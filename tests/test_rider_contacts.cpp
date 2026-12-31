// Synthetic checks for the detached rider's plane contact passes (333E88,
// 334158, 3343D8, 3347E8). Poses and expected values are hand-derived from
// the listing's tests on simple boxes; nothing is fitted to recorded motion.
#include "tt/rider_contacts.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tt::posture;
using tt::fall::Body;
using tt::fall::CornerFlags;
using tt::fall::Head;
using tt::fall::Plane;
using tt::fall::Surface;
namespace contacts = tt::fall::contacts;
using Bodies = std::array<Body, tt::fall::nodes.size()>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, float b, float tolerance = 1e-4f) { return std::abs(a.host() - b) <= tolerance; }
bool same(F a, F b) { return a.bits == b.bits; }
bool same(V3 a, V3 b) { return same(a.x, b.x) && same(a.y, b.y) && same(a.z, b.z); }
bool zero(V3 a) { return a.x.host() == 0.f && a.y.host() == 0.f && a.z.host() == 0.f; }
unsigned count(const std::array<bool, 8>& flags) {
    unsigned n = 0;
    for (bool flag : flags) n += flag;
    return n;
}

const Plane ground{{f(0), f(1), f(0)}, f(0)};
const V3 gravity{f(0), F::raw(0xc11ccccc), f(0)}; // −9.8, the value 335FC8 adds
const Surface surface{F::raw(0x3e4ccccd), F::raw(0x3c449ba6)}; // 0.2, 0.012

Bodies rest() {
    Bodies body;
    for (unsigned i = 0; i < body.size(); ++i) {
        body[i] = Body::segment(i);
        body[i].position = {f(static_cast<float>(i)), f(1), f(0)}; // well above the ground
    }
    return body;
}
// Pelvis box (half-height .15) sunk 0.01 into y = 0 and pulled down by gravity.
Body sunk_pelvis() {
    auto b = Body::segment(0);
    b.position = {f(0), F::raw(0x3e0f5c29), f(0)}; // 0.14
    b.acceleration = gravity;
    return b;
}

void corners_above_plane_are_ignored() {
    auto b = Body::segment(0);
    b.position = {f(0), f(1), f(0)};
    b.acceleration = gravity;
    CornerFlags flags;
    check(!contacts::detect_corners(b, flags, ground), "No corner reaches the plane");
    check(!count(flags.touching) && !count(flags.deepest), "No flag is set above the plane");
}

void resting_corners_touch() {
    const auto b = sunk_pelvis();
    CornerFlags flags;
    check(contacts::detect_corners(b, flags, ground), "A sunk, loaded box reports contact");
    // Bit 2 negates local Y: corners 2, 3, 6 and 7 are the bottom face.
    for (unsigned i = 0; i < 8; ++i)
        check(flags.touching[i] == bool(i & 2), "Exactly the bottom corners touch");
    // All four are equally deep; the strict comparison keeps the first.
    check(count(flags.deepest) == 1 && flags.deepest[2], "The first of equally deep corners is deepest");
}

void fast_corners_are_deepest_only() {
    auto b = sunk_pelvis();
    b.velocity = {f(0), f(-2), f(0)};
    CornerFlags flags;
    check(contacts::detect_corners(b, flags, ground), "A fast impact still reports contact");
    check(!count(flags.touching), "Corners with normal speed of at least 1 do not touch");
    check(count(flags.deepest) == 1 && flags.deepest[2], "The deepest corner is flagged at any speed");

    b.velocity = {f(0), F::raw(0x3f7fffff), f(0)}; // just below 1, moving away
    CornerFlags slow;
    contacts::detect_corners(b, slow, ground);
    check(count(slow.touching) == 4, "The speed test uses the absolute normal speed");
}

void unloaded_corners_are_ignored() {
    auto b = sunk_pelvis();
    b.acceleration = {};
    CornerFlags flags;
    check(!contacts::detect_corners(b, flags, ground), "Zero normal acceleration is not contact");
    b.acceleration = {f(0), f(1), f(0)};
    check(!contacts::detect_corners(b, flags, ground), "Acceleration away from the plane is not contact");
}

void touching_corners_are_skipped() {
    const auto b = sunk_pelvis();
    CornerFlags flags;
    flags.touching[2] = true;
    check(contacts::detect_corners(b, flags, ground), "The other bottom corners still report");
    check(count(flags.deepest) == 1 && flags.deepest[3], "A corner already touching is not a deepest candidate");

    CornerFlags all;
    for (unsigned i : {2u, 3u, 6u, 7u}) all.touching[i] = true;
    check(!contacts::detect_corners(b, all, ground), "Nothing new is reported when all are touching");
    check(!count(all.deepest), "No deepest corner without a new candidate");
}

void deepest_is_lowest_corner() {
    auto b = sunk_pelvis();
    // Tilt about X so the −Z bottom corners (bit 4) drop, then about Z so
    // the −X side (bit 1) drops further: corner 7 is the lowest.
    b.rotation = mul(axis_angle({f(0), f(0), f(1)}, F::raw(0x3d4ccccd)),   // 0.05 rad
                     axis_angle({f(1), f(0), f(0)}, F::raw(0xbdcccccd)));  // −0.1 rad
    b.position.y = F::raw(0x3e000000); // 0.125
    unsigned lowest = 0;
    F least{};
    std::array<bool, 8> sunk{};
    for (unsigned i = 0; i < 8; ++i) {
        const auto d = dot(ground.normal, rotate(b.rotation, b.corner(i)) + b.position) + ground.d;
        if (i == 0 || d < least) { lowest = i; least = d; }
        sunk[i] = d <= F{};
    }
    check(lowest == 7 && least.host() < 0.f, "Corner 7 is the lowest in this pose");
    CornerFlags flags;
    check(contacts::detect_corners(b, flags, ground), "The tilted box reports contact");
    check(count(flags.deepest) == 1 && flags.deepest[7], "The most negative corner is deepest");
    check(flags.touching == sunk && flags.touching[7] && !flags.touching[0], "Only sunk corners touch");
}

Head make_head() {
    Head head;
    head.offset = {f(0), F::raw(0x3e4ccccd), f(0)}; // 0.2 above the shoulder centre
    head.radius = F::raw(0x3da3d70a);               // 0.08
    return head;
}
Body shoulder_at(F bottom) {
    auto b = Body::segment(2);
    // centre.y = position.y + 0.2; bottom = centre.y − 0.08 → position.y = bottom − 0.12.
    b.position = {f(0), bottom - F::raw(0x3df5c28f), f(0)};
    return b;
}

void head_detection() {
    auto shoulder = shoulder_at(F::raw(0x3a03126f)); // 0.0005, inside the 0.001 band
    auto head = make_head();
    check(contacts::detect_head(shoulder, head, ground), "A slow head within 0.001 rests");
    check(head.resting && !head.impact, "Slow contact sets only the resting flag");
    check(same(head.contact, head.center(shoulder) - ground.normal * head.radius),
          "The contact is the sphere's lowest point");
    check(near(head.center(shoulder).y, .0805f, 1e-6f), "The centre follows the shoulder offset");

    head.clear();
    shoulder.velocity = {f(0), f(-1), f(0)};
    check(contacts::detect_head(shoulder, head, ground), "A falling head reports contact");
    check(head.impact && !head.resting, "Approach at 0.1 or more sets only the impact flag");

    head.clear();
    shoulder.velocity = {f(0), f(1), f(0)};
    head.contact = {};
    check(!contacts::detect_head(shoulder, head, ground), "A separating head is not in contact");
    check(!head.impact && !head.resting, "Separating sets no flag");
    check(!zero(head.contact), "The contact point is stored once the sphere reaches the band");

    head = make_head();
    auto high = shoulder_at(F::raw(0x3b03126f)); // 0.002, above the band
    check(!contacts::detect_head(high, head, ground) && zero(head.contact),
          "Above the band nothing is stored");
}

void support_carries_the_weight() {
    Bodies body = rest();
    body[0] = sunk_pelvis();
    CornerFlags flags;
    contacts::detect_corners(body[0], flags, ground);
    flags.deepest = {}; // support only
    contacts::respond_corners(body, 0, flags, ground, surface);
    // Each of the four touching corners carries mass/4 against −9.8.
    check(near(body[0].force.y, 196.f, 1e-3f) && near(body[0].force.x, 0) && near(body[0].force.z, 0),
          "Four supports with load mass/4 cancel the pelvis weight");
    check(zero(body[0].torque), "Symmetric supports apply no torque");
    check(zero(body[0].velocity), "Support does not change velocity");
}

void impacts_and_pelvis_share() {
    Bodies body = rest();
    auto& arm = body[5];
    arm.position = {f(0), F::raw(0x3d23d70a), f(0)}; // forearm half-height .05, sunk 0.01
    arm.velocity = {f(0), f(-2), f(0)};
    arm.acceleration = gravity;
    CornerFlags flags;
    contacts::detect_corners(arm, flags, ground);
    check(count(flags.deepest) == 1 && !count(flags.touching), "A fast forearm has one deepest corner");
    // The pelvis impulse uses the pelvis's own point velocity, so it must move too.
    body[0].velocity = {f(0), f(-1), f(0)};

    const Bodies before = body;
    contacts::respond_corners(body, 5, flags, ground, surface);
    check(body[5].velocity.y.host() > before[5].velocity.y.host(), "The impact slows the forearm's descent");

    // The same impulses composed directly from Body, in the listing's order.
    Bodies expect = before;
    const auto corner = expect[5].corner(2);
    const auto n5 = rotate(conjugate(expect[5].rotation), ground.normal);
    expect[5].impact(corner, n5, f(1) / expect[5].mass, surface.friction, surface.restitution);
    const auto world = rotate(expect[5].rotation, corner) + expect[5].position;
    const auto at = rotate(conjugate(expect[0].rotation), world - expect[0].position);
    expect[0].impact(at, rotate(conjugate(expect[0].rotation), ground.normal), f(1) / expect[0].mass,
                     surface.friction, surface.restitution);
    check(same(body[5].velocity, expect[5].velocity) && same(body[5].spin, expect[5].spin),
          "The segment impact matches 3C6828 with its own frame");
    check(same(body[0].velocity, expect[0].velocity) && same(body[0].spin, expect[0].spin),
          "The pelvis receives the impact at the same world point");
    check(!same(body[0].velocity, before[0].velocity) || !same(body[0].spin, before[0].spin),
          "The pelvis share changes the pelvis");

    // At or below 1 km/h the pelvis is untouched.
    body = before;
    body[5].velocity = {f(0), F::raw(0xbe4ccccd), f(0)}; // −0.2: |v|² = 0.04 < 0.0772
    const auto slow_pelvis = body[0];
    contacts::respond_corners(body, 5, flags, ground, surface);
    check(same(body[0].velocity, slow_pelvis.velocity) && same(body[0].spin, slow_pelvis.spin),
          "Slow segments do not share their impact with the pelvis");
    body = before;
    body[5].velocity = {f(0), F::raw(0xbe99999a), f(0)}; // −0.3: |v|² = 0.09 > 0.0772
    contacts::respond_corners(body, 5, flags, ground, surface);
    check(!same(body[0].velocity, slow_pelvis.velocity), "Just above 1 km/h the pelvis shares the impact");

    // The pelvis never shares with itself: only one impact is applied.
    body = before;
    body[0] = sunk_pelvis();
    body[0].velocity = {f(0), f(-2), f(0)};
    CornerFlags pelvis_flags;
    contacts::detect_corners(body[0], pelvis_flags, ground);
    auto single = body[0];
    single.impact(single.corner(2), rotate(conjugate(single.rotation), ground.normal), f(1) / single.mass,
                  surface.friction, surface.restitution);
    contacts::respond_corners(body, 0, pelvis_flags, ground, surface);
    check(same(body[0].velocity, single.velocity) && same(body[0].spin, single.spin),
          "Segment 0 receives its impact once");
}

void head_response() {
    Bodies body = rest();
    body[2] = shoulder_at(F::raw(0x3a03126f));
    body[2].acceleration = gravity;
    auto head = make_head();
    contacts::detect_head(body[2], head, ground);
    check(head.resting, "Resting head for the support check");
    const Bodies before = body;
    contacts::respond_head(body, head, ground, surface);
    check(near(body[2].force.y, 147.f, 1e-3f), "A resting head carries the full shoulder mass");
    check(zero(body[0].force) && same(body[0].velocity, before[0].velocity), "Support does not reach the pelvis");

    body = before;
    body[2].velocity = {f(0), f(-1), f(0)};
    head.clear();
    contacts::detect_head(body[2], head, ground);
    check(head.impact, "Impacting head for the impulse check");
    const Bodies moving = body;
    contacts::respond_head(body, head, ground, surface);
    check(zero(body[2].force), "An impact alone applies no support");
    check(body[2].velocity.y.host() > moving[2].velocity.y.host(), "The head impact slows the shoulder");
    Bodies expect = moving;
    const auto r2 = rotate(conjugate(expect[2].rotation), head.contact - expect[2].position);
    expect[2].impact(r2, rotate(conjugate(expect[2].rotation), ground.normal), f(1) / expect[2].mass,
                     surface.friction, surface.restitution);
    const auto r0 = rotate(conjugate(expect[0].rotation), head.contact - expect[0].position);
    expect[0].impact(r0, rotate(conjugate(expect[0].rotation), ground.normal), f(1) / expect[0].mass,
                     surface.friction, surface.restitution);
    check(same(body[2].velocity, expect[2].velocity) && same(body[2].spin, expect[2].spin) &&
              same(body[0].velocity, expect[0].velocity) && same(body[0].spin, expect[0].spin),
          "Head impacts go to the shoulder, then to the pelvis, at the stored contact");
}

void ground_pass_order() {
    Bodies body = rest();
    body[0] = sunk_pelvis();
    body[2] = shoulder_at(F::raw(0x3a03126f));
    std::array<CornerFlags, tt::fall::nodes.size()> flags{};
    auto head = make_head();
    std::array<Plane, tt::fall::nodes.size()> planes;
    planes.fill(ground);
    // Plane 2 alone is used for the head: move every other plane away.
    for (unsigned i = 0; i < planes.size(); ++i)
        if (i != 2 && i != 0) planes[i].d = f(5);
    const auto hits = tt::fall::ground_contacts(body, flags, head, planes, surface);
    check(hits[0] && hits[11], "The pelvis and head report against their planes");
    for (unsigned i = 1; i < 11; ++i) check(!hits[i], "Other segments are clear of their planes");
    check(count(flags[0].touching) == 4, "Flags stay set for the joint pass");
    check(head.resting, "Head flags stay set until after integration");
    check(near(body[0].force.y, 196.f, 1e-3f), "Responses follow detection in the same call");

    // The shoulder box itself must not be judged against the head's use of plane 2.
    planes[2].d = f(5);
    head.clear();
    std::array<CornerFlags, tt::fall::nodes.size()> none{};
    const auto away = tt::fall::ground_contacts(body, none, head, planes, surface);
    check(!away[11] && !head.resting && !head.impact, "The head uses segment 2's plane");
}

void wall_pass_enables_and_clears() {
    Bodies body = rest();
    body[0] = sunk_pelvis();
    body[1] = sunk_pelvis();
    body[1].mass = f(15);
    std::array<CornerFlags, tt::fall::nodes.size()> flags{};
    flags[4].touching[0] = true; // a disabled segment keeps its flags
    auto head = make_head();
    std::array<Plane, tt::fall::nodes.size() + 1> planes;
    planes.fill(ground);
    std::array<bool, tt::fall::nodes.size() + 1> enabled{};
    enabled[0] = true;
    tt::fall::ContactHits hits{};
    hits[1] = true; // not enabled: left as it was
    tt::fall::wall_contacts(body, flags, head, planes, enabled, surface, hits);
    check(hits[0] && hits[1] && !hits[11], "Only enabled entries are rewritten");
    check(!count(flags[0].touching) && !count(flags[0].deepest), "Enabled segments are cleared after response");
    check(flags[4].touching[0], "Disabled segments keep their flags");
    check(near(body[0].force.y, 196.f, 1e-3f), "The enabled segment received its support");
    check(zero(body[1].force), "The disabled segment received nothing");

    body[2] = shoulder_at(F::raw(0x3a03126f));
    body[2].acceleration = gravity;
    enabled = {};
    enabled[11] = true;
    // Plane 11 alone is under the head: move every other plane away.
    for (unsigned i = 0; i < 11; ++i) planes[i].d = f(5);
    hits = {};
    tt::fall::wall_contacts(body, flags, head, planes, enabled, surface, hits);
    check(hits[11], "The head entry uses plane 11");
    check(!head.resting && !head.impact, "Head flags are cleared after the wall response");
    check(near(body[2].force.y, 147.f, 1e-3f), "The head support was applied before clearing");
}
} // namespace

int main() {
    try {
        corners_above_plane_are_ignored();
        resting_corners_touch();
        fast_corners_are_deepest_only();
        unloaded_corners_are_ignored();
        touching_corners_are_skipped();
        deepest_is_lowest_corner();
        head_detection();
        support_carries_the_weight();
        impacts_and_pelvis_share();
        head_response();
        ground_pass_order();
        wall_pass_enables_and_clears();
    } catch (const std::exception& error) {
        std::cerr << "rider contacts: " << error.what() << '\n';
        return 1;
    }
    std::cout << "rider contacts: ok\n";
    return 0;
}
