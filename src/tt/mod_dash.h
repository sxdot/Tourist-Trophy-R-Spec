#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A mod bike's [dash] section (docs/DASH_MODS.md): the needles, digits, bar and shift
// light of a body of its own, by the names of their objects in the .glb.
namespace tt::mods {
struct Dash {
    // The needle's own objects have these names. The others are named by the section.
    static constexpr std::string_view kTach = "tach_needle", kSpeed = "speed_needle";

    struct Needle {
        std::array<float, 3> pivot{}, axis{}; // in the .glb's coordinates, the axis out of the dial
        std::vector<std::pair<float, float>> points; // reading and degrees from the modeled pose. Empty: no needle
        bool bars = false;
        // Counterclockwise as seen from the axis' end. Held at the first and last point.
        float degrees(float reading) const;
    };
    Needle tach, speed;

    enum class Units { Kmh, Mph, Player } units = Units::Kmh;
    // A number's places from left to right, and its picture of 11 cells: 0 to 9, then N.
    struct Digits {
        std::vector<std::string> places;
        std::string picture;
        bool bars = false;
    };
    Digits speed_digits, rpm_digits, gear_digit;
    bool leading_zeros = false;

    std::vector<std::string> bar; // from the first segment to light to the last
    float bar_from = 0, bar_to = 0;
    bool bar_bars = false;

    std::string shift;
    float shift_rpm = 0;
    bool shift_blink = false, shift_bars = false;

    // What the bike is doing. `kmh` is a whole number as the race display has it.
    struct Reading {
        int rpm = 0, kmh = 0, mph = 0;
        int gear = 0;            // 0: neutral
        float speed = 0;         // m/s, for the needle
        bool player_mph = false; // the player's units
        int picture = 0;         // counts 60ths, for the blinking light
        bool miles(Units u) const { return u == Units::Mph || (u == Units::Player && player_mph); }
    };
    float tach_degrees(const Reading& r) const { return tach.degrees(float(r.rpm)); }
    float speed_degrees(const Reading&) const;

    // Every lit object is built once, each digit in each of its places. A drawing
    // picks these numbers. Those on the bars are drawn apart from the chassis'.
    static constexpr int kCells = 11, kNeutral = 10;
    static constexpr int digit(size_t place, int cell) { return int(place) * kCells + cell; }
    size_t places() const { return speed_digits.places.size() + rpm_digits.places.size() + gear_digit.places.size(); }
    int segment(size_t i) const { return digit(places(), 0) + int(i); }
    int light() const { return segment(bar.size()); }
    struct Shown {
        std::vector<std::uint16_t> chassis, bars;
    };
    void show(const Reading&, Shown&) const;

    // Every object the section names, in lower case.
    std::vector<std::string> objects() const;
    bool lit() const { return places() || !bar.empty() || !shift.empty(); }
};

using DashText = std::map<std::string, std::string>;
bool dash_key(std::string_view key);
// The section's keys and their text. `max_rpm`: the bike's own, if its file gives it.
// None, with what is wrong in `error`, for a bad section.
std::optional<Dash> read_dash(const DashText&, std::optional<float> max_rpm, std::string* error);
} // namespace tt::mods
