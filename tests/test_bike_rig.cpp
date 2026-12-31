// Synthetic records only. Run this test even when no disc is available.
#include "tt/bike_rig.h"
#include "tt/rider_skin.h"
#include "tt/rider_targets.h"
#include "tt/rider_fall.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <random>

namespace {
using namespace gt3r;
using tt::BikeRig;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void rejects(const Bytes& file) {
    try {
        (void)BikeRig::parse(BikeRig::block(file));
    } catch (const FormatError&) {
        return;
    }
    throw std::runtime_error("Invalid rig was accepted");
}

void moving_rider() {
    using namespace tt::posture;
    const auto near = [](F x, float y) { return std::abs(x.host()-y) < 1e-5f; };
    auto s = build_skeleton({f(.26f), f(.43f), f(.42f), f(.18f), f(.1f), f(.14f), f(.14f), f(.14f),
                             f(.03f), f(.1f), f(.12f), f(.34f), f(.3f), f(.24f), f(.08f)});
    Bytes record(0x140);
    const auto put = [&](size_t off, float x) { write_le(record, off, x); };
    const auto place = [&](size_t off, float x, float y, float z) { put(off,x); put(off+4,y); put(off+8,z); };
    place(0x14, 1, 2, 3);
    place(0x2c, 0, .43f, .18f);
    place(0x38, -.26f, .5f, -.47f);
    place(0x44, .29f, .45f, -.44f);
    place(0x50, -.19f, .14f, .27f);
    place(0x5c, .18f, .05f, .11f);
    place(0x68, -1, 0, 0);
    place(0x74, 1, 0, 0);
    place(0xc0, .25f, -.5f, -5);
    put(0, 2);
    put(0x80, -1);
    put(0x84, 2);
    put(0x90, 1);
    put(0xa4, .05f);
    put(0xa8, .3f);
    put(0x100, 1);
    put(0x104, .9f);
    const auto input = tt::RidingRecord::read(record);
    const auto targets = tt::rider_targets(input, s);
    const auto& c = targets.controls;
    const auto& t = targets.target;
    check(near(t.pelvis.y, 2.43f) && near(t.pelvis.z, 3.18f), "Seat placement");
    check(near(t.hand[0].x, .74f) && near(t.hand[0].y, 2.515f) && near(t.hand[1].z, 2.54f), "Grip correction");
    check(near(t.foot[0].y, 2.14f) && near(t.foot[1].y, 2.05f), "Asymmetric boots");
    check(near(c.elbow[0], 0) && near(c.elbow[1], 1) && near(c.grip_side[0], .5f) &&
          near(c.grip_side[1], 1) && near(c.heel_tilt[0], kPi/4), "Riding control limits");
    V3 tip = t.chest-t.pelvis;
    check(std::abs(std::sqrt(dot(tip,tip).host())-.495f) < 1e-5, "Spine cap");
    tt::solve_rider(s, targets);
    for (const auto& bone : s.bone) {
        auto q = bone.q;
        const float norm = (q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w).host();
        check(std::abs(norm-1) < .001f, "Unit bone orientation");
    }
    auto old = s[kLHand];
    s[kLHand].pos = {};
    s[kLHand].q = identity();
    tt::solve_rider(s, targets);
    check(s[kLHand].pos.y == old.pos.y && s[kLHand].q.w == old.q.w, "Solve ignores previous pose");

    const auto before = s;
    const tt::RiderFrame start{{f(1), f(0), f(-2)}, {}};
    const tt::RiderFrame finish{{f(-2), f(3), f(-1)}, {f(.3f), f(.1f), f(-.2f)}};
    tt::carry_rider(s, start, finish);
    const auto delta = s[kLHand].pos - old.pos;
    check(dot(delta, delta).host() > 1, "Carried hand must follow the moving bike");
    tt::carry_rider(s, finish, start);
    for (size_t i = 0; i < s.bone.size(); ++i) {
        const auto error = s[i].pos - before[i].pos;
        check(dot(error, error).host() < 1e-9f && near(s[i].q.x, before[i].q.x.host()) &&
              near(s[i].q.y, before[i].q.y.host()) && near(s[i].q.z, before[i].q.z.host()) &&
              near(s[i].q.w, before[i].q.w.host()), "Two-way frame change");
        check(s[i].len == before[i].len, "Frame change must preserve lengths");
    }
    try {
        (void)tt::rider_targets(input, {});
        check(false, "Accepted zero-length skeleton");
    } catch (const FormatError&) {}
    try {
        (void)tt::RidingRecord::read(ByteSpan(record).first(0x13f));
        check(false, "Accepted short record");
    } catch (const FormatError&) {}
}

void fall_response() {
    using namespace tt::posture;
    using tt::fall::Body;
    F total{};
    for(unsigned i=0;i<tt::fall::nodes.size();++i) {
        const auto part=Body::segment(i);
        total=total+part.mass;
        check(part.inertia.x>F{} && part.inertia.y>F{} && part.inertia.z>F{}, "Invalid fall inertia");
        check(part.corner(7).x == -part.corner(0).x, "Opposite corners");
    }
    check(total==f(96), "Doll segment mass is separate from the bike rider mass");
    Body b=Body::segment(0);
    b.place({f(0),f(2),f(0)},identity());
    check(b.penetration(axis_y(),F{})==F{}, "A box above ground has no penetration");
    b.position={};
    check(std::abs((b.penetration(axis_y(),F{})+b.half_size.y).host())<1e-6f, "Deepest support corner");
    b.apply_joint(axis_x(),{f(2),f(3),f(0)});
    check(b.force.x==f(2) && b.force.y==f(0) && b.torque.z==f(3), "Joint projection and torque");
    b.resolve();
    check(b.acceleration.x>F{} && b.angular_acceleration.z>F{} && b.torque.z==F{}, "Body acceleration");
    b.velocity={f(10),f(0),f(0)};
    b.advance({f(.1f),f(0),f(0),f(3),f(1)});
    check(std::abs(b.position.x.host()-.3f)<1e-5f && b.rotation.z>F{}, "Velocity cap before pose");
    b=Body::segment(1);
    b.velocity={f(3),f(-2),f(0)};
    b.impact({},axis_y(),f(1)/b.mass,f(.2f),f(.5f));
    check(std::abs(b.velocity.y.host()-1)<1e-5f && b.velocity.x<f(3), "Normal restitution and tangent impulse");
    b.acceleration=-axis_y();
    b.contact_force({},axis_y(),b.mass,f(0),f(1));
    check(b.force.y==b.mass && b.torque.z==F{}, "Resting support at centre");
}

void test() {
    constexpr size_t at = 0x100;
    Bytes file(at + 0xe4);
    std::memcpy(file.data(), "CAR4", 4);
    wr32(file, 0x10, 0x40);
    wr32(file, 0x14, u32(file.size()));
    wr32(file, 0x40 + 0x60, at);
    auto set = [&](size_t offset, float x) { write_le(file, at + offset, x); };
    set(0x08, 0.5f);
    set(0x0c, -0.5f);
    set(0x18, -0.5f); // vertical steering axis
    set(0x1c, 0.04f);
    set(0x20, 0.5f);
    set(0x3c, 0.7f);
    set(0x4c, 0.3f);
    set(0x58, 0.32f);
    set(0x88, 0.42f);
    set(0x9c, 0.3f);
    set(0xa8, 1.0f);
    set(0xb4, -0.3f);
    set(0xc0, -1.0f);
    set(0xcc, 0.2f);
    set(0xd8, -0.2f);
    const auto block = BikeRig::block(file);
    auto rig = BikeRig::parse(block);
    check(std::abs(rig.front_axle.z + 0.54f) < 1e-6f && rig.front_axle.y == 0, "Fork placement");
    check(rig.rear_axle.z == 0.7f && rig.front_radius == 0.3f && rig.rear_radius == 0.32f, "Wheel fields");
    auto p = rig.cockpit(1, 0);
    check(p.handlebars && p.seat.y.host() == 0.42f && p.pedal[0].x.host() == -0.2f, "Rider frame");
    check(std::abs(p.grip[0].x.host() + 0.3f) < 1e-6f && std::abs(p.grip[1].x.host() - 0.3f) < 1e-6f, "Grip order");
    auto turned = rig.cockpit(1, tt::posture::kHalfPi);
    check(std::abs(turned.grip[0].z.host() + 0.2f) < 1e-5f &&
          std::abs(turned.grip_axis[0].z.host() - 1) < 1e-5f, "Grip point and direction turn together");
    check(turned.pedal[0].x == p.pedal[0].x && turned.seat.y == p.seat.y, "Only bars turn");

    Bytes chassis(117);
    for (auto [dst, src] : {std::pair{0x0c, 0x3c}, {0x10, 0x08}, {0x14, 0x0c}, {0x1c, 0x18},
                           {0x20, 0x1c}, {0x24, 0x20}, {0x40, 0x4c}, {0x48, 0x58}})
        wr32(chassis, dst, rd32(block, src));
    check(BikeRig::matches_chassis(block, chassis), "Reordered CHASSIS fields");
    chassis[0x24] ^= 1;
    check(!BikeRig::matches_chassis(block, chassis), "One-bit mismatch");
    check(!BikeRig::matches_chassis(block, ByteSpan(chassis).first(37)), "GT4 row width");

    auto bad = file;
    wr32(bad, 0xa0, 0xffffffffu);
    rejects(bad);
    bad = file;
    wr32(bad, 0x14, u32(file.size() - 1));
    rejects(bad);
    rejects(Bytes(32));
    set(0x14, 0.5f);
    rejects(file); // coincident steering points
    set(0x14, 0);
    set(0x4c, -0.1f);
    rejects(file);
    set(0x4c, 0.3f);
    set(0xc0, 0);
    rejects(file);
    set(0xc0, -1);
    set(0xd4, std::numeric_limits<float>::quiet_NaN());
    rejects(file);
}
} // namespace

// The drawn vertex against the program's own blend, in both stored layouts.
void drawn_vertices() {
    using namespace render;
    namespace mdls = gt4r::mdls;
    std::mt19937 random(1);
    const auto pick = [&](int low, int high) { return low + int(random() % unsigned(high - low + 1)); };
    const auto real = [&](float size) { return size * float(pick(-10000, 10000)) / 10000; };
    for (int i = 0; i < 20000; ++i) {
        mdls::Palette palette;
        for (int k = 0; k < 19; ++k)
            palette.push_back(translate({real(2), real(2), real(2)}) * rotate_y(real(3)) * rotate_x(real(3)) * rotate_z(real(3)));
        mdls::SkinVertex v;
        v.packed = i % 3 != 0;
        v.scale = v.packed ? 1.f / 16384 : 1;
        const bool sixteenths = i % 3 == 2;
        if (sixteenths) v.weight_unit = 0x3C000000u;
        const int whole = sixteenths ? 128 : 127;
        const int used = pick(1, 4);
        for (int k = 0, left = whole; k < used; ++k) {
            const int weight = k + 1 == used ? left : pick(0, left);
            left -= weight;
            v.bones[k] = gt4r::u8(pick(0, 18));
            v.iweight[k] = weight;
            v.weights[k] = float(weight) / float(whole);
        }
        // An unused slot can name a bone the set does not have.
        for (int k = used; k < 4; ++k) v.bones[k] = 255;
        for (int k = 0; k < 3; ++k) {
            v.ipos[k] = pick(-32768, 32767);
            v.pos[k] = float(v.ipos[k]) / 16384;
            v.inormal[k] = i % 100 ? pick(-127, 127) : 0;
            v.normal[k] = float(v.inormal[k]) / 127;
        }
        if (i % 100 == 0) v.normal[1] = v.packed; // stored, but without length in the blend
        const std::array move{real(.5f), real(.5f), real(.5f)};
        float pos[3], normal[3], drawn[3], up[3];
        mdls::blend(v, palette, pos, normal);
        tt::DrawnVertex(v, move).blend(palette, drawn, up);
        // Opposite bones can cancel a normal, which magnifies its rounding.
        for (int k = 0; k < 3; ++k) {
            check(std::abs(drawn[k] - (pos[k] + move[k])) < 4e-6f, "Drawn vertex position");
            check(std::abs(up[k] - normal[k]) < 2e-4f, "Drawn vertex normal");
        }
    }
}

int main() {
    try {
        drawn_vertices();
        test();
        moving_rider();
        fall_response();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
