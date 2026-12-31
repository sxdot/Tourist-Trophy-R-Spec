#include "tt/mod_dash.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <sstream>

namespace tt::mods {
namespace {
constexpr std::string_view kKeys[] = {
    "parent", "tach_pivot", "tach_axis", "tach_sweep_deg", "tach_max", "tach_points", "tach_parent",
    "speed_pivot", "speed_axis", "speed_sweep_deg", "speed_max", "speed_points", "speed_parent", "speed_units",
    "digits", "speed_digits", "rpm_digits", "gear_digit", "leading_zeros",
    "speed_digits_picture", "rpm_digits_picture", "gear_digits_picture", "rpm_parent", "gear_parent",
    "tach_bar", "tach_bar_range", "bar_parent", "shift_light", "shift_rpm", "shift_blink", "shift_parent"};

struct Bad {
    std::string why;
};
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
std::vector<std::string> split(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string word; in >> word;) out.push_back(std::move(word));
    return out;
}
float number(const std::string& key, const std::string& word) {
    char* end = nullptr;
    const float x = std::strtof(word.c_str(), &end);
    if (word.empty() || *end || !std::isfinite(x)) throw Bad{key + ": bad number '" + word + "'"};
    return x;
}

struct Reader {
    const DashText& text;
    const std::string* find(const std::string& key) const {
        const auto it = text.find(key);
        return it == text.end() ? nullptr : &it->second;
    }
    bool has(const std::string& key) const { return find(key) != nullptr; }
    std::vector<float> numbers(const std::string& key, size_t count) const {
        std::vector<float> out;
        for (const auto& word : split(*find(key))) out.push_back(number(key, word));
        if (out.size() != count) throw Bad{key + " takes " + std::to_string(count) + (count == 1 ? " number" : " numbers")};
        return out;
    }
    bool yes(const std::string& key) const {
        const auto* v = find(key);
        if (!v) return false;
        const auto word = lower(*v);
        if (word == "yes") return true;
        if (word == "no") return false;
        throw Bad{key + ": yes or no, not '" + *v + "'"};
    }
    bool bars(const std::string& key, bool otherwise = false) const {
        const auto* v = find(key);
        if (!v) return otherwise;
        const auto word = lower(*v);
        if (word == "bars") return true;
        if (word == "chassis") return false;
        throw Bad{key + ": chassis or bars, not '" + *v + "'"};
    }
    std::vector<std::string> names(const std::string& key, size_t most) const {
        const auto* v = find(key);
        if (!v) return {};
        auto out = split(lower(*v));
        if (out.empty() || out.size() > most) throw Bad{key + " takes 1 to " + std::to_string(most) + " object names"};
        return out;
    }
    std::array<float, 3> point(const std::string& key) const {
        const auto v = numbers(key, 3);
        return {v[0], v[1], v[2]};
    }

    Dash::Needle needle(const std::string& name, std::optional<float> top, bool bars_too) const {
        Dash::Needle n;
        const auto key = [&](const char* s) { return name + s; };
        const bool any = has(key("_pivot")) || has(key("_axis")) || has(key("_sweep_deg")) || has(key("_points")) || has(key("_max"));
        if (!any) return n;
        for (const auto* need : {"_pivot", "_axis"})
            if (!has(key(need))) throw Bad{key(need) + " is needed for the needle"};
        n.pivot = point(key("_pivot"));
        n.axis = point(key("_axis"));
        for (const float x : n.pivot)
            if (std::fabs(x) > 10) throw Bad{key("_pivot") + " is in meters"};
        const float length = std::hypot(n.axis[0], n.axis[1], n.axis[2]);
        if (!(length > 1e-4f)) throw Bad{key("_axis") + " has no direction"};
        for (float& x : n.axis) x /= length;
        n.bars = bars_too;
        if (const auto* list = find(key("_points"))) {
            if (has(key("_sweep_deg")) || has(key("_max"))) throw Bad{"give " + key("_points") + ", or " + key("_sweep_deg") + " and " + key("_max") + ", not both"};
            for (const auto& word : split(*list)) {
                const auto colon = word.find(':');
                if (colon == std::string::npos) throw Bad{key("_points") + ": reading:degrees, not '" + word + "'"};
                n.points.push_back({number(key("_points"), word.substr(0, colon)), number(key("_points"), word.substr(colon + 1))});
            }
            if (n.points.size() < 2 || n.points.size() > 32) throw Bad{key("_points") + " takes 2 to 32 points"};
            for (size_t i = 1; i < n.points.size(); ++i)
                if (n.points[i].first <= n.points[i - 1].first) throw Bad{key("_points") + ": the readings must rise"};
            return n;
        }
        if (!has(key("_sweep_deg"))) throw Bad{"the needle needs " + key("_sweep_deg") + " or " + key("_points")};
        if (has(key("_max"))) top = numbers(key("_max"), 1)[0];
        if (!top) throw Bad{key("_max") + " is needed: the last number on the dial"};
        if (!(*top > 0)) throw Bad{key("_max") + " must be over 0"};
        n.points = {{0, 0}, {*top, numbers(key("_sweep_deg"), 1)[0]}};
        return n;
    }
    Dash::Digits digits(const std::string& key, const std::string& picture, size_t most, bool bars_too) const {
        Dash::Digits d;
        d.places = names(key, most);
        d.bars = bars_too;
        if (d.places.empty()) return d;
        if (const auto* own = find(picture)) d.picture = *own;
        else if (const auto* all = find("digits")) d.picture = *all;
        if (d.picture.empty()) throw Bad{key + " needs a picture: digits = pictures/digits.png"};
        return d;
    }
};
} // namespace

bool dash_key(std::string_view key) { return std::find(std::begin(kKeys), std::end(kKeys), key) != std::end(kKeys); }

std::optional<Dash> read_dash(const DashText& text, std::optional<float> max_rpm, std::string* error) try {
    const Reader in{text};
    Dash d;
    const bool bars = in.bars("parent");
    if (const auto* units = in.find("speed_units")) {
        const auto word = lower(*units);
        if (word == "kmh" || word == "km/h") d.units = Dash::Units::Kmh;
        else if (word == "mph") d.units = Dash::Units::Mph;
        else if (word == "player") d.units = Dash::Units::Player;
        else throw Bad{"speed_units: kmh, mph or player, not '" + *units + "'"};
    }
    const bool speed_bars = in.bars("speed_parent", bars);
    d.tach = in.needle("tach", max_rpm, in.bars("tach_parent", bars));
    d.speed = in.needle("speed", std::nullopt, speed_bars);
    d.speed_digits = in.digits("speed_digits", "speed_digits_picture", 3, speed_bars);
    d.rpm_digits = in.digits("rpm_digits", "rpm_digits_picture", 5, in.bars("rpm_parent", bars));
    d.gear_digit = in.digits("gear_digit", "gear_digits_picture", 1, in.bars("gear_parent", bars));
    d.leading_zeros = in.yes("leading_zeros");
    d.bar = in.names("tach_bar", 64);
    d.bar_bars = in.bars("bar_parent", bars);
    if (!d.bar.empty()) {
        if (in.has("tach_bar_range")) {
            const auto range = in.numbers("tach_bar_range", 2);
            d.bar_from = range[0], d.bar_to = range[1];
        } else if (max_rpm) d.bar_to = *max_rpm;
        else throw Bad{"tach_bar needs tach_bar_range"};
        if (d.bar_from < 0 || d.bar_to <= d.bar_from) throw Bad{"tach_bar_range: the first segment's rpm, then a higher one"};
    }
    if (const auto light = in.names("shift_light", 1); !light.empty()) {
        d.shift = light.front();
        if (!in.has("shift_rpm")) throw Bad{"shift_light needs shift_rpm"};
        d.shift_rpm = in.numbers("shift_rpm", 1)[0];
    }
    d.shift_blink = in.yes("shift_blink");
    d.shift_bars = in.bars("shift_parent", bars);

    std::set<std::string> seen;
    for (const auto& name : d.objects()) {
        for (const auto* part : {"chassis", "bars", "fork", "swingarm", "front_wheel", "rear_wheel", "shadow"})
            if (name == part) throw Bad{"'" + name + "' is a part of the bike. Give the dash an object of its own"};
        if (!seen.insert(name).second) throw Bad{"'" + name + "' is named twice"};
    }
    return d;
} catch (const Bad& bad) {
    if (error) *error = "[dash] " + bad.why;
    return std::nullopt;
}

float Dash::Needle::degrees(float reading) const {
    if (points.empty()) return 0;
    if (reading <= points.front().first) return points.front().second;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto [x0, y0] = points[i - 1];
        const auto [x1, y1] = points[i];
        if (reading < x1) return y0 + (y1 - y0) * (reading - x0) / (x1 - x0);
    }
    return points.back().second;
}

float Dash::speed_degrees(const Reading& r) const {
    return speed.degrees(std::fabs(r.speed) * (r.miles(units) ? 2.2369363f : 3.6f));
}

void Dash::show(const Reading& r, Shown& out) const {
    out.chassis.clear(), out.bars.clear();
    size_t place = 0;
    const auto put = [&](bool on_bars, int id) { (on_bars ? out.bars : out.chassis).push_back(std::uint16_t(id)); };
    const auto write = [&](const Digits& d, int value) {
        const size_t n = d.places.size();
        int top = 1;
        for (size_t i = 0; i < n; ++i) top *= 10;
        value = std::clamp(value, 0, top - 1);
        for (size_t i = 0; i < n; ++i) {
            top /= 10;
            // The last place always shows, so standing still reads 0.
            if (leading_zeros || value >= top || i + 1 == n) put(d.bars, digit(place + i, value / top % 10));
        }
        place += n;
    };
    write(speed_digits, r.miles(units) ? r.mph : r.kmh);
    write(rpm_digits, r.rpm);
    if (!gear_digit.places.empty()) put(gear_digit.bars, digit(place, r.gear > 0 ? std::min(r.gear, 9) : kNeutral));
    for (size_t i = 0; i < bar.size(); ++i) {
        const float at = bar.size() == 1 ? bar_from : bar_from + (bar_to - bar_from) * float(i) / float(bar.size() - 1);
        // A range from 0 leaves the bar dark with the engine off.
        if (r.rpm > 0 && float(r.rpm) >= at) put(bar_bars, segment(i));
    }
    if (!shift.empty() && float(r.rpm) >= shift_rpm && (!shift_blink || r.picture / 6 % 2 == 0)) put(shift_bars, light());
}

std::vector<std::string> Dash::objects() const {
    std::vector<std::string> out;
    if (!tach.points.empty()) out.emplace_back(kTach);
    if (!speed.points.empty()) out.emplace_back(kSpeed);
    for (const auto* list : {&speed_digits.places, &rpm_digits.places, &gear_digit.places, &bar}) out.insert(out.end(), list->begin(), list->end());
    if (!shift.empty()) out.push_back(shift);
    return out;
}
} // namespace tt::mods
