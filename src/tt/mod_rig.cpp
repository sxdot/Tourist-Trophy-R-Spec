#include "tt/mod_rig.h"

#include <array>
#include <cmath>

namespace tt::mods {
namespace {
struct Key {
    std::string_view name;
    size_t count;
};
constexpr Key keys[] = {{"pivot", 3}, {"head", 3}, {"fork", 3}, {"front_axle", 3}, {"rear_axle", 3},
                        {"front_tire", 2}, {"rear_tire", 2}, {"front_rim", 1}, {"rear_rim", 1}, {"steer_deg", 1},
                        {"stand", 3}, {"seat", 3}, {"seat_back", 3}, {"passenger", 3}, {"grip", 3}, {"grip_axis", 3}, {"peg", 3}};
} // namespace

size_t rig_values(std::string_view key) {
    for (const auto& k : keys)
        if (k.name == key) return k.count;
    return 0;
}

std::string rig_problem(const Rig& rig) {
    if (rig.empty()) return {};
    const auto has = [&](const char* name) { return rig.contains(name); };
    if (!has("pivot")) return "[rig] pivot is needed: every other place is measured from it";
    if (has("head") != has("fork")) return "[rig] head and fork are the two ends of the steering axis: give both or neither";
    if (has("head") && rig.at("head")[1] - rig.at("fork")[1] < .05f) return "[rig] head must be above fork";
    if (has("grip") && !has("head")) return "[rig] grip needs head and fork";
    if (has("front_axle") != has("rear_axle")) return "[rig] give both axles or neither";
    if (has("front_axle") && rig.at("front_axle")[2] - rig.at("rear_axle")[2] < .5f)
        return "[rig] the front axle must be ahead of the rear axle (the bike faces +z)";
    if (has("rear_axle") && rig.at("pivot")[2] - rig.at("rear_axle")[2] < .1f) return "[rig] the pivot must be ahead of the rear axle";
    for (const auto* tire : {"front_tire", "rear_tire"})
        if (has(tire) && !(rig.at(tire)[0] > .1f && rig.at(tire)[0] < .6f && rig.at(tire)[1] > .03f && rig.at(tire)[1] < .4f))
            return std::string("[rig] ") + tire + ": radius and width in meters";
    for (const auto* rim : {"front_rim", "rear_rim"})
        if (has(rim) && !(rig.at(rim)[0] > .05f && rig.at(rim)[0] < .5f)) return std::string("[rig] ") + rim + ": radius in meters";
    if (has("steer_deg") && !(rig.at("steer_deg")[0] > 0 && rig.at("steer_deg")[0] <= 60)) return "[rig] steer_deg: 1 to 60";
    if (has("grip_axis")) {
        const auto& a = rig.at("grip_axis");
        if (!(std::hypot(a[0], a[1], a[2]) > .01f)) return "[rig] grip_axis has no direction";
    }
    return {};
}

void write_rig(const Rig& rig, const std::function<float(size_t)>& get, const std::function<void(size_t, float)>& set) {
    using Point = std::array<float, 3>;
    const auto list = [&](const char* name) -> const std::vector<float>* {
        const auto it = rig.find(name);
        return it == rig.end() ? nullptr : &it->second;
    };
    const auto* pivot = list("pivot");
    if (!pivot) return;
    // glTF: +y up, facing +z. The game: +y up, facing -z, from the swingarm's pivot.
    const auto point = [&](const char* name) -> std::optional<Point> {
        const auto* v = list(name);
        if (!v) return std::nullopt;
        return Point{(*pivot)[0] - (*v)[0], (*v)[1] - (*pivot)[1], (*pivot)[2] - (*v)[2]};
    };
    const auto put = [&](size_t at, const Point& p) {
        for (size_t i = 0; i < 3; ++i) set(at + 4 * i, p[i]);
    };
    if (const auto head = point("head"), low = point("fork"); head && low) {
        set(0x08, (*head)[1]), set(0x0c, (*head)[2]);
        set(0x10, 0), set(0x14, (*low)[1]), set(0x18, (*low)[2]);
    }
    if (const auto axle = point("front_axle")) {
        // BikeRig: axle = head - axis * length + forward * offset, forward = axis x right.
        float y = get(0x08) - get(0x14), z = get(0x0c) - get(0x18);
        const float n = std::hypot(y, z);
        y /= n, z /= n;
        const float dy = (*axle)[1] - get(0x08), dz = (*axle)[2] - get(0x0c);
        set(0x1c, dy * z - dz * y);
        set(0x20, -(dy * y + dz * z));
    }
    if (const auto axle = point("rear_axle")) put(0x34, {0, (*axle)[1], (*axle)[2]});
    if (const auto* t = list("front_tire")) set(0x4c, (*t)[0]), set(0x50, (*t)[1] * .5f);
    if (const auto* t = list("rear_tire")) set(0x58, (*t)[0]), set(0x5c, (*t)[1] * .5f);
    if (const auto* t = list("front_rim")) set(0x48, (*t)[0]);
    if (const auto* t = list("rear_rim")) set(0x54, (*t)[0]);
    if (const auto* a = list("steer_deg")) {
        const float r = (*a)[0] * 3.14159265f / 180;
        set(0x2c, -r), set(0x30, r);
    }
    // One point twice is a side stand (Motorcycle::parked).
    if (const auto p = point("stand")) put(0x60, *p), put(0x6c, *p);
    if (const auto p = point("seat")) put(0x78, *p);
    if (const auto p = point("seat_back")) put(0x84, *p);
    if (const auto p = point("passenger")) put(0x90, *p);
    // The pairs are the right hand's or foot's, then its mirror.
    const auto pair = [&](size_t right, size_t left, Point p) {
        p[0] = std::fabs(p[0]);
        put(right, p);
        p[0] = -p[0];
        put(left, p);
    };
    if (auto p = point("grip")) {
        (*p)[1] -= get(0x08), (*p)[2] -= get(0x0c);
        pair(0x9c, 0xb4, *p);
    }
    if (const auto* a = list("grip_axis")) {
        const float n = std::hypot((*a)[0], (*a)[1], (*a)[2]);
        pair(0xa8, 0xc0, {(*a)[0] / n, (*a)[1] / n, -(*a)[2] / n});
    }
    if (const auto p = point("peg")) pair(0xcc, 0xd8, *p);
}
} // namespace tt::mods
