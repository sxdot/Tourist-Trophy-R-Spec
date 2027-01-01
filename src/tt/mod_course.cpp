#include "tt/mod_course.h"

#include "base/file.h"
#include "base/log.h"
#include "formats/course/course_recipe.h"
#include "formats/gs_memory.h"
#include "formats/png_reader.h"
#include "gt4r/formats/course/ai_line.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/formats/course/runway.h"
#include "gt4r/formats/db/specdb.h"
#include "gt4r/menu/font.h"
#include "gt4r/menu/kanji_font.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/text_layout.h"
#include "gt4r/race/race_display.h"
#include "tt/gt4_disc.h"
#include "tt/menu_picture.h"
#include "video/field_layout.h"
#include "video/ipu.h"
#include "video/yuv.h"
#include <algorithm>
#include <cmath>

namespace tt::mods {
using namespace gt4r;
using script::Kind;
using script::Module;
using script::Value;

namespace {
// ---- What the course's INI says beside what the engine reads.
struct Info {
    std::string label, name, short_name, description, category, base;
    std::string photo, logo, map, thumb; // host files
    int riders = 6;
    bool gt4 = false; // the player's GT4 disc has it: no mod, no file
};

const db::SpecDb::ModCourse* row_of(db::SpecDb& db, const std::string& label) {
    for (const auto& c : db.mod_courses())
        if (c.id && c.label == label) return &c;
    return nullptr;
}

std::optional<Info> info(db::SpecDb& db, const std::string& label) {
    const auto* c = row_of(db, label);
    if (!c) return {};
    Info i;
    i.label = label;
    i.name = c->name;
    const auto* labels = db.labels("COURSE");
    if (const auto* table = db.table("COURSE"))
        if (const ByteSpan row = table->row(c->id); row.size() > 0x12) i.riders = row[0x12] ? 1 : row[0x11];
    if (c->file.empty()) {
        i.gt4 = true;
        i.description = "From your Gran Turismo 4 disc.";
        i.base = tt::gt4::plain(label);
        if (labels && labels->id("tt_" + i.base)) i.base = "tt_" + i.base;
        for (const char* real : {"sarthe", "tsukuba_wet", "infineon_nascar", "new_fisco_gt"})
            if (label.starts_with(real)) i.category = "circuit";
        if (i.base.starts_with("paris_") || label == "lasvegas") i.category = "city";
        return i;
    }
    const auto ini = gt3r::course::load_course_ini(c->file);
    if (!ini) return i;
    const auto text = [&](const char* key) { return ini->get("course", key).value_or(""); };
    i.short_name = text("short_name");
    i.description = text("description");
    i.category = text("category");
    i.base = text("base");
    // GT4's name for a course TT has too: its page and its still are TT's.
    if (labels && !labels->id(i.base) && labels->id("tt_" + i.base)) i.base = "tt_" + i.base;
    // <mod>/courses/<label>.ini. The pictures are named from the mod's folder and stay inside it.
    const auto root = c->file.substr(0, c->file.rfind("/courses/") + 1);
    const auto file = [&](const char* key) -> std::string {
        const auto name = ini->get("pictures", key).value_or("");
        if (name.empty() || name[0] == '/' || name.find("..") != std::string::npos || name.find_first_of("\\:") != std::string::npos) return {};
        return root + name;
    };
    i.photo = file("photo"), i.logo = file("logo"), i.map = file("map"), i.thumb = file("thumb");
    return i;
}

// ---- Pictures.
constexpr u32 kPhotoW = 640, kPhotoH = 448;

bool has(const Image& i) { return i.width && i.height && i.rgba.size() >= size_t(i.width) * i.height; }

Image blank(u32 w, u32 h) {
    Image i;
    i.width = w, i.height = h;
    i.rgba.assign(size_t(w) * h, 0);
    return i;
}

void lay_over(Image& to, const Image& from, int x, int y) {
    for (u32 sy = 0; sy < from.height; ++sy)
        for (u32 sx = 0; sx < from.width; ++sx) {
            const int tx = x + int(sx), ty = y + int(sy);
            if (tx < 0 || ty < 0 || tx >= int(to.width) || ty >= int(to.height)) continue;
            const u32 s = from.rgba[size_t(sy) * from.width + sx];
            u32& d = to.rgba[size_t(ty) * to.width + size_t(tx)];
            const u32 sa = s >> 24, da = d >> 24;
            if (!sa) continue;
            const u32 a = sa + da * (255 - sa) / 255;
            u32 v = a << 24;
            for (int c = 0; c < 24; c += 8)
                v |= std::min(255u, ((s >> c & 0xFF) * sa + (d >> c & 0xFF) * da * (255 - sa) / 255) / std::max(1u, a)) << c;
            d = v;
        }
}

// Each pixel the mean of those under it by their alpha, or the nearest when it grows.
Image resampled(const Image& from, u32 w, u32 h) {
    if (from.width == w && from.height == h) return from;
    Image out = blank(w, h);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const u32 x0 = u32(u64(x) * from.width / w), x1 = std::max(x0 + 1, u32(u64(x + 1) * from.width / w));
            const u32 y0 = u32(u64(y) * from.height / h), y1 = std::max(y0 + 1, u32(u64(y + 1) * from.height / h));
            u64 sum[3] = {}, alpha = 0, n = 0;
            for (u32 sy = y0; sy < std::min(y1, from.height); ++sy)
                for (u32 sx = x0; sx < std::min(x1, from.width); ++sx, ++n) {
                    const u32 p = from.rgba[size_t(sy) * from.width + sx], a = p >> 24;
                    alpha += a;
                    for (int c = 0; c < 3; ++c) sum[c] += u64(p >> (8 * c) & 0xFF) * a;
                }
            u32 v = n ? u32(alpha / n) << 24 : 0;
            if (alpha)
                for (int c = 0; c < 3; ++c) v |= u32(sum[c] / alpha) << (8 * c);
            out.rgba[size_t(y) * w + x] = v;
        }
    return out;
}

// The size the pages lay it out at, whatever its pixels.
Image shown_at(Image i, u32 w, u32 h) {
    i.original_width = std::max(1u, w), i.original_height = std::max(1u, h);
    return i;
}

// Smaller to fit w x h, by its layout size; up to `detail` pixels a unit are kept.
Image within(const Image& i, u32 w, u32 h, u32 detail) {
    if (!has(i)) return {};
    const float s = std::min({1.f, float(w * detail) / float(i.width), float(h * detail) / float(i.height)});
    Image out = resampled(i, std::max(1u, u32(float(i.width) * s)), std::max(1u, u32(float(i.height) * s)));
    const float fit = std::min({1.f, float(w) / float(out.width), float(h) / float(out.height)});
    const u32 lw = u32(std::lround(float(out.width) * fit)), lh = u32(std::lround(float(out.height) * fit));
    return shown_at(std::move(out), lw, lh);
}

// The middle of it, cut to w x h.
Image cut(const Image& from, u32 w, u32 h) {
    if (!has(from)) return {};
    Image out = blank(std::max(1u, std::min(from.width, u32(u64(from.height) * w / h))),
                      std::max(1u, std::min(from.height, u32(u64(from.width) * h / w))));
    const u32 left = (from.width - out.width) / 2, top = (from.height - out.height) / 2;
    for (u32 y = 0; y < out.height; ++y)
        std::copy_n(from.rgba.begin() + ptrdiff_t(size_t(top + y) * from.width + left), out.width, out.rgba.begin() + ptrdiff_t(size_t(y) * out.width));
    if (out.width > w * 3) out = resampled(out, w * 3, h * 3);
    return shown_at(std::move(out), w, h);
}

Image png(const std::string& file) {
    if (file.empty()) return {};
    try {
        const auto data = gt3r::read_host_file(file);
        if (!data) throw FormatError("not read");
        gt3r::PngImage p = gt3r::decode_png(*data, 4096, 4096ull * 2304);
        Image out;
        out.width = p.width, out.height = p.height, out.rgba = std::move(p.rgba);
        return out;
    } catch (const std::exception& e) {
        LOG_WARN("Course picture %s: %s", file.c_str(), e.what());
        return {};
    }
}

// A name in the largest of the disc's fonts that has its letters, in one line or two.
Image name_picture(ByteSpan fnt, const std::string& name) {
    const auto file = menu::read_fonts(fnt);
    const auto spacing = menu::read_font_spacing(fnt);
    const auto letters = menu::decode_utf8(name);
    const gt3r::text::LatinFont* font = nullptr;
    for (const auto& f : file.fonts) {
        if (!f.has('A') || !f.has('a') || !std::ranges::all_of(letters, [&](char32_t c) { return c == U' ' || f.has(u32(c)); })) continue;
        const auto rank = [](const auto& x) { return x.name.starts_with("hb") ? 2 : x.name.starts_with("h") ? 1 : 0; };
        if (!font || std::pair(rank(f), f.line_height) > std::pair(rank(*font), font->line_height)) font = &f;
    }
    if (!font || name.empty()) return {};
    menu::TextStyle style;
    style.font = font;
    if (const auto it = spacing.find(font->name); it != spacing.end()) style.spacing = it->second;
    std::string text;
    for (const char c : name) text += c == '%' ? "%%" : std::string(1, c);
    if (text.size() > 14) {
        size_t best = std::string::npos;
        const auto off = [&](size_t at) { return std::abs(long(at) * 2 - long(text.size())); };
        for (size_t at = text.find(' '); at != std::string::npos; at = text.find(' ', at + 1))
            if (best == std::string::npos || off(at) < off(best)) best = at;
        if (best != std::string::npos) text[best] = '\n';
    }
    style.align = gt3r::text::HAlign::Center;
    const auto lay = menu::layout_menu_text(text, style, 0, 0);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const auto& g : lay.glyphs) {
        if (!g.font || !g.sw || !g.sh) continue;
        x0 = std::min(x0, g.x), y0 = std::min(y0, g.y), x1 = std::max(x1, g.x + g.w), y1 = std::max(y1, g.y + g.h);
    }
    if (x1 <= x0 || y1 <= y0 || x1 - x0 > 4096 || y1 - y0 > 512) return {};
    Image out = blank(u32(std::ceil(x1 - x0)) + 2, u32(std::ceil(y1 - y0)) + 2);
    for (const auto& g : lay.glyphs) {
        if (!g.font || !g.sw || !g.sh) continue;
        const Image& atlas = g.font->atlas[0];
        Image cell = blank(g.sw, g.sh);
        for (u32 y = 0; y < g.sh; ++y)
            for (u32 x = 0; x < g.sw; ++x)
                if (g.sx + x < atlas.width && g.sy + y < atlas.height) cell.rgba[size_t(y) * g.sw + x] = atlas.rgba[size_t(g.sy + y) * atlas.width + g.sx + x];
        lay_over(out, cell, int(std::lround(g.x - x0)) + 1, int(std::lround(g.y - y0)) + 1);
    }
    return out;
}

// The pictures of GT4's courses are still on TT's disc, a folder for each kind. Those of a
// reverse course are its plain one's, which may be one TT has as its own.
Image disc_picture(const Info& c, const Reader& read, const std::string& folder, bool versions) {
    if (!c.gt4) return {};
    std::vector<std::string> labels{c.label};
    if (versions) labels.push_back(tt::gt4::plain(c.label)), labels.push_back(c.base);
    for (const auto& label : labels)
        if (const auto file = read("piece/" + folder + "/" + label + ".img"); file && gt3r::Tex1::is_tex1(*file)) {
            const auto set = gt3r::Tex1::parse(*file);
            if (set.textures.empty()) continue;
            gt3r::GsMemory gs;
            set.upload(*file, gs);
            if (Image i = set.decode(gs, 0); has(i)) return i;
        }
    return {};
}

Image logo_of(const Info& c, const Reader& read) {
    if (Image own = png(c.logo); has(own)) return own;
    if (Image own = disc_picture(c, read, "crs_logo", false); has(own)) return own;
    for (const char* path : {"font/TTsystem.fnt", "font/system.fnt"})
        if (const auto font = read(path))
            for (const auto& name : {c.name, c.label})
                if (Image i = name_picture(*font, name); has(i)) return i;
    return {};
}

Image map_of(const Info& c, const Reader& read) {
    if (Image own = png(c.map); has(own)) return own;
    if (Image own = disc_picture(c, read, "crs_map", true); has(own)) return own;
    if (const auto file = read("crs/" + c.label)) {
        auto map = race::CourseMap::parse(course::CourseFile::parse(*file).section(*file, course::kSlotMiniMap));
        if (has(map.image)) return std::move(map.image);
    }
    return {};
}

// The disc's still of the course a mod starts from.
Image still_of(const std::string& label, const Reader& read) {
    const auto file = label.empty() ? std::nullopt : read("mpeg/tt/course.ipic");
    if (!file) return {};
    for (const auto& e : gt3r::video::parse_ipua(*file)) {
        if (e.name != label || size_t(e.offset) + e.size > file->size()) continue;
        auto frame = gt3r::video::decode_ipum(ByteSpan(*file).subspan(e.offset, e.size));
        if (gt3r::video::seam_ratio(frame) > gt3r::video::FieldLayoutDetector::kSeamThreshold) frame = gt3r::video::weave_fields(frame);
        Image out;
        out.rgba = gt3r::video::frame_to_rgba(frame);
        out.width = u32(std::max(0, int(frame.width))), out.height = u32(std::max(0, int(frame.height)));
        if (has(out)) return out;
    }
    return {};
}

Image photo_of(const Info& c, const Reader& read) {
    if (Image own = png(c.photo); has(own)) return own;
    if (Image own = disc_picture(c, read, "crs_pict", true); has(own)) return own;
    if (Image disc = still_of(c.base, read); has(disc)) return disc;
    // A plain ground, lighter to the top, with the course's map.
    Image out = blank(kPhotoW, kPhotoH);
    for (u32 y = 0; y < kPhotoH; ++y) {
        const float t = 1.f - float(y) / float(kPhotoH);
        const u32 r = u32(18 + 30 * t), g = u32(24 + 40 * t), b = u32(36 + 56 * t);
        std::fill_n(out.rgba.begin() + ptrdiff_t(size_t(y) * kPhotoW), kPhotoW, 0xFF000000u | b << 16 | g << 8 | r);
    }
    if (const Image m = within(map_of(c, read), 360, 170, 1); has(m)) lay_over(out, m, int(kPhotoW - m.width) / 2, int(kPhotoH - m.height) / 2);
    return out;
}

// The pictures' folders, and the size of the disc's in each.
enum class Art { Icon, Logo, Map, SmallMap, Mini };
struct Folder {
    std::string_view path;
    Art art;
};
constexpr Folder kFolders[] = {{"course/icon/", Art::Icon}, {"piece/crs_logo/", Art::Logo}, {"piece/crs_map/", Art::Map},
                               {"piece/crs_map_s/", Art::SmallMap}, {"piece/crs_mini/", Art::Mini}};

std::optional<std::pair<Art, std::string>> art_of(std::string_view path) {
    while (path.starts_with('/')) path.remove_prefix(1);
    if (path.starts_with("image/")) path.remove_prefix(6);
    if (path.size() < 5 || (!path.ends_with(".png") && !path.ends_with(".img"))) return {};
    path.remove_suffix(4);
    for (const auto& f : kFolders)
        if (path.starts_with(f.path)) return std::pair{f.art, std::string(path.substr(f.path.size()))};
    return {};
}

// ---- The scripts' lists.
std::vector<Value>* list_of(const std::shared_ptr<Module>& m, const std::string& name) {
    const auto v = m ? m->find(name) : nullptr;
    return v ? v->value.items() : nullptr;
}

std::string code_of(script::Vm& vm, const Value& entry) {
    const auto* pair = entry.items();
    const Value code = pair ? (pair->empty() ? Value{} : pair->front()) : vm.attribute(entry, "code");
    return code.kind == Kind::String ? code.as_string() : std::string();
}

// Onto a list once. A list in the order of its codes stays so: the pages look
// real and city courses up by halves.
void put_on(script::Vm& vm, std::vector<Value>* list, const std::string& label, const Value& entry) {
    if (!list) return;
    std::vector<std::string> codes;
    for (const auto& v : *list) codes.push_back(code_of(vm, v));
    if (std::ranges::find(codes, label) != codes.end()) return;
    const auto at = std::ranges::is_sorted(codes) ? std::ranges::upper_bound(codes, label) : codes.end();
    list->insert(list->begin() + (at - codes.begin()), entry);
}

float length_of(const Reader& read, const std::string& label, float& height) {
    height = 0;
    try {
        const auto data = read("crs/" + label);
        if (!data || !course::CourseFile::looks_like_course(*data)) return 0;
        const ByteSpan road = course::CourseFile::parse(*data).section(*data, course::kSlotRunway);
        if (!course::Runway::is_runway(road)) return 0;
        const auto r = course::Runway::parse(road);
        if (!r.checkpoints.empty()) {
            const auto [low, high] = std::ranges::minmax_element(r.checkpoints, {}, [](const auto& p) { return p.middle.y; });
            height = high->middle.y - low->middle.y;
        }
        return r.length;
    } catch (const std::exception& e) {
        LOG_WARN("Mod course %s: no road length: %s", label.c_str(), e.what());
        return 0;
    }
}

// An entry with the attributes of the scripts' ArcadeCourse. The road is read
// when a page first shows its length: a recipe has to be built for it.
Value entry_of(menu::Runtime& rt, const Info& c) {
    struct Road { float length = -1, height = 0; };
    auto o = std::make_shared<menu::Object>("ArcadeCourse");
    auto road = std::make_shared<Road>();
    const auto measured = [road, rt = &rt, label = c.label]() -> const Road& {
        if (road->length < 0) road->length = length_of(rt->reader(), label, road->height);
        return *road;
    };
    o->set("code", Value::string(c.label));
    o->property("length", [measured] { return Value::number(measured().length); });
    o->property("height", [measured] { return Value::number(measured().height); });
    o->set("nation", Value{});
    o->set("has_reverse", Value::integer(0));
    o->set("can_splitbattle", Value::integer(c.riders >= 2));
    o->set("can_arcade", Value::integer(c.riders >= 2));
    return menu::object_value(o);
}

// The page a course is on: its category, else its base's, else the originals.
std::string page_of(script::Vm& vm, const std::shared_ptr<Module>& courses, const Info& c) {
    if (c.category == "circuit") return "real";
    if (c.category == "city") return "city";
    if (c.category.empty() && !c.base.empty())
        for (const char* page : {"real", "city"})
            if (const auto* list = list_of(courses, std::string(page) + "_crslist"))
                if (std::ranges::any_of(*list, [&](const Value& v) { return code_of(vm, v) == c.base; })) return page;
    return "original";
}
} // namespace

bool mod_course(db::SpecDb& db, const std::string& label) { return row_of(db, label) != nullptr; }

bool solo_course(db::SpecDb& db, const std::string& label) {
    const auto c = info(db, label);
    return c && c->riders < 2;
}

Bytes rider_lines(db::SpecDb& db, const std::string& label, float length, Bytes file) {
    const auto* c = row_of(db, label);
    const auto* table = c ? db.table("COURSE") : nullptr;
    if (!table || !course::AiData::looks_like(file)) return file;
    const ByteSpan row = table->row(c->id);
    const bool loose = row.size() > 0x10 && row[0x10] >= 2;
    const bool no_lap = row.size() > 0x12 && row[0x12];
    // The bytes of a driver set (AiData::Set). GT4 leaves the ones only TT reads at zero.
    enum { Braking, Corner, FreeDistance = 0x19, FreeSpeed = 0x1a, AlongLine = 0x1e, Distance = 0x23, Spacing = 0x25, Look = 0x27, SetSize = 0x2a };
    for (size_t slot = 2; slot < 6; ++slot) {
        const size_t at = gt3r::rd32(file, 4 * slot);
        if (!at || at > file.size() || file.size() - at < SetSize) continue;
        u8* set = file.data() + at;
        if (set[AlongLine] || set[Look]) return file;
    }
    for (size_t slot = 2; slot < 6; ++slot) {
        const size_t at = gt3r::rd32(file, 4 * slot);
        if (!at || at > file.size() || file.size() - at < SetSize) continue;
        u8* set = file.data() + at;
        set[AlongLine] = 1;
        set[Distance] = 10; // tens of meters
        set[Spacing] = u8(std::clamp(length / 30, 10.f, 80.f));
        // The defaults of TT's own settings, which a file with any of the above replaces.
        set[Look] = 10, set[Look + 1] = 20, set[Look + 2] = 60;
        set[0x15] = 230, set[0x17] = 160;
        set[Corner] = std::min<u8>(set[Corner], loose ? 50 : 80);
        if (loose) set[Braking] = std::min<u8>(set[Braking], 70);
        if (no_lap) set[FreeDistance] = set[FreeSpeed] = 0; // from a standstill: there is no line to roll up to
    }
    return file;
}

std::optional<Image> course_picture(db::SpecDb& db, const Reader& read, std::string_view path) {
    const auto art = art_of(path);
    const auto c = art ? info(db, art->second) : std::nullopt;
    if (!c) return {};
    try {
        Image i;
        switch (art->first) {
        case Art::Icon:
        case Art::Mini: {
            i = png(c->thumb);
            if (!has(i)) i = photo_of(*c, read);
            i = art->first == Art::Icon ? cut(i, 144, 58) : cut(i, 88, 44);
            break;
        }
        case Art::Logo: i = within(logo_of(*c, read), 170, 72, 4); break;
        case Art::Map: {
            // (the disc's are square, the course in the middle)
            const Image m = within(map_of(*c, read), 180, 180, 1);
            if (!has(m)) break;
            i = blank(180, 180);
            lay_over(i, m, int(180 - m.width) / 2, int(180 - m.height) / 2);
            break;
        }
        case Art::SmallMap: i = within(map_of(*c, read), 160, 110, 3); break;
        }
        if (has(i)) return i;
    } catch (const std::exception& e) {
        LOG_WARN("Course picture %s: %s", std::string(path).c_str(), e.what());
    }
    return {};
}

std::optional<Image> course_photo(db::SpecDb& db, const Reader& read, const std::string& label) {
    const auto c = info(db, label);
    if (!c) return {};
    try {
        if (Image i = cut(photo_of(*c, read), kPhotoW, kPhotoH); has(i)) return i;
    } catch (const std::exception& e) {
        LOG_WARN("Course photo %s: %s", label.c_str(), e.what());
    }
    return {};
}

const Image* course_picture(menu::Runtime& rt, menu::Project& project, const std::string& path) {
    if (!art_of(path)) return nullptr;
    const auto n = menu::natives_of(rt);
    auto* db = n ? n->db().db.get() : nullptr;
    auto made = db ? course_picture(*db, rt.reader(), path) : std::nullopt;
    if (!made) return nullptr;
    project.add_image(path, std::move(*made));
    return project.image({}, path);
}

void add_courses(menu::Runtime& rt, db::SpecDb& db) {
    if (db.mod_courses().empty()) return;
    auto& vm = rt.vm();
    for (const auto& [name, v] : vm.root()->members) {
        const auto project = v ? v->value.as<Module>() : nullptr;
        const auto data = project ? project->find("CourseData") : nullptr;
        const auto courses = data ? data->value.as<Module>() : nullptr;
        // (the script file is still running: its lists come with the next one)
        if (!courses || !courses->find("ArcadeCourse") || !list_of(courses, "all_crslist")) continue;
        for (const auto& row : db.mod_courses()) {
            if (!row.id || courses->find(row.label)) continue;
            const auto c = info(db, row.label);
            if (!c) continue;
            const Value entry = entry_of(rt, *c);
            courses->define(c->label, entry);
            const auto page = page_of(vm, courses, *c);
            for (const std::string list : {"all", "arcade", "arcade_racing", "arcade_timetrial"})
                put_on(vm, list_of(courses, list + "_crslist"), c->label, entry);
            put_on(vm, list_of(courses, page + "_crslist"), c->label, entry);
            std::string title = page;
            title[0] = char(title[0] - 'a' + 'A');
            for (const std::string& list : {std::string("All"), title})
                put_on(vm, list_of(courses, list + "CourseList"), c->label, Value::array({Value::string(c->label), Value{}}));
        }
    }
}

void add_course_texts(menu::Runtime& rt, db::SpecDb& db, const std::string& label, const std::string& name) {
    const auto c = info(db, label);
    if (!c) return;
    for (const char* page : {"CourseName", "CourseNameTitle", "CourseNameCaption"}) rt.add_text(page, label, name);
    // The strip's cards take about 16 letters.
    std::string small = c->short_name.empty() ? name : c->short_name;
    if (c->short_name.empty() && small.size() > 16) {
        size_t n = 14;
        while (n && (u8(small[n]) & 0xC0) == 0x80) --n;
        while (n && small[n - 1] == ' ') --n;
        small = small.substr(0, n) + "...";
    }
    rt.add_text("CourseNameShort", label, small);
    rt.add_text("TTCourseInfo", "CRSINFO|" + label, c->description);
}
} // namespace tt::mods
