// Synthetic checks for the knee spread of the primary riding producer
// (3B0F80, 3B6970..3B6D5C and 3B91E0..3B92BC). They test the decoded arithmetic
// and control flow; they are not a comparison against captured records.
#include "tt/rider_knee.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tt::posture;
using tt::fall::KneeArm;
using tt::fall::KneeInput;
using tt::fall::KneeResult;
using tt::fall::KneeSpread;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, double b, double tolerance = 1e-6) { return std::fabs(a.value() - b) <= tolerance; }

const F dt = F::raw(0x3c888888);

// A seated rider on a flat road (normal +y, offset 0) with the previous frame at
// the origin and unturned. Knees 0.5 m up, 0.1 m outboard of pegs at x = -/+0.15.
KneeInput rest() {
    KneeInput in;
    in.ground_normal = {f(0), f(1), f(0)};
    in.origin = {f(0), f(0), f(0)};
    in.angles = {f(0), f(0), f(0)};
    in.leg[0].knee = {f(-0.25f), f(0.5f), f(0.2f)};
    in.leg[1].knee = {f(0.25f), f(0.5f), f(0.2f)};
    in.leg[0].peg_x = f(-0.15f);
    in.leg[1].peg_x = f(0.15f);
    in.reach = tt::fall::knee_reach(40, 0);
    in.opening = f(0.3f);
    return in;
}

// The follower 3B6D3C..3B6D58 then 3B91E0..3B9228, written out.
void spring(F& x, F& v, F goal, F k, F d) {
    F acc = F{} + (goal - x) * k;
    acc = acc - v * d;
    v = v + acc * dt;
    x = x + v * dt;
}

void pieces() {
    using tt::fall::standing_goal;
    check(standing_goal(false, true, false).bits == 0x3e800000, "standing: own foot free, other on its peg");
    check(standing_goal(false, true, true).bits == 0 && standing_goal(false, false, false).bits == 0, "standing: else 0");
    check(standing_goal(true, true, false).bits == 0x3e999999, "spread: 0.3 chopped");
    check(standing_goal(true, false, false).bits == 0x3e800000 && standing_goal(true, true, true).bits == 0x3e800000,
          "spread: else 0.25");

    const auto h = tt::fall::road_holds(f(0.2f), false, -3);
    check(h.lean[0] && !h.lean[1] && h.turn[0] && !h.turn[1], "positive roll holds leg 0, negative side turns leg 0");
    const auto g = tt::fall::road_holds(f(-0.2f), false, 1);
    check(!g.lean[0] && g.lean[1] && !g.turn[0] && g.turn[1], "negative roll holds leg 1");
    check(!tt::fall::road_holds(F::raw(0x3e32b8c1), false, 0).lean[0], "the 10 degree edge is excluded");
    check(!tt::fall::road_holds(f(0.5f), true, 0).lean[0], "tucking drops the lean hold");

    check(near(tt::fall::knee_reach(40, 0), 0.4, 1e-7) && near(tt::fall::knee_reach(-5, 0), -0.05, 1e-7),
          "3823B8 reads a signed byte");

    check(near(tt::fall::knee_height({f(1), f(0.3f), f(2)}, {f(0), f(1), f(0)}, f(-0.1f)), 0.2), "plane distance");
    const V3 a = tt::fall::knee_local({f(1), f(2), f(3)}, {f(0.5f), f(1), f(1)}, {f(0), f(0), f(0)});
    check(near(a.x, 0.5) && near(a.y, 1) && near(a.z, 2), "unturned frame: knee - origin");
    // The previous frame turned 90 degrees about y: world +z lies along its -x.
    const V3 b = tt::fall::knee_local({f(0), f(0), f(1)}, {f(0), f(0), f(0)}, {f(0), f(kHalfPi), f(0)});
    check(near(b.x, -1) && near(b.y, 0) && near(b.z, 0), "turned into the rider frame");
    const V3 c = tt::fall::knee_local({f(0), f(0), f(1)}, {f(0), f(0), f(0)}, {f(0), f(-kHalfPi), f(0)});
    check(near(c.x, 1) && near(c.y, 0) && near(c.z, 0), "turned the other way: +x");
}

void relax_from_placement() {
    KneeSpread s;
    check(s.spread[0].bits == 0x3f000000 && s.spread[1].bits == 0x3f000000 && s.velocity[0].bits == 0, "placement");
    const KneeInput in = rest();
    const KneeResult r = tt::fall::knee_spread(s, in);
    check(r.leg[0].arm == KneeArm::relax && r.leg[1].arm == KneeArm::relax, "outboard knees relax");
    check(near(r.leg[0].inboard, -0.1) && near(r.leg[1].inboard, -0.1), "inboard is negative outboard of the peg");
    check(near(r.leg[0].height, 0.5) && near(r.leg[0].local.x, -0.25), "height and local point");
    F x = F::raw(0x3f000000), v{};
    spring(x, v, F{}, f(100), f(20));
    check(s.spread[0].bits == x.bits && s.velocity[0].bits == v.bits && s.spread[1].bits == x.bits, "100/20 toward 0");
    check(r.spread[0].bits == s.spread[0].bits, "result carries R+98");
}

void ground() {
    KneeSpread s;
    s.velocity[1] = f(0.2f);
    KneeInput in = rest();
    in.leg[1].knee.y = f(0.05f);
    const KneeResult r = tt::fall::knee_spread(s, in);
    check(r.leg[1].arm == KneeArm::ground && r.leg[0].arm == KneeArm::relax, "only the low knee");
    check(r.leg[1].acceleration.bits == 0xc0400000, "acc = 0 + -3");
    // v = -0.5 before the step, then the 100/20 slot damping.
    F v = f(-0.5f), x = F::raw(0x3f000000);
    F acc = F::raw(0xc0400000) - v * f(20);
    v = v + acc * dt;
    x = x + v * dt;
    check(s.velocity[1].bits == v.bits && s.spread[1].bits == x.bits, "ground step");

    KneeSpread t;
    t.velocity[1] = f(-2);
    tt::fall::knee_control(t, 1, in);
    check(t.velocity[1].bits == f(-2).bits, "a faster inward velocity is kept");
}

void lean_and_turn() {
    KneeSpread s;
    KneeInput in = rest();
    in.leg[0].lean_hold = true;
    in.leg[1].turn_hold = true;
    const KneeResult r = tt::fall::knee_spread(s, in);
    check(r.leg[0].arm == KneeArm::lean && r.leg[0].goal.bits == in.reach.bits, "lean: larger of reach and J+1E4");
    check(r.leg[0].stiffness.bits == 0x40800000 && r.leg[0].damping.bits == 0x40800000, "road A4C/A50 = 4/4");
    F x = F::raw(0x3f000000), v{};
    spring(x, v, in.reach, f(4), f(4));
    check(s.spread[0].bits == x.bits && s.velocity[0].bits == v.bits, "lean step");
    check(r.leg[1].arm == KneeArm::turn && r.leg[1].stiffness.bits == 0x41c80000 && r.leg[1].damping.bits == 0x41200000,
          "turn: 25/10");
    const F goal = (in.reach + in.opening) * F::raw(0x3f000000);
    check(r.leg[1].goal.bits == goal.bits, "turn: mean of the open goal and J+1E4");

    in.reach = f(0.1f);
    KneeSpread u;
    check(tt::fall::knee_control(u, 0, in).goal.bits == in.opening.bits, "J+1E4 when larger");
    in.held_stiffness = f(100);
    in.held_damping = f(20);
    check(tt::fall::knee_control(u, 0, in).stiffness.bits == f(100).bits, "Dirt passes 100/20");
}

void inboard() {
    KneeInput in = rest();
    in.leg[1].knee.x = f(0);
    in.leg[1].peg_x = F::raw(0x3cf5c28f);                 // inboard exactly 0.03
    KneeSpread s;
    check(tt::fall::knee_control(s, 1, in).arm == KneeArm::relax, "0.03 is still relax (c.lt)");
    in.leg[1].peg_x = F::raw(0x3d6147ad);                 // exactly 0.055
    s.velocity[1] = f(0.4f);
    const auto h = tt::fall::knee_control(s, 1, in);
    check(h.arm == KneeArm::hold && h.acceleration.bits == 0 && s.velocity[1].bits == 0, "0.055 holds and stops");
    const float before = s.spread[1].value();
    KneeSpread t = s;
    tt::fall::KneeLegControl c[2] = {tt::fall::knee_control(t, 0, in), h};
    tt::fall::knee_step(t, c, dt);
    check(t.spread[1].value() == before, "a held knee does not move");

    in.leg[1].peg_x = f(0.08f);
    KneeSpread p;
    p.velocity[1] = f(-0.3f);
    const auto q = tt::fall::knee_control(p, 1, in);
    check(q.arm == KneeArm::push && q.acceleration.bits == ((F{} + f(0.3f) * f(60)) + f(5)).bits, "cancel, then +5");
    p.velocity[1] = f(0.3f);
    check(tt::fall::knee_control(p, 1, in).acceleration.bits == f(5).bits, "outward velocity: only +5");
    // Leg 0 mirrors the sign.
    in.leg[0].knee.x = f(0);
    in.leg[0].peg_x = f(-0.08f);
    check(tt::fall::knee_control(p, 0, in).arm == KneeArm::push, "leg 0 inboard is +x of its peg");
}

void standing_and_release() {
    KneeInput in = rest();
    in.seated = false;
    in.standing = true;
    in.leg[0].foot_free = true;
    in.leg[1].foot_free = true;
    in.leg[1].other_foot_free = true;
    KneeSpread s;
    s.spread[0] = f(0);
    s.spread[1] = f(0);
    const KneeResult r = tt::fall::knee_spread(s, in);
    check(r.leg[0].arm == KneeArm::standing && r.leg[0].goal.bits == 0x3e800000 && r.leg[1].goal.bits == 0,
          "only the leg whose partner is on its peg opens");
    check(r.leg[0].stiffness.bits == 0x42c80000 && r.leg[0].damping.bits == 0x41a00000, "slot rate 100/20");
    check(s.spread[0].value() > 0 && s.spread[1].bits == 0, "standing step");

    in.standing = false;
    KneeSpread t;
    const auto c = tt::fall::knee_control(t, 0, in);
    check(c.arm == KneeArm::release && c.acceleration.bits == (F{} + (F{} - F::raw(0x3f000000)) * f(100)).bits,
          "release: toward 0 at the slot rate");
    // The ground test belongs to the seated arm only.
    in.leg[0].knee.y = f(0);
    check(tt::fall::knee_control(t, 0, in).arm == KneeArm::release, "no ground arm when not seated");
}

void limits_and_snap() {
    KneeSpread s;
    s.spread[0] = f(0.999f);
    s.velocity[0] = f(3);
    s.spread[1] = f(0.001f);
    s.velocity[1] = f(-3);
    tt::fall::KneeLegControl c[2];
    c[0].damping = c[1].damping = f(20);
    tt::fall::knee_step(s, c, dt);
    check(s.spread[0].bits == 0x3f800000 && s.velocity[0].bits == 0, "stopped at 1");
    check(s.spread[1].bits == 0 && s.velocity[1].bits == 0, "stopped at 0");
    s.velocity[0] = f(1.5f);
    s.velocity[1] = f(-2.5f);
    tt::fall::snap_knees(s, f(0.42f));
    check(s.spread[0].bits == f(0.42f).bits && s.spread[1].bits == f(0.42f).bits, "reset tick copies J+1E4");
    check(s.velocity[0].bits == f(1.5f).bits && s.velocity[1].bits == f(-2.5f).bits, "and leaves the velocities");
}

void settles() {
    KneeSpread s;
    KneeInput in = rest();
    in.leg[0].lean_hold = true;
    for (int i = 0; i < 600; ++i) tt::fall::knee_spread(s, in);
    check(near(s.spread[0], 0.4, 1e-3) && near(s.spread[1], 0, 1e-4), "lean leg opens to the reach, the other closes");
}
} // namespace

int main() {
    try {
        pieces();
        relax_from_placement();
        ground();
        lean_and_turn();
        inboard();
        standing_and_release();
        limits_and_snap();
        settles();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider knee: ok\n";
    return 0;
}
