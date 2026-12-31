// Synthetic checks for the seated rider's wall clearance: the reset-only reach
// block 3B36C8..3B38B4 of 3B0F80 and 3BB810 (from 32EF68), with 2E5740.
// Expected values are hand-derived from the listing or from an independent
// double-precision model of the same geometry; nothing is fitted to recorded
// motion and no TT execution was compared.
#include "tt/rider_clearance.h"

#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace {
using namespace tt::posture;
namespace walls = tt::fall::walls;
namespace cl = tt::fall::clearance;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, double b, double tolerance = 1e-5) { return std::abs(double(a.host()) - b) <= tolerance; }
bool same(F a, F b) { return a.bits == b.bits; }
V3 v3(float x, float y, float z) { return {f(x), f(y), f(z)}; }

cl::ReachInput reach_case() {
    cl::ReachInput in;
    in.grip0 = v3(-0.32f, 0.95f, 0.55f);
    in.grip1 = v3(0.30f, 0.97f, 0.58f);
    in.seat = v3(0.0f, 0.62f, -0.18f);
    in.pelvis = f(0.10f), in.lower_spine = f(0.12f), in.middle_spine = f(0.14f), in.scapula = f(0.18f);
    in.upper_arm = f(0.28f), in.forearm = f(0.26f), in.hand = f(0.08f);
    return in;
}

void reach_target() {
    cl::ReachInput in = reach_case();
    cl::Reach r = cl::reach(in);
    check(same(r.target.z, in.grip1.z), "z takes the larger grip (grip 1)");
    check(near(r.target.x, (-0.32 + 0.30) * 0.5) && near(r.target.y, (0.95 + 0.97) * 0.5), "x and y are the grip midpoint");
    std::swap(in.grip0.z, in.grip1.z);
    r = cl::reach(in);
    check(same(r.target.z, in.grip0.z), "z takes the larger grip (grip 0)");
    // c.lt g1.z, g0.z is false for −0 against +0, so the tie takes grip 1.
    in.grip0.z = F::raw(0x00000000), in.grip1.z = F::raw(0x80000000);
    r = cl::reach(in);
    check(r.target.z.bits == 0x80000000u, "a tie keeps grip 1's word");
}

void reach_geometry() {
    const cl::ReachInput in = reach_case();
    const cl::Reach r = cl::reach(in);
    // Independent model in double precision.
    const double dy = (0.95 + 0.97) * 0.5 - 0.62, dz = 0.58 - (-0.18);
    const double dist = std::sqrt(dy * dy + dz * dz);
    const double torso = 0.10 + 0.12 + 0.14 + 0.18, arm = 0.28 + 0.26 + 0.08;
    const double c = (dist * dist + torso * torso - arm * arm) * 0.5 / (dist * torso);
    const double s = std::sqrt(1 - c * c);
    const double arg = std::abs(dz) / dist * c - std::abs(dy) / dist * s;
    check(near(r.distance, dist), "distance is the y-z length seat -> target");
    check(near(r.torso, torso) && near(r.arm, arm), "torso and arm are the summed bones");
    check(near(r.cosine, c) && near(r.sine, s), "cosine rule at the seat");
    check(near(r.pitch, std::asin(arg), 2e-5), "J+1E8 = asin((|dz|/r)c − (|dy|/r)s)");
    check(near(r.limit, std::atan2(-dz, dy) - std::numbers::pi / 9, 2e-5), "J+1EC = atan2(−dz, dy) − π/9");
    check(near(r.offset.x, (-0.32 + 0.30) * 0.5), "offset x is stored, unused");
    // Bit-level order of the two sums (left to right, in call order).
    check(same(r.torso, ((in.pelvis + in.lower_spine) + in.middle_spine) + in.scapula), "torso sum order");
    check(same(r.arm, (in.upper_arm + in.forearm) + in.hand), "arm sum order");
}

void reach_out_of_range() {
    // Arm too short to reach: c > 1, and sqrt.s takes |1 − c²| (EE sqrt).
    cl::ReachInput in = reach_case();
    in.upper_arm = f(0.01f), in.forearm = f(0.01f), in.hand = f(0.01f);
    const cl::Reach r = cl::reach(in);
    check(F(1.0f) < r.cosine, "the cosine leaves [−1, 1]");
    check(same(r.sine, gt3r::ee::sqrt(gt3r::ee::abs(F(1.0f) - r.cosine * r.cosine))), "sqrt.s of a negative uses |x|");
}

void reach_skeleton() {
    Skeleton s{};
    const int nodes[] = {kPelvis, kLowerSpine, kMiddleSpine, kScapula, kLUpperArm, kLForearm, kLHand};
    for (int n = 0; n < kNodes; ++n) s[n].len = f(100.0f + float(n)); // decoys
    for (int i = 0; i < 7; ++i) s[nodes[i]].len = f(float(i + 1));
    const cl::ReachInput in = cl::reach_input(s, {}, {}, {});
    check(same(in.pelvis, f(1)) && same(in.lower_spine, f(2)) && same(in.middle_spine, f(3)) && same(in.scapula, f(4)),
          "torso bones are nodes 0, 7, 8, 9 (S+0/250/2A0/2F0)");
    check(same(in.upper_arm, f(5)) && same(in.forearm, f(6)) && same(in.hand, f(7)),
          "arm bones are nodes 10, 11, 17 (S+360/400/590)");
}

void leg_choice() {
    check(cl::leg(f(-0.1f)) == 0, "negative −B+690 picks leg 0");
    check(cl::leg(f(0.1f)) == 1, "positive −B+690 picks leg 1");
    check(cl::leg(F::raw(0x80000000)) == 1, "−0 is not below +0");
}

// Level bike at (10, 0, 20), upright torso: peg (10.2, 0.3, 20) and head
// (10, 1.25, 20). The sweep in (x, z) runs from x = 10.2 to x = 10.
cl::ClearanceInput upright() {
    cl::ClearanceInput in;
    in.bike_origin = v3(10, 0, 20);
    in.gy = f(0.6f);
    in.peg_x = {f(-0.2f), f(0.2f)};
    in.peg_y = {f(0.3f), f(0.3f)};
    in.torso = f(0.6f);
    in.limit = f(1.0f);
    in.hint = 0x00030007;
    in.velocity = v3(-3, 1, 2);
    return in;
}

void gates() {
    int calls = 0;
    const walls::EdgeQuery query = [&](const walls::Box&, std::int32_t, std::vector<walls::Edge>&) { ++calls; };
    cl::ClearanceInput in = upright();
    in.mode = 2;
    check(!cl::clearance(in, query).ran && calls == 0, "J+1D68 != 0 returns before the query");
    in = upright();
    in.seat = 1;
    check(!cl::clearance(in, query).ran && calls == 0, "J+1D60 != 0 returns before the query");
    in = upright();
    const cl::Clearance r = cl::clearance(in, query);
    check(r.ran && calls == 1, "one query per call");
    check(!r.hit && !r.flag && !r.fall && same(r.velocity.x, in.velocity.x), "no edges: nothing is written");
}

void points() {
    cl::ClearanceInput in = upright();
    in.seat_shift = v3(0.01f, 0.02f, 0.03f);
    in.gx = f(0.04f), in.gz = f(-0.05f), in.fit = f(0.07f);
    const cl::Clearance r = cl::clearance(in, std::span<const walls::Edge>{});
    const F lift = F::raw(0x3d4ccccc);
    check(same(r.seat_local.x, in.gx - in.seat_shift.x), "seat x subtracts R+CC");
    check(same(r.seat_local.y, (in.seat_shift.y + in.gy) + lift), "seat y adds R+D0, then 0.05");
    check(same(r.seat_local.z, (in.gz - in.seat_shift.z) + in.fit), "seat z subtracts R+D4, then adds fit");
    check(r.leg == 1 && same(r.peg_local.x, in.peg_x[1]) && same(r.peg_local.y, in.peg_y[1]), "leg 1 peg words");
    check(same(r.peg_local.z, r.seat_local.z), "peg z is the seat z");

    in = upright();
    const cl::Clearance u = cl::clearance(in, std::span<const walls::Edge>{});
    check(near(u.seat_world.x, 10) && near(u.seat_world.y, 0.65) && near(u.seat_world.z, 20), "seat in the world");
    check(near(u.peg_world.x, 10.2) && near(u.peg_world.y, 0.3) && near(u.peg_world.z, 20), "peg in the world");
    check(near(u.head_world.x, 10) && near(u.head_world.y, 1.25) && near(u.head_world.z, 20), "head = seat + torso up");
    check(same(u.detector.from[0].x, u.peg_world.x) && same(u.detector.from[0].z, u.peg_world.z), "probe starts at the peg");
    check(same(u.detector.to[0].x, u.head_world.x) && same(u.detector.to[0].z, u.head_world.z), "probe ends at the head");
    check(u.detector.radius[0].bits == 0x3e4ccccc && u.detector.count == 1 && u.detector.hint == in.hint, "one probe, r = 0.2");
}

void torso_angle() {
    cl::ClearanceInput in = upright();
    in.pitch = f(0.3f), in.pitch_alt = f(0.2f), in.limit = f(0.4f), in.lean_alt = f(0.1f);
    cl::Clearance r = cl::clearance(in, std::span<const walls::Edge>{});
    check(same(r.angle, in.limit), "J+1EC caps J+230 + J+1E8");
    in.limit = f(0.6f);
    r = cl::clearance(in, std::span<const walls::Edge>{});
    check(same(r.angle, in.pitch_alt + in.pitch), "below the cap the sum is used");
    const Quat q = from_euler(-r.angle, F{}, -in.lean_alt);
    const V3 top = rotate(q, V3{F{}, in.torso, F{}});
    check(same(r.top_local.x, top.x) && same(r.top_local.y, top.y) && same(r.top_local.z, top.z),
          "torso turn is 44EE18(−angle, +0, −J+24C)");
    const V3 d = r.head_world - r.seat_world;
    check(near(f(0) + dot(d, d), 0.36, 2e-5), "the head stays a torso length from the seat");
    // Tie: +0 against −0 + −0 = −0; c.lt is false, so the sum's word is kept.
    in.limit = F::raw(0), in.pitch = F::raw(0x80000000), in.pitch_alt = F::raw(0x80000000);
    r = cl::clearance(in, std::span<const walls::Edge>{});
    check(r.angle.bits == 0x80000000u, "a tie takes the sum");
}

void wall_hit() {
    // Wall x = 9.9 running +z: accepted for a −x sweep, normal (1, +0, ·).
    const walls::Edge wall{{f(9.9f), f(19)}, {f(9.9f), f(21)}};
    cl::ClearanceInput in = upright();
    walls::Box seen{};
    std::int32_t hint = 0;
    const walls::EdgeQuery query = [&](const walls::Box& box, std::int32_t h, std::vector<walls::Edge>& out) {
        seen = box, hint = h;
        out.push_back(wall);
    };
    cl::Clearance r = cl::clearance(in, query);
    check(hint == in.hint, "the query gets J+C4C");
    check(near(seen.x0, 10 - 0.2) && near(seen.x1, 10.2 + 0.2) && near(seen.z0, 19.8) && near(seen.z1, 20.2),
          "the query box is the sweep grown by 0.2");
    check(r.hit && r.fall && r.flag, "a hit starts the fall and sets J+1D34");
    check(near(r.detector.plane[0].normal.x, 1), "the wall faces the rider");
    check(same(r.dot, ((in.velocity.x * r.detector.plane[0].normal.x) + (in.velocity.y * r.detector.plane[0].normal.y)) +
                          (in.velocity.z * r.detector.plane[0].normal.z)),
          "dot order");
    check(r.clipped && near(r.velocity.x, 0) && near(r.velocity.y, 1) && near(r.velocity.z, 2),
          "into the wall: the normal part is removed");

    in.velocity = v3(3, 1, 2);
    r = cl::clearance(in, query);
    check(r.hit && r.flag && r.fall && !r.clipped, "away from the wall: hit without a clip");
    check(same(r.velocity.x, in.velocity.x) && same(r.velocity.y, in.velocity.y) && same(r.velocity.z, in.velocity.z),
          "velocity is unchanged when not clipped");

    // The other side of the same line is rejected (one-sided), and a wall
    // beyond the head is missed.
    const walls::Edge back{{f(9.9f), f(21)}, {f(9.9f), f(19)}};
    const walls::Edge far{{f(9.5f), f(19)}, {f(9.5f), f(21)}};
    check(!cl::clearance(in, std::span<const walls::Edge>(&back, 1)).hit, "a wall facing away is ignored");
    check(!cl::clearance(in, std::span<const walls::Edge>(&far, 1)).hit, "a wall out of reach is missed");
}

void fall_start() {
    std::uint8_t flags = 0x41;
    std::int16_t timer = 0;
    check(!cl::start_fall(false, 0, flags, timer, 72) && flags == 0x41 && timer == 0, "disabled by 582D1C");
    check(!cl::start_fall(true, 2, flags, timer, 72) && flags == 0x41, "kind 2 is left alone");
    check(cl::start_fall(true, 0, flags, timer, 72) && flags == 0x45 && timer == 72, "sets mask 04 and the timer");
    timer = 50;
    check(!cl::start_fall(true, 0, flags, timer, 72) && timer == 50, "an active fall is not restarted");
}
} // namespace

int main() {
    try {
        reach_target();
        reach_geometry();
        reach_out_of_range();
        reach_skeleton();
        leg_choice();
        gates();
        points();
        torso_angle();
        wall_hit();
        fall_start();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider clearance: all checks passed\n";
    return 0;
}
