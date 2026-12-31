// Synthetic rig words only. Run this test even when no disc is available.
#include "tt/rider_grips.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace gt3r;
namespace g = tt::grips;
using g::F;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct D3 {
    double x, y, z;
};
D3 host(g::V3 v) { return {v.x.value(), v.y.value(), v.z.value()}; }
double distance(D3 a, D3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
bool same(g::V3 a, g::V3 b) { return a.x.bits == b.x.bits && a.y.bits == b.y.bits && a.z.bits == b.z.bits; }

// A rake of about 26.6°, asymmetric grips and a nonzero head X so that an
// exchanged pair, a lost translation or reversed turns all show up.
Bytes rig_block() {
    Bytes d(0xE4);
    const auto put = [&](size_t at, float x) { write_le(d, at, x); };
    const auto place = [&](size_t at, float x, float y, float z) { put(at, x); put(at + 4, y); put(at + 8, z); };
    place(0x04, .01f, .57f, -.49f);
    place(0x10, 0, .30f, -.625f);
    put(0x2C, -.5f);
    put(0x30, .45f);
    place(0x9C, .27f, .014f, .025f);   // positive X grip
    place(0xA8, .77f, -.11f, .628f);   // positive X axis
    place(0xB4, -.26f, .012f, .031f);  // negative X grip
    place(0xC0, -.77f, -.12f, .627f);  // negative X axis
    wr32(d, 0xCC, 0x80000000);         // a peg word, never read here
    return d;
}

// Double-precision model of the same transform for the checks below.
struct Reference {
    double rake, steer;
    bool swapped = false;
    D3 rx(D3 v) const {
        const double c = std::cos(rake), s = std::sin(rake);
        return {v.x, v.y * c - v.z * s, v.y * s + v.z * c};
    }
    D3 ry(D3 v) const {
        const double c = std::cos(steer), s = std::sin(steer);
        return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c};
    }
    D3 turn(D3 v) const { return swapped ? ry(rx(v)) : rx(ry(v)); }
};

void parse_order() {
    const auto d = rig_block();
    const auto rig = g::Geometry::parse(d);
    check(rig.grip[0].x.host() == -.26f && rig.grip[1].x.host() == .27f, "Grip index follows getter side 0 = D+B4");
    check(rig.axis[0].y.host() == -.12f && rig.axis[1].y.host() == -.11f, "Axis index follows getter side 0 = D+C0");
    check(rig.head.x.host() == .01f && rig.lower_y.host() == .30f && rig.lower_z.host() == -.625f, "Bar frame words");
    check(rig.steer_min.host() == -.5f && rig.steer_max.host() == .45f, "Travel limits");
    bool rejected = false;
    try {
        (void)g::Geometry::parse(ByteSpan(d).first(0xC8));
    } catch (const FormatError&) {
        rejected = true;
    }
    check(rejected, "Truncated rig was accepted");
}

void sine_lanes() {
    // Hand-derived words. At 90° the cosine lane reduces to exactly zero.
    // At 0° the sine lane is 180 × (π/180) − π = −2⁻²², negated.
    const auto a = g::sin_cos_degrees(F(0)), b = g::sin_cos_degrees(F(90)), c = g::sin_cos_degrees(F(180));
    check(a.cos.bits == 0x3F800000 && a.sin.bits == 0x34800000, "sin/cos 0°");
    check(b.sin.bits == 0x3F800000 && b.cos.bits == 0, "sin/cos 90°");
    check(c.sin.bits == 0 && c.cos.bits == 0xBF800000, "sin/cos 180°");
    double worst = 0;
    for (int i = -7200; i <= 7200; ++i) {
        const float deg = i * .1f;
        const auto r = g::sin_cos_degrees(F(deg));
        const double t = double(deg) * 3.14159265358979323846 / 180;
        worst = std::max({worst, std::abs(r.sin.value() - std::sin(t)), std::abs(r.cos.value() - std::cos(t))});
    }
    check(worst < 2e-6, "VU0 sine polynomial accuracy over ±720°");
}

void targets_follow_reference() {
    const auto d = rig_block();
    const auto rig = g::Geometry::parse(d);
    const double rake = std::atan((-.625 + .49) / (.30 - .57));
    check(std::abs(g::rake_degrees(rig).value() - rake * 180 / 3.14159265358979323846) < 1e-4, "Rake in degrees");
    const D3 head = host(rig.head);
    double worst = 0, swapped = 0;
    for (float steer : {-.7f, -.5f, -.31f, -.05f, 0.f, .02f, .2f, .45f, .6f}) {
        const auto out = g::targets(rig, F(steer));
        const double clamped = std::clamp(double(steer), -.5, .45);
        const Reference ref{rake, clamped}, other{rake, clamped, true};
        for (int i = 0; i < 2; ++i) {
            const D3 local = host(rig.grip[i]), axis = host(rig.axis[i]);
            const D3 t = ref.turn(local), u = other.turn(local);
            worst = std::max({worst, distance(host(out.grip[i]), {head.x + t.x, head.y + t.y, head.z + t.z}),
                              distance(host(out.axis[i]), ref.turn(axis))});
            swapped = std::max(swapped, distance(host(out.grip[i]), {head.x + u.x, head.y + u.y, head.z + u.z}));
        }
    }
    check(worst < 2e-6, "Grips and axes match the turned bar frame");
    check(swapped > 1e-2, "Exchanging the two turns must be detectable");
}

void travel_limits() {
    const auto rig = g::Geometry::parse(rig_block());
    const auto at_max = g::targets(rig, rig.steer_max), past_max = g::targets(rig, F(3));
    const auto at_min = g::targets(rig, rig.steer_min), past_min = g::targets(rig, F(-3));
    for (int i = 0; i < 2; ++i) {
        check(same(at_max.grip[i], past_max.grip[i]) && same(at_max.axis[i], past_max.axis[i]), "Upper limit");
        check(same(at_min.grip[i], past_min.grip[i]) && same(at_min.axis[i], past_min.axis[i]), "Lower limit");
    }
    check(!same(at_max.grip[0], at_min.grip[0]), "Steering moves the grip");
}

void secondary_axes() {
    const auto rig = g::Geometry::parse(rig_block());
    const auto primary = g::targets(rig, F(.1f)), other = g::targets(rig, F(.1f), false);
    const auto m = g::bar_matrix(rig, F(.1f));
    for (int i = 0; i < 2; ++i) check(same(primary.grip[i], other.grip[i]), "Grips do not depend on the seat flag");
    // (±0.707, −0.707, 0) turned by the same rows.
    const double h = F::raw(0x3F34FDF3).value();
    const D3 expect[2] = {{h, -h, 0}, {-h, -h, 0}};
    for (int i = 0; i < 2; ++i) {
        D3 e{};
        for (int l = 0; l < 3; ++l) {
            const double v = expect[i].x * m.row[0][l].value() + expect[i].y * m.row[1][l].value();
            (l == 0 ? e.x : l == 1 ? e.y : e.z) = v;
        }
        check(distance(host(other.axis[i]), e) < 1e-6, "Fixed axes on the second seat");
    }
}
} // namespace

int main() {
    try {
        parse_order();
        sine_lanes();
        targets_follow_reference();
        travel_limits();
        secondary_axes();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider grips: ok\n";
    return 0;
}
