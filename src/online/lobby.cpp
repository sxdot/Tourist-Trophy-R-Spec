#include "online/lobby.h"
#include "gt4r/net/identity.h"
#include "gt4r/save/codec.h"
#include "tt/storage.h"
#include "gt4r_version.h"
#include <algorithm>
#include <cmath>

namespace tt::online {
using gt3r::FormatError;
namespace {
constexpr u8 kFormat = 2;

// Stock specs and course data differ even between the two NTSC discs.
// All five European languages share one race database. The /4 suffix
// keeps lobbies of up to 32 bikes out of the lists of copies that end at six.
struct DiscGroup {
    const char* key;
    const char* version;
    const char* code;
    const char* region;
    net::OnlineDisc disc() const {
        return {std::string("ttr-") + code + "-" + version + "/4", std::string(region) + " " + version};
    }
};
constexpr DiscGroup groups[] = {
    {"SCUS-97502", "1.00", "us", "US"},
    {"SCES-53372", "1.00", "eu", "Europe"},
    {"SCPS-15105", "1.02", "jp", "Japan"},
};

void check(bool ok, const char* why) {
    if (!ok) throw FormatError(why);
}

Bytes descriptor(const BuiltBike& entry, u32 vote) {
    const auto& b = entry.choice;
    net::Writer w;
    w.u8_(kFormat);
    w.str(b.model);
    w.u8_(u8(b.paint));
    w.u8_(u8(b.manual | b.active << 1 | b.garage << 2));
    w.u8_(u8(b.control));
    w.u8_(u8(b.steering));
    w.str(tour::storage::setup(b.tune));
    w.u32_(entry.digest);
    w.u32_(vote);
    return std::move(w.data);
}
} // namespace

net::OnlineDisc online_disc(const gt4r::DiscInfo& info) {
    for (const auto& g : groups)
        if (info.verified && info.key == g.key && info.version == g.version) return g.disc();
    throw FormatError("Unsupported Tourist Trophy disc for Online battle");
}

std::string Lobby::refusal_text(const std::string& reason) const {
    // Match the engine's own refusal, without parsing the host's message.
    for (const auto& group : groups) {
        const auto host = group.disc();
        if (host.id != disc_.id && reason == net::disc_mismatch(host, disc_))
            return "This lobby requires " + host.name + ". Your disc is " + disc_.name + ".";
    }
    return gt4r::net::refusal_text(reason, false);
}

int Round::slot(u8 id) const {
    for (size_t i = 0; i < seats.size(); ++i)
        if (seats[i].id == id) return int(i);
    return -1;
}

void Round::prepare(tt::race::Rules& r) const {
    r.online = true;
    r.players = humans;
    r.laps = rules.laps;
    r.standing = true;
    r.strict_judgment = rules.strict;
    r.active_steering = 0;
    r.battle(0, rules.boost, rules.wear);
    r.places.clear();
    for (size_t i = 0; i < seats.size(); ++i) {
        r.places.push_back(seats[i].place);
        if (seats[i].bike.choice.active) r.active_steering |= 1u << i;
        r.online_steering.at(i) = seats[i].bike.choice.steering;
        if (int(i) >= humans) {
            // TT's signed automatic-rider grip allowance. The middle
            // setting keeps Battle physics; Single Player uses +20.
            constexpr std::array grip{-10, 0, 20};
            r.online_cpu_grip.at(i) = grip.at(rules.cpu.at(i - humans).skill);
        }
    }
}

void Round::prepare(tt::motion::Start& start, size_t i) const {
    const auto& b = seats.at(i).bike.choice;
    start.manual = b.manual;
    start.separate = b.control == 2;
    start.auto_tuck = b.control == 0;
}

std::string Rules::problem(const BuiltBike& b) const {
    if (category == 1 && b.racing) return "Street bikes only";
    if (category == 2 && !b.racing) return "Racing bikes only";
    if (!garage && b.choice.garage) return "Garage bikes are off";
    if (power && gt3r::ee::to_int(gt3r::ee::F(b.ps)) > power) return "Over the " + std::to_string(power) + " PS limit";
    auto sheet = b.choice.tune;
    sheet.front_tire = sheet.rear_tire = 0;
    if (!tuning && sheet != tour::Tune{}) return "Stock settings only";
    if (!(tires & (1u << b.front)) || !(tires & (1u << b.rear))) return "Tire compound not allowed";
    return {};
}

Lobby::Lobby(net::Session& session, gt4r::db::SpecDb& db, const game::Catalog& catalog, const gt4r::DiscInfo& info)
    : session_(session), db_(db), catalog_(catalog), disc_(online_disc(info)) {
    const auto version = net::parse_game_version(GT4R_VERSION).value();
    session_.set_game_version(version);
    session_.set_game_tag(net::GameTag{"ttr", version});
    session_.set_disc(disc_);
    session_.set_player_limit(kPlayers);
}

BuiltBike Lobby::build(const BikeChoice& b) const {
    const auto& bike = catalog_.bikes.at(catalog_.bike(b.model));
    check(bike.model == b.model && b.paint >= 0 && b.paint < int(bike.paints), "Unknown bike or paint");
    check(!catalog_.events.bikes.at(bike.label).mod, "Mod bikes cannot be ridden online");
    check(b.control >= 0 && b.control <= 2 && b.steering >= 0 && b.steering <= 2, "Unknown riding controls");
    const auto stock = stock_bike(db_, bike.label);
    const auto parts = tour::part_choices(db_, stock);
    const auto& t = b.tune;
    for (const auto& part : parts) {
        const int cat = t.*part.setting - 1;
        check(cat < 0 || std::ranges::find(part.categories, cat) != part.categories.end(), "Part unavailable for this bike");
    }
    auto eq = tour::apply(db_, stock, t);
    if (t != tour::Tune{}) {
        check(tour::changes(db_, stock, eq) == t, "Invalid bike setup");
        const auto range = garage_gear_range(db_, eq);
        for (int i = 0; i < int(t.ratios.size()); ++i) {
            int ratio = t.ratios[i];
            check(!ratio || (i < range[4] && ratio >= range.at(9 + i*2) && ratio <= range.at(10 + i*2)),
                  "Invalid gear ratio");
        }
    }
    eq.set_b(0x18, u8(b.paint));
    eq.set_b(NumberPlate, 0xff);
    const auto spec = bike_spec(db_, eq);
    const float power = gt4r::sim::spec_figures(spec).ps;
    const int front = t.front_tire ? t.front_tire - 1 : parts[0].stock;
    const int rear = t.rear_tire ? t.rear_tire - 1 : parts[1].stock;
    check(front >= 0 && front < 5 && rear >= 0 && rear < 5 && std::isfinite(power), "Invalid bike specification");
    return {b, eq, power, bike.racing, front, rear, gt4r::save::crc32(spec.bytes)};
}

void Lobby::select(const BikeChoice& b) {
    auto built = build(b);
    if (session_.joined() && !session_.is_host()) session_.set_ready(false);
    session_.set_car(b.model, u8(b.paint));
    session_.set_car_info(descriptor(built, 0));
}

void Lobby::validate(const Rules& r) const {
    check(std::ranges::any_of(catalog_.circuits, [&](auto i) { return catalog_.tracks[i].label == r.course; }),
          "This course is unavailable");
    check(r.laps >= 1 && r.laps <= 99 && r.boost >= 0 && r.boost <= 2 && r.wear >= 0 && r.wear <= 2 &&
          r.category >= 0 && r.category <= 2 && r.tires && r.tires <= 31 && r.power >= 0 && r.power <= 500 &&
          r.ghost_ms <= 1000 && r.hud_overlays <= net::HudPolicy::Full, "Invalid race rules");
    check(r.cpu.size() <= kRiders - 2 && r.before >= 0 && r.before <= int(r.cpu.size()), "Invalid CPU grid");
    for (const auto& opp : r.cpu)
        check(opp.skill >= 0 && opp.skill <= 2 && !opp.bike.garage && opp.bike.tune == tour::Tune{}, "Invalid CPU bike");
}

void Lobby::publish(const Rules& r, bool new_round, std::optional<net::CourseMod> course, gt3r::gb::Source source) {
    check(session_.is_host() && session_.in_lobby(), "Only the host can change this race");
    validate(r);
    check(r.cpu.size() + session_.players().size() <= kRiders, "Grid full");
    const auto& old = session_.settings();
    if (!course) source = {};
    if (!new_round && revision_ && r == rules_ && old.tt_revision == revision_ &&
        old.course_mod == course && old.tt_course_source == source) return;
    std::vector<Bytes> computers;
    net::Settings s;
    s.course = r.course;
    s.laps = r.laps;
    s.ghost_ping_ms = r.ghost_ms;
    s.hud_overlays = r.hud_overlays;
    s.allow_mods = false;
    s.stock_only = !r.garage;
    s.stock_settings = !r.tuning;
    s.tires = r.tires;
    s.max_ps = u16(r.power);
    s.category = u8(r.category);
    s.tire_wear = r.wear != 0;
    s.cpu_place = u8(r.before);
    for (const auto& opp : r.cpu) {
        computers.push_back(descriptor(build(opp.bike), 0));
        auto& car = s.cpu.emplace_back();
        car.paint = u8(opp.bike.paint);
        car.skill = u8(opp.skill);
    }
    session_.cancel_start();
    for (size_t i = 0; i < computers.size(); ++i) session_.set_cpu_car_info(int(i), computers[i]);
    s.course_mod = std::move(course);
    s.tt_course_source = source;
    s.tt_revision = ++revision_;
    s.tt_boost = u8(r.boost);
    s.tt_wear = u8(r.wear);
    s.tt_strict = r.strict;
    session_.set_settings(s);
    rules_ = r;
    error_.clear();
}

const Lobby::Record& Lobby::record(u8 id) const {
    auto& result = records_[id];
    const auto* data = session_.car_info(id);
    if (!data || data->empty()) {
        result = {};
        result.error = "Waiting for bike details";
    } else if (result.wire != *data) {
        result = {};
        result.wire = *data;
        try {
            net::Reader r(*data);
            check(r.u8_() == kFormat, "Incompatible bike data");
            BikeChoice b;
            b.model = r.str();
            b.paint = r.u8_();
            const auto flags = r.u8_();
            b.manual = flags & 1;
            b.active = flags & 2;
            b.garage = flags & 4;
            b.control = r.u8_();
            b.steering = r.u8_();
            b.tune = tour::storage::setup(r.str());
            const auto digest = r.u32_();
            result.vote = r.u32_();
            check(r.ok() && r.at_end() && flags < 8, "Invalid bike data");
            auto built = build(b);
            check(built.digest == digest, "Bike specifications differ between copies");
            result.bike = std::move(built);
        } catch (const std::exception& ex) {
            result.error = ex.what();
        }
    }
    return result;
}

const BuiltBike* Lobby::bike(u8 id) const {
    const auto& b = record(id).bike;
    return b ? &*b : nullptr;
}

void Lobby::refresh() {
    if (!session_.joined() || session_.is_host()) return;
    try {
        const auto& s = session_.settings();
        const auto revision = s.tt_revision;
        check(revision, "Waiting for race settings");
        Rules next;
        next.course = s.course;
        next.laps = s.laps;
        next.ghost_ms = s.ghost_ping_ms;
        next.hud_overlays = s.hud_overlays;
        next.garage = !s.stock_only;
        next.tuning = !s.stock_settings;
        next.power = s.max_ps;
        next.category = s.category;
        next.tires = s.tires;
        next.boost = s.tt_boost;
        next.wear = s.tt_wear;
        next.strict = s.tt_strict;
        next.before = s.cpu_place;
        check(s.cpu.size() <= kRiders - 2, "Invalid race settings");
        for (size_t i = 0; i < s.cpu.size(); ++i) {
            const auto* entry = bike(u8(net::kCpuId + i));
            check(entry, "Waiting for CPU bike details");
            next.cpu.push_back({entry->choice, s.cpu[i].skill});
        }
        validate(next);
        if (revision != revision_ && revision_ && session_.in_lobby()) session_.set_ready(false);
        rules_ = std::move(next);
        revision_ = revision;
        error_.clear();
    } catch (const std::exception& ex) {
        error_ = ex.what();
    }
}

void Lobby::ready(bool yes) {
    if (yes) {
        check(session_.in_lobby() && revision_ && session_.course_ready(), "Race is not ready");
        if (auto why = grid_problem(); !why.empty()) throw FormatError(why);
        session_.set_car_info(descriptor(*bike(u8(session_.my_id())), revision_));
    }
    session_.set_ready(yes);
}

bool Lobby::ready(const net::Player& p) const {
    return p.ready && revision_ && record(p.id).vote == revision_ && problem(p.id).empty();
}

bool Lobby::all_ready() const {
    if (!session_.in_lobby() || !session_.all_ready() || !grid_problem().empty()) return false;
    return std::ranges::all_of(session_.players(), [&](const auto& p) { return !p.id || ready(p); });
}

std::string Lobby::problem(u8 id) const {
    const auto& rec = record(id);
    if (!rec.bike) return rec.error;
    return rules_.problem(*rec.bike);
}

std::string Lobby::grid_problem(bool include_self) const {
    if (!error_.empty()) return error_;
    if (!session_.joined() || !revision_) return "Waiting for host";
    if (session_.players().size() + rules_.cpu.size() > kRiders) return "Grid full";
    for (const auto& p : session_.players()) {
        if (!include_self && p.id == session_.my_id()) continue;
        if (auto why = problem(p.id); !why.empty()) return gt4r::net::online_name(p.name) + ": " + why;
    }
    for (size_t i = 0; i < rules_.cpu.size(); ++i) {
        if (auto why = problem(u8(net::kCpuId + i)); !why.empty()) return "CPU " + std::to_string(i + 1) + ": " + why;
    }
    return {};
}

Round Lobby::load(const net::Event& e) {
    refresh();
    if (auto why = grid_problem(); !why.empty()) throw FormatError(why);
    check(e.kind == net::Event::Kind::Load && e.course == rules_.course && e.laps == rules_.laps &&
          session_.players().size() >= 2 && e.grid.size() == session_.players().size() + rules_.cpu.size(),
          "Online grid changed before the start");
    Round match;
    match.rules = rules_;
    match.revision = revision_;
    match.humans = int(session_.players().size());
    auto seat = [&](u8 id, std::string name) {
        const auto place = std::ranges::find(e.grid, id);
        check(place != e.grid.end() && match.slot(id) < 0, "Invalid starting grid");
        match.seats.push_back({id, std::move(name), int(place - e.grid.begin()), *bike(id)});
    };
    // Roster updates and Load travel on the same ordered channel. Use
    // the Load order, even after a rider left and their ID was reused.
    for (auto id : e.grid) if (!net::is_cpu_id(id)) {
        const auto* p = session_.player(id);
        check(p && (!id || record(id).vote == revision_), "Rider is not ready for these rules");
        seat(id, gt4r::net::online_name(p->name));
    }
    for (size_t i = 0; i < rules_.cpu.size(); ++i) seat(u8(net::kCpuId + i), "CPU " + std::to_string(i + 1));
    match.local = match.slot(u8(session_.my_id()));
    check(match.local >= 0 && match.seats.size() == e.grid.size() && match.seats.front().id == 0,
          "Incomplete starting grid");
    return match;
}
} // namespace tt::online
