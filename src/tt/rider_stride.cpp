#include "tt/rider_stride.h"

#include "gt4r/sim/ground.h"

namespace tt::stride {
namespace ee = gt3r::ee;
using namespace posture;

namespace {
constexpr F kZero{};
constexpr F kHalf = F::raw(0x3f000000);
constexpr F kQuarter = F::raw(0x3e800000);
constexpr F kThreeQuarters = F::raw(0x3f400000);
constexpr F kOne = F::raw(0x3f800000);
constexpr F kSpeedCap = F::raw(0x3fb1c71c);      // 5 km/h in m/s (3D15F8)
constexpr F kSlow = F::raw(0x3e8e38e3);          // 1 km/h in m/s (3D165C)
constexpr F kShortStride = F::raw(0x3e333333);   // 0.175 (3D16D8)
constexpr F kTurnOne = F::raw(0x3e32b8c1);       // 10 degrees (3D191C)
constexpr F kTurnBoth = F::raw(0x3edf66f1);      // 25 degrees (3D1908)
constexpr F kClearance = F::raw(0x3d4ccccc);     // 0.05 (3D1D60)
constexpr F kReach = F::raw(0x40c80000);         // 6.25 = 2.5 m squared (3D202C, 3D206C)
constexpr F kSpreadShort = F::raw(0x3ccccccc);   // 0.025 (3B5F74)
constexpr F kSpreadTall = F::raw(0x3da3d70a);    // 0.08 (3B5F84)

F length_squared(V3 d) { return ((d.x * d.x) + (d.y * d.y)) + (d.z * d.z); }
} // namespace

Plane cast_down(const gt4r::sim::RoadGround& road, V3 world, std::int32_t* hint) {
    const F point[] = {world.x, world.y + kOne, world.z}; // 34B5F4
    gt4r::sim::GroundHit hit;
    if (!road.query(point, hit)) {
        if(hint)*hint=-1;
        return {axis_y(), kZero}; // 34B670..34B67C
    }
    if(hint)*hint=std::int32_t((std::uint32_t(hit.cluster)<<16)|std::uint32_t(hit.triangle));
    return {{F(hit.normal.x), F(hit.normal.y), F(hit.normal.z)}, F(hit.plane_d)};
}

Ground road_ground(const gt4r::sim::RoadGround& road) {
    return [&road](V3 world) { return cast_down(road, world); };
}

Shape shape(V3 velocity) {
    Shape s;
    // 3D167C..3D16A8: the sum in x, y, z order, then sqrt.s.
    const F speed = ee::sqrt(length_squared(velocity));
    if (!(speed < kSlow)) return s;
    const F r = speed / kSlow;
    if (r < kHalf) return {kShortStride, kZero}; // 3D16D8..3D16E4
    const F above = r - kHalf;
    return {r * s.length, (above + above) * s.lift}; // 3D16F0..3D16F8
}

V3 step_offset(F distance, F length, F lift, int side) {
    const F inverse = kHalf / length;
    F t = distance * inverse;
    if (side == 0) t = t - kHalf;
    // cvt.w.s truncates, cvt.s.w converts back; a negative t steps up by one.
    F u = t - ee::int_to_f(ee::to_int(t));
    if (t < kZero) u = u + kOne;
    if (u <= kQuarter) {
        const F z = (-u) * length;
        return {kZero, kZero, z + z};
    }
    if (u <= kThreeQuarters) {
        const F rise = u - kQuarter;
        const F fall = u - kThreeQuarters;
        const F run = rise * length;
        const F y = ((-rise) * fall) * lift;
        const F z = ((-length) * kHalf) + (run + run);
        return {kZero, y, z};
    }
    const F back = (u - kThreeQuarters) * length;
    return {kZero, kZero, (length * kHalf) - (back + back)};
}

F wrap(F distance, F length) {
    const F period = length + length;
    const F whole = ee::int_to_f(ee::to_int(distance / period));
    return distance - (whole * period);
}

Result advance(F& distance, const Input& in, const Ground& ground) {
    Result out;
    if (!in.support[0] && !in.support[1]) return out; // 3D150C..3D1518: f0 = 0

    // 3D1610..3D1678: the capped speed times dt.
    F speed = in.speed;
    if (kSpeedCap <= speed) speed = kSpeedCap;
    else if (speed <= -kSpeedCap) speed = -kSpeedCap;
    distance = distance + (speed * in.dt);

    // 3D167C..3D1744: both phases use the unwrapped distance.
    out.shape = shape(in.velocity);
    const F length = out.shape.length, lift = out.shape.lift;
    out.steps[0] = step_offset(distance, length, lift, 0);
    out.steps[1] = step_offset(distance, length, lift, 1);
    distance = wrap(distance, length); // 3D1748..3D179C

    // 3D17A0..3D17B8: from_euler (452918) and its conjugate at sp+80.
    const Quat q = from_euler(in.angles.x, in.angles.y, in.angles.z);
    const Quat inverse = conjugate(q);

    // 3D17BC..3D1894: the peg's x and y, the seat's z, plus the step.
    std::array<V3, 2> boot;
    for (int i = 0; i < 2; ++i) boot[i] = V3{in.pegs[i].x, in.pegs[i].y, in.seat.z} + out.steps[i];

    // 3D1898..3D1940: plan angle from the seat to boot 0, limited to 10
    // degrees, or 25 when both boots are supported.
    const V3 reach = boot[0] - in.seat;
    const F angle = posture::atan2(reach.z, -reach.x); // 4A5B78
    const F limit = in.support[0] && in.support[1] ? kTurnBoth : kTurnOne;
    out.turn = ee::min(limit, ee::max(-limit, angle));

    // 3D1944..3D1B54: into the world (450CB8 is rotate).
    for (int i = 0; i < 2; ++i) boot[i] = rotate(q, boot[i]) + in.origin;

    // 3D1B58..3D1C08: both queries, then each boot's height on its plane.
    for (int i = 0; i < 2; ++i) out.planes[i] = ground(boot[i]);
    for (int i = 0; i < 2; ++i) {
        const Plane& p = out.planes[i];
        boot[i].y = (-(((p.normal.x * boot[i].x) + (p.normal.z * boot[i].z)) + p.d)) / p.normal.y;
    }

    // 3D1C0C..3D1D50: back into the bike frame.
    for (int i = 0; i < 2; ++i) boot[i] = rotate(inverse, boot[i] - in.origin);

    // 3D1D54..3D1E6C: 5 cm out and up (z gains +0), then the step again.
    boot[0] = {boot[0].x - kClearance, boot[0].y + kClearance, boot[0].z + kZero};
    boot[1] = {boot[1].x + kClearance, boot[1].y + kClearance, boot[1].z + kZero};
    for (int i = 0; i < 2; ++i) boot[i] = boot[i] + out.steps[i];

    // 3D1E70..3D20AC: written to J, then a supported boot that ended up
    // 2.5 m or more from its peg returns to the peg.
    for (int i = 0; i < 2; ++i) {
        out.boots[i] = boot[i];
        if (in.support[i] && kReach <= length_squared(boot[i] - in.pegs[i])) out.boots[i] = in.pegs[i];
    }
    out.ran = true;
    return out;
}

F spread(F height) {
    return ((kOne - height) * kSpreadShort) + (height * kSpreadTall);
}

CallResult seat_stride(Seat& seat, const Call& call, const Ground& ground) {
    CallResult out;
    if (!call.standing) return out; // 3B5F00..3B5F04 -> 3B5FBC
    out.called = true;
    out.stride = advance(seat.distance, call.input, ground);
    if (out.stride.ran) seat.boots = out.stride.boots;
    out.hip_turn = out.stride.turn * kHalf; // 3B5F48..3B5F64
    if (call.spread) {
        const F s = spread(call.height);
        seat.boots[0].x = seat.boots[0].x - s; // [sp+2E0] = J+120
        seat.boots[1].x = seat.boots[1].x + s; // [sp+320] = J+12C
    }
    return out;
}

} // namespace tt::stride
