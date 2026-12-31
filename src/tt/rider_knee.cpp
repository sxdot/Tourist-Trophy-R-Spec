#include "tt/rider_knee.h"
#include "tt/rider_shift.h"

#include "base/ee_math.h"

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

namespace {
constexpr F kZero{};
constexpr F kOne = F::raw(0x3f800000);
constexpr F kMinusOne = F::raw(0xbf800000);
constexpr F kHalf = F::raw(0x3f000000);
constexpr F kGround = F::raw(0x3da3d70a);        // 0.08 (3B6AEC)
constexpr F kGroundVelocity = F::raw(0xbf000000); // -0.5 (3B6B08)
constexpr F kGroundPush = F::raw(0xc0400000);    // -3 (3B6B1C)
constexpr F kHoldEdge = F::raw(0x3cf5c28f);      // 0.03 (3B6CA8)
constexpr F kPushEdge = F::raw(0x3d6147ad);      // 0.055 (3B6CC0)
constexpr F kPush = F::raw(0x40a00000);          // 5 (3B6D0C)
constexpr F kQuarter = F::raw(0x3e800000);       // 0.25 (3B6B54 / 3B6BA4)
constexpr F kSpreadFree = F::raw(0x3e999999);    // 0.3, chopped (3B6B88)
constexpr F kStiff = F::raw(0x42c80000);         // 100: sp+7B0 default (5F83E0) and 3B6D20
constexpr F kStiffDamping = F::raw(0x41a00000);  // 20: sp+7C0 default (5F83E8) and 3B6D2C
constexpr F kTurn = F::raw(0x41c80000);          // 25 (3B6C54)
constexpr F kTurnDamping = F::raw(0x41200000);   // 10 (3B6C5C)
constexpr F kTen = F::raw(0x3e32b8c1);           // 10 deg (3B3B00)
constexpr F kMinusTen = F::raw(0xbe32b8c1);      // (3B3B30)
} // namespace

F knee_height(V3 p, V3 n, F d) {
    return dot(p, n) + d;                                   // 3B6A34..3B6A80
}

V3 knee_local(V3 knee, V3 origin, V3 angles) {
    const Quat to_rider = conjugate(from_euler(angles.x, angles.y, angles.z)); // 452918, negated at 3B2DD0..3B2DF8
    return rotate(to_rider, knee - origin);                 // 3AEDA8: subtract, then 450CB8
}

F knee_reach(std::int8_t value, std::uint8_t exponent) {
    return profile_length(value, exponent);                 // 3823B8 -> 381890, * 3C23D70A
}

F standing_goal(bool spread, bool foot_free, bool other_foot_free) {
    if (!spread) return foot_free && !other_foot_free ? kQuarter : kZero; // 3B6B44..3B6B74
    return foot_free && !other_foot_free ? kSpreadFree : kQuarter;        // 3B6B78..3B6BA8
}

KneeHolds road_holds(F roll, bool tuck, std::int8_t side) {
    KneeHolds h;
    h.lean[0] = kTen < roll && !tuck;                       // 3B3B14..3B3B2C
    h.lean[1] = roll < kMinusTen && !tuck;                  // 3B3B40..3B3B50, 3B3B7C
    h.turn[0] = side < 0;                                   // 3B3B68 srl 31 -> sp+868
    h.turn[1] = 0 < side;                                   // 3B3B64 slt -> sp+86C
    return h;
}

void snap_knees(KneeSpread& s, F opening) {
    s.spread[0] = opening;                                  // 3B3680 via 3ACA70
    s.spread[1] = opening;                                  // 3B369C via 3ACA80
}

KneeLegControl knee_control(KneeSpread& s, int leg, const KneeInput& in) {
    const KneeLegInput& l = in.leg[leg];
    KneeLegControl c;
    c.stiffness = kStiff;                                   // sp+7B0+4*leg, copied at 3B4334..3B4340
    c.damping = kStiffDamping;                              // sp+7C0+4*leg, copied at 3B434C..3B4358
    F acc = kZero;                                          // sp+680 / 690 = f25 = 0 (3B3DE4 / 3B3E04)
    F& v = s.velocity[leg];                                 // s1 (3B6978 / 3B6988)
    const F x = s.spread[leg];                              // *(s0+8) = R+98 / R+9C

    // 3B69C8..3B6AE8: height in world, then the knee in the previous rider frame.
    c.height = knee_height(l.knee, in.ground_normal, in.ground_offset);
    c.local = knee_local(l.knee, in.origin, in.angles);
    const F side = leg ? kOne : kMinusOne;                  // f21 from 3B6250..3B6264
    c.inboard = side * (l.peg_x - c.local.x);

    if (in.seated) {
        if (c.height < kGround) {
            // 3B6B04..3B6B28, 3B6D14: drive the knee in.
            c.arm = KneeArm::ground;
            if (kGroundVelocity < v) v = kGroundVelocity;  // bc1tl store
            acc = acc + kGroundPush;
        } else {
            // 3B6BD4..3B6C10: 3823B8 is called again for the larger, J+1E4 on a tie.
            const F open = in.opening < in.reach ? in.reach : in.opening;
            if (l.lean_hold) {
                c.arm = KneeArm::lean;                      // 3B6C1C..3B6C44
                c.stiffness = in.held_stiffness;
                c.damping = in.held_damping;
                c.goal = open;
                acc = acc + (c.goal - x) * c.stiffness;     // 3B6D50..3B6D58
            } else if (l.turn_hold) {
                c.arm = KneeArm::turn;                      // 3B6C54..3B6CA0
                c.stiffness = kTurn;
                c.damping = kTurnDamping;
                c.goal = (open + in.opening) * kHalf;
                acc = acc + (c.goal - x) * c.stiffness;     // 3B6D54
            } else if (kHoldEdge < c.inboard) {
                if (kPushEdge < c.inboard) {
                    // 3B6CE8..3B6D1C: cancel an inward velocity in one tick, then push out.
                    c.arm = KneeArm::push;
                    if (v < kZero) acc = acc + (-v) * in.rate;
                    acc = acc + kPush;
                } else {
                    // 3B6CD8..3B6CE4: freeze.
                    c.arm = KneeArm::hold;
                    v = kZero;
                }
            } else {
                c.arm = KneeArm::relax;                     // 3B6D20..3B6D58
                acc = acc + (c.goal - x) * c.stiffness;
            }
        }
    } else if (in.standing) {
        c.arm = KneeArm::standing;                          // 3B6B3C..3B6BC0 -> 3B6D50, slot rate
        c.goal = standing_goal(in.spread, l.foot_free, l.other_foot_free);
        acc = acc + (c.goal - x) * c.stiffness;
    } else {
        c.arm = KneeArm::release;                           // 3B6D3C..3B6D58 with f22 = 0, slot rate
        acc = acc + (c.goal - x) * c.stiffness;
    }
    c.acceleration = acc;
    return c;
}

void knee_step(KneeSpread& s, const KneeLegControl (&control)[2], F dt) {
    for (int i = 0; i < 2; ++i) {                           // 3B91E0..3B9228 / 3B922C..3B9274
        F acc = control[i].acceleration;
        acc = acc - s.velocity[i] * control[i].damping;
        s.velocity[i] = s.velocity[i] + acc * dt;
        s.spread[i] = s.spread[i] + s.velocity[i] * dt;
    }
    for (int i = 0; i < 2; ++i) {                           // 3B9278..3B92BC / 3B92C0..3B9314
        if (kOne < s.spread[i]) {
            s.velocity[i] = kZero;
            s.spread[i] = kOne;
        } else if (s.spread[i] < kZero) {
            s.velocity[i] = kZero;
            s.spread[i] = kZero;
        }
    }
}

KneeResult knee_spread(KneeSpread& s, const KneeInput& in) {
    KneeResult r;
    r.leg[0] = knee_control(s, 0, in);                      // loop pass s4 = 0
    r.leg[1] = knee_control(s, 1, in);                      // loop pass s4 = 1
    knee_step(s, r.leg, in.step);
    r.spread[0] = s.spread[0];
    r.spread[1] = s.spread[1];
    return r;
}
} // namespace tt::fall
