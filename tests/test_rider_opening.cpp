// Synthetic checks for the fitted knee opening of the primary riding producer
// (3B0F80, reset-only block 3B31D4..3B36B4). They test the decoded arithmetic and
// control flow against an independent double-precision model; they are not a
// comparison against captured records.
#include "tt/rider_knee.h"
#include "tt/rider_opening.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace tt::posture;
using tt::fall::OpeningInput;
using tt::fall::OpeningResult;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, double b, double tolerance = 1e-6) { return std::fabs(a.value() - b) <= tolerance; }

struct D3 {
    double x, y, z;
};
D3 d3(V3 v) { return {v.x.value(), v.y.value(), v.z.value()}; }
D3 sub(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
D3 add(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
D3 scale(D3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dotd(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
D3 crossd(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double lend(D3 a) { return std::sqrt(dotd(a, a)); }

// The block's geometry in doubles: the expected opening and knee.
struct Model {
    D3 hip, knee;
    double opening;
};
Model model(const OpeningInput& in) {
    Model m;
    m.hip = sub(d3(in.seat), d3(in.hip_joint));
    const D3 d = sub(d3(in.peg), m.hip);
    const double c = lend(d), a = in.thigh.value(), b = in.shank.value();
    const D3 u = scale(d, 1 / c);
    const double angle = std::acos((a * a + c * c - b * b) / (2 * a * c)); // between thigh and hip->peg
    const D3 k = scale(crossd(u, {0, 0, -1}), 1 / lend(crossd(u, {0, 0, -1})));
    // Rodrigues: rotate u about k by angle.
    const D3 r = add(add(scale(u, std::cos(angle)), scale(crossd(k, u), std::sin(angle))),
                     scale(k, dotd(k, u) * (1 - std::cos(angle))));
    m.knee = add(scale(r, a), m.hip);
    const double reach = std::hypot(m.hip.x - m.knee.x, m.hip.z - m.knee.z);
    const auto bounded = [](double t) { return t > 1 ? 0.0 : t < -1 ? std::numbers::pi : std::acos(t); };
    const double peg = bounded((in.peg.x.value() + 0.05 - m.hip.x) / reach);
    const double knee = bounded((m.knee.x - m.hip.x) / reach);
    m.opening = std::min(std::max(peg - knee, 0.0), std::numbers::pi / 2) / (std::numbers::pi / 2);
    return m;
}

OpeningInput leg(float peg_x) {
    OpeningInput in;
    in.hip_joint = {f(-0.1f), f(0.1f), f(0)};
    in.thigh = f(0.45f);
    in.shank = f(0.45f);
    in.seat = {f(0), f(0), f(0)};
    in.peg = {f(peg_x), f(-0.6f), f(-0.2f)};
    return in;
}

void helpers() {
    using tt::fall::bounded_acos;
    check(bounded_acos(f(0), f(1), f(2)).bits == 0, "3AD8E0: +0 above 1");
    check(bounded_acos(f(0), f(1), f(-2)).bits == 0x40490fda, "3AD8E0: pi below -1");
    check(bounded_acos(f(1), f(2), f(1)).bits == 0x3fc90fda, "3AD8E0: (c - a) / b = 0 gives 3FC90FDA");
    check(near(bounded_acos(f(0.25f), f(0.5f), f(0.5f)), std::acos(0.5), 2e-7), "3AD8E0: acos of (c - a) / b");
    const F one = bounded_acos(f(0), f(1), f(1));
    check(one.bits == 0x34000000, "3AD8E0: t = 1 is not clipped and stays 2^-23 above zero");

    using tt::fall::leg_triangle;
    const auto t = leg_triangle(f(3), f(4), f(5));
    check(t.formed && !t.undefined, "3E7410: 3-4-5 forms");
    check(near(t.angle[0], std::numbers::pi / 2, 2e-7), "out[0] lies between a and b");
    check(near(t.angle[1], std::asin(0.6), 2e-7), "out[1] lies between b and c");
    check(near(t.angle[2], std::asin(0.8), 4e-7), "out[2] = (pi - out[0]) - out[1]");
    check(!leg_triangle(f(1), f(1), f(2.5f)).formed, "a + b < c fails");
    check(!leg_triangle(f(3), f(1), f(1)).formed, "b + c < a fails");
    check(!leg_triangle(f(-1), f(1), f(1)).formed, "a negative side fails");
    check(leg_triangle(f(1), f(1), f(2)).formed, "a + b == c still forms");
    // a = b, c = 0: the second 3E73A0 sees b*c = 0 and leaves sp+0 = out[0].
    const auto flat = leg_triangle(f(1), f(1), f(0));
    check(flat.formed && !flat.undefined && flat.angle[1].bits == flat.angle[0].bits, "b*c = 0 repeats out[0]");
    check(leg_triangle(f(0), f(1), f(1)).undefined, "a*b = 0 leaves out[0] unwritten in the program");

    using tt::fall::peg_point;
    const V3 g{f(-0.18f), f(0.3f), f(0.25f)};
    const V3 zero = peg_point(g, true, false);
    check(zero.x.bits == g.x.bits && zero.y.bits == (g.y + F::raw(0x3cf5c28f)).bits && zero.z.bits == g.z.bits,
          "seat zero: y + 0.03");
    const V3 other = peg_point(g, false, true);
    check(other.x.bits == g.x.bits && other.y.bits == ((g.y + F::raw(0x3e0f5c28)) + F::raw(0x3cf5c28f)).bits &&
              other.z.bits == (g.z + F::raw(0x3e75c28f)).bits,
          "other seat: (y + 0.14) + 0.03, z + 0.24");
    check(peg_point({f(0), F::raw(0x80000000), f(0)}, true, true).y.bits ==
              (F{} + F::raw(0x3cf5c28f)).bits,
          "option record adds 4171B8 = +0 first");

    Skeleton s{};
    s[kPelvis].left = {f(-0.09f), f(0.02f), f(0.01f)};
    s[kPelvis].right = {f(0.09f), f(0.02f), f(0.01f)};
    s[kLThigh].len = f(0.41f);
    s[kRThigh].len = f(0.5f);
    s[kLShank].len = f(0.43f);
    s[kRShank].len = f(0.5f);
    const OpeningInput in = tt::fall::opening_input(s, {f(0), f(1), f(0)}, {f(-0.2f), f(0.3f), f(-0.1f)});
    check(in.hip_joint.x.bits == s[kPelvis].left.x.bits && in.thigh.bits == f(0.41f).bits &&
              in.shank.bits == f(0.43f).bits,
          "S+50 / S+70 / S+110 are the left hip joint, thigh and shank");
}

void fitted(float peg_x, bool positive) {
    const OpeningInput in = leg(peg_x);
    const OpeningResult r = tt::fall::knee_opening(in);
    const Model m = model(in);
    check(r.triangle.formed && r.hip_angle.bits == r.triangle.angle[2].bits, "reachable peg uses out[2]");
    check(near(r.hip.x, m.hip.x) && near(r.hip.y, m.hip.y) && near(r.hip.z, m.hip.z), "hip = seat - S+50");
    check(near(r.knee.x, m.knee.x, 2e-6) && near(r.knee.y, m.knee.y, 2e-6) && near(r.knee.z, m.knee.z, 2e-6),
          "knee from the hip angle about direction x (0, 0, -1)");
    const D3 knee = d3(r.knee);
    check(std::fabs(lend(sub(knee, d3(r.hip))) - 0.45) < 2e-6 && std::fabs(lend(sub(d3(in.peg), knee)) - 0.45) < 2e-6,
          "the knee closes the triangle");
    check(r.knee.z < r.hip.z, "the knee bends toward -z");
    check(near(r.opening, m.opening, 2e-6), "opening matches the double model");
    if (positive) {
        check(m.opening > 0.05 && m.opening < 0.95, "scenario is inside the limits");
    } else {
        check(m.opening == 0 && r.opening.bits == 0, "a negative difference clamps to +0");
    }
}

void unreachable() {
    OpeningInput in = leg(-0.1f);
    in.peg = {f(-0.1f), f(-1.5f), f(-0.2f)};
    const OpeningResult r = tt::fall::knee_opening(in);
    check(!r.triangle.formed, "peg beyond thigh + shank");
    check(r.hip_angle.bits == r.direction.z.bits, "3E7410 leaves sp+5A8 = direction.z as the angle");
    check(!(r.opening < F{}) && !(F::raw(0x3f800000) < r.opening), "opening stays in [0, 1]");
}

void reset_copy() {
    // 3B3670..3B36B0: J+1E4 then R+98 = R+9C = J+1E4.
    const OpeningResult r = tt::fall::knee_opening(leg(-0.1f));
    tt::fall::KneeSpread spread;
    tt::fall::snap_knees(spread, r.opening);
    check(spread.spread[0].bits == r.opening.bits && spread.spread[1].bits == r.opening.bits,
          "both knee spreads take J+1E4");
}
} // namespace

int main() {
    try {
        helpers();
        fitted(-0.1f, true);
        fitted(0.2f, false);
        unreachable();
        reset_copy();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider opening: ok\n";
    return 0;
}
