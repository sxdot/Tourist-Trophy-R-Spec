// Synthetic checks for the seated rider gaze point of the primary riding producer
// (3B0F80, 3BA280..3BAAE0). They test the decoded arithmetic and control flow;
// they are not a comparison against captured records.
#include "tt/rider_gaze.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace tt::posture;
using tt::fall::GazeBike;
using tt::fall::GazeSource;
using tt::fall::RiderGaze;
using tt::fall::RiderGazeInput;
using tt::fall::RiderGazeResult;

constexpr double kDeg = 3.14159265358979323846 / 180;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool near(F a, double b, double tolerance = 1e-5) { return std::fabs(a.value() - b) <= tolerance; }

// A seated rider on a level bike with a racing-line point straight ahead.
RiderGazeInput ahead() {
    RiderGazeInput in;
    in.gesture_seen = 1;
    in.line_found = true;
    in.line_point = {f(0), f(0), f(-20)};
    in.line_azimuth = f(0);
    in.to_bike = identity();
    return in;
}

RiderGaze riding() {
    RiderGaze s;
    s.gesture = 1;
    return s;
}

void cone() {
    using tt::fall::front_cone;
    V3 out{f(7), f(7), f(7)};
    check(!front_cone({f(0), f(3), f(0)}, out) && out.x.bits == 0x40e00000, "no horizontal part: refused, out kept");
    check(!front_cone({f(0.1f), f(0), f(1)}, out) && out.x.bits == 0x40e00000, "behind: refused, out kept");
    check(front_cone({f(0.3f), f(0.4f), f(-2)}, out) && out.x.bits == f(0.3f).bits && out.y.bits == f(0.4f).bits &&
              out.z.bits == f(-2).bits,
          "within 60 deg of -Z: copied");
    // Straight to the side: turned onto the 60 deg edge, length and y kept.
    check(front_cone({f(2), f(0.5f), f(0)}, out), "side accepted");
    check(near(out.x, 2 * std::sin(60 * kDeg), 2e-6) && near(out.z, -2 * std::cos(60 * kDeg), 2e-6) &&
              out.y.bits == f(0.5f).bits,
          "+x side lands on (sin 60, -cos 60)");
    check(front_cone({f(-2), f(0), f(0)}, out), "other side accepted");
    check(near(out.x, -2 * std::sin(60 * kDeg), 2e-6) && near(out.z, -2 * std::cos(60 * kDeg), 2e-6), "-x side mirrored");
    // Exactly on the -0.5 edge is not below it, so it is turned by a near-zero angle.
    check(front_cone({f(0.8660254f), f(0), f(-0.5f)}, out) && near(out.z, -0.5, 1e-6), "edge itself");
}

void mode() {
    using tt::fall::look_mode;
    RiderGazeInput in = ahead();
    F settle = f(1), last = f(0.3f);
    check(look_mode(0, settle, last, in) == 1 && settle.bits == f(1).bits && last.bits == f(0.3f).bits,
          "gesture 0 forces the steering look and keeps J+260/J+264");
    in.options.steer_only = 1;
    check(look_mode(1, settle, last, in) == 1 && settle.bits == f(1).bits, "O+324 == 1 forces it too");
    in.options.steer_only = 2;
    // Steering small: J+260 counts, racing line straight ahead restarts it.
    in.steer = f(0.01f);
    check(look_mode(1, settle, last, in) == 0 && settle.bits == 0 && last.bits == 0, "|azimuth| < 5 deg restarts");
    in.line_azimuth = f(0.5f);
    last = f(0.5f);
    int ticks = 0;
    while (look_mode(5, settle, last, in) == 0) check(++ticks < 200, "racing line while settling");
    // 1/60 is chopped (3C888888), so 120 steps stay just under 2 and the 121st switches.
    check(ticks == 120 && near(settle, 121.0 / 60, 1e-4) && f(2) <= settle && last.bits == f(0.5f).bits,
          "after O+148 = 2 s the steering look");
    // Crossing from one side to the other restarts the timer.
    in.line_azimuth = f(-0.5f);
    check(look_mode(1, settle, last, in) == 0 && settle.bits == 0 && last.bits == f(-0.5f).bits, "crossed left");
    settle = f(3);
    in.line_azimuth = f(0.5f);
    check(look_mode(1, settle, last, in) == 0 && settle.bits == 0, "crossed right");
    // Steering beyond 2.5 deg clears the timer before the test.
    settle = f(3);
    in.steer = f(0.05f);
    check(look_mode(1, settle, last, in) == 0 && settle.bits == 0, "steering clears J+260");
    // Without a racing-line point the steering look is used and J+264 is kept.
    in.line_found = false;
    in.steer = f(0);
    settle = f(1);
    last = f(0.2f);
    check(look_mode(1, settle, last, in) == 1 && last.bits == f(0.2f).bits && settle.bits != f(1).bits,
          "no point: mode 1, J+260 still counts");
}

void azimuth() {
    using tt::fall::look_azimuth;
    RiderGazeInput in = ahead();
    GazeSource src{};
    in.steer = f(1);
    check(look_azimuth(1, 1, in, &src).bits == 0x3edf66f1 && src == GazeSource::Steer, "steering clamped to 25 deg");
    in.steer = f(-0.2f);
    check(look_azimuth(1, 1, in).bits == f(-0.2f).bits, "inside the clamp");
    check(near(look_azimuth(1, 0, in), -0.02, 1e-7), "gesture 0 keeps a tenth");
    // max.s(-0.2, -0) then min.s(-0, +0): a zero whose sign follows ee_float's tie rule.
    check(look_azimuth(2, 1, in, &src).value() == 0 && src == GazeSource::Steer, "mode 2 clamps to zero");
    check(look_azimuth(3, 1, in, &src).bits == 0 && src == GazeSource::None, "other modes leave 0");
    // Mode 0: straight ahead is 0, a point 30 deg left is +30 deg (atan2(-x, -z)).
    check(look_azimuth(0, 1, in, &src).value() == 0 && src == GazeSource::Line, "racing line ahead (atan2(-0, 20))");
    in.line_point = {f(-1), f(0.3f), f(-1.7320508f)};
    check(near(look_azimuth(0, 1, in), 30 * kDeg, 2e-6), "racing line to the left");
    // Beyond 60 deg the cone turns it onto the edge; behind it falls back to steering.
    in.line_point = {f(3), f(0), f(0.5f)};
    check(near(look_azimuth(0, 1, in), -60 * kDeg, 2e-6), "racing line held at 60 deg");
    in.line_point = {f(0), f(0), f(5)};
    check(look_azimuth(0, 1, in, &src).bits == f(-0.2f).bits && src == GazeSource::Steer, "behind: steering look");
    in.line_point = {f(0), f(0), f(0)};
    check(look_azimuth(0, 1, in, &src).bits == f(-0.2f).bits && src == GazeSource::Steer, "zero point: steering");
    in.line_point = {f(0), f(0), f(-5)};
    in.line_found = false;
    check(look_azimuth(0, 1, in, &src).bits == f(-0.2f).bits && src == GazeSource::Steer, "sp+A00 == 0: steering");
}

void pieces() {
    using tt::fall::pitch_scaled;
    check(near(pitch_scaled(f(1), f(0)), 0.6, 1e-7), "ordinary pitch keeps 0.6 (3F199999)");
    // As with 1 * 3D4CCCCC in rider_shift, the EE product 1 * 3F199999 may lose its last bit.
    check((pitch_scaled(f(1), f(0)).bits | 1) == 0x3f199999, "the constant, to the last bit");
    check(near(pitch_scaled(f(1), f(-1)), 0.1, 1e-7), "below -50 deg keeps a tenth");
    check(near(pitch_scaled(f(1), F::raw(0xbf5f66f1)), 0.6, 1e-7), "-50 deg itself is not below");
    const V3 v = tt::fall::look_vector(f(0));
    check(v.x.bits == 0x80000000 && v.y.bits == 0xc0000000 && v.z.bits == 0xc1200000, "(-0, -2, -10) straight ahead");
    const V3 w = tt::fall::look_vector(f(0.5f));
    check(near(w.x, -10 * std::sin(0.5), 1e-5) && near(w.z, -10 * std::cos(0.5), 1e-5), "azimuth turns toward -x");
    // q = turned_x(about_z(-roll), -10 deg): first the roll about Z, then -10 deg about X.
    const double roll = 0.3;
    const Quat q = tt::fall::look_turn(f(float(roll)));
    const double r = -roll, t = -10 * kDeg;
    const double x1 = 0 * std::cos(r) - (-2) * std::sin(r), y1 = 0 * std::sin(r) + (-2) * std::cos(r), z1 = -10;
    const double y2 = y1 * std::cos(t) - z1 * std::sin(t), z2 = y1 * std::sin(t) + z1 * std::cos(t);
    const V3 p = rotate(q, {f(0), f(-2), f(-10)});
    check(near(p.x, x1, 2e-5) && near(p.y, y2, 2e-5) && near(p.z, z2, 2e-5), "roll about Z, then -10 deg about X");
}

void gestures() {
    using tt::fall::rider_gaze;
    RiderGazeInput in = ahead();
    RiderGaze s = riding();
    s.settle = f(1);
    s.velocity = {f(1), f(2), f(3)};

    // 2, 10, 11 become 1 and look straight ahead.
    for (int g : {2, 10, 11}) {
        s.gesture = g;
        in.gesture_seen = g;
        const RiderGazeResult r = rider_gaze(s, in);
        check(r.state.gesture == 1 && r.reset && r.azimuth.bits == 0 && r.source == GazeSource::None, "2/10/11 -> 1");
        check(r.state.velocity.x.bits != f(1).bits && r.state.settle.bits == f(1).bits, "reset clears velocities only");
    }
    // 3/12/13 and 4/14 by J+18; J+260 cleared even for other sides.
    for (int g : {3, 12, 13, 4, 14}) {
        s.gesture = g;
        in.gesture_seen = g;
        const bool wide = g == 4 || g == 14;
        in.side = 0;
        RiderGazeResult r = rider_gaze(s, in);
        check(r.state.settle.bits == 0 && !r.reset && r.source == GazeSource::Fixed, "fixed look");
        check(near(r.azimuth, (wide ? 90 : 60) * kDeg * 0.6, 2e-6), "side 0 positive");
        in.side = 1;
        r = rider_gaze(s, in);
        check(near(r.azimuth, -(wide ? 90 : 60) * kDeg * 0.6, 2e-6), "side 1 negative");
        in.side = 2;
        r = rider_gaze(s, in);
        check(r.azimuth.bits == 0 && r.state.settle.bits == 0 && r.source == GazeSource::None, "other sides stay 0");
    }
    in.side = 0;
    for (int g : {8, 9, 15, -1}) {
        s.gesture = g;
        in.gesture_seen = g;
        const RiderGazeResult r = rider_gaze(s, in);
        check(r.azimuth.bits == 0 && r.state.gesture == g && r.state.settle.bits == f(1).bits, "8, 9 and out of table");
    }
    // Steep pitch keeps a tenth of a fixed look.
    s.gesture = 4;
    in.gesture_seen = 4;
    in.pitch = f(-1);
    check(near(rider_gaze(s, in).azimuth, 90 * kDeg * 0.1, 2e-6), "steep pitch");
    in.pitch = f(0);
    // Gesture 0 looks by steering at a tenth: 0.2 * 0.1 * 0.6.
    s.gesture = 0;
    in.gesture_seen = 0;
    in.steer = f(0.2f);
    check(near(rider_gaze(s, in).azimuth, 0.2 * 0.1 * 0.6, 1e-7), "gesture 0");
}

void other_bike() {
    using tt::fall::rider_gaze;
    RiderGazeInput in = ahead();
    in.gesture_seen = 6;
    in.target_id = 3;
    in.position = {f(100), f(5), f(-40)};
    RiderGaze s = riding();
    s.gesture = 6;
    std::vector<GazeBike> bikes = {{0, {f(0), f(0), f(0)}}, {3, {f(100), f(5), f(-50)}}, {3, {f(200), f(5), f(-40)}}};
    in.bikes = bikes;
    RiderGazeResult r = rider_gaze(s, in);
    check(r.source == GazeSource::Bike && std::fabs(r.azimuth.value()) < 1e-6, "first matching bike straight ahead");
    bikes[1].point = {f(110), f(5), f(-40)};
    r = rider_gaze(s, in);
    check(near(r.azimuth, -25 * kDeg * 0.6, 2e-6), "+x side: -25 deg after the clamp");
    bikes[1].point = {f(99), f(5), f(-50)};
    r = rider_gaze(s, in);
    check(near(r.azimuth, std::atan2(1.0, 10.0) * 0.6, 2e-6), "small angle to the left is positive");
    // The bike frame turns the offset: a quarter turn about Y puts +x ahead.
    in.to_bike = about_y(f(1.5707963f));
    bikes[1].point = {f(110), f(5), f(-40)};
    r = rider_gaze(s, in);
    check(std::fabs(r.azimuth.value()) < 2e-6, "offset taken into bike axes");
    in.to_bike = identity();
    bikes[1].point = {f(100.05f), f(5), f(-40.05f)};
    r = rider_gaze(s, in);
    check(r.source == GazeSource::BikeNear && r.azimuth.bits == 0, "within 0.1 m: 0");
    in.target_id = 259;
    r = rider_gaze(s, in);
    check(r.source == GazeSource::None && r.azimuth.bits == 0, "the id is a byte");
    in.bikes = {};
    check(rider_gaze(s, in).source == GazeSource::None, "no slots");
}

void follower() {
    using tt::fall::rider_gaze;
    RiderGazeInput in = ahead();
    RiderGaze s = riding();
    const RiderGazeResult r = rider_gaze(s, in);
    // One semi-implicit step from rest: v = 400 g dt, x = v dt.
    const F dt = in.step;
    const F vx = (((F{} + ((r.state.target.y - F{}) * f(400))) - (F{} * f(40))) * dt);
    check(r.state.velocity.y.bits == vx.bits && r.state.point.y.bits == (F{} + (vx * dt)).bits, "first step");
    check(near(r.state.target.y, -2 * std::cos(10 * kDeg) - 10 * std::sin(10 * kDeg), 2e-5), "target below eye");
    RiderGaze t = r.state;
    for (int i = 0; i < 600; ++i) t = rider_gaze(t, in).state;
    check(near(t.point.x, t.target.x.value(), 1e-4) && near(t.point.y, t.target.y.value(), 1e-4) &&
              near(t.point.z, t.target.z.value(), 1e-4),
          "R+C0 settles on J+13C");
    // A gesture change since 3B9BF0 zeroes the velocities before the step.
    t.velocity = {f(5), f(5), f(5)};
    in.gesture_seen = 0;
    const RiderGazeResult u = rider_gaze(t, in);
    RiderGaze z = t;
    z.velocity = {};
    in.gesture_seen = 1;
    const RiderGazeResult v = rider_gaze(z, in);
    check(u.reset && !v.reset && u.state.point.x.bits == v.state.point.x.bits &&
              u.state.velocity.z.bits == v.state.velocity.z.bits,
          "reset is the same as starting from rest");
}
} // namespace

int main() {
    try {
        cone();
        mode();
        azimuth();
        pieces();
        gestures();
        other_bike();
        follower();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "rider gaze: ok\n";
    return 0;
}
