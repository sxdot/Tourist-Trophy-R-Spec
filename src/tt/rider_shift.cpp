#include "tt/rider_shift.h"
#include "tt/rider_spring.h"

#include "base/ee_math.h"

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

namespace {
constexpr F kZero{};
constexpr F kOne = F::raw(0x3f800000);
constexpr F kHalf = F::raw(0x3f000000);
constexpr F kQuarter = F::raw(0x3e800000);
constexpr F kTenth = F::raw(0x3dcccccc);         // 0.1 as the program stores it (chopped)
constexpr F kMinusTenth = F::raw(0xbdcccccc);
constexpr F kHundredth = F::raw(0x3c23d70a);     // 382580 / 3825F8
constexpr F kFive = F::raw(0x3d4ccccc);          // 0.05
constexpr F kMinusFive = F::raw(0xbd4ccccc);
constexpr F kQuarterCm = F::raw(0x3ccccccc);     // 0.025
constexpr F kMinusQuarterCm = F::raw(0xbccccccc);
constexpr F kChest = F::raw(0xbc4ccccc);         // -0.0125
constexpr F kStiff = F::raw(0x43c80000);         // 400
constexpr F kStiffDamping = F::raw(0x42200000);  // 40
constexpr F kSoft = F::raw(0x41c80000);          // 25
constexpr F kSoftDamping = F::raw(0x41200000);   // 10
constexpr F kPushRadius2 = F::raw(0x41f6e9df);   // 30.864197 = 5.5555553^2
constexpr F kPushRadius = F::raw(0x40b1c71c);    // 5.5555553
constexpr F kLift = F::raw(0x419ccccc);          // 19.6
constexpr F kStage = F::raw(0x3f666666);         // 0.9

using riding::follow;
} // namespace

// 3B18E0, 3B38D4..3B3A7C. The impact is measured in world axes.
// The upper cap affects the duration, never the direction. The last
// partial interval contributes the overshoot with its sign reversed.
V3 SeatImpact::advance(V3 velocity,bool reset) {
    const auto rate=f(60);
    auto acceleration=reset?V3{}:(velocity-previous)*rate;
    previous=velocity;
    const auto a=acceleration;
    const auto magnitude=(a.x*a.x+a.y*a.y)+a.z*a.z;
    const auto low=rate*F::raw(0x40b1c71c);
    if(low*low<magnitude) {
        const auto high=rate*F::raw(0x41855555);
        direction=a*ee::rsqrt(kOne,magnitude);
        remaining=ee::sqrt(ee::min(magnitude,high*high));
    }
    if(kZero<remaining) {
        auto amount=F::raw(0x42055555);
        remaining=remaining-amount;
        if(remaining<kZero) {
            amount=-remaining;
            remaining={};
        }
        acceleration=acceleration+direction*amount;
    }
    return acceleration;
}

F shift_from(F shift_source, bool mode_at_least_two) {
    const F n = -shift_source;
    const F u = (n + n) + kOne;                           // 3B422C..3B4238 (f5 = 1 from 3B41DC)
    return mode_at_least_two ? u * kFive : u;             // 3B4248
}

int weight_request(std::uint8_t controls_7a1) {
    if (controls_7a1 & 0x08) return 1;
    return (controls_7a1 & 0x10) ? -1 : 0;
}

F profile_length(std::int16_t value, std::uint8_t exponent) {
    F x = ee::int_to_f(value);                            // 381890: cvt.s.w
    for (unsigned i = 0; i < exponent; ++i) x = x * kTenth;
    return x * kHundredth;
}

F dead_band(F u) {
    if (u <= kFive) return (kMinusFive <= u) ? kZero : u + kFive; // 3B44C4..3B44F0
    return (kZero < u) ? u - kFive : u + kFive;           // 3B44E4..3B44F4 (second arm unreachable)
}

V3 bounce_push(V3 a) {
    F x = a.x * kQuarter, y = (-a.y) * kQuarter, z = a.z * kQuarter; // 3B46B8..3B4714
    const F m2 = (x * x) + (z * z);
    if (m2 < kPushRadius2) {
        x = kZero;                                        // 3B472C / 3B4734
        z = kZero;
    } else {
        const F inv = kOne / ee::sqrt(m2);                // 3B4738 sqrt.s f1,f0; 3B4750 div.s
        x = x - ((x * inv) * kPushRadius);
        z = z - ((z * inv) * kPushRadius);
    }
    if (!(kLift < ee::abs(y))) y = kZero;                 // 3B4788..3B4794
    else y = (kZero < y) ? y - kLift : y + kLift;         // 3B47A4 / 3B47A8
    return {x, y, z};
}

StanceFlags stance_flags(std::int32_t stage, F record_0c, std::int32_t gesture) {
    return {stage >= 2 && kStage < record_0c, gesture == 14 || gesture == 4};
}

SeatShiftResult seat_shift(SeatShift& s, const SeatShiftInput& in) {
    SeatShiftResult r;
    const F dt = in.step;
    const F u = shift_from(in.shift_source, in.mode_at_least_two);
    r.shift = u;

    // 3B43B8..3B44B4: fore/aft weight J+278/27C, seat zero only.
    if (in.seat_zero) {
        F goal = in.weight_request == 1 ? kFive : in.weight_request == -1 ? kMinusFive : kZero;
        if (in.mode_at_least_two) goal = goal * kQuarter;
        follow(s.weight, s.weight_velocity, goal, kStiff, kStiffDamping, dt);
    } else {
        s.weight = kZero;
        s.weight_velocity = kZero;
    }

    // 3B44B8..3B45B0: lateral J+148/154 toward the dead-banded half shift.
    const F hang = in.hang_limit;
    const F lateral_goal = ee::min(hang, ee::max(-hang, dead_band(u) * kHalf)); // max.s / min.s operand order
    follow(s.lateral, s.lateral_velocity, lateral_goal, kStiff, kStiffDamping, dt);

    // 3B45BC..3B45DC: vertical J+14C.
    s.vertical = -((u * u) * in.vertical_scale);

    // 3B45E0..3B4640: fore/aft J+150. Swinging the seat sideways by `lateral` on a
    // radius `reach` to the grip midpoint pulls it toward the bars.
    const F reach = in.seat_z - ((in.grip_z[0] + in.grip_z[1]) * kHalf);
    const F swing = posture::atan2(s.lateral, reach);             // 4A5B78
    s.fore_aft = ((kOne - ee::cos(swing)) * reach) + s.weight; // 4A5C50

    // 3B4644..3B4C3C: impact bounce J+160..174, skipped while J+10 is set.
    if (!in.reset) {
        const V3 push = bounce_push(in.acceleration);
        F* const x[3] = {&s.bounce.x, &s.bounce.y, &s.bounce.z};
        F* const v[3] = {&s.bounce_velocity.x, &s.bounce_velocity.y, &s.bounce_velocity.z};
        const F p[3] = {push.x, push.y, push.z};
        F acc[3];
        for (int i = 0; i < 3; ++i) acc[i] = (kZero + p[i]) + (kZero - *x[i]); // 3B47C4..3B483C
        for (int i = 0; i < 3; ++i) {                     // 3B4840..3B4920
            acc[i] = acc[i] - (*v[i] + *v[i]);
            *v[i] = *v[i] + (acc[i] * dt);
            *x[i] = *x[i] + (*v[i] * dt);
        }
        if (!(in.impact == kZero)) {
            // 3B4930..3B49F0: during an impact only the position is limited.
            for (int i = 0; i < 3; ++i) {
                if (kTenth < *x[i]) *x[i] = kTenth;
                else if (*x[i] < kMinusTenth) *x[i] = kMinusTenth;
            }
        } else {
            // 3B4A00..3B4C3C: otherwise a limited channel also stops. The inner
            // +-0.025 arm (3B4A68 / 3B4B28 / 3B4BE8) cannot trigger and is omitted.
            for (int i = 0; i < 3; ++i) {
                if (kTenth < *x[i]) {
                    *v[i] = kZero;
                    *x[i] = kTenth;
                } else if (*x[i] < kMinusTenth) {
                    *v[i] = kZero;
                    *x[i] = kMinusTenth;
                }
            }
        }
    }

    // 3B4C40..3B4D18: into bike axes with frame+20 (the conjugate of frame+10,
    // 3D7400..3D7458) by 3E6350 -> 454070, then limit to 5 / 2.5 / 5 cm.
    const Quat to_bike{-in.bike_rotation.x, -in.bike_rotation.y, -in.bike_rotation.z, in.bike_rotation.w};
    const V3 b = posture::rotate(to_bike, s.bounce);
    r.bounce_local = {ee::min(kFive, ee::max(kMinusFive, b.x)),
                      ee::min(kQuarterCm, ee::max(kMinusQuarterCm, b.y)),
                      ee::min(kFive, ee::max(kMinusFive, b.z))};

    // 3B4D1C..3B4D84: R+CC/D0/D4.
    r.seat = {s.lateral + r.bounce_local.x, s.vertical + r.bounce_local.y, s.fore_aft + r.bounce_local.z};

    // 3B4D88..3B4ED0: J+270 follows R+CC at 25/10, held within 0.1 of it; R+D8 is the gap.
    follow(s.follow, s.follow_velocity, r.seat.x, kSoft, kSoftDamping, dt);
    if (kTenth <= s.follow - r.seat.x) s.follow = r.seat.x + kTenth;
    else if (s.follow - r.seat.x <= kMinusTenth) s.follow = r.seat.x - kTenth;
    r.chest_x = s.follow - r.seat.x;

    // 3B4ED4..3B5008: chest Y/Z at 400/40.
    const F size = ee::abs(u);
    r.abs_shift = size;
    const bool tucked = in.tuck_requested || in.steep_previous_pitch;
    const F goal_y = tucked ? kChest : size * kChest;
    const F goal_z = tucked ? kChest : kZero;
    follow(s.chest_y, s.chest_y_velocity, goal_y, kStiff, kStiffDamping, dt);
    follow(s.chest_z, s.chest_z_velocity, goal_z, kStiff, kStiffDamping, dt);
    r.chest_y = s.chest_y;
    r.chest_z = s.chest_z;
    return r;
}
} // namespace tt::fall
