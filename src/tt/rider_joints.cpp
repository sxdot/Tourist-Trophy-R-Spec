#include "tt/rider_joints.h"

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

namespace {
// Static vectors 585390 and 585360.
const V3 minus_x{f(-1), f(0), f(0)}, plus_x{f(1), f(0), f(0)};

// 3E7EB0 is posture::signed_angle: acos of the clamped dot product through
// asinf (4EE530 → 4EFB20, π/2 = 3FC90FDA), negated when
// dot(b, cross(axis, a)) < 0 (453F60, VU0 outer product).
// 3E6258/3E6290/3E62C8 are x_axis/y_axis/z_axis (44DA00/44DAC0/44DB80),
// 3E6350 is rotate (454070) and 44F728 is slerp (sinf at 4A5D18).

void add_to(V3& accumulator, V3 value) { accumulator = accumulator + value; }

// Elbows and knees. The rate damping uses the lower segment's absolute
// spin, not the relative spin.
void hinge(Body& upper, Body& lower, bool knee, V3 arm_axis) {
    const auto middle = slerp(upper.rotation, lower.rotation, f(.5f));
    const auto upper_z = z_axis(upper.rotation), lower_z = z_axis(lower.rotation);
    const auto axis = knee ? y_axis(middle) : rotate(middle, arm_axis);
    const auto angle = signed_angle(upper_z, lower_z, axis);
    const auto spring = (axis * angle) * F::raw(0x42c80000); // 100
    const auto damping = lower.spin * F::raw(0x41a00000);    // 20
    add_to(lower.angular_acceleration, spring - damping);
}

// Spine bending about one axis of the lower segment's neighbour: the
// spring acts along −axis and the damping uses the spin component along it.
void bend(Body& body, V3 axis, F angle, V3 spin, F stiffness, F damping) {
    const auto spring = ((-axis) * angle) * stiffness;
    const auto rate = (axis * dot(spin, axis)) * damping;
    add_to(body.angular_acceleration, spring - rate);
}

// One local vector per spine segment, each turned by that segment's orientation.
void spine_kick(std::array<Body, nodes.size()>& body, V3 v0, V3 v1, V3 v2) {
    add_to(body[0].angular_acceleration, rotate(body[0].rotation, v0));
    add_to(body[1].angular_acceleration, rotate(body[1].rotation, v1));
    add_to(body[2].angular_acceleration, rotate(body[2].rotation, v2));
}

bool either(const CornerFlags& flags, unsigned a, unsigned b) {
    return flags.touching[a] || flags.touching[b];
}
} // namespace

namespace joints {
void push_apart(Body& a, Body& b, V3 local, F k) {
    const auto c = cross(rotate(a.rotation, local), rotate(b.rotation, local));
    const auto length_sq = ((c.x * c.x) + (c.y * c.y)) + (c.z * c.z);
    if (!(F::raw(0x3a83126e) < length_sq)) return; // 0.001
    const auto n = c * ee::rsqrt(f(1), length_sq);
    add_to(a.angular_acceleration, n * k);
    add_to(b.angular_acceleration, n * (-k));
}
} // namespace joints

void constrain_joints(std::array<Body, nodes.size()>& body, JointState& state,
                      V3 pelvis_plane_normal, F step) {
    // Forearm ends against the plane. Segments 5 and 6 extend along +X
    // and −X, so corners with bit 1 clear (left) or set (right) are the far
    // end; bit 4 selects the −Z face. 78.54 = 429D1462.
    const auto push = F::raw(0x429d1462);
    const auto& left = state.corners[5];
    const auto& right = state.corners[6];
    if (either(left, 4, 6)) joints::push_apart(body[3], body[5], minus_x, push);
    if (either(left, 0, 2)) joints::push_apart(body[3], body[5], minus_x, -push);
    if (either(right, 5, 7)) joints::push_apart(body[4], body[6], plus_x, push);
    if (either(right, 1, 3)) joints::push_apart(body[4], body[6], plus_x, -push);

    hinge(body[3], body[5], false, minus_x); // left elbow
    hinge(body[4], body[6], false, plus_x);  // right elbow
    hinge(body[7], body[9], true, {});       // left knee
    hinge(body[8], body[10], true, {});      // right knee

    // Spine: pelvis → middle spine → shoulder plate. All nine axes are
    // taken before any acceleration changes.
    const auto& q0 = body[0].rotation;
    const auto& q1 = body[1].rotation;
    const auto& q2 = body[2].rotation;
    const auto x0 = x_axis(q0), x1 = x_axis(q1), x2 = x_axis(q2);
    const auto y0 = y_axis(q0), y1 = y_axis(q1), y2 = y_axis(q2);
    const auto z0 = z_axis(q0), z1 = z_axis(q1), z2 = z_axis(q2);
    const auto pitch01 = signed_angle(z0, z1, y0), pitch12 = signed_angle(z1, z2, y1);
    const auto roll01 = signed_angle(z0, z1, x0), roll12 = signed_angle(z1, z2, x1);
    const auto spin1 = body[1].spin, spin2 = body[2].spin;
    const auto k144 = F::raw(0x43100000), k24 = F::raw(0x41c00000);
    const auto k100 = F::raw(0x42c80000), k20 = F::raw(0x41a00000);
    bend(body[1], y1, pitch01, spin1, k144, k24);
    bend(body[2], y2, pitch12, spin2, k144, k24);
    bend(body[1], x1, roll01, spin1, k100, k20);
    bend(body[2], x2, roll12, spin2, k100, k20);

    // D+10FC: a constant 2π rad/s² about each spine segment's own X while
    // the pelvis does not spin backwards about its X.
    if (state.spine_twist && f(0) <= dot(body[0].spin, x0)) {
        const V3 twist{F::raw(0x40c90fda), f(0), f(0)};
        spine_kick(body, twist, twist, twist);
    }

    // Roll over a rider lying on the pelvis's +Z face: when z0 is within
    // 30° (cos = 3F5DB3D7) of the plane's inward direction for more than
    // 0.125 s, clear the spine corner flags and spin about the segments' Y
    // in the existing direction. The timer resets only when the face lifts.
    const auto down = -pelvis_plane_normal;
    if (!(F::raw(0x3f5db3d7) < dot(z0, down))) {
        state.roll_time = f(0);
        return;
    }
    state.roll_time = state.roll_time + step;
    if (!(F::raw(0x3e000000) < state.roll_time)) return; // 3375B0: 0.125
    for (unsigned i = 0; i < 3; ++i) state.corners[i].clear();
    const V3 k0{f(0), F::raw(0x427b53d0), f(0)}; // 20π
    const V3 k1{f(0), F::raw(0x41fb53d0), f(0)}; // 10π
    const V3 k2{f(0), F::raw(0x417b53d0), f(0)}; // 5π
    if (f(0) < dot(body[0].spin, y0)) spine_kick(body, k0, k1, k2);
    else spine_kick(body, -k0, -k1, -k2); // negated components, signed zeros included
}
} // namespace tt::fall
