// A headless fit check on TT.VOL. No program image, renderer or reference run required.
#include "tt/assets.h"
#include "tt/bike_rig.h"
#include "tt/rider_skin.h"

#include "base/log.h"
#include "formats/course/road_build.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/race/driver_figure.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace {
using namespace gt4r;
using namespace gt4r::race::posture;
using gt3r::render::Mat4;
using gt3r::render::Vec3;
using Meshes = std::vector<gt3r::scene::Mesh>;
using std::string;

using tt::require;

Vec3 host(V3 v) { return {v.x.host(), v.y.host(), v.z.host()}; }

// Unsigned distance to the nearest drawn triangle. A target can be inside a
// glove or bar. This measures proximity, not contact or penetration.
double surface_gap(Vec3 target, const Meshes& meshes, const Mat4& frame = {}) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& mesh : meshes) {
        const auto world = frame * Mat4::from(mesh.transform);
        const auto point = [&](size_t i) {
            const auto& v = mesh.vertices.at(mesh.indices[i]);
            const auto p = world.transform_point({v.pos[0], v.pos[1], v.pos[2]});
            return std::array{p.x, p.y, p.z};
        };
        for (size_t j = 0; j + 2 < mesh.indices.size(); j += 3) {
            const auto d2 = gt3r::course::point_triangle_distance2(
                {target.x, target.y, target.z}, point(j), point(j + 1), point(j + 2));
            if (std::isfinite(d2)) best = std::min(best, d2);
        }
    }
    if (!std::isfinite(best)) throw FormatError("No usable triangles");
    return std::sqrt(best);
}

struct Rider {
    Skeleton rest;
    std::optional<tt::RiderSkin> suit;
    Meshes glove[2];
    std::vector<mdls::Bone> bones;
    std::vector<int> nodes;

    explicit Rider(ByteSpan data) : rest(race::driver_skeleton(data)), bones(mdls::read_bones(data)) {
        std::set<u32> slots;
        for (const auto& bone : bones) {
            int n = 0;
            while (n < kNodes && bone.name != kNodeNames[n]) ++n;
            if (n == kNodes || bone.index >= bones.size() || !slots.insert(bone.index).second)
                throw FormatError("Invalid rider palette");
            nodes.push_back(n);
        }
        for (const auto& part : race::driver_parts(data)) {
            if (part.skinned) {
                suit.emplace(data, int(part.model), 0);
            } else if (part.node == kLHand || part.node == kRHand) {
                mdls::Options opt;
                opt.model = int(part.model);
                opt.textures = false;
                glove[part.node == kRHand] = mdls::build_model(data, opt).meshes;
            }
        }
        if (!suit || glove[0].empty() || glove[1].empty()) throw FormatError("Incomplete rider");
    }

    Meshes pose(const Skeleton& s) const {
        mdls::Palette palette(bones.size());
        for (size_t i = 0; i < bones.size(); ++i)
            palette[bones[i].index] = race::node_matrix(s[nodes[i]]) * bones[i].inverse_bind;
        Meshes posed;
        posed.push_back(suit->pose(palette));
        return posed;
    }
};

// Moving every palette slot by the same amount should move every vertex,
// including those in packets with a model-space translation of their own.
void verify_translation(const tt::RiderSkin& skin, size_t slots) {
    const mdls::Palette rest(slots, Mat4::identity());
    const mdls::Palette moved(slots, gt3r::render::translate({0, 0.25f, 0}));
    const auto a = skin.pose(rest);
    const auto b = skin.pose(moved);
    for (size_t i = 0; i < skin.bound(); ++i) {
        const auto& p = a.vertices[i].pos;
        const auto& q = b.vertices[i].pos;
        if (!(std::abs((q[1] - p[1]) - 0.25f) < 1e-5f && q[0] == p[0] && q[2] == p[2]))
            throw FormatError("Rider vertex did not follow the palette");
    }
}

// How far the drawn vertices of a set are from the program's blend in a pose.
std::pair<double, double> drawing_error(ByteSpan data, const Skeleton& s) {
    const auto header = mdls::read_header(data);
    mdls::Palette palette(header.bones);
    for (const auto& bone : mdls::read_bones(data)) {
        const auto* name = std::ranges::find(kNodeNames, bone.name);
        palette.at(bone.index) = race::node_matrix(s[int(name - std::begin(kNodeNames))]) * bone.inverse_bind;
    }
    double position = 0, normal = 0;
    for (u32 i = 0; i < header.shapes; ++i) {
        const size_t shape = rd32(data, header.shape_table + 4 * size_t(i));
        const auto flags = rd16(data, shape + 8);
        if (!(flags & mdls::kShapeSkinned)) continue;
        for (size_t entry = shape + 0x10, n = rd16(data, shape + 10); n--; entry += 8) {
            const size_t at = shape + rd32(data, entry) + 16 * size_t(rd16(data, entry + 4));
            for (const auto& v : mdls::read_skin_block(data, at, flags & mdls::kShapeSkinPacked).vertices) {
                float p[3], n0[3], q[3], n1[3];
                mdls::blend(v, palette, p, n0);
                tt::DrawnVertex(v, {}).blend(palette, q, n1);
                position = std::max(position, double(length(Vec3{q[0] - p[0], q[1] - p[1], q[2] - p[2]})));
                normal = std::max(normal, double(length(Vec3{n1[0] - n0[0], n1[1] - n0[1], n1[2] - n0[2]})));
            }
        }
    }
    return {position, normal};
}

struct Report {
    std::map<string, size_t> count;
    std::map<string, std::vector<double>> distances;
    std::map<string, std::pair<double, string>> worst;

    void measure(const string& key, double metres, const string& model = {}) {
        if (!std::isfinite(metres)) throw FormatError("Non-finite measurement in " + key);
        distances[key].push_back(1000 * metres);
        if (!model.empty() && (!worst.contains(key) || worst.at(key).first < metres))
            worst[key] = {metres, model};
    }

    void print() {
        for (const auto& [key, n] : count) std::cout << key << '=' << n << '\n';
        std::cout << std::fixed << std::setprecision(4);
        for (auto& [key, v] : distances) {
            std::sort(v.begin(), v.end());
            const double median = (v[(v.size() - 1) / 2] + v[v.size() / 2]) / 2;
            std::cout << key << ".median_mm=" << median << '\n' << key << ".max_mm=" << v.back() << '\n';
            if (worst.contains(key)) std::cout << key << ".max_model=" << worst.at(key).second << '\n';
        }
    }
};

std::vector<Rider> check_equipment(Report& out, const gt3r::Volume& volume) {
    std::vector<Rider> presets;
    for (const auto& e : volume.entries()) {
        if (!e.path.starts_with("rider/")) continue;
        const auto data = volume.read(e);
        const auto parts = race::driver_parts(data);
        for (const auto& part : parts) {
            if (!part.skinned) continue;
            const auto slots = mdls::read_bones(data).size();
            for (int lod = 0; lod < 3; ++lod) {
                const tt::RiderSkin skin(data, int(part.model), lod);
                verify_translation(skin, slots);
                const auto key = "skin.lod" + std::to_string(lod);
                ++out.count[key + ".parts"];
                out.count[key + ".parts_with_misses"] += skin.missed_after_transform() != 0;
                out.count[key + ".missed_before"] += skin.missed_after_transform();
                out.count[key + ".different_weights"] += skin.different_weights();
                out.count[key + ".bound_and_moved"] += skin.bound();
            }
        }
        if (parts.size() == 4 && e.path.starts_with("rider/lod/")) presets.emplace_back(data);
    }
    out.count["presets.riders"] = presets.size();
    return presets;
}

Skeleton check_pose(Report& out, const tt::BikeRig& rig, const Rider& rider, int pitch, int steer,
                bool preset = false) {
    const auto c = rig.cockpit(1, steer * kPi / 180);
    auto input = still_posture(c);
    input.controls.fixed_recline = 1;
    input.controls.recline = radians(f(float(pitch)));
    input.controls.knee[0] = input.controls.knee[1] = f(0.2f);
    auto s = rider.rest;
    solve(input.controls, s, input.places, &input.gaze);
    const auto key = preset ? "presets" : "pitch" + std::to_string(pitch) + (steer ? ".turned" : ".straight");
    float hand = 0, ankle = 0;
    bool forward = bone_direction(s[kCranium]).z < f(0);
    for (int i : {0, 1}) {
        const auto& h = s[i ? kRHand : kLHand];
        const auto& knee = s[i ? kRShank : kLShank];
        const auto& foot = s[i ? kRFoot : kLFoot];
        forward &= knee.pos.z < s[i ? kRThigh : kLThigh].pos.z;
        const auto dh = length(host(bone_end(h) - c.grip[i]));
        const auto da = length(host(foot.pos - c.pedal[i]));
        if (!std::isfinite(dh) || !std::isfinite(da)) throw FormatError("Invalid rider pose");
        hand = std::max(hand, dh);
        ankle = std::max(ankle, da);
    }
    ++out.count[key + ".poses"];
    out.count[key + ".forward"] += forward;
    out.count[key + ".within_1mm"] += hand <= 0.001f && ankle <= 0.001f;
    out.measure(key + ".hand", hand);
    out.measure(key + ".ankle", ankle);
    if (pitch == 45 && steer == 0) {
        const auto suit = rider.pose(s);
        ++out.count[preset ? "presets.skinned_poses" : "rider.skinned_poses"];
        if (preset) return s;
        for (int i : {0, 1}) {
            const auto frame = race::node_matrix(s[i ? kRHand : kLHand]);
            out.measure("mesh.grip_to_glove", surface_gap(host(c.grip[i]), rider.glove[i], frame));
            out.measure("mesh.peg_to_suit", surface_gap(rig.pegs[i], suit));
        }
    }
    return s;
}

// Four seated poses of one bike, on every suit, glove and boot of the disc.
void check_drawing(Report& out, const gt3r::Volume& volume, const tt::BikeRig& rig, const Rider& rider) {
    std::vector<Skeleton> poses;
    Report ignored;
    for (int pitch : {30, 60})
        for (int steer : {-10, 10}) poses.push_back(check_pose(ignored, rig, rider, pitch, steer));
    for (const auto& e : volume.entries()) {
        if (!e.path.starts_with("rider/")) continue;
        const auto data = volume.read(e);
        const auto parts = race::driver_parts(data);
        if (std::ranges::none_of(parts, [](const auto& part) { return part.skinned; })) continue;
        double position = 0, normal = 0;
        for (const auto& pose : poses) {
            const auto [p, n] = drawing_error(data, pose);
            position = std::max(position, p);
            normal = std::max(normal, n);
        }
        out.measure("drawn.position", position, e.path);
        out.count["drawn.normals_match"] += normal < 1e-6;
        ++out.count["drawn.sets"];
    }
}

void check_bike(Report& out, const gt3r::Volume& volume, db::SpecDb& db,
                const db::CarEntry& bike, const Rider& rider, const std::vector<Rider>& presets) {
    const auto open = require(volume, "car/open/" + bike.model);
    const auto menu = require(volume, "car/menu/" + bike.model);
    const auto block = tt::BikeRig::block(open);
    const auto rig = tt::BikeRig::parse(block);
    const auto* chassis = db.table("CHASSIS");
    const auto id = db.default_part(bike.label, 6);
    const auto row = chassis && id ? chassis->row(*id) : ByteSpan{};
    if (row.size() != 117) throw FormatError("Expected TT CHASSIS row for " + bike.model);
    ++out.count["bikes"];
    out.count["rig.matches_menu"] += std::ranges::equal(block, tt::BikeRig::block(menu));
    out.count["rig.matches_chassis"] += tt::BikeRig::matches_chassis(block, row);
    const auto wheelbase = rd16(row, 0x54);
    const auto spacing = rig.rear_axle.z - rig.front_axle.z;
    out.count["wheelbase.missing"] += wheelbase == 0;
    if (wheelbase) out.measure("wheelbase.absolute_error", std::abs(spacing - 0.001 * wheelbase), bike.model);
    out.measure("wheelbase.spacing", spacing);
    out.measure("wheelbase.contact_height_delta", std::abs((rig.front_axle.y - rig.front_radius) -
                                                          (rig.rear_axle.y - rig.rear_radius)), bike.model);

    // Isolate the handlebar geometry in steering-head coordinates, excluding the slider.
    mdls::Options opt;
    opt.model = 0;
    opt.textures = false;
    opt.scene.resolve_callbacks = true;
    opt.scene.only_inside = 20;
    opt.scene.callback_values[21] = -1;
    const auto body = car::CarFile::parse(open).body;
    const auto bars = mdls::build_model(ByteSpan(open).subspan(body), opt);
    for (const auto grip : rig.local_grips)
        out.measure("mesh.grip_to_bars", surface_gap(grip, bars.meshes), bike.model);
    for (int pitch : {0, 30, 45, 60}) {
        check_pose(out, rig, rider, pitch, 0);
        if (pitch >= 45) {
            for (int steer : {-10, 10}) check_pose(out, rig, rider, pitch, steer);
        }
    }
    for (const auto& preset : presets) check_pose(out, rig, preset, 45, 0, true);
}

void check(const gt3r::Volume& volume, const string& model) {
    auto db = tt::database(volume);
    const auto bikes = db.cars();
    if (bikes.empty() || (!model.empty() && std::ranges::none_of(bikes, [&](const auto& b) { return b.model == model; })))
        throw FormatError("No matching bike model: " + model);
    const Rider rider(require(volume, "rider/lod/pdi_0007"));
    Report out;
    out.count["rider.bones"] = rider.bones.size();
    out.count["rider.bound_vertices"] = rider.suit->bound();
    const auto presets = check_equipment(out, volume);
    for (const auto& bike : bikes)
        if (model.empty() || bike.model == model) check_bike(out, volume, db, bike, rider, presets);
    const auto open = require(volume, "car/open/" + (model.empty() ? bikes.front().model : model));
    check_drawing(out, volume, tt::BikeRig::from_car(open), rider);
    out.print();
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: ttfit <Tourist Trophy.iso> [bike model]\n";
        return 2;
    }
    try {
        gt3r::log_set_level(gt3r::LogLevel::Warn);
        auto file = gt3r::File::open(argv[1]);
        if (!file) throw FormatError("Cannot open TT image");
        auto image = tt::mount(*file);
        gt3r::Volume volume(image, 0, image.size(), "TT.VOL");
        check(volume, argc == 3 ? argv[2] : "");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Fit check failed: " << e.what() << '\n';
        return 1;
    }
}
