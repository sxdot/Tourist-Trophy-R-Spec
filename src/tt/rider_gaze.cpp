#include "tt/rider_gaze.h"
#include "tt/rider_spring.h"

#include "base/ee_math.h"

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

namespace {
constexpr F kZero{};
constexpr F kOne = F::raw(0x3f800000);
constexpr F kTenth = F::raw(0x3dcccccc);         // 0.1 (3BA500, 3BA890)
constexpr F kSixTenths = F::raw(0x3f199999);     // 0.59999996 (3BA8A8)
constexpr F kLookLimit = F::raw(0x3edf66f1);     // 25 deg: f22 (3BA284), f23 (3BA64C)
constexpr F kSixty = F::raw(0x3f860a90);         // 60 deg (3BA54C)
constexpr F kMinusSixty = F::raw(0xbf860a90);    // (3BA588)
constexpr F kNinety = F::raw(0x3fc90fda);        // 90 deg (3BA5CC)
constexpr F kMinusNinety = F::raw(0xbfc90fda);   // (3BA608)
constexpr F kSteep = F::raw(0xbf5f66f1);         // -50 deg (3BA874)
constexpr F kNear = F::raw(0x3c23d70a);          // 0.01 m^2 (3BA6FC)
constexpr F kDistance = F::raw(0xc1200000);      // -10 (3BA8BC)
constexpr F kDrop = F::raw(0xc0000000);          // -2 (3BA8CC)
constexpr F kTilt = F::raw(0xbe32b8c1);          // -10 deg (3BA90C)
constexpr F kStiff = F::raw(0x43c80000);         // 400 (3BA940)
constexpr F kStiffDamping = F::raw(0x42200000);  // 40 (3BA954)
// 3AEEB8
constexpr F kHalf = F::raw(0xbf000000);          // -0.5
constexpr F kBehind = F::raw(0x3f3504f3);        // 0.70710677
constexpr F kEdge = F::raw(0x3f5db3d7);          // 0.8660254 (sin 60 deg)
constexpr F kHalfPiBits = F::raw(0x3fc90fda);

// 3E9C18: turn about Y by the full angle with 4A6328. y is kept.
V3 turn_y(V3 v, F angle) {
    F s, c;
    ee::sincos(angle, s, c);
    return {(v.x * c) + (v.z * s), v.y, ((-v.x) * s) + (v.z * c)};
}
} // namespace

bool front_cone(V3 in, V3& out) {
    const F h = (in.x * in.x) + (in.z * in.z);
    if (!(kZero < h)) return false;
    const F inv = ee::rsqrt(kOne, h);
    const F nx = in.x * inv, nz = in.z * inv;
    if (nz < kHalf) {
        out = in;                                         // lq/sq of the whole quadword
        return true;
    }
    if (!(nz < kBehind)) return false;
    // Angle from the direction to the 60 deg edge on its side, through 4EE530.
    const F edge = (kZero < nx) ? kEdge : -kEdge;
    const F angle = kHalfPiBits - posture::asin((edge * nx) + (nz * kHalf));
    out = turn_y(in, (kZero < nx) ? angle : -angle);
    return true;
}

int look_mode(std::int32_t gesture, F& settle, F& last_line, const RiderGazeInput& in) {
    // 3BA2C0..3BA2EC: s1 = (O+324 == 1), forced to 1 when J+0C == 0.
    if (gesture == 0 || in.options.steer_only == 1) return 1;
    // 3BA2F4..3BA338: J+260 counts while the steering is within O+144.
    if (ee::abs(in.steer) < in.options.steer_threshold) settle = settle + in.step;
    else settle = kZero;
    // 3BA33C..3BA348: no racing-line point.
    if (!in.line_found) return 1;
    // 3BA350..3BA3FC.
    int mode = 0;
    const F t = in.options.line_threshold, a = in.line_azimuth;
    const bool restart = ee::abs(a) < t || (t <= last_line && a <= -t) || (last_line <= -t && t <= a);
    if (restart) settle = kZero;                          // 3BA3C4
    else if (in.options.line_delay <= settle) mode = 1;   // 3BA3E8..3BA3FC
    last_line = a;                                        // 3BA400..3BA40C
    return mode;
}

F look_azimuth(int mode, std::int32_t gesture, const RiderGazeInput& in, GazeSource* source) {
    F limit = kLookLimit;                                 // f22
    F azimuth = kZero;                                    // sp+8C4
    GazeSource from = GazeSource::None;
    bool again;
    do {
        again = false;                                    // s0 = 0 at 3BA424
        bool steer = false;
        if (mode == 1) {
            steer = true;
        } else if (mode < 2) {
            if (mode == 0) {                              // 3BA458..3BA4C8
                const V3 p = in.line_point;
                const F m = ((p.x * p.x) + (p.y * p.y)) + (p.z * p.z);
                V3 out{};
                if (!in.line_found || !(kZero < m) || !front_cone(p, out)) {
                    again = true;
                    mode = 1;
                } else {
                    azimuth = posture::atan2(-out.x, -out.z); // 4A5B78(f12 = -x, f13 = -z)
                    from = GazeSource::Line;
                }
            }
        } else if (mode == 2) {
            limit = kZero;                                // 3BA4D0
            steer = true;
        }
        if (steer) {                                      // 3BA4D4..3BA510
            azimuth = ee::min(ee::max(in.steer, -limit), limit);
            if (gesture == 0) azimuth = azimuth * kTenth;
            from = GazeSource::Steer;
        }
    } while (again);
    if (source) *source = from;
    return azimuth;
}

F pitch_scaled(F azimuth, F pitch) { return azimuth * (pitch < kSteep ? kTenth : kSixTenths); }

V3 look_vector(F azimuth) { return {ee::sin(azimuth) * kDistance, kDrop, ee::cos(azimuth) * kDistance}; }

Quat look_turn(F roll) { return posture::turned_x(posture::about_z(-roll), kTilt); }

RiderGazeResult rider_gaze(const RiderGaze& state, const RiderGazeInput& in) {
    RiderGazeResult r;
    r.state = state;
    RiderGaze& s = r.state;
    F azimuth = kZero;                                    // 3BA280: sw zero, sp+8C4
    GazeSource source = GazeSource::None;

    // 3BA290..3BA2B8: jump table 5F8440 on J+0C, unsigned below 15.
    switch (static_cast<std::uint32_t>(s.gesture)) {
    case 0: case 1: case 5: case 7: {                     // 3BA2C0
        const int mode = look_mode(s.gesture, s.settle, s.last_line, in);
        azimuth = look_azimuth(mode, s.gesture, in, &source);
        break;
    }
    case 2: case 10: case 11:                             // 3BA810
        s.gesture = 1;
        break;
    case 3: case 12: case 13:                             // 3BA528
        s.settle = kZero;
        if (in.side == 0) azimuth = kSixty, source = GazeSource::Fixed;
        else if (in.side == 1) azimuth = kMinusSixty, source = GazeSource::Fixed;
        break;
    case 4: case 14:                                      // 3BA5A8
        s.settle = kZero;
        if (in.side == 0) azimuth = kNinety, source = GazeSource::Fixed;
        else if (in.side == 1) azimuth = kMinusNinety, source = GazeSource::Fixed;
        break;
    case 6:                                               // 3BA628..3BA808
        for (const GazeBike& bike : in.bikes) {
            if (static_cast<std::int32_t>(bike.id) != in.target_id) continue;
            const V3 local = posture::rotate(in.to_bike, bike.point - in.position); // 3E6300 -> 454070
            const F m = ((local.x * local.x) + (local.y * local.y)) + (local.z * local.z);
            if (!(kNear < m)) {
                azimuth = kZero;                          // 3BA738
                source = GazeSource::BikeNear;
                break;
            }
            s.target = local;                             // 3BA740..3BA774, rewritten at 3BA970
            const V3 dir = local * ee::rsqrt(kOne, m);
            const F a = posture::signed_angle_about({kZero, kZero, -kOne}, dir, {kZero, kOne, kZero}); // 3E7FC8
            azimuth = ee::min(ee::max(a, -kLookLimit), kLookLimit);
            source = GazeSource::Bike;
            break;
        }
        break;
    default:                                              // 8, 9 and >= 15
        break;
    }

    // 3BA834..3BA86C: a gesture change since 3B9BF0 clears the velocities.
    r.reset = s.gesture != in.gesture_seen;
    if (r.reset) s.velocity = {kZero, kZero, kZero};

    azimuth = pitch_scaled(azimuth, in.pitch);
    r.azimuth = azimuth;
    r.look = look_vector(azimuth);
    r.turn = look_turn(in.roll);
    s.target = posture::rotate(r.turn, r.look);           // 450CB8 -> sp+980 -> sp+970 -> J+13C

    // 3BA9A4..3BAAE0 for each axis. acc is the stack word sp+8D0/8E0/8F0: +0 on entry
    // (f20 = 0 stored at 3B9B8C/3B9BAC/3B9BD0, or the reset at 3BA84C) and +0 again at
    // exit (f21 at 3BAA48/3BAA94/3BAAE0). The spring terms of all three axes are formed
    // first (3BA994..3BAA00); the axes are independent, so the order does not matter.
    riding::follow(s.point.x, s.velocity.x, s.target.x, kStiff, kStiffDamping, in.step);
    riding::follow(s.point.y, s.velocity.y, s.target.y, kStiff, kStiffDamping, in.step);
    riding::follow(s.point.z, s.velocity.z, s.target.z, kStiff, kStiffDamping, in.step);
    r.source = source;
    return r;
}
} // namespace tt::fall
