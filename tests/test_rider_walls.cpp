// Synthetic checks for the detached rider's wall detector (338D18, 338D48,
// 338D78, 3ADBC8, 3ADCA8, 3AD950) and the runway adapter. Geometry and the
// expected values are hand-derived from the listing on axis-aligned walls;
// nothing is fitted to recorded motion.
#include "tt/rider_walls.h"

#include "gt4r/formats/course/runway.h"
#include "gt4r/sim/collide.h"
#include "gt4r/sim/ground.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tt::posture;
namespace walls = tt::fall::walls;
using walls::Box;
using walls::Detector;
using walls::Edge;
using walls::Point;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, float b, float tolerance = 1e-5f) { return std::abs(a.host() - b) <= tolerance; }
bool exact(F a, float b) { return a.bits == F(b).bits; }
Point p(float x, float z) { return {f(x), f(z)}; }
Edge edge(float ax, float az, float bx, float bz) { return {p(ax, az), p(bx, bz)}; }

const F half = F::raw(0x3f000000);

// A probe sweeping +x from the origin by 2, against a wall at x = 1 whose
// direction is −z (the side 3ADCA8 accepts for this sweep).
Detector sweep(float radius, float length = 2) {
    Detector d;
    d.from[0] = p(0, 0);
    d.to[0] = p(length, 0);
    d.radius[0] = f(radius);
    d.count = 1;
    return d;
}

void intersection() {
    F t = f(7), u = f(7);
    check(walls::intersect(p(0, 0), p(2, 0), p(1, 1), p(1, -1), t, u), "Crossing lines meet");
    check(exact(t, .5f) && exact(u, .5f), "Fractions along both lines");
    t = u = f(7);
    check(!walls::intersect(p(0, 0), p(2, 0), p(0, 1), p(2, 1), t, u), "Parallel lines do not meet");
    check(exact(t, 7) && exact(u, 7), "A parallel result leaves the outputs alone");
}

void distances() {
    // Middle, before the start, past the end.
    check(exact(walls::distance2(p(1, 2), p(0, 0), p(4, 0)), 4), "Projection inside the segment");
    check(exact(walls::distance2(p(-3, 4), p(0, 0), p(4, 0)), 25), "Before the start: the start");
    check(exact(walls::distance2(p(7, 4), p(0, 0), p(4, 0)), 25), "Past the end: the end");
}

void crossing_hit() {
    auto d = sweep(.5f);
    check(walls::test_edge(d, 0, d.from[0], d.to[0], p(1, 1), p(1, -1), d.radius[0]), "A crossed wall is a hit");
    check(d.hit[0], "The hit flag is set");
    // The wall moved back by r = .5 is met at x = .5, a quarter of the sweep.
    check(exact(d.time[0], .25f), "Time of the moved wall");
    // n = (−(−2)·.5, 0·.5) = (1, 0) points along the sweep and is negated.
    check(exact(d.plane[0].normal.x, -1) && d.plane[0].normal.y.bits == 0, "The normal faces the sweep's start");
    check(d.plane[0].normal.z.bits == 0x80000000u, "0·.5 negated is −0");
    check(exact(d.plane[0].d, 1), "d = −(a·n): the plane is −x + 1");
}

void one_sided() {
    auto d = sweep(.5f);
    check(!walls::test_edge(d, 0, d.from[0], d.to[0], p(1, -1), p(1, 1), d.radius[0]), "The reversed wall is skipped");
    check(!d.hit[0], "No flag for the reversed wall");
    check(!walls::test_edge(d, 0, d.from[0], d.to[0], p(0, 1), p(2, 1), d.radius[0]), "A parallel wall is skipped");
}

void sweep_end_near_wall() {
    // The sweep stops .25 short of the wall, inside r = .5: the ends of the
    // wall are far (1.0625), the start is 1 away, the end .0625 squared.
    auto d = sweep(.5f, .75f);
    check(walls::test_edge(d, 0, d.from[0], d.to[0], p(1, 1), p(1, -1), d.radius[0]), "The sweep's end is near the wall");
    // The moved wall at x = .5 lies 2/3 along a sweep of .75. Not clamped.
    check(near(d.time[0], 2.f / 3.f), "Time on the shortened sweep");
    auto miss = sweep(.5f, .25f);
    check(!walls::test_edge(miss, 0, miss.from[0], miss.to[0], p(1, 1), p(1, -1), miss.radius[0]),
          "The end .75 from the wall is outside r");
    check(!miss.hit[0], "No flag on a miss");
}

void wall_end_near_sweep() {
    // The wall stops at z = .25, beside the sweep: the lines cross at u > 1,
    // and only the wall's end is within r of the sweep.
    Detector d;
    d.from[0] = p(0, 0), d.to[0] = p(4, 0), d.radius[0] = half, d.count = 1;
    check(walls::test_edge(d, 0, d.from[0], d.to[0], p(2, 3), p(2, .25f), half), "The wall's end is near the sweep");
    check(near(d.time[0], .375f), "The whole moved line counts, not the segment");
    check(near(d.plane[0].normal.x, -1) && near(d.plane[0].d, 2), "Plane through the wall's line");
}

void earliest_is_kept() {
    for (const bool near_first : {false, true}) {
        auto d = sweep(.5f);
        const Edge far = edge(1, 1, 1, -1), close = edge(.75f, 1, .75f, -1);
        const Edge list[2] = {near_first ? close : far, near_first ? far : close};
        d.detect(1, list);
        check(exact(d.time[0], .125f), "The earlier hit wins whatever the order");
        check(exact(d.plane[0].d, .75f), "The plane is the earlier wall's");
    }
    // Equal times (r = 0, both walls through (1, 0)) keep the first.
    for (const bool diagonal_first : {false, true}) {
        auto d = sweep(0);
        const Edge straight = edge(1, 1, 1, -1), diagonal = edge(2, 1, 0, -1);
        const Edge list[2] = {diagonal_first ? diagonal : straight, diagonal_first ? straight : diagonal};
        d.detect(1, list);
        check(exact(d.time[0], .5f), "Both walls are met half way");
        check(diagonal_first ? near(d.plane[0].normal.x, -std::sqrt(.5f)) : exact(d.plane[0].normal.x, -1),
              "A tie keeps the first plane");
    }
}

void detector_record() {
    Detector d;
    d.from[0] = p(0, 0), d.to[0] = p(2, 1), d.radius[0] = half;
    d.from[1] = p(-1, 3), d.to[1] = p(1, -2), d.radius[1] = F::raw(0x3e800000); // .25
    d.from[2] = p(0, 0), d.to[2] = p(2, 0), d.radius[2] = f(9); // beyond count
    d.hint = 0x00030007;
    Box seen{};
    std::int32_t hint = 0;
    d.detect(2, [&](const Box& box, std::int32_t h, std::vector<Edge>& out) {
        seen = box, hint = h;
        out.push_back(edge(1, 1, 1, -1));
    });
    check(d.count == 2, "338D78 stores the count");
    check(hint == 0x00030007, "The hint goes to the query unchanged");
    check(exact(seen.x0, -1.5f) && exact(seen.z0, -2.5f) && exact(seen.x1, 2.5f) && exact(seen.z1, 3.5f),
          "Bounds of the active points grown by the largest active radius");
    check(d.hit[0] && !d.hit[1] && !d.hit[2], "Only active probes are tested");
    const auto plane = d.plane[0];
    Detector start;
    start.from[0] = p(2, -3);
    const auto empty = start.box(0);
    check(exact(empty.x0, 2) && exact(empty.x1, 2) && exact(empty.z0, -3) && exact(empty.z1, -3),
          "With no probes the box is from[0]");
    d.clear();
    check(!d.hit[0] && d.time[0].bits == 0, "338D18 clears hit and time");
    check(d.plane[0].d.bits == plane.d.bits && d.count == 2, "338D18 keeps planes and count");
    d.advance();
    check(exact(d.from[1].x, 1) && exact(d.from[1].z, -2), "338D48 moves every start to its end");
}

void runway_adapter() {
    gt4r::course::Runway road;
    auto vertex = [&](float x, float z, int link) {
        road.wall_vertices.push_back({{x, 0, z}, gt4r::u32(gt4r::u16(gt4r::s16(link)))});
    };
    // A closed square (links 4, 0, 0, −4) and a closed pair (2, −2).
    vertex(0, 0, 4), vertex(10, 0, 0), vertex(10, 10, 0), vertex(0, 10, -4);
    vertex(100, 100, 2), vertex(110, 100, -2);
    road.wall_indices = {3, 0, 4, 1, 2, 4};
    gt4r::course::Runway::Triangle t0, t1;
    t0.flags = (5u << 24) | 0u; // entries 0..4
    t1.flags = (1u << 24) | 5u; // entry 5
    road.triangles = {t0, t1};
    const gt4r::sim::RoadGround ground(road);
    const gt4r::sim::collide::Walls list(road, ground);
    const auto query = walls::runway_edges(list);

    std::vector<Edge> out;
    query({f(-1), f(-1), f(5), f(5)}, 0, out);
    // 3→0 (codes 8 and 0) and 0→1 pass; 4→5, 1→2, 2→3 share a side.
    check(out.size() == 2, "Two listed walls reach the box");
    check(exact(out[0].a.z, 10) && exact(out[0].b.z, 0) && exact(out[0].b.x, 0), "List order, closing link back to 0");
    check(exact(out[1].a.x, 0) && exact(out[1].b.x, 10), "Then the square's first side");
    out.clear();
    query({f(90), f(90), f(120), f(120)}, (1 << 16) | 1, out);
    check(out.size() == 1 && exact(out[0].a.x, 100) && exact(out[0].b.x, 110), "The other triangle's list");
    out.clear();
    query({f(-1), f(-1), f(5), f(5)}, -1, out);
    check(out.empty(), "No road under the box: no walls");

    // A probe from outside the square crossing its first side.
    Detector d;
    d.from[0] = p(5, -5), d.to[0] = p(5, 5), d.radius[0] = half, d.hint = 0;
    d.detect(1, query);
    check(d.hit[0] && near(d.time[0], .45f), "The square's side stops the probe at z = −.5");
    check(near(d.plane[0].normal.z, -1) && near(d.plane[0].d, 0), "The plane is −z, through the side");
    Detector inside;
    inside.from[0] = p(5, 5), inside.to[0] = p(5, -5), inside.radius[0] = half, inside.hint = 0;
    inside.detect(1, query);
    check(!inside.hit[0], "Leaving through the same side is not a hit");
}
} // namespace

int main() {
    try {
        intersection();
        distances();
        crossing_hit();
        one_sided();
        sweep_end_near_wall();
        wall_end_near_sweep();
        earliest_is_kept();
        detector_record();
        runway_adapter();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider walls: all checks passed\n";
    return 0;
}
