// Synthetic checks for the detached rider's corrections after integration,
// 334BD8 (limb limits) and 331240 (joint pulls). Expected values are
// derived by hand or with host float arithmetic from the listing's terms on
// simple poses; nothing here is fitted to recorded motion.
#include "tt/rider_constraints.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tt::posture;
using tt::fall::Body;
using tt::fall::LimbClock;
using tt::fall::LimbCorrections;
using Bodies = std::array<Body, tt::fall::nodes.size()>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, float b, float tolerance = 1e-5f) { return std::abs(a.host() - b) <= tolerance; }

// Host arithmetic for expected values.
struct H3 {
    float x, y, z;
};
struct HQ {
    float x, y, z, w;
};
H3 host(V3 v) { return {v.x.host(), v.y.host(), v.z.host()}; }
HQ host(Quat q) { return {q.x.host(), q.y.host(), q.z.host(), q.w.host()}; }
H3 operator+(H3 a, H3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
H3 operator-(H3 a, H3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
H3 operator*(H3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float hdot(H3 a, H3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
H3 hcross(H3 a, H3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
HQ hturn(H3 axis, float angle) {
    const float s = std::sin(angle / 2), c = std::cos(angle / 2);
    return {axis.x * s, axis.y * s, axis.z * s, c};
}
HQ hmul(HQ a, HQ b) {
    return {a.w * b.x + b.w * a.x + (a.y * b.z - a.z * b.y), a.w * b.y + b.w * a.y + (a.z * b.x - a.x * b.z),
            a.w * b.z + b.w * a.z + (a.x * b.y - a.y * b.x), a.w * b.w - (a.x * b.x + a.y * b.y + a.z * b.z)};
}
H3 hrotate(HQ q, H3 v) {
    const H3 u{q.x, q.y, q.z};
    const H3 t = hcross(u, v) * 2.f;
    return v + t * q.w + hcross(u, t);
}
bool near(Quat a, HQ b, float tolerance = 2e-5f) {
    return near(a.x, b.x, tolerance) && near(a.y, b.y, tolerance) && near(a.z, b.z, tolerance) &&
           near(a.w, b.w, tolerance);
}
bool near(V3 a, H3 b, float tolerance = 2e-5f) {
    return near(a.x, b.x, tolerance) && near(a.y, b.y, tolerance) && near(a.z, b.z, tolerance);
}
bool same(const Body& a, const Body& b) { return std::memcmp(&a, &b, sizeof(Body)) == 0; }
bool same(const Bodies& a, const Bodies& b) {
    for (unsigned i = 0; i < a.size(); ++i)
        if (!same(a[i], b[i])) return false;
    return true;
}

const F h = f(1.f / 120);
const float r = 0.70710677f;

// All segments at rest with identity orientations: the upper arms and the
// thighs are then 90° from their references, beyond the 20° limits.
Bodies rest(V3 pelvis_velocity) {
    Bodies body;
    for (unsigned i = 0; i < body.size(); ++i) {
        body[i] = Body::segment(i);
        body[i].velocity = {f(.5f * float(i)), f(-1), f(.25f)};
        body[i].spin = {f(1), f(2), f(-3)};
    }
    body[0].velocity = pelvis_velocity;
    return body;
}
LimbClock due(std::int32_t style = 3) {
    LimbClock clock;
    clock.time = f(2);
    clock.first_contact = f(1);
    clock.delay = f(.6f);
    clock.style = style;
    return clock;
}

void gates() {
    const auto start = rest({f(6), f(0), f(0)});
    auto body = start;
    auto clock = due();
    clock.first_contact = f(-1);
    check(!tt::fall::limit_limbs(body, clock, h).right_arm && same(body, start), "No contact yet: no change");
    clock = due();
    clock.time = f(1.5f);
    check(!tt::fall::limit_limbs(body, clock, h).right_arm && same(body, start), "Within the delay: no change");
    clock.time = f(1.6f); // 1.6 − 1 is not below 0.6 in either arithmetic
    check(tt::fall::limit_limbs(body, clock, h).right_arm, "At the delay the limits run");
    body = start;
    clock = due(1);
    check(!tt::fall::limit_limbs(body, clock, h).right_arm && same(body, start), "Style 1 disables the limits");
    // Only horizontal speed counts: 5.5 m/s along X (19.8 km/h) is below 20 km/h even with 30 m/s along Y.
    auto slow = rest({f(5.5f), f(30), f(0)});
    const auto before = slow;
    check(!tt::fall::limit_limbs(slow, due(), h).right_arm && same(slow, before),
          "Vertical speed does not open the gate");
}

void selection() {
    struct Case {
        V3 v;
        std::int32_t style;
        LimbCorrections expect;
        const char* message;
    };
    const Case cases[] = {
        {{f(6), f(0), f(0)}, 3, {false, true, false, true}, "Both diagonals ahead: right arm and right leg"},
        {{f(0), f(1), f(6)}, 3, {true, true, false, false}, "Only the first diagonal ahead: both arms"},
        {{f(-1), f(0), f(6)}, 3, {true, false, true, false}, "Both behind: left arm and left leg"},
        {{f(0), f(-1), f(6)}, 2, {false, false, true, false}, "Only the second ahead, style 2: left leg"},
        {{f(0), f(-1), f(6)}, 4, {false, false, false, true}, "Only the second ahead, other styles: right leg"},
    };
    for (const auto& c : cases) {
        auto body = rest(c.v);
        const auto start = body;
        const auto done = tt::fall::limit_limbs(body, due(c.style), h);
        check(done.left_arm == c.expect.left_arm && done.right_arm == c.expect.right_arm &&
                  done.left_leg == c.expect.left_leg && done.right_leg == c.expect.right_leg,
              c.message);
        // Settled limbs: zero spin and 0.9·v0 + 0.1·v. Others untouched.
        const std::array<std::pair<bool, std::array<unsigned, 2>>, 4> limbs{{
            {done.left_arm, {3, 5}}, {done.right_arm, {4, 6}}, {done.left_leg, {7, 9}}, {done.right_leg, {8, 10}}}};
        for (const auto& [settled, pair] : limbs)
            for (const unsigned i : pair) {
                if (!settled) {
                    check(same(body[i], start[i]), "Unselected limbs are untouched");
                    continue;
                }
                const auto expected = host(start[0].velocity) * .9f + host(start[i].velocity) * .1f;
                check(near(body[i].velocity, expected) && body[i].spin.x.bits == 0 &&
                          body[i].spin.y.bits == 0 && body[i].spin.z.bits == 0,
                      "Corrected limbs take 0.9 of the pelvis velocity and lose their spin");
            }
        check(same(body[0], start[0]) && same(body[1], start[1]) && same(body[2], start[2]),
              "The spine is never changed");
    }
}

void shoulder_and_hip_rates() {
    // Upper limbs at 90°: the turn is the rate cap times h.
    auto body = rest({f(0), f(1), f(6)}); // both arms
    tt::fall::limit_limbs(body, due(), h);
    const float shoulder = F::raw(0x418ba057).host() / 120;
    // Left: axis z2 × x3 = +Y, turned by −rate·h. Right: z2 × −x4 = −Y.
    check(near(body[3].rotation, hturn({0, 1, 0}, -shoulder)), "Left upper arm turns −1000°/s about +Y");
    check(near(body[4].rotation, hturn({0, -1, 0}, -shoulder)), "Right upper arm turns −1000°/s about −Y");
    check(host(body[5].rotation).w == 1.f && host(body[6].rotation).w == 1.f,
          "At 90° the elbow limit is skipped");

    auto legs = rest({f(6), f(0), f(0)}); // right leg
    tt::fall::limit_limbs(legs, due(), h);
    const float hip = F::raw(0x41c90fda).host() / 120;
    check(near(legs[8].rotation, hturn({1, 0, 0}, -hip)), "Thigh turns −8π rad/s about its X");
    check(host(legs[10].rotation).w == 1.f, "The aligned shank is within its bound");

    // A long step is limited by the remaining angle: the arm ends at 20°.
    auto capped = rest({f(0), f(1), f(6)});
    tt::fall::limit_limbs(capped, due(), f(1));
    const auto z2 = z_axis(capped[2].rotation);
    check(near(signed_angle(z2, x_axis(capped[3].rotation), {f(0), f(1), f(0)}), 0.3490658f, 2e-5f),
          "A capped shoulder turn stops at the 20° limit");
}

void left_elbow() {
    // Upper arm and forearm turned −1.2 rad about Y: the shoulder is just
    // past 20° and well under 70°, so the elbow limit runs too.
    auto body = rest({f(-1), f(0), f(6)}); // left arm, left leg
    const auto turned = about_y(f(-1.2f));
    body[3].rotation = body[5].rotation = turned;
    tt::fall::limit_limbs(body, due(), h);
    // x3 is 1.2 rad from X towards Z, so π/2 − 1.2 from z2.
    const auto q3 = hturn({0, 1, 0}, -((1.5707963f - 1.2f) - 0.3490658f));
    const auto upper = hmul(q3, host(turned));
    check(near(body[3].rotation, upper, 5e-5f), "The shoulder turns by its small excess over 20°");
    const auto axis = hrotate(host(body[3].rotation), {0, r, -r});
    const float elbow = F::raw(0x41490fda).host() / 120;
    check(near(body[5].rotation, hmul(hturn(axis, -elbow), host(turned))),
          "The left forearm turns −720°/s about the turned upper arm's (0, r, −r)");
}

void right_elbow() {
    auto body = rest({f(6), f(0), f(0)}); // right arm, right leg
    const auto turned = about_y(f(1.2f));
    body[4].rotation = body[6].rotation = turned;
    tt::fall::limit_limbs(body, due(), h);
    const auto axis = hrotate(host(body[4].rotation), {0, r, -r});
    const float elbow = F::raw(0x41490fda).host() / 120;
    check(near(body[6].rotation, hmul(hturn(axis, elbow), host(turned))),
          "The right forearm turns +720°/s about the same local axis");
}

void knee() {
    // The thigh 0.2 rad from the pelvis's Y is inside 20°; the aligned
    // shank is below its bound π/2 − 0.2 and turns at 4π about its X.
    auto body = rest({f(0), f(-1), f(6)}); // style 2: left leg only
    const auto thigh = about_x(f(-1.5707963f + .2f));
    body[7].rotation = body[9].rotation = thigh;
    const auto done = tt::fall::limit_limbs(body, due(2), h);
    check(done.left_leg && !done.left_arm && !done.right_arm && !done.right_leg, "Only the left leg");
    check(near(body[7].rotation, host(thigh), 0), "The thigh within 20° is not turned");
    const float rate = F::raw(0x41490fda).host() / 120;
    check(near(body[9].rotation, hmul(hturn({1, 0, 0}, rate), host(thigh))), "The shank turns +4π rad/s about X");
}

// Host form of one 3C6110 call.
void expect_joint(H3& force, H3& torque, HQ q, H3 local, H3 g) {
    const auto arm = hrotate(q, local);
    torque = torque + hcross(arm, g);
    const float sq = hdot(arm, arm);
    if (sq >= 1e-4f) {
        const auto unit = arm * (1 / std::sqrt(sq));
        force = force + unit * hdot(unit, g);
    }
}

void joint_pulls() {
    Bodies body;
    for (unsigned i = 0; i < body.size(); ++i) {
        body[i] = Body::segment(i);
        body[i].position = {f(.1f * float(i)), f(1 - .05f * float(i)), f(-.02f * float(i))};
        body[i].force = {f(.5f), f(0), f(0)};
    }
    body[1].rotation = about_z(f(.3f));
    body[5].rotation = about_y(f(.4f));
    const auto start = body;

    std::array<H3, 11> force{}, torque{};
    for (unsigned i = 0; i < body.size(); ++i) force[i] = host(start[i].force);
    const auto point = [&](unsigned i, H3 local) { return hrotate(host(start[i].rotation), local) + host(start[i].position); };
    const auto local = [&](unsigned i, bool along_x, float sign) {
        const auto& b = start[i];
        const auto o = host(b.offset);
        return along_x ? H3{sign * b.half_size.x.host() + o.x, o.y, o.z}
                       : H3{o.x, sign * b.half_size.y.host() + o.y, o.z};
    };
    const auto pair = [&](unsigned a, H3 la, unsigned b, H3 lb, float gain) {
        const auto g = (point(b, lb) - point(a, la)) * gain;
        expect_joint(force[a], torque[a], host(start[a].rotation), la, g);
        expect_joint(force[b], torque[b], host(start[b].rotation), lb, g * -1.f);
    };
    pair(0, local(0, false, -1), 1, local(1, false, 1), .5f);
    pair(1, local(1, false, -1), 2, local(2, false, 1), .5f);
    pair(3, local(3, true, -1), 5, local(5, true, 1), 5);
    pair(4, local(4, true, 1), 6, local(6, true, -1), 5);

    tt::fall::pull_joints(body);
    for (unsigned i = 0; i < body.size(); ++i) {
        check(near(body[i].force, force[i]) && near(body[i].torque, torque[i]),
              "Joint pulls match the hand form of the eight apply_joint calls");
        auto rest_of = body[i];
        rest_of.force = start[i].force;
        rest_of.torque = start[i].torque;
        check(same(rest_of, start[i]), "Joint pulls write only force and torque");
    }
    for (const unsigned i : {7u, 8u, 9u, 10u})
        check(near(body[i].torque, H3{0, 0, 0}, 0) && near(body[i].force, H3{.5f, 0, 0}, 0),
              "The legs have no joint pull");
}

void call_site() {
    LimbClock clock;
    clock.time = f(.75f);
    tt::fall::ContactHits hits{};
    tt::fall::constraints::note_first_contact(clock, hits);
    check(clock.first_contact.host() == -1.f, "No hit leaves the contact time unset");
    hits[11] = true; // the head entry counts too
    tt::fall::constraints::note_first_contact(clock, hits);
    check(clock.first_contact.host() == .75f, "The first hit records the clock");
    clock.tick(f(.25f));
    tt::fall::constraints::note_first_contact(clock, hits);
    check(clock.first_contact.host() == .75f && clock.time.host() == 1.f, "Later hits keep the first time");

    Body pelvis = Body::segment(0);
    check(tt::fall::constraints::limbs_due(pelvis, {f(0), f(0), f(1)}), "Pelvis Z along the normal is due");
    check(!tt::fall::constraints::limbs_due(pelvis, {f(0), f(.8660254f), f(.5f)}),
          "Exactly 0.5 is not due (strictly greater)");

    // Not due: only the joint pulls run.
    auto body = rest({f(6), f(0), f(0)});
    auto pulled = body;
    tt::fall::pull_joints(pulled);
    auto clock2 = due();
    clock2.first_contact = f(-1);
    tt::fall::ContactHits some{};
    some[0] = true;
    const auto done = tt::fall::correct_after_integration(body, clock2, some, {f(0), f(1), f(0)}, h);
    check(!done.right_arm && same(body, pulled) && clock2.first_contact.host() == 2.f,
          "Off the face the limits are skipped and the pulls still run");

    // Due: the limits run first, then the pulls on the turned bodies.
    auto both = rest({f(6), f(0), f(0)});
    auto expected = both;
    tt::fall::limit_limbs(expected, due(), h);
    tt::fall::pull_joints(expected);
    auto clock3 = due();
    tt::fall::correct_after_integration(both, clock3, some, {f(0), f(0), f(1)}, h);
    check(same(both, expected), "The limits precede the pulls");
}

void construction_draws() {
    std::uint32_t seed = 0;
    auto clock = tt::fall::start_limb_clock(0, seed);
    // Draws: 1 then 0x0900D30A, both below 0.3.
    check(seed == 0x0900d30au && clock.style == 2, "Small first draw gives style 2");
    check(near(clock.delay, .5f + .25f * float(0x0900d30au) / 4294967296.f), "The delay is 0.5 + 0.25u");
    check(clock.first_contact.host() == -1.f && clock.time.host() == 0.f, "The clock starts unset");

    seed = 0x10; // next word 0x900D3091 has its top bit set
    clock = tt::fall::start_limb_clock(0, seed);
    check(clock.style == 3, "u ≈ 0.566 gives style 3 through the unsigned conversion");
    check(near(clock.delay, .5f + .25f * float(seed) / 4294967296.f), "The second draw sets the delay");

    seed = 0;
    clock = tt::fall::start_limb_clock(4, seed);
    check(clock.style == 4 && seed == 1u, "A given descriptor is kept and takes no draw");
    check(clock.delay.host() == .5f, "2⁻³²·0.25 vanishes against 0.5");
}
} // namespace

int main() {
    gates();
    selection();
    shoulder_and_hip_rates();
    left_elbow();
    right_elbow();
    knee();
    joint_pulls();
    call_site();
    construction_draws();
    std::cout << "TT detached rider constraints passed\n";
}
