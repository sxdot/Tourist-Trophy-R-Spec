#include "tt/rider_launch.h"
#include "tt/rider_constraints.h"

#include <stdexcept>

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

// 3C4F40 maps segment to bone; 3E4710(skeleton, 14) is the cranium.
static_assert(nodes == std::array<int, 11>{0, 8, 9, 10, 12, 11, 13, 1, 4, 2, 5});
static_assert(kCranium == 14);

namespace {
constexpr F kZero{};
constexpr F kOne = F::raw(0x3f800000);
constexpr F kHalf = F::raw(0x3f000000);
constexpr F kSmall = F::raw(0x3a83126e);       // 0.001
constexpr F k10kmh = F::raw(0x4031c71c);       // 2.7777777
constexpr F k5kmh = F::raw(0x3fb1c71c);        // 1.3888888
} // namespace

void construct(std::array<Body, nodes.size()>& body, Head& head) {
    for (unsigned i = 0; i < nodes.size(); ++i) body[i] = Body::segment(i);
    head.radius = F::raw(0x3da3d70a);
    head.cranium = {kZero, F::raw(0x3d999999), kZero};
    head.clear();
}

LaunchState reset(std::array<Body, nodes.size()>& body, Head& head, V3 velocity, V3 spin) {
    LaunchState state;
    for (unsigned i = 0; i < nodes.size(); ++i) {
        auto& b = body[i];
        // 3C5900, then 3C5A40/3C5AB0 clear the two sets of corner flags.
        b.velocity = velocity;
        b.acceleration = {};
        b.force = {};
        b.spin = spin;
        b.angular_acceleration = {};
        b.torque = {};
        state.segment_tag[i] = -1;
    }
    head.clear();
    return state;
}

void add_launch(std::array<Body, nodes.size()>& body, V3 legs, V3 spine, V3 upper) {
    body[0].velocity = body[0].velocity + legs;
    body[1].velocity = body[1].velocity + spine;
    for (unsigned i = 2; i < 7; ++i) body[i].velocity = body[i].velocity + upper;
    for (unsigned i = 7; i < 11; ++i) body[i].velocity = body[i].velocity + legs;
}

void import_pose(std::array<Body, nodes.size()>& body, Head& head,
                 const Skeleton& skeleton, bool with_head) {
    for (unsigned i = 0; i < nodes.size(); ++i) {
        const auto& bone = skeleton[nodes[i]];
        body[i].place(bone.pos, bone.q);
    }
    if (!with_head) return;
    // 3C49D0 then 32FD80. Only x, y and z are differenced.
    const auto& cranium = skeleton[kCranium];
    const auto world = rotate(cranium.q, head.cranium) + cranium.pos;
    head.offset = rotate(conjugate(body[2].rotation), world - body[2].position);
}

LaunchMotion launch_motion(const LaunchInput& in, const WallQuery& wall) {
    LaunchMotion out;
    const V3 up{kZero, kOne, kZero};

    // 3B1B0C: planar direction of the bike frame's up axis.
    V3 n = rotate(from_euler(in.bike_angles.x, in.bike_angles.y, in.bike_angles.z), up);
    n.y = kZero;
    bool thrown = in.angles.x < F::raw(0xbf860a90);              // s4: pitch below -60 degrees
    const bool rolled = F::raw(0x3f860a90) < ee::abs(in.angles.z); // s0: roll beyond 60 degrees
    const F n_sq = ((n.x * n.x) + kZero) + (n.z * n.z);
    V3 offset{};
    if (kSmall <= n_sq) {
        n = n * ee::rsqrt(kOne, n_sq);
        const F vx = in.velocity.x, vz = in.velocity.z;
        const F v_sq = ((vz * vz) + kZero) + (vx * vx);
        if (!(kSmall <= v_sq)) {
            offset = n * k10kmh;
        } else {
            // The stored horizontal vector is (vz, 0, vx).
            const auto r = ee::rsqrt(kOne, v_sq);
            V3 w{vz * r, kZero * r, vx * r};
            const F along = (n.x * w.z) + (n.z * w.x);
            if (along < F::raw(0x3f400000)) {
                offset = n * k10kmh;
            } else {
                thrown = true;
                if (in.angles.z < kZero) w.x = -w.x;
                else w.z = -w.z;
                offset = w * k5kmh;
            }
        }
    }

    const auto q = from_euler(in.angles.x, in.angles.y, in.angles.z); // 452918
    out.record_velocity = in.velocity;
    out.record_spin = in.spin;
    if (thrown) {
        out.record_spin = rotate(q, {F::raw(0xc116cbe3), kZero, kZero});
    } else {
        // Limit the spin to 5.236 rad/s.
        const auto s = in.spin;
        const F s_sq = ((s.x * s.x) + (s.y * s.y)) + (s.z * s.z);
        if (F::raw(0x41db5312) < s_sq)
            out.record_spin = (s * ee::rsqrt(kOne, s_sq)) * F::raw(0x40a78d35);
        if (rolled && ee::abs(in.angles.x) < F::raw(0x3f060a90)) {
            const auto reach = rotate(q, {kZero, F::raw(0x41000000), kZero});
            const WallProbe probe{in.origin.x, in.origin.z,
                                  in.origin.x + reach.x, in.origin.z + reach.z};
            if (!wall) throw std::invalid_argument("Rider launch needs the wall probe result");
            out.probed = true;
            out.wall_hit = wall(probe);
            const auto scale = ee::min(ee::max((F::raw(0x3db851eb) * in.speed) + F::raw(0x3e7ffffe),
                                               kHalf), kOne);
            V3 local{};
            if (!in.seat_zero) {
                local.z = scale * F::raw(0x40855555);
            } else if (out.wall_hit) {
                local.z = scale * F::raw(0x3e555555);
            } else {
                local.y = scale * F::raw(0x3f31c71c);
                local.z = scale * F::raw(0x3fb1c71c);
            }
            const auto push = rotate(q, local);
            auto& v = out.record_velocity;
            v.x = v.x + (push.x * in.gain);
            v.y = v.y + (push.y * in.gain);
            v.z = v.z + (push.z * in.gain);
        }
    }
    out.velocity = out.record_velocity + offset;
    out.spin = out.record_spin;

    if (thrown) {
        // 3B2324: horizontal part of the record frame's up axis.
        auto b = rotate(q, up);
        b.y = kZero;
        const F b_sq = ((b.x * b.x) + kZero) + (b.z * b.z);
        if (kSmall < b_sq) {
            out.boost = true;
            out.boost_legs = (b * ee::rsqrt(kOne, b_sq)) * k10kmh;
            out.boost_spine = out.boost_legs * kHalf;
            out.boost_upper = out.boost_legs * F::raw(0x3d4ccccc);
        }
    }
    return out;
}

LaunchResult launch(std::array<Body, nodes.size()>& body, Head& head,
                    const Skeleton& seated, const LaunchInput& in, const WallQuery& wall) {
    LaunchResult result;
    result.motion = launch_motion(in, wall);
    construct(body, head);
    result.state = reset(body, head, result.motion.velocity, result.motion.spin);

    auto& state = result.state;
    result.seed = in.seed;
    const auto clock=start_limb_clock(in.descriptor,result.seed);
    state.descriptor=clock.style;
    state.settle=clock.delay;

    if (result.motion.boost)
        add_launch(body, result.motion.boost_legs, result.motion.boost_spine,
                   result.motion.boost_upper);
    state.substeps = in.field_count < 3 && !in.base_seat_flag ? 3 : 2;
    import_pose(body, head, seated, true);
    return result;
}
} // namespace tt::fall
