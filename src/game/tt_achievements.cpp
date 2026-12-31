#include "game/tt_achievements.h"

#include "gt4r/disc/disc.h"
#include "gt4r/menu/game.h"
#include "tt/race_session.h"
#include "tt/ride_log.h"

#include <algorithm>
#include <array>

namespace tt::game {
namespace {
using gt3r::ra::Memory;
using gt3r::u32;
using gt3r::u8;
using gt4r::sim::Equipment;

// Pointer roots and offsets from the Tourist Trophy code notes (24612).
// The licence section starts eight records later on the European disc.
struct Layout { u32 id, aux, race, profile, licenses; };
constexpr Layout us{0x5dcf80, 0x579774, 0x5846b4, 0x5857dc, 0xb528};
constexpr Layout eu{0x5e0d80, 0x57cde4, 0x57fd34, 0x5818d4, 0xb548};
constexpr u32 quick = 0x1000000, info = 0x1010000, field = 0x1020000, entries = 0x1020100;
constexpr u32 event = 0x1020200, player = 0x1020300, device = 0x1020400, controls = 0x1020500;
constexpr u32 view = 0x1020800, finish = 0x1020b00, bikes = 0x1030000, display = 0x1040000;
constexpr u32 hud = 0x1050000, simulation = 0x1060000, profile = 0x1100000;

// The three equipment sheets have a different stride in TT's profile and
// in the host garage. Only the selected sheet follows the live bike.
constexpr u32 garage = profile + 0xaaf0, sheet_size = 0x190;
constexpr u32 lap_times = 0x30, bike_id = 0xfd8;

void career(Memory& m, const tour::Events& events, const gt4r::menu::GameState& g,
            const Equipment* equipped = nullptr) {
    m.text(profile + 0x44, g.race.race, 64);
    m.word(profile + 0x177c, u32(g.option_int("strict_judgment")));
    m.wide(profile + 0x2bf0, gt3r::u64(g.aspec_distance));
    const auto* riding = g.riding_car >= 0 && size_t(g.riding_car) < g.garage.size() ? &g.garage[size_t(g.riding_car)] : nullptr;
    const auto* record = riding && riding->record ? &*riding->record : nullptr;
    const int active = record ? record->active_sheet() : 0;
    m.word(garage, record ? record->u32at(0) : 0xffffffff);
    m.byte(garage + 0x18, riding ? u8(riding->paint) : 0);
    m.byte(profile + 0xafc0, u8(active));
    for (int i = 0; i < 3; ++i) {
        for (auto slot : {Equipment::FrontTire, Equipment::RearTire}) {
            u32 part = 0xffffffff;
            if (equipped && i == active) part = gt4r::db::part_row_id(equipped->part(slot));
            else if (record) part = record->u32at(i * gt4r::menu::CarRecord::kSheet + slot);
            m.word(garage + sheet_size * u32(i) + slot, part);
        }
    }
    const auto& layout = events.release.region == "uk" ? eu : us;
    for (u32 i = 0; i < events.licenses.size(); ++i) {
        const size_t unit = events.event(events.licenses[i]).unit;
        if (unit < g.race_units.size()) m.word(profile + layout.licenses + 4 * i, g.race_units[unit]);
    }
    m.byte(profile + 0x207f8, g.suspended != 0);
    m.word(profile + 0x2088c, g.today);
}

void standby(Memory& m) {
    m.word(info + 0x60, 0);
    m.word(info + 0x70, 0);
    m.word(info + 0x84, 0);
    m.word(info + 0x88, u32(-2));
    m.word(info + 0x8c, gt4r::menu::kNoTime);
    m.word(info + 0xdc, 1);
    m.byte(info + 0x96c, 0);
    // The quick page is visible to the evaluator before the first grid.
    for (u32 offset = 0x3ac; offset <= 0x3bc; offset += 4) m.word(quick + offset, 0);
    m.word(quick + 0x4b0, 0xffffffff);
    m.word(finish, 0);
    for (u32 i = 0; i < 4; ++i) m.word(entries + i * 4, 0);
}

u32 sequence(const RidePlan& r) {
    if (r.photo) return 9;
    switch (r.mode) {
    case Mode::Championship: return r.championship ? 3 : 2;
    case Mode::Free: return 5;
    case Mode::Practice: return 6;
    case Mode::License: return 7;
    case Mode::Challenge: return 10;
    case Mode::Single:
    case Mode::Duel: return 11;
    case Mode::TimeTrial: return 12;
    case Mode::Battle: return 13;
    }
    return 0;
}

const gt4r::db::RaceEvent* event_row(const RidePlan& r, const tour::Events& book, std::string_view bike) {
    if (book.contains(r.event)) return &book.event(r.event).data;
    if (r.photo) return &book.photo_drive;
    if (r.mode == Mode::TimeTrial) return &book.time_trial;
    if (r.mode == Mode::Free) return &book.free_run;
    if (r.mode == Mode::Practice || r.split()) {
        const std::string code = r.qualifying_pool.empty() ? "tt_arc_sample_2" : r.qualifying_pool;
        return book.contains(code) ? &book.event(code).data : nullptr;
    }
    const auto* row = book.arcade(std::string(bike));
    return row ? &row->data : nullptr;
}
} // namespace

gt3r::ra::Client::Init tt_achievements(const gt4r::DiscInfo& disc) {
    if (disc.serial != "SCUS_975.02" && disc.serial != "SCES_533.72") return {};
    return [pal = disc.serial == "SCES_533.72"](Memory& m) {
        for (const auto& l : {us, eu}) {
            m.text(l.id, "", 16);
            m.word(l.aux, 0);
            m.word(l.race, 0);
            m.word(l.profile, 0);
        }
        const auto& l = pal ? eu : us;
        m.text(l.id, pal ? "SCES-53372" : "SCUS-97502", 16);
        m.word(l.aux, quick);
        m.word(l.race, info);
        m.word(l.profile, profile);
        m.word(field + 8, entries);
        m.word(display + 0x58, player);
        m.word(player + 0x30, device);
        m.word(device, controls);
        m.word(controls + 0x1c4, 0); // the foreground ride, never a replay
        m.word(display + 0x1d4, view);
        m.word(display + 0xe4dc, finish);
        m.word(display + 0xe4e0, hud);
        m.word(hud + 0x10, simulation);
        m.word(profile + 0x1da8, 1);
        for (u32 i = 0; i < 40; ++i) m.word(profile + l.licenses + 4 * i, 0xfff0);
        standby(m);
    };
}

void tt_menu(Memory& m, const tour::Events& events, const gt4r::menu::GameState& g, std::string_view project) {
    standby(m);
    career(m, events, g);
    m.word(profile + 0x1da8, 1);
    m.text(profile + 0x1e1c, project, 32);
}

void tt_grid(Memory& m, const tour::Events& events, const gt4r::menu::GameState& g,
             const RidePlan& r, std::string_view bike, int laps, const Equipment* equipped) {
    standby(m);
    career(m, events, g, r.from_garage() ? equipped : nullptr);
    // Conditions can index riders directly, independently of the entry
    // pointers. A solo ride must not inherit a previous opponent's state.
    static constexpr std::array<u8, 0x90c> empty{};
    for (u32 i = 0; i < 4; ++i) m.write(simulation + 0x6a24 + i * 0x4540, empty);
    // The grid is a separate evaluator frame before the first timed lap.
    // Publish an unscored lap here so abandoning a primed attempt cannot
    // carry its clean-lap progress to another bike, tune or course.
    m.word(info + 0x84, display);
    m.word(view + 0x184, 0xffffffff);
    m.word(hud + 0x1370, 0);
    m.word(hud + 0x1624, 0);
    m.word(simulation + 0x23960, 0);
    m.byte(simulation + 0x6ef7, 1);
    m.word(profile + 0x1da8, sequence(r));
    m.text(profile + 0x1e1c, "", 32);
    m.word(profile + 0x177c, r.strict_judgment);
    m.word(quick + 0x3ac, u32(r.arcade.weight));
    m.word(quick + 0x3b0, u32(r.arcade.power));
    // An untouched top-speed slider keeps the bike's stock gearing.
    m.word(quick + 0x3b4, equipped && r.quick_tune() ? equipped->b(Equipment::GearSlider) : u32(r.arcade.speed));
    m.word(quick + 0x3b8, u32(r.arcade.front));
    m.word(quick + 0x3bc, u32(r.arcade.rear));
    m.word(quick + 0x3c0, r.manual);
    m.word(quick + 0x3c8, u32(r.gear.form.type));
    m.text(quick + 0x3cc, r.event.empty() ? g.race.race : r.event, 64);
    m.text(quick + 0x40c, r.track, 64);
    const auto* row = event_row(r, events, bike);
    const auto track = events.course_ids.find(r.track);
    m.word(info, u32(laps));
    m.word(info + 0x60, field);
    m.word(info + 0x70, event);
    m.word(event + 0xa0, row ? row->id : 0xffffffff);
    m.word(event + 0xa8, track == events.course_ids.end() ? 0xffffffff : track->second);
}

void tt_entry(Memory& m, size_t i, u32 bike, int paint) {
    if (i >= 4) return;
    const u32 p = bikes + 0x2000 * u32(i);
    m.word(entries + u32(i) * 4, p);
    m.word(p + bike_id, bike);
    m.byte(p + 0xff0, u8(paint));
    m.word(p + 0x2c, 0);
    m.word(p + lap_times, gt4r::menu::kNoTime);
    m.word(p + 0x12a4, gt4r::menu::kNoTime);
}

void tt_race(Memory& m, const race::Session& s, int camera) {
    if (s.entries.empty() || s.rules.playback) return;
    m.word(info + 0x84, display);
    m.word(info + 0x88, u32(s.judge_code()));
    m.word(info + 0x8c, s.judge_time());
    m.word(info + 0xdc, 0);
    m.word(view + 0x184, u32(camera));
    m.word(finish, s.done);
    m.word(hud + 0x1370, u32(s.entries[0].place));
    m.word(hud + 0x1624, s.lap_time(0));
    m.word(simulation + 0x23960, s.clock.race);
    for (u32 i = 0; i < 4 && i < s.entries.size() && i < s.field.bikes.size(); ++i) {
        const auto& e = s.entries[i];
        const u32 p = bikes + i * 0x2000;
        // TT reads both the last-lap field and the time indexed by the
        // completed lap count. Keep the array inside its entry on long runs.
        constexpr int last_slot = (bike_id - lap_times) / 4 - 1;
        const u32 index = u32(std::clamp(e.laps, 0, last_slot));
        const u32 last = e.last ? e.last : gt4r::menu::kNoTime;
        m.word(p + 0x2c, index);
        if (index) m.word(p + lap_times + 4 * index, last);
        m.word(p + 0x12a4, last);
        // Fields begins at the bike's +0x104, in the original byte order.
        // Includes the wheel contacts, lap validity, lean, falls and recovery.
        const u32 state = simulation + 0x6a24 + i * 0x4540;
        const auto& bytes = s.field.bikes[i].state.bytes;
        m.write(state, bytes);
        // Revisited also rejects the lap after the host's manual rejoin.
        if (e.manual_reset && !bytes[0x4d3]) m.byte(state + 0x4d3, 1);
    }
}

void tt_result(Memory& m, const tour::Events& events, const gt4r::menu::GameState& g,
               const tour::Award& award) {
    career(m, events, g);
    // The win tests look for a zero-to-positive edge at classification.
    // Use the career's verdict, including retirement and disqualification.
    m.byte(info + 0x96c, award.win);
    // The quick page's SeriesRank is zero based and stays -1 until the final round.
    m.word(quick + 0x4b0, u32(award.overall - 1));
}

} // namespace tt::game
