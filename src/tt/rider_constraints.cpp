#include "tt/rider_constraints.h"

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

namespace {
// Constants with the raw bits the listing loads.
const F diagonal = F::raw(0x3f3504f3);     // 0.707107, the pelvis diagonals and elbow axis
const F min_speed_sq = F::raw(0x41f6e9df); // (20/3.6)²
const F min_cross_sq = F::raw(0x3c23d70a); // 0.01
const F limit20 = F::raw(0x3eb2b8c1);      // 20° in radians
const F limit70 = F::raw(0x3f9c61a8);      // 70° in radians
const F half_pi = F::raw(0x3fc90fda);
const F shoulder_rate = F::raw(0x418ba057); // 1000°/s
const F elbow_knee_rate = F::raw(0x41490fda); // 4π, 720°/s
const F hip_rate = F::raw(0x41c90fda);      // 8π, 1440°/s
const F keep = F::raw(0x3f666666);          // 0.9 of the pelvis velocity
const F own = F::raw(0x3dcccccc);           // 0.1 of the segment's own

// 44E020 then 453FD0: the turn is applied before the existing orientation.
void turn(Body& b, V3 axis, F angle) { b.rotation = mul(axis_angle(axis, angle), b.rotation); }

// The twelve-float block repeated four times from 3356B4: both spins
// become +0, then each velocity takes (v0·0.9) + (v·0.1). v0 is the pelvis
// velocity copied at entry.
void settle(Body& upper, Body& lower, V3 v0) {
    upper.spin = {f(0), f(0), f(0)};
    lower.spin = {f(0), f(0), f(0)};
    upper.velocity = v0 * keep + upper.velocity * own;
    lower.velocity = v0 * keep + lower.velocity * own;
}

// The (0, r, −r) elbow axis in the upper arm's frame. The X word is stored
// with `sw zero`, so it is +0.
V3 elbow_axis(const Body& upper) { return rotate(upper.rotation, {f(0), diagonal, -diagonal}); }

// The upper-arm limit. `across` is the upper arm's X axis for the left arm
// and its negation for the right arm. The angle starts at π/2 (f20/f21) so a
// short cross product also skips the elbow.
F shoulder(Body& upper, V3 z2, V3 across, F step, bool& turned) {
    F angle = half_pi;
    const auto c = cross(z2, across);
    const auto length_sq = ((c.x * c.x) + (c.y * c.y)) + (c.z * c.z);
    if (!(min_cross_sq < length_sq)) return angle;
    const auto n = c * ee::rsqrt(f(1), length_sq);
    angle = signed_angle(z2, across, n);
    if (limit20 < angle) {
        turn(upper, n, -ee::min(step * shoulder_rate, angle - limit20));
        turned = true;
    }
    return angle;
}

// The hip and knee limits of one leg. y0 is the pelvis's Y axis. The knee
// uses the thigh's Z axis from before the hip turn and the hip angle as its
// own bound.
void leg(Body& thigh, Body& shank, V3 y0, F step, bool& turned) {
    const auto x_thigh = x_axis(thigh.rotation);
    const auto z_thigh = z_axis(thigh.rotation);
    const auto hip = signed_angle(y0, z_thigh, x_thigh);
    if (limit20 < hip) {
        turn(thigh, x_thigh, -ee::min(step * hip_rate, hip - limit20));
        turned = true;
    }
    const auto z_shank = z_axis(shank.rotation);
    const auto x_shank = x_axis(shank.rotation);
    const auto knee = signed_angle(z_thigh, z_shank, x_shank);
    const auto bound = half_pi - hip;
    if (knee < bound) {
        turn(shank, x_shank, ee::min(step * elbow_knee_rate, bound - knee));
        turned = true;
    }
}

// The joint points: one end of a box along its Y (spine) or X (arms) axis,
// plus the segment's centre offset, added lane by lane to +0 elsewhere.
V3 end_y(const Body& b, F half) {
    return {f(0) + b.offset.x, half + b.offset.y, f(0) + b.offset.z};
}
V3 end_x(const Body& b, F half) {
    return {half + b.offset.x, f(0) + b.offset.y, f(0) + b.offset.z};
}
V3 world(const Body& b, V3 local) { return rotate(b.rotation, local) + b.position; }

// The world gap from a's point to b's, times the gain, pulls a; its
// negation pulls b. Both points are found before either call.
void pull(Body& a, V3 at_a, V3 world_a, Body& b, V3 at_b, V3 world_b, F gain) {
    const auto g = (world_b - world_a) * gain;
    a.apply_joint(at_a, g);
    b.apply_joint(at_b, -g);
}
} // namespace

F unit_draw(std::uint32_t& seed) {
    seed = seed * 0x0900d309u + 1u;
    const auto word = static_cast<std::int32_t>(seed);
    F value;
    if (word < 0) {
        // 3B2228: halve with the low bit kept, convert, then double.
        const auto half = static_cast<std::int32_t>((seed >> 1) | (seed & 1u));
        value = ee::int_to_f(half);
        value = value + value;
    } else {
        value = ee::int_to_f(word);
    }
    return value * F::raw(0x2f800000);
}

LimbClock start_limb_clock(std::int32_t descriptor, std::uint32_t& seed) {
    LimbClock clock;
    clock.style = descriptor;
    if (descriptor == 0) {
        const auto u = (f(1) * unit_draw(seed)) + f(0);
        if (u < F::raw(0x3e999999)) clock.style = 2;
        else if (u < F::raw(0x3f199999)) clock.style = 3;
        else clock.style = 4;
    }
    clock.delay = (F::raw(0x3e800000) * unit_draw(seed)) + f(.5f);
    return clock;
}

LimbCorrections limit_limbs(std::array<Body, nodes.size()>& body, const LimbClock& clock, F step) {
    LimbCorrections done;
    if (clock.first_contact < f(0)) return done;
    if (clock.time - clock.first_contact < clock.delay) return done;
    if (clock.style == 1) return done;
    const auto v0 = body[0].velocity;
    if ((v0.x * v0.x) + (v0.z * v0.z) < min_speed_sq) return done;

    // 334C84..334DD8. Two diagonals of the pelvis in its XY plane against
    // its own velocity choose the limbs. da < 0 with 0 <= db falls through to the style.
    const auto& q0 = body[0].rotation;
    const auto a = rotate(q0, {diagonal, diagonal, f(0)});
    const auto b = rotate(q0, {diagonal, -diagonal, f(0)});
    const auto da = dot(a, v0), db = dot(b, v0);
    const auto zero = f(0);
    bool left_arm = false, right_arm = false, left_leg = false, right_leg = false;
    if (zero <= da && zero <= db) right_arm = right_leg = true;
    else if (zero <= da && db < zero) left_arm = right_arm = true;
    else if (da < zero && db < zero) left_arm = left_leg = true;
    else if (clock.style == 2) left_leg = true;
    else right_leg = true;

    const auto z2 = z_axis(body[2].rotation);
    if (left_arm) {
        const auto x3 = x_axis(body[3].rotation);
        if (shoulder(body[3], z2, x3, step, done.left_arm) < limit70) {
            const auto x5 = x_axis(body[5].rotation);
            const auto axis = elbow_axis(body[3]);
            const auto angle = signed_angle(-x3, -x5, axis);
            if (-limit70 < angle) {
                turn(body[5], axis, -ee::min(step * elbow_knee_rate, angle + limit70));
                done.left_arm = true;
            }
        }
    }
    if (right_arm) {
        const auto x4 = -x_axis(body[4].rotation);
        if (shoulder(body[4], z2, x4, step, done.right_arm) < limit70) {
            const auto x6 = x_axis(body[6].rotation);
            const auto axis = elbow_axis(body[4]);
            const auto angle = signed_angle(x4, -x6, axis);
            if (angle < limit70) {
                turn(body[6], axis, ee::min(step * elbow_knee_rate, limit70 - angle));
                done.right_arm = true;
            }
        }
    }
    const auto y0 = y_axis(q0);
    if (left_leg) leg(body[7], body[9], y0, step, done.left_leg);
    if (right_leg) leg(body[8], body[10], y0, step, done.right_leg);

    if (done.left_arm) settle(body[3], body[5], v0);
    if (done.right_arm) settle(body[4], body[6], v0);
    if (done.left_leg) settle(body[7], body[9], v0);
    if (done.right_leg) settle(body[8], body[10], v0);
    return done;
}

void pull_joints(std::array<Body, nodes.size()>& body) {
    // Spine. The listing also turns a second spine point before the first
    // two calls; apply_joint changes no orientation or position, so the
    // values are the same.
    const auto pelvis = end_y(body[0], -body[0].half_size.y);
    const auto spine_low = end_y(body[1], -body[1].half_size.y);
    const auto spine_high = end_y(body[1], body[1].half_size.y);
    const auto shoulders = end_y(body[2], body[2].half_size.y);
    const auto pelvis_world = world(body[0], pelvis);
    const auto spine_low_world = world(body[1], spine_low);
    const auto spine_high_world = world(body[1], spine_high);
    const auto shoulders_world = world(body[2], shoulders);
    const auto half = F::raw(0x3f000000);
    pull(body[0], pelvis, pelvis_world, body[1], spine_high, spine_high_world, half);
    pull(body[1], spine_low, spine_low_world, body[2], shoulders, shoulders_world, half);

    // Elbows. The listing also turns the unused other end of each upper
    // arm (q3 at +X, q4 at −X); rotate is pure, so they are omitted.
    const auto five = F::raw(0x40a00000);
    const auto left_upper = end_x(body[3], -body[3].half_size.x);
    const auto left_lower = end_x(body[5], body[5].half_size.x);
    pull(body[3], left_upper, world(body[3], left_upper),
         body[5], left_lower, world(body[5], left_lower), five);
    const auto right_upper = end_x(body[4], body[4].half_size.x);
    const auto right_lower = end_x(body[6], -body[6].half_size.x);
    pull(body[4], right_upper, world(body[4], right_upper),
         body[6], right_lower, world(body[6], right_lower), five);
}

namespace constraints {
void note_first_contact(LimbClock& clock, const ContactHits& hits) {
    if (!(clock.first_contact < f(0))) return;
    for (const bool hit : hits)
        if (hit) clock.first_contact = clock.time;
}

bool limbs_due(const Body& pelvis, V3 pelvis_plane_normal) {
    return F::raw(0x3f000000) < dot(z_axis(pelvis.rotation), pelvis_plane_normal);
}
} // namespace constraints

LimbCorrections correct_after_integration(std::array<Body, nodes.size()>& body,
                                          LimbClock& clock, const ContactHits& hits,
                                          V3 pelvis_plane_normal, F step) {
    constraints::note_first_contact(clock, hits);
    LimbCorrections done;
    if (constraints::limbs_due(body[0], pelvis_plane_normal)) done = limit_limbs(body, clock, step);
    pull_joints(body);
    return done;
}
} // namespace tt::fall
