#include "tt/mod_bike.h"
#include "tt/mod_rig.h"

#include "base/log.h"
#include "formats/course/course_model.h"
#include "formats/json.h"
#include "formats/png_reader.h"
#include "gt4r/formats/course/course_recipe.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/race/car_lamps.h"
#include "gt4r/race/car_visual.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

namespace tt::mods {
using namespace gt4r;
using gt3r::json::Value;
namespace {
constexpr char kMagic[8] = {'T', 'T', 'R', 'B', 'I', 'K', 'E', '2'};
constexpr size_t kFooter = 32; // offset and size of the glb, the INI and the pictures, then the magic
constexpr int kObjects = 100;  // the first of the dash's objects among the owners of a node
constexpr size_t kRig = 0xe4;

std::string_view text_of(ByteSpan bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

std::string_view document(ByteSpan glb) {
    if (glb.size() < 20 || !gt3r::has_magic(glb, "glTF")) throw FormatError("glTF: not a .glb file");
    const size_t size = rd32(glb, 12);
    if (size > glb.size() - 20) throw FormatError("glTF: truncated file");
    return text_of(glb.subspan(20, size));
}

// Blender numbers a second object of the same name.
std::string unnumbered(std::string name) {
    if (const auto dot = name.rfind('.'); dot != std::string::npos && name.find_first_not_of("0123456789", dot + 1) == std::string::npos)
        name.resize(dot);
    return name;
}

std::optional<Piece> named(const std::string& name) {
    static constexpr std::pair<std::string_view, Piece> names[] = {
        {"chassis", Piece::Chassis}, {"bars", Piece::Bars}, {"fork", Piece::Fork}, {"swingarm", Piece::Swingarm},
        {"front_wheel", Piece::FrontWheel}, {"rear_wheel", Piece::RearWheel}, {"shadow", Piece::Shadow}};
    for (const auto& [key, piece] : names)
        if (name == key) return piece;
    return std::nullopt;
}

// Who each node belongs to: a Piece or an object of the dash, by its own name, else
// the nearest named node above it, else the chassis.
std::vector<int> node_owners(const Value& doc, const std::vector<std::string>& objects) {
    const auto owner = [&](const Value& node) -> std::optional<int> {
        const auto name = gt3r::to_lower(node["name"].string());
        for (const auto& known : {name, unnumbered(name)})
            if (const auto it = std::find(objects.begin(), objects.end(), known); it != objects.end())
                return kObjects + int(it - objects.begin());
        const auto piece = named(unnumbered(name));
        return piece ? std::optional<int>(int(*piece)) : std::nullopt;
    };
    const auto& nodes = doc["nodes"].items();
    std::vector<int> parent(nodes.size(), -1);
    for (size_t i = 0; i < nodes.size(); ++i)
        for (const auto& child : nodes[i]["children"].items())
            if (const int k = child.integer(-1); k >= 0 && size_t(k) < nodes.size()) parent[size_t(k)] = int(i);
    std::vector<int> out(nodes.size(), int(Piece::Chassis));
    for (size_t i = 0; i < nodes.size(); ++i) {
        int at = int(i);
        for (int depth = 0; at >= 0 && depth < 64; ++depth, at = parent[size_t(at)])
            if (const auto found = owner(nodes[size_t(at)])) {
                out[i] = *found;
                break;
            }
    }
    return out;
}

std::vector<std::string> objects_of(const std::optional<Dash>& dash) { return dash ? dash->objects() : std::vector<std::string>{}; }

// The file with one owner's meshes alone. Every node keeps its place.
Bytes only(ByteSpan glb, const std::vector<std::string>& objects, int owner, bool outline) {
    Value doc = Value::parse(document(glb));
    const auto pieces = node_owners(doc, objects);
    Value* nodes = doc.member("nodes");
    for (size_t i = 0; i < pieces.size(); ++i)
        if (pieces[i] != owner) nodes->item(i)->erase("mesh");
    if (Value* meshes = outline ? doc.member("meshes") : nullptr)
        for (size_t i = 0; i < meshes->size(); ++i)
            if (Value* prims = meshes->item(i)->member("primitives"))
                for (size_t k = 0; k < prims->size(); ++k) prims->item(k)->erase("material");
    std::string text = doc.dump();
    text.resize((text.size() + 3) & ~size_t(3), ' ');
    Bytes out(glb.begin(), glb.begin() + 20);
    out.insert(out.end(), text.begin(), text.end());
    const auto rest = glb.subspan(20 + rd32(glb, 12));
    out.insert(out.end(), rest.begin(), rest.end());
    gt3r::write_le<u32>(out, 8, u32(out.size()));
    gt3r::write_le<u32>(out, 12, u32(text.size()));
    return out;
}

void write_lamps(Bytes& out, size_t info, const db::ModCarDef& d) {
    auto lamps = d.lamps;
    if (!lamps.any()) return;
    // resolve_lamps turns the points to the game's axes. Take the pivot off first.
    const auto& pivot = d.rig.at("pivot");
    const auto move = [&](std::array<float, 3>& p) {
        for (size_t i = 0; i < 3; ++i) p[i] -= pivot[i];
    };
    for (auto& list : lamps.lists)
        if (list)
            for (auto& lamp : *list) {
                move(lamp.pos);
                if (lamp.test) move(*lamp.test);
            }
    const auto donor = gt4r::race::read_car_lamps(out, info);
    std::vector<std::string> notes;
    const auto own = gt3r::race::resolve_lamps(lamps, donor, 0, &notes);
    for (const auto& note : notes) LOG_WARN("Mod bike %s: %s", d.label.c_str(), note.c_str());
    for (size_t list = 0; list < own.size(); ++list) {
        const bool given = lamps.lists[list] || (list == 2 && lamps.lists[1]);
        if (!given) continue;
        const size_t at = info + 0x18 + 8 * list;
        const size_t source = rd32(out, at) ? rd32(out, at + 4) : 0;
        Bytes base(0x70, 0);
        if (source && source + base.size() <= out.size()) std::copy_n(out.begin() + ptrdiff_t(source), base.size(), base.begin());
        out.resize((out.size() + 15) & ~size_t(15));
        gt3r::write_le<u32>(out, at, u32(own[list].size()));
        gt3r::write_le<u32>(out, at + 4, u32(out.size()));
        for (const auto& lamp : own[list]) {
            Bytes row = base;
            const auto put = [&](size_t o, const gt3r::render::Vec3& v) {
                gt3r::write_le(row, o, v.x), gt3r::write_le(row, o + 4, v.y), gt3r::write_le(row, o + 8, v.z);
            };
            const auto& r = lamp.rec;
            put(0x00, r.xaxis);
            put(0x10, cross(r.view_axis, r.xaxis));
            put(0x20, r.view_axis);
            put(0x30, r.pos);
            gt3r::write_le(row, 0x40, r.a), gt3r::write_le(row, 0x44, r.b);
            put(0x48, r.test);
            for (size_t i = 0; i < 3; ++i) gt3r::write_le(row, 0x54 + 4 * i, r.rgb[i]);
            gt3r::write_le<u32>(row, 0x60, u32(r.exponent));
            gt3r::write_le<u16>(row, 0x64, r.fade ? 1 : 0);
            gt3r::write_le<u16>(row, 0x66, u16(lamp.flash));
            gt3r::write_le(row, 0x68, lamp.flash_phase);
            gt3r::write_le<u16>(row, 0x6c, 0); // on the chassis
            out.insert(out.end(), row.begin(), row.end());
        }
    }
}
} // namespace

std::optional<Body> body(ByteSpan file) {
    if (file.size() < kFooter || std::memcmp(file.data() + file.size() - 8, kMagic, 8) != 0) return std::nullopt;
    const size_t at = file.size() - kFooter;
    const size_t glb = rd32(file, at), glb_size = rd32(file, at + 4), ini = rd32(file, at + 8), ini_size = rd32(file, at + 12);
    const size_t art = rd32(file, at + 16), art_size = rd32(file, at + 20);
    if (glb > at || glb_size > at - glb || ini > at || ini_size > at - ini || art > at || art_size > at - art) throw FormatError("Damaged mod bike");
    if (!glb_size) return std::nullopt;
    Body out;
    out.glb = file.subspan(glb, glb_size);
    std::string error;
    auto def = db::parse_mod_car(text_of(file.subspan(ini, ini_size)), &error);
    if (!def) throw FormatError("Mod bike: " + error);
    out.def = std::move(*def);
    if (!out.def.dash.empty()) {
        out.dash = read_dash(out.def.dash, out.def.max_rpm, &error);
        if (!out.dash) throw FormatError("Mod bike: " + error);
    }
    for (auto rest = file.subspan(art, art_size); rest.size() >= 8;) {
        const size_t name = rd32(rest, 0), size = rd32(rest, 4);
        if (name > rest.size() - 8 || size > rest.size() - 8 - name) throw FormatError("Damaged mod bike");
        out.pictures.emplace(text_of(rest.subspan(8, name)), rest.subspan(8 + name, size));
        rest = rest.subspan(8 + name + size);
    }
    const Value doc = Value::parse(document(out.glb));
    const auto objects = objects_of(out.dash);
    const auto pieces = node_owners(doc, objects);
    std::vector<bool> found(objects.size());
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (!doc["nodes"][i].has("mesh")) continue;
        if (pieces[i] >= kObjects) found[size_t(pieces[i] - kObjects)] = true;
        else out.pieces |= 1u << pieces[i];
    }
    for (size_t i = 0; i < objects.size(); ++i)
        if (!found[i]) out.missing.push_back(objects[i]);
    if (!out.has(Piece::Chassis)) throw FormatError("Mod bike " + out.def.label + ": the .glb has no chassis");
    return out;
}

gt3r::scene::Model Body::model(Piece piece, unsigned paint, bool outline) const {
    return has(piece) ? object(int(piece), paint, outline, true) : gt3r::scene::Model{};
}

int Body::find(const std::string& name) const {
    if (std::find(missing.begin(), missing.end(), name) != missing.end()) return -1;
    const auto all = objects_of(dash);
    const auto it = std::find(all.begin(), all.end(), name);
    return it == all.end() ? -1 : kObjects + int(it - all.begin());
}

gt3r::scene::Model Body::needle(bool speed, unsigned paint) const {
    const int owner = dash ? find(std::string(speed ? Dash::kSpeed : Dash::kTach)) : -1;
    return owner < 0 ? gt3r::scene::Model{} : object(owner, paint, false, true);
}

gt3r::scene::Model Body::lit(bool bars, unsigned paint) const {
    namespace scene = gt3r::scene;
    scene::Model out;
    if (!dash) return out;
    // Read at night as by day: no light falls on them.
    const auto glow = [](scene::Primitive& p) {
        p.flags |= scene::kUnlit;
        p.material = {};
    };
    size_t place = 0;
    std::map<std::string, int> textures;
    for (const auto* number : {&dash->speed_digits, &dash->rpm_digits, &dash->gear_digit}) {
        for (const auto& name : number->places) {
            const size_t at = place++;
            const int owner = number->bars == bars ? find(name) : -1;
            const auto picture = pictures.find(number->picture);
            if (owner < 0 || picture == pictures.end()) continue;
            auto [it, fresh] = textures.try_emplace(number->picture, int(out.textures.size()));
            if (fresh) {
                auto image = gt3r::decode_png(picture->second, 4096);
                scene::Texture t;
                t.name = def.label + "/" + number->picture;
                t.width = image.width, t.height = image.height;
                t.rgba = std::move(image.rgba);
                t.clamp_u = t.clamp_v = true;
                out.textures.push_back(std::move(t));
            }
            const auto flat = object(owner, paint, true, false);
            for (int cell = 0; cell < Dash::kCells; ++cell)
                for (auto mesh : flat.meshes) {
                    mesh.node = Dash::digit(at, cell);
                    for (auto& v : mesh.vertices) {
                        v.uv[0] = (float(cell) + std::clamp(v.uv[0], 0.f, 1.f)) / Dash::kCells;
                        v.uv[1] = std::clamp(v.uv[1], 0.f, 1.f);
                        v.color = 0xFFFFFFFFu;
                    }
                    for (auto& p : mesh.primitives) {
                        glow(p);
                        p.texture = it->second;
                        p.flags |= scene::kAlphaBlend | scene::kNoDepthWrite | scene::kDoubleSided;
                        p.uv_region[0] = float(cell) / Dash::kCells, p.uv_region[2] = float(cell + 1) / Dash::kCells;
                        p.uv_region[1] = 0, p.uv_region[3] = 1;
                    }
                    out.meshes.push_back(std::move(mesh));
                }
        }
    }
    const auto lamp = [&](const std::string& name, int id) {
        const int owner = find(name);
        if (owner < 0) return;
        auto part = object(owner, paint, false, false);
        for (auto& mesh : part.meshes) {
            mesh.node = id;
            for (auto& p : mesh.primitives) glow(p);
        }
        gt3r::course::append_model(out, std::move(part));
    };
    if (dash->bar_bars == bars)
        for (size_t i = 0; i < dash->bar.size(); ++i) lamp(dash->bar[i], dash->segment(i));
    if (!dash->shift.empty() && dash->shift_bars == bars) lamp(dash->shift, dash->light());
    out.compute_bounds();
    return out;
}

gt3r::scene::Model Body::object(int owner, unsigned paint, bool outline, bool reflections) const {
    gt3r::GlbOptions o;
    o.reflections = reflections;
    if (!def.paints.empty()) {
        const auto& rgb = def.paints[std::min<size_t>(paint, def.paints.size() - 1)].second;
        o.paint = std::array<float, 3>{rgb[0] / 255.f, rgb[1] / 255.f, rgb[2] / 255.f};
    }
    o.materials = def.materials;
    o.looks = gt4r::race::own_body_looks();
    o.reflection_rows = std::array<float, 2>{1, 0};
    auto out = gt3r::load_glb(only(glb, objects_of(dash), owner, outline), o, def.label);
    const auto& p = def.rig.at("pivot");
    for (auto& mesh : out.meshes) {
        mesh.lod = 0;
        for (auto& v : mesh.vertices) v.pos[0] += p[0], v.pos[1] -= p[1], v.pos[2] += p[2];
    }
    out.compute_bounds();
    return out;
}

Bytes compose(ByteSpan donor, const std::string& ini, ByteSpan glb, const std::map<std::string, Bytes>& pictures) {
    std::string error;
    const auto d = db::parse_mod_car(ini, &error);
    if (!d) throw FormatError(error);
    if (!car::CarFile::is_car(donor)) throw FormatError("The donor's model is not a motorcycle");
    Bytes out(donor.begin(), donor.end());
    const size_t info = rd32(donor, 0x10), rig = rd32(donor, info + 0x60);
    if (rig > out.size() || out.size() - rig < kRig) throw FormatError("The donor has no bike rig");
    write_rig(d->rig, [&](size_t at) { return gt3r::read_le<float>(out, rig + at); },
              [&](size_t at, float x) { gt3r::write_le(out, rig + at, x); });
    if (!glb.empty()) {
        if (!d->rig.contains("pivot")) throw FormatError("A body of its own needs [rig] pivot");
        std::fill_n(out.begin() + ptrdiff_t(info + 0x64), 3, u8(0)); // the donor's number plates are on its own fairing
        write_lamps(out, info, *d);
    }
    out.resize((out.size() + 15) & ~size_t(15));
    const size_t at = out.size();
    out.insert(out.end(), glb.begin(), glb.end());
    const size_t text = out.size();
    out.insert(out.end(), ini.begin(), ini.end());
    const size_t art = out.size();
    for (const auto& [name, bytes] : pictures) {
        const size_t head = out.size();
        out.resize(head + 8);
        gt3r::write_le<u32>(out, head, u32(name.size())), gt3r::write_le<u32>(out, head + 4, u32(bytes.size()));
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    const size_t art_size = out.size() - art;
    out.resize((out.size() + 3) & ~size_t(3));
    const size_t foot = out.size();
    out.resize(foot + kFooter);
    gt3r::write_le<u32>(out, foot, u32(at)), gt3r::write_le<u32>(out, foot + 4, u32(glb.size()));
    gt3r::write_le<u32>(out, foot + 8, u32(text)), gt3r::write_le<u32>(out, foot + 12, u32(ini.size()));
    gt3r::write_le<u32>(out, foot + 16, u32(art)), gt3r::write_le<u32>(out, foot + 20, u32(art_size));
    std::memcpy(out.data() + foot + 24, kMagic, 8);
    return out;
}

gt3r::Vfs::CourseRecipes recipes(const gt3r::Volume* disc, std::string language) {
    auto out = course::mod_course_recipes(disc);
    // The donor's model name, from the disc's own tables. A bike is read on loading
    // threads, so keep this apart from the app's database.
    struct Models {
        std::mutex mutex;
        std::map<std::string, std::string> names;
    };
    auto models = std::make_shared<Models>();
    const auto model_of = [disc, language = std::move(language), models](const std::string& label) {
        std::lock_guard lock(models->mutex);
        if (models->names.empty()) {
            db::SpecDb stock([disc](const std::string& path) -> std::optional<Bytes> {
                const auto* entry = disc->find(path);
                if (!entry) return std::nullopt;
                return disc->read(*entry);
            }, [disc](const std::string& dir) { return disc->list_dir(dir); }, language);
            for (const auto& bike : stock.cars()) models->names.emplace(bike.label, bike.model);
        }
        const auto it = models->names.find(label);
        if (it == models->names.end()) throw FormatError("the donor '" + label + "' is not a bike of this disc");
        return it->second;
    };
    struct Checked {
        std::mutex mutex;
        std::set<std::string> labels;
    };
    auto checked = std::make_shared<Checked>();
    out.build = [course = out.build, model_of, checked](const gt3r::IniDocument& ini, const std::string& label, const std::string& path,
                                               const std::string& root, const gt3r::Vfs::CourseRecipes::Reader& read) -> Bytes {
        if (!path.starts_with("car/")) return course(ini, label, path, root, read);
        // The course reader has taken what looks like a comment off, a color's #RRGGBB too.
        const auto raw = gt3r::read_mod_folder_file(root, "bikes/" + label + ".ini");
        if (!raw) throw FormatError("cannot read it");
        const std::string text(text_of(*raw));
        std::string error;
        const auto def = db::parse_mod_car(text, &error);
        if (!def) throw FormatError(error);
        const auto folder = path.substr(0, path.rfind('/') + 1);
        const auto name = folder + model_of(def->donor);
        if (path.ends_with(".pat")) return def->model_file.empty() ? read(name + ".pat").value_or(Bytes{}) : Bytes{}; // (its own body: [paints])
        const auto donor = read(name);
        if (!donor) throw FormatError("missing " + name);
        if (def->model_file.empty()) return compose(*donor, text, {});
        try {
            const auto glb = gt3r::read_mod_folder_file(root, def->model_file);
            if (!glb) throw FormatError("missing " + def->model_file);
            std::map<std::string, Bytes> pictures;
            std::vector<std::string> notes;
            if (const auto dash = def->dash.empty() ? std::nullopt : read_dash(def->dash, def->max_rpm, nullptr))
                for (const auto* number : {&dash->speed_digits, &dash->rpm_digits, &dash->gear_digit}) {
                    if (number->picture.empty() || pictures.contains(number->picture)) continue;
                    auto bytes = gt3r::read_mod_folder_file(root, number->picture);
                    const auto size = bytes ? gt3r::png_size(*bytes) : std::nullopt;
                    if (!size) {
                        notes.push_back(number->picture + (bytes ? " is not a PNG" : " is missing"));
                        continue;
                    }
                    if (size->first % Dash::kCells) notes.push_back(number->picture + ": its width does not divide into 11 cells");
                    pictures.emplace(number->picture, std::move(*bytes));
                }
            auto out = compose(*donor, text, *glb, pictures);
            // Read each part once here: a race cannot start without its bikes' files.
            std::lock_guard lock(checked->mutex);
            if (!checked->labels.contains(label)) {
                const auto own = body(out);
                for (int i = 0; own && i < int(Piece::Count); ++i) own->model(Piece(i), 0);
                if (own && own->dash) {
                    for (const bool side : {false, true}) own->needle(side, 0), own->lit(side, 0);
                    for (const auto& name : own->missing) notes.push_back("the .glb has no object named " + name);
                }
                for (const auto& note : notes) LOG_WARN("Mod bike %s: [dash] %s", label.c_str(), note.c_str());
                checked->labels.insert(label);
            }
            return out;
        } catch (const std::exception& e) {
            LOG_WARN("Mod bike %s: %s. It has its donor's body.", label.c_str(), e.what());
            return *donor;
        }
    };
    return out;
}

bool challenge(gt4r::db::SpecDb& db, const std::string& bike) {
    const auto* labels = db.labels("RACE");
    const auto* races = db.table("RACE");
    const auto* courses = db.labels("COURSE");
    const auto id = labels ? labels->id("ttc01_" + bike) : std::nullopt;
    const auto row = id && races ? races->row(*id) : gt3r::ByteSpan{};
    return courses && row.size() >= 4 && courses->label(gt3r::rd32(row, 0));
}
} // namespace tt::mods
