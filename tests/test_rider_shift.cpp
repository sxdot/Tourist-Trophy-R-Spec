// Synthetic checks for the seat shift and chest block of the primary riding
// producer (3B0F80, 3B4228..3B5008). They test the decoded arithmetic and control
// flow; they are not a comparison against captured records.
#include "tt/rider_shift.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tt::posture;
using tt::fall::SeatShift;
using tt::fall::SeatShiftInput;
using tt::fall::SeatShiftResult;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, double b, double tolerance = 1e-5) { return std::fabs(a.value() - b) <= tolerance; }

// A seated rider at rest: u = 0, neutral profile values, grips 0.6 m ahead of the seat.
SeatShiftInput rest() {
    SeatShiftInput in;
    in.shift_source = f(0.5f);
    in.hang_limit = tt::fall::profile_length(13, 0);
    in.vertical_scale = tt::fall::profile_length(5, 0);
    in.seat_z = f(-0.1f);
    in.grip_z[0] = f(-0.7f);
    in.grip_z[1] = f(-0.7f);
    in.bike_rotation = identity();
    return in;
}

SeatShiftResult run(SeatShift& s, const SeatShiftInput& in, int ticks) {
    SeatShiftResult r;
    for (int i = 0; i < ticks; ++i) r = tt::fall::seat_shift(s, in);
    return r;
}

void constants() {
    // posture::atan2 stands in for 4A5B78, whose octant constants are 3FC90FDA / 40490FDA.
    check(f(kHalfPi).bits == 0x3fc90fda && f(kPi).bits == 0x40490fda, "atan2 octant constants match 4A5B78");
    check(tt::posture::atan2(f(0), f(0)).bits == 0, "4A5B78 returns 0 at the origin");
    check(near(tt::posture::atan2(f(0.13f), f(0.6f)), std::atan2(0.13, 0.6), 2e-7) &&
              near(tt::posture::atan2(f(-0.13f), f(-0.6f)), std::atan2(-0.13, -0.6), 4e-7),
          "atan2 quadrants");
}

void shift() {
    using tt::fall::shift_from;
    check(shift_from(f(0.5f), false).bits == 0, "F[808] = 0.5 is centred");
    check(shift_from(f(0), false).bits == 0x3f800000, "F[808] = 0 is full right, u = 1");
    check(shift_from(f(1), false).bits == 0xbf800000, "F[808] = 1 is full left, u = -1");
    // The EE's product 1 * 3D4CCCCC loses its last bit, so full shift in mode >= 2 is 3D4CCCCB.
    check(shift_from(f(0), true).bits == 0x3d4ccccb, "mode >= 2 keeps 5%");
    check(tt::fall::weight_request(0x08) == 1 && tt::fall::weight_request(0x18) == 1, "bit 08 wins");
    check(tt::fall::weight_request(0x10) == -1 && tt::fall::weight_request(0x07) == 0, "bit 10, then none");
}

void profile() {
    check(near(tt::fall::profile_length(13, 0), 0.13, 1e-7), "13 cm");
    check(near(tt::fall::profile_length(130, 1), 0.13, 1e-6), "one exponent step divides by ten");
    check(near(tt::fall::profile_length(-6, 0), -0.06, 1e-7), "signed halfword");
}

void band() {
    using tt::fall::dead_band;
    check(dead_band(f(0.03f)).bits == 0 && dead_band(F::raw(0xbd4ccccc)).bits == 0, "inside the band");
    check(dead_band(f(-0.05f)).value() < 0, "host -0.05f (BD4CCCCD) is just outside the chopped band");
    check(dead_band(F::raw(0x3d4ccccc)).bits == 0, "the edge itself is inside (c.le.s)");
    check(near(dead_band(f(0.5f)), 0.45) && near(dead_band(f(-0.5f)), -0.45), "sign kept");
}

void push() {
    using tt::fall::bounce_push;
    // Quarter scale, then x/z below 5.5555553 together and |y| up to 19.6 vanish.
    V3 p = bounce_push({f(16), f(-70), f(8)});
    check(p.x.bits == 0 && p.y.bits == 0 && p.z.bits == 0, "a moderate shove is ignored");
    p = bounce_push({f(40), f(0), f(0)});
    check(near(p.x, 10 - 5.5555553, 1e-5) && p.z.bits == 0, "x/z lose the radius along their direction");
    p = bounce_push({f(0), f(-100), f(0)});
    check(near(p.y, 25 - 19.6, 1e-4), "y is negated (vertical push down) and loses 19.6");
    p = bounce_push({f(0), f(100), f(0)});
    check(near(p.y, -25 + 19.6, 1e-4), "negative y gains 19.6");
}

void at_rest_after_placement() {
    SeatShift s; // placement zeroes everything
    SeatShiftInput in = rest();
    in.reset = true;
    SeatShiftResult r = tt::fall::seat_shift(s, in);
    check(r.seat.x.bits == 0 && r.seat.z.bits == 0 && near(r.seat.y, 0), "no shift at rest");
    check(r.chest_x.bits == 0 && r.chest_y.bits == 0 && r.chest_z.bits == 0, "no chest offset at rest");
    in.reset = false;
    r = run(s, in, 300);
    check(r.seat.x.bits == 0 && near(r.seat.z, 0) && r.chest_x.bits == 0, "stays put");
}

void weight() {
    SeatShift s;
    SeatShiftInput in = rest();
    in.weight_request = 1;
    tt::fall::seat_shift(s, in);
    // acc = 400 * 0.05 = 20, v = 20 / 60, x = v / 60 (the semi-implicit order).
    check(near(s.weight_velocity, 20.0 / 60, 1e-6) && near(s.weight, 20.0 / 3600, 1e-7), "first step");
    run(s, in, 300);
    check(near(s.weight, 0.05, 1e-6) && near(s.fore_aft, 0.05, 1e-6), "settles at 5 cm and moves the seat");
    in.mode_at_least_two = true;
    run(s, in, 300);
    check(near(s.weight, 0.0125, 1e-6), "a quarter in mode >= 2");
    in.seat_zero = false;
    tt::fall::seat_shift(s, in);
    check(s.weight.bits == 0 && s.weight_velocity.bits == 0, "the other seat clears J+278/27C");
}

void lateral_and_fore_aft() {
    SeatShift s;
    SeatShiftInput in = rest();
    in.shift_source = f(0); // u = 1: (1 - 0.05) / 2 = 0.475, capped at 0.13
    const SeatShiftResult r = run(s, in, 600);
    check(near(s.lateral, 0.13, 1e-6) && near(r.seat.x, 0.13, 1e-6), "lateral capped by profile 10");
    check(near(r.seat.y, -0.05, 1e-6), "vertical is -u^2 * profile 0C");
    const double reach = -0.1 + 0.7;
    const double want = (1 - std::cos(std::atan2(0.13, reach))) * reach;
    check(near(r.seat.z, want, 1e-6), "fore/aft keeps the grip distance");
    check(near(r.chest_x, 0, 1e-6), "the follower has caught up");
    check(near(r.chest_y, -0.0125, 1e-6) && near(r.chest_z, 0, 1e-6), "chest drops with |u|");
    in.shift_source = f(1); // u = -1
    const SeatShiftResult l = run(s, in, 600);
    check(near(l.seat.x, -0.13, 1e-6) && near(l.seat.z, want, 1e-6), "symmetric to the left");
}

void follower() {
    SeatShift s;
    SeatShiftInput in = rest();
    in.hang_limit = f(1);
    in.shift_source = f(0);
    // The lateral spring (400/40) outruns the follower (25/10); the gap is held at 0.1.
    SeatShiftResult r;
    double widest = 0;
    for (int i = 0; i < 120; ++i) {
        r = tt::fall::seat_shift(s, in);
        widest = std::max(widest, std::fabs(r.chest_x.value()));
        check(std::fabs(r.chest_x.value()) <= 0.1 + 1e-7, "R+D8 within 10 cm");
    }
    check(widest > 0.099, "the limit is reached when the seat swings fast");
}

void chest_tuck() {
    SeatShift s;
    SeatShiftInput in = rest();
    in.tuck_requested = true;
    SeatShiftResult r = run(s, in, 300);
    check(near(r.chest_y, -0.0125, 1e-6) && near(r.chest_z, -0.0125, 1e-6), "tuck drops and pulls back");
    in.tuck_requested = false;
    in.steep_previous_pitch = true;
    r = run(s, in, 10);
    check(near(r.chest_z, -0.0125, 1e-4), "a steep old pitch counts as the tuck");
    in.steep_previous_pitch = false;
    r = run(s, in, 300);
    check(near(r.chest_y, 0, 1e-6) && near(r.chest_z, 0, 1e-6) && r.abs_shift.bits == 0, "back to neutral");
}

void bounce() {
    SeatShift s;
    SeatShiftInput in = rest();
    in.acceleration = {f(0), f(-200), f(0)}; // a hard landing
    in.reset = true;
    tt::fall::seat_shift(s, in);
    check(s.bounce.y.bits == 0 && s.bounce_velocity.y.bits == 0, "J+10 skips the bounce spring");
    in.reset = false;
    SeatShiftResult r = tt::fall::seat_shift(s, in);
    check(s.bounce_velocity.y.value() > 0 && s.bounce.y.value() > 0, "the push raises the bounce");
    in.acceleration = {};
    r = run(s, in, 20);
    check(std::fabs(r.bounce_local.y.value()) <= 0.025 + 1e-9, "vertical bounce in the seat is limited to 2.5 cm");
    check(near(r.seat.y, r.bounce_local.y.value(), 1e-7), "added to R+D0");

    // Over the 0.1 limit: an impact (J+298 != 0) keeps the velocity, otherwise it stops.
    SeatShift a, b;
    a.bounce.x = b.bounce.x = f(0.2f);
    a.bounce_velocity.x = b.bounce_velocity.x = f(1);
    SeatShiftInput hit = rest();
    hit.impact = f(10);
    tt::fall::seat_shift(a, hit);
    check(a.bounce.x.bits == F::raw(0x3dcccccc).bits && a.bounce_velocity.x.value() > 0, "impact: position only");
    tt::fall::seat_shift(b, rest());
    check(b.bounce.x.bits == F::raw(0x3dcccccc).bits && b.bounce_velocity.x.bits == 0, "no impact: stop");
}

void bike_axes() {
    // frame+20 is the conjugate of the bike rotation: world x seen from a bike turned
    // 90 degrees about y lies along the bike's z axis.
    SeatShift s;
    s.bounce = {f(0.04f), f(0), f(0)};
    SeatShiftInput in = rest();
    in.reset = true; // keep the bounce as set
    in.bike_rotation = about_y(f(kHalfPi));
    const SeatShiftResult r = tt::fall::seat_shift(s, in);
    check(std::fabs(r.bounce_local.x.value()) < 1e-6 && std::fabs(r.bounce_local.z.value() - 0.04) < 1e-6,
          "rotated into bike axes");
    check(near(r.seat.z, r.bounce_local.z.value(), 1e-7), "lands on R+D4");
    s.bounce = {f(0.09f), f(0.09f), f(0)};
    in.bike_rotation = identity();
    const SeatShiftResult c = tt::fall::seat_shift(s, in);
    check(c.bounce_local.x.bits == 0x3d4ccccc && c.bounce_local.y.bits == 0x3ccccccc, "limits 5 cm and 2.5 cm");
}

void flags() {
    using tt::fall::stance_flags;
    check(stance_flags(2, f(0.95f), 0).a3c && !stance_flags(1, f(0.95f), 0).a3c, "stage at least 2");
    check(!stance_flags(3, f(0.9f), 0).a3c, "R+0C must exceed 0.9 (3F666666)");
    check(stance_flags(0, f(0), 4).a40 && stance_flags(0, f(0), 14).a40 && !stance_flags(0, f(0), 5).a40, "4 or 14");
}
} // namespace

int main() {
    try {
        constants();
        shift();
        profile();
        band();
        push();
        at_rest_after_placement();
        weight();
        lateral_and_fore_aft();
        follower();
        chest_tuck();
        bounce();
        bike_axes();
        flags();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider shift: ok\n";
    return 0;
}
