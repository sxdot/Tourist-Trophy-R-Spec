// Synthetic checks for the detached-rider launch inputs (3B0F80 -> 335FC8).
#include "tt/rider_launch.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tt::posture;
using tt::fall::Body;
using tt::fall::Head;
using tt::fall::LaunchInput;
using tt::fall::WallProbe;
using Bodies = std::array<Body, tt::fall::nodes.size()>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, double b, double tolerance = 1e-5) { return std::fabs(a.value() - b) <= tolerance; }
bool near(V3 a, V3 b, double tolerance = 1e-5) {
    return near(a.x, b.x.value(), tolerance) && near(a.y, b.y.value(), tolerance) &&
           near(a.z, b.z.value(), tolerance);
}
bool same(V3 a, V3 b) { return a.x.bits == b.x.bits && a.y.bits == b.y.bits && a.z.bits == b.z.bits; }

Skeleton seated(bool turned) {
    Skeleton s{};
    for (int i = 0; i < kNodes; ++i) {
        s[i].pos = {f(0.1f * static_cast<float>(i)), f(1.f + 0.05f * static_cast<float>(i)), f(-0.3f)};
        s[i].q = turned ? from_euler(f(0.3f + 0.01f * static_cast<float>(i)), f(-0.7f), f(0.2f)) : identity();
    }
    return s;
}

void head_geometry() {
    const Head head;
    check(head.radius.bits == 0x3da3d70a, "Head radius is 0.08");
    check(head.cranium.y.bits == 0x3d999999 && head.cranium.x.bits == 0 && head.cranium.z.bits == 0,
          "Head displacement is 0.075 along the cranium's y");
}

void import_identity() {
    const auto s = seated(false);
    Bodies body{};
    Head head;
    tt::fall::construct(body, head);
    tt::fall::import_pose(body, head, s);
    for (unsigned i = 0; i < body.size(); ++i) {
        const auto& bone = s[tt::fall::nodes[i]];
        // The EE quaternion turn chops even for the identity.
        check(same(body[i].position, bone.pos + rotate(bone.q, body[i].offset)), "Import adds the turned centre offset");
        check(body[i].rotation.w.bits == 0x3f800000, "Import keeps the bone orientation");
    }
    // Upper arms use bones 10 and 12, forearms 11 and 13.
    const auto turned = [&](int bone, unsigned i) {
        return s[bone].pos + rotate(identity(), body[i].offset);
    };
    check(same(body[3].position, turned(kLUpperArm, 3)) && same(body[4].position, turned(kRUpperArm, 4)) &&
          same(body[5].position, turned(kLForearm, 5)) && same(body[6].position, turned(kRForearm, 6)),
          "Segment order follows 3C4F40");
    const auto world = rotate(identity(), head.cranium) + s[kCranium].pos;
    check(same(head.offset, rotate(identity(), world - body[2].position)), "Head offset in the shoulder frame");
    check(near(head.center(body[2]), world), "3C53C0 reconstructs the centre");
}

void import_turned() {
    const auto s = seated(true);
    Bodies body{};
    Head head;
    tt::fall::construct(body, head);
    tt::fall::import_pose(body, head, s);
    const auto world = rotate(s[kCranium].q, head.cranium) + s[kCranium].pos;
    check(near(head.center(body[2]), world), "The head centre survives the shoulder frame");
    const auto before = head.offset;
    const V3 sentinel{f(0.25f), f(-0.5f), f(0.75f)};
    head.offset = sentinel;
    tt::fall::import_pose(body, head, s, false);
    check(same(head.offset, sentinel), "Import without head leaves the offset");
    tt::fall::import_pose(body, head, s, true);
    check(same(head.offset, before), "Import is repeatable");
}

void reset_clears() {
    Bodies body{};
    Head head;
    for (auto& b : body) {
        b.force = b.torque = b.acceleration = b.angular_acceleration = {f(1), f(2), f(3)};
    }
    head.impact = head.resting = true;
    const auto state = tt::fall::reset(body, head, {f(1), f(2), f(3)}, {f(4), f(5), f(6)});
    for (unsigned i = 0; i < body.size(); ++i) {
        const auto& b = body[i];
        check(b.velocity.y == f(2) && b.spin.z == f(6), "Reset gives every segment the launch");
        check(b.force.x.bits == 0 && b.torque.y.bits == 0 && b.acceleration.z.bits == 0 &&
              b.angular_acceleration.x.bits == 0, "Reset clears accumulators");
        check(state.segment_tag[i] == -1 && state.segment_flag[i] == 0, "Segment tags start at -1");
    }
    check(!head.impact && !head.resting, "Reset clears the head words");
    check(state.state == -1 && state.word_10ec.bits == 0xbf800000 && state.time.bits == 0,
          "Reset state words");
}

LaunchInput upright() {
    LaunchInput in;
    in.gain = f(1);
    in.seat_zero = true;
    in.field_count = 1;
    in.descriptor = 3;
    return in;
}

void upright_launch() {
    auto in = upright();
    in.velocity = {f(5), f(0.5f), f(-2)};
    in.spin = {f(0.1f), f(0.2f), f(0.3f)};
    const auto m = tt::fall::launch_motion(in);
    check(same(m.velocity, in.velocity) && same(m.spin, in.spin), "An upright bike passes the record through");
    check(!m.boost && !m.probed, "An upright bike has no boost or probe");
}

void spin_cap() {
    auto in = upright();
    in.spin = {f(6), f(8), f(0)};
    const auto m = tt::fall::launch_motion(in);
    check(near(m.spin, {f(3.14159f), f(4.18879f), f(0)}, 1e-4), "Spin is limited to 5.236 rad/s");
    check(same(m.record_spin, m.spin), "The limited spin is written back");
}

void side_launch() {
    // Lying on the right: the up axis is horizontal, pitch is level.
    auto in = upright();
    in.angles = {f(0), f(0), f(-1.5707963f)};
    in.bike_angles = in.angles;
    in.origin = {f(10), f(3), f(20)};
    in.speed = f(5);
    in.gain = f(2);
    unsigned calls = 0;
    WallProbe seen{};
    const auto query = [&](const WallProbe& p) { ++calls; seen = p; return false; };
    const auto m = tt::fall::launch_motion(in, query);
    const auto q = from_euler(in.angles.x, in.angles.y, in.angles.z);
    const auto up = rotate(q, {f(0), f(1), f(0)});
    check(calls == 1 && m.probed && !m.wall_hit, "A rolled, level bike probes for a wall");
    check(near(seen.to_x, 10 + 8 * up.x.value()) && near(seen.to_z, 20 + 8 * up.z.value()) &&
          seen.from_x == f(10) && seen.from_z == f(20), "The probe reaches 8 m along the bike's up axis");
    const double scale = std::min(std::max(0.09 * 5 + 0.25, 0.5), 1.0);
    const auto push = rotate(q, {f(0), f(static_cast<float>(scale * 0.6944444)), f(static_cast<float>(scale * 1.3888889))});
    check(near(m.record_velocity, {push.x * f(2), push.y * f(2), push.z * f(2)}, 1e-4),
          "The push scales with speed and the option gain");
    const auto n = 1 / std::sqrt(up.x.value() * up.x.value() + up.z.value() * up.z.value());
    check(near(m.velocity - m.record_velocity,
               {f(static_cast<float>(up.x.value() * n * 2.7777777)), f(0),
                f(static_cast<float>(up.z.value() * n * 2.7777777))}, 1e-4),
          "A stationary side fall adds 10 km/h along the bike's up axis");
    check(!m.boost, "A level bike does not boost the segments");

    in.seat_zero = false;
    const auto other = tt::fall::launch_motion(in, [](const WallProbe&) { return true; });
    const auto far = rotate(q, {f(0), f(0), f(static_cast<float>(scale * 4.1666665))});
    check(near(other.record_velocity, {far.x * f(2), far.y * f(2), far.z * f(2)}, 1e-4),
          "Other seats push forward at 15 km/h");

    bool threw = false;
    try { (void)tt::fall::launch_motion(in); } catch (const std::invalid_argument&) { threw = true; }
    check(threw, "A needed probe result is not invented");
}

void pitched_launch() {
    auto in = upright();
    in.angles = {f(-1.2f), f(0.4f), f(0)};
    in.bike_angles = in.angles;
    const auto m = tt::fall::launch_motion(in);
    const auto q = from_euler(in.angles.x, in.angles.y, in.angles.z);
    check(same(m.spin, rotate(q, {F::raw(0xc116cbe3), f(0), f(0)})), "A pitched rider spins at 3 pi rad/s");
    check(m.boost, "A pitched rider boosts the segments");
    check(near(F::raw(0) + (m.boost_legs.x * m.boost_legs.x + m.boost_legs.z * m.boost_legs.z), 7.7160494, 1e-4) &&
          m.boost_legs.y.bits == 0, "The leg boost is 10 km/h horizontally");
    check(near(m.boost_spine, {m.boost_legs.x * f(.5f), f(0), m.boost_legs.z * f(.5f)}) &&
          near(m.boost_upper, {m.boost_legs.x * f(.05f), f(0), m.boost_legs.z * f(.05f)}),
          "Spine and upper body take half and a twentieth");
    const auto offset = m.velocity - m.record_velocity;
    check(near(F::raw(0) + (offset.x * offset.x + offset.z * offset.z), 7.7160494, 1e-4) &&
          offset.y.bits == 0, "A stationary pitched fall adds 10 km/h along the planar up axis");

    Bodies body{};
    Head head;
    in.descriptor = 4;
    const auto r = tt::fall::launch(body, head, seated(true), in);
    check(same(body[0].velocity, m.velocity + m.boost_legs) && same(body[8].velocity, m.velocity + m.boost_legs) &&
          same(body[1].velocity, m.velocity + m.boost_spine) && same(body[6].velocity, m.velocity + m.boost_upper),
          "3C5478 increments by region");
    check(r.state.descriptor == 4, "A retained descriptor is kept");
}

void aligned_launch() {
    // Rolled left, moving along the bike's planar up direction.
    auto in = upright();
    in.angles = {f(0), f(0), f(0.9f)};
    in.bike_angles = in.angles;
    const auto up = rotate(from_euler(in.bike_angles.x, in.bike_angles.y, in.bike_angles.z), {f(0), f(1), f(0)});
    in.velocity = {up.x * f(10), f(0), up.z * f(10)};
    const auto m = tt::fall::launch_motion(in);
    check(m.boost, "Moving along the throw marks the rider thrown");
    const auto side = m.velocity - m.record_velocity;
    check(near(F::raw(0) + (side.x * side.x + side.z * side.z), 1.3888889 * 1.3888889, 1e-4),
          "The sideways offset is 5 km/h");
    check(std::fabs(side.x.value() * in.velocity.x.value() + side.z.value() * in.velocity.z.value()) < 1e-4,
          "The sideways offset is perpendicular to the motion");
    // Positive roll negates the third component of (vz, 0, vx)/|v|.
    const double speed = std::hypot(in.velocity.x.value(), in.velocity.z.value());
    check(near(side, {f(static_cast<float>(in.velocity.z.value() / speed * 1.3888889)), f(0),
                      f(static_cast<float>(-in.velocity.x.value() / speed * 1.3888889))}, 1e-5),
          "Roll sign selects the side");
    in.angles.z = -in.angles.z;
    in.bike_angles = in.angles;
    const auto up2 = rotate(from_euler(in.bike_angles.x, in.bike_angles.y, in.bike_angles.z), {f(0), f(1), f(0)});
    in.velocity = {up2.x * f(10), f(0), up2.z * f(10)};
    const auto mirrored = tt::fall::launch_motion(in);
    const auto side2 = mirrored.velocity - mirrored.record_velocity;
    check(near(side2, {f(static_cast<float>(-in.velocity.z.value() / speed * 1.3888889)), f(0),
                       f(static_cast<float>(in.velocity.x.value() / speed * 1.3888889))}, 1e-5),
          "Negative roll negates the first component");
}

void draws_and_substeps() {
    Bodies body{};
    Head head;
    auto in = upright();
    in.descriptor = 0;
    in.seed = 0;
    auto r = tt::fall::launch(body, head, seated(false), in);
    // Seeds 1 then 0x0900D30A.
    check(r.state.descriptor == 2, "A tiny draw selects 2");
    check(r.seed == 0x0900d30au, "Two draws advance the generator");
    check(near(r.state.settle, 0.5 + 0.25 * (0x0900d30a / 4294967296.0), 1e-6), "Settle draw");
    check(r.state.substeps == 3, "Small fields with the flag clear use three substeps");

    in.seed = 0x50000000u;  // next 0x...; checked against host arithmetic
    const auto next = in.seed * 0x0900d309u + 1u;
    const double u = next / 4294967296.0;
    r = tt::fall::launch(body, head, seated(false), in);
    check(r.state.descriptor == (u < 0.3 ? 2 : u < 0.6 ? 3 : 4), "Descriptor cuts at 0.3 and 0.6");

    in.descriptor = 2;
    in.seed = 0;
    r = tt::fall::launch(body, head, seated(false), in);
    check(r.seed == 1u && near(r.state.settle, 0.5, 1e-6), "A retained descriptor skips the first draw");

    in.base_seat_flag = true;
    check(tt::fall::launch(body, head, seated(false), in).state.substeps == 2, "The base seat flag selects 2");
    in.base_seat_flag = false;
    in.field_count = 3;
    check(tt::fall::launch(body, head, seated(false), in).state.substeps == 2, "Three riders select 2");

    // Large unsigned seeds use the halved conversion.
    constexpr std::uint32_t big = 15;
    static_assert(big * 0x0900d309u + 1u >= 0x80000000u, "the next word has its top bit set");
    in.seed = big;
    in.descriptor = 2;
    r = tt::fall::launch(body, head, seated(false), in);
    const double v = (big * 0x0900d309u + 1u) / 4294967296.0;
    check(near(r.state.settle, 0.5 + 0.25 * v, 1e-6), "Unsigned conversion above 2^31");
}
} // namespace

int main() {
    try {
        head_geometry();
        import_identity();
        import_turned();
        reset_clears();
        upright_launch();
        spin_cap();
        side_launch();
        pitched_launch();
        aligned_launch();
        draws_and_substeps();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider launch ok\n";
    return 0;
}
