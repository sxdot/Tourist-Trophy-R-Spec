#include "game/online_race.h"
#include "game/race_ui.h"
#include "game/standings.h"
#include "app/online_race_ui.h"
#include "base/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>

namespace tt::game {
namespace {
using gt3r::Color;
using gt3r::UiRect;
using Phase = online::Race::Phase;
constexpr std::array<const char*,4> kOptions{"Resume", "Camera", "Gearbox", "Retire to lobby"};

std::string clock_text(u32 ms) {
    if (!ms || ms == timing::no_time) return "–";
    char out[32];
    std::snprintf(out, sizeof(out), "%u:%02u.%03u", ms / 60000, ms / 1000 % 60, ms % 1000);
    return out;
}
} // namespace

OnlineRide::OnlineRide(const Ride& ride, race::Session& world, int hold, Instruments& hud)
    : session(gt3r::net::online(), *ride.online, world, hold),
      manual(ride.online->seats.at(ride.online->local).bike.choice.manual), world_(world), ride_(ride), hud_(hud) {}

void OnlineRide::action(int row, int direction, int& camera, int views) {
    switch (row) {
    case 0: menu_ = false; break;
    case 1: camera = (camera + direction + views) % views; break;
    case 2: manual = !manual; break;
    case 3:
        retire_.ask("Retire from the race?", gt3r::net::online().is_host() ?
            "This ends the race for everyone and returns all riders to the lobby." :
            "You will return to the lobby. The race will continue.", "Retire");
        break;
    }
}

void OnlineRide::update(App& app, double dt, int& camera, int views) {
    using Kind = gt3r::MenuAction::Kind;
    session.poll();
    if (session.phase() == Phase::Over) return;
    messages_.tick(dt);
    for (int i = 0; i < session.round().humans; ++i) {
        const auto& row = session.result(i);
        const auto& name = session.round().seats[i].name;
        if (row.out && !previous_[i].out) messages_.post(name + " left the race", "out" + std::to_string(i));
        if (row.time && !previous_[i].time) messages_.post(name + " finished  " + clock_text(row.time), "finish" + std::to_string(i));
        if (row.ghost != previous_[i].ghost && !row.out)
            messages_.post(name + (row.ghost ? " is ghosted" : " is back in contact"), "ghost" + std::to_string(i));
        previous_[i] = row;
    }
    const auto& m = app.menu();
    if (session.results()) {
        menu_ = false;
        hud_.resume();
        if (!results_shown_) return;
        // Let every remaining rider finish or run out the finishing window.
        if (!session.finished() && gt3r::net::online().is_host()) return;
        if (m.pressed(PadButton::Cross) || m.pressed(PadButton::Triangle)) return session.leave();
        for (const auto& a : app.pointer())
            if (a.kind == Kind::Click && back_.contains(a.x, a.y)) return session.leave();
        return;
    }
    if (retire_.active()) {
        if (retire_.update(m, app.pointer())) session.leave();
        return;
    }
    if (hud_.paused()) {
        // The disc pause movie is a local overlay only. Like GT4's
        // online battle, Select opens the additional online controls.
        bool settings = m.pressed(PadButton::Select);
        for (const auto& a : app.pointer())
            if (a.kind == Kind::Click && settings_.contains(a.x, a.y)) settings = true;
        if (settings) return hud_.resume();
        const auto op = hud_.update_pause(app, dt);
        if (op.empty()) return;
        hud_.resume();
        if (op == "exit") action(3, 1, camera, views);
        else menu_ = false;
        return;
    }
    if (m.pressed(PadButton::Start)) {
        menu_ = !menu_;
        hits_.clear();
        row_ = 0;
        if (menu_) {
            try { hud_.open_pause(app, ride_); }
            catch (const std::exception& e) { LOG_WARN("Online pause display: %s", e.what()); }
        }
        if (std::getenv("TTR_TRACE_ONLINE")) LOG_INFO("TT online menu=%d tick=%u", int(menu_), session.confirmed());
        return;
    }
    if (!menu_) return;
    for (const auto& a : app.pointer()) {
        if (a.kind == Kind::Back) { menu_ = false; return; }
        if (a.kind != Kind::Hover && a.kind != Kind::Click) continue;
        if (const auto* hit = hits_.at(a.x, a.y)) {
            row_ = hit->id;
            if (a.kind == Kind::Click) return action(row_, 1, camera, views);
        }
    }
    row_ = (row_ + m.vertical() + int(kOptions.size())) % int(kOptions.size());
    if (m.pressed(PadButton::Circle) || m.pressed(PadButton::Triangle)) menu_ = false;
    else if (m.pressed(PadButton::Cross)) action(row_, 1, camera, views);
    else if (const int h = m.horizontal(); h && (row_ == 1 || row_ == 2)) action(row_, h, camera, views);
}

std::vector<size_t> OnlineRide::order() const {
    std::vector<size_t> rows(session.round().seats.size());
    std::iota(rows.begin(), rows.end(), 0);
    std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) { return session.result(a).place < session.result(b).place; });
    return rows;
}

void OnlineRide::draw(Ui& ui, const gt3r::render::Mat4& view, const gt3r::render::Mat4& proj, SDL_FRect window) {
    if (session.phase() != Phase::Riding || session.results()) return;
    std::vector<gt3r::OnlineRaceCar> bikes;
    std::vector<gt3r::OnlineRaceLabel> labels;
    const auto& grid = session.round();
    for (int i = 0; i < int(grid.seats.size()); ++i) {
        const auto& r = session.result(i);
        bikes.push_back({grid.seats[i].name, grid.seats.size() <= 6 ? char('A' + grid.seats[i].place) : char(0), i == grid.local, r.out, r.time != 0, r.ghost, r.ghost ? "slow link" : ""});
        const auto& b = world_.field.bikes[i].state;
        labels.push_back(gt3r::online_race_label(i, {b.get(0x7f0), b.get(0x7f4) + 1.9f, b.get(0x7f8)}, view, proj, window));
    }
    gt3r::draw_online_names(ui, bikes, std::move(labels));
    gt3r::draw_online_list(ui, bikes, order(), ui.width() - 8, 122);
}

void OnlineRide::results(Ui& ui, const std::string& course) {
    const auto& p = ui.palette();
    const auto& round = session.round();
    const auto rows = order();
    const bool waiting = !session.finished() && gt3r::net::online().is_host();
    if (rows.size() > 8) {
        std::vector<Standing> list;
        for (int i : rows) {
            const auto& r = session.result(i);
            list.push_back({r.place, round.seats[i].name, r.out ? "Retired" : r.time ? clock_text(r.time) :
                            session.finished() ? "DNF" : "Lap " + std::to_string(r.laps + 1), i == round.local});
        }
        const int left = session.seconds_left();
        back_ = draw_standings(ui, "Race results", course, list, left ? "Waiting for riders   " + std::to_string(left) + " s" : "",
                               waiting ? "" : ui.touch() ? "Back to lobby" : "{Cross} Back to lobby");
        results_shown_ = true;
        return;
    }
    const float pitch = ui.touch() ? 40 : 30;
    const float w = std::min(ui.safe().w - 16, 540.0f), h = 120 + pitch * float(rows.size());
    const float x = ui.safe().x + (ui.safe().w - w) / 2, y = ui.safe().y + (ui.safe().h - h) / 2;
    ui.fill(0, 0, ui.width(), ui.height(), Color{0,0,0,150});
    ui.fill(x, y, w, h, p.paper);
    ui.gradient({x, y, w, 42}, p.chrome, p.panel);
    ui.label({x + 10, y, w * .47f, 42}, "Race results", 20, p.ink, 0, gt3r::FontFace::Title);
    ui.label({x + w * .48f, y, w * .52f - 10, 42}, course, 15, p.ink, 1);
    auto line = [&](float top, float height, Color color, const std::string& name, const std::string& best, const std::string& time) {
        ui.label({x + 10, top, w * .48f - 12, height}, name, 15, color);
        ui.label({x + w * .48f, top, w * .24f, height}, best, 15, color, 1);
        ui.label({x + w * .72f, top, w * .28f - 10, height}, time, 15, color, 1);
    };
    ui.fill(x, y + 42, w, 24, p.dark);
    line(y + 42, 24, p.ink, "Rider", "Best lap", "Time");
    float at = y + 66;
    for (int i : rows) {
        const auto& r = session.result(i);
        const bool ours = i == round.local;
        if (ours) ui.gradient({x, at, w, pitch}, p.select, p.select_end);
        const auto time = r.out ? "Retired" : r.time ? clock_text(r.time) :
                          session.finished() ? "DNF" : "Lap " + std::to_string(r.laps + 1);
        line(at, pitch, ours ? p.ink : p.text, std::to_string(r.place) + "    " + round.seats[i].name, clock_text(r.best), time);
        at += pitch;
    }
    ui.fill(x, at, w, 54, p.dark);
    if (const int left = session.seconds_left())
        ui.label({x + 10, at, waiting ? w - 20 : w - 178, 54}, "Waiting for riders   " + std::to_string(left) + " s", 14, p.ink);
    if (!waiting) {
        back_ = {x + w - 166, at + 6, 160, 42};
        gt3r::menu_button(ui, back_, ui.touch() ? "Back to lobby" : "{Cross} Back to lobby", true, true);
    }
    results_shown_ = true;
}

void OnlineRide::overlay(Ui& ui, const std::string& camera, const std::string& course) {
    if (session.results()) return results(ui, course);
    const auto& p = ui.palette();
    if (menu_) {
        if (hud_.paused()) {
            hud_.draw_pause();
            const auto safe = ui.safe();
            settings_ = {safe.right() - 178, safe.bottom() - 50, 170, 42};
            gt3r::menu_button(ui, settings_, ui.touch() ? "Race options" : "{Select} Race options", false, true);
            const UiRect info{safe.x + 8, settings_.y, std::min(safe.w - 198, 210.f), settings_.h};
            ui.fill(info.x, info.y, info.w, info.h, Color{0,0,0,165});
            ui.label(info, "Online race in progress", 15, p.ink, .5f);
            return;
        }
        const float pitch = ui.touch() ? 46 : 30;
        const float w = std::min(ui.safe().w - 16, 380.0f), h = 44 + pitch * float(kOptions.size());
        const float x = ui.safe().x + (ui.safe().w - w) / 2, y = ui.safe().y + (ui.safe().h - h) / 2;
        ui.fill(0, 0, ui.width(), ui.height(), Color{0,0,0,126});
        ui.fill(x, y, w, h, p.paper);
        ui.gradient({x, y, w, 44}, p.chrome, p.panel);
        ui.label({x + 12, y, w - 24, 44}, "Online race in progress", 19, p.ink, 0, gt3r::FontFace::Title);
        hits_.clear();
        for (int i = 0; i < int(kOptions.size()); ++i) {
            const UiRect box{x, y + 44 + float(i) * pitch, w, pitch};
            const std::string value = i == 1 ? camera : i == 2 ? manual ? "Manual" : "Automatic" : "";
            gt3r::menu_row(ui, box, kOptions[i], value, i == row_, true);
            hits_.add(box, i);
        }
        ui.fill(x, y + h, w, 25, p.dark);
        ui.label({x + 10, y + h, w - 20, 25}, "The race continues with your controls released.", 13, p.ink, .5f);
        retire_.draw(ui);
        return;
    }
    float y = 80;
    auto line = [&](const std::string& text, float opacity = 1) {
        const float w = std::ceil(Ui::text_width(text)) + 16, x = std::floor((ui.width() - w) / 2);
        ui.fill(x, y, w, 18, Color{0,0,0,u8(170 * opacity)});
        ui.text(x + 8, y + 5, text, Color{255,255,255,u8(255 * opacity)});
        y += 20;
    };
    if (session.phase() == Phase::Loading) line("Waiting for the other riders...");
    else if (session.phase() == Phase::Countdown) line("Get ready!");
    else if (session.seconds_left()) line("Finish in " + std::to_string(session.seconds_left()) + " s");
    for (const auto& item : messages_.lines()) line(item.text, item.opacity);
}
} // namespace tt::game
