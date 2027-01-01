// Two independent application sessions, TT physics fields and clocks. All
// traffic stays on loopback, including discovery and the optional relay.
#include "online/race.h"
#include "tt/assets.h"
#include "tt/rider_dimensions.h"
#include "tt/rider_edit.h"
#include "tt/rider_skin.h"
#include "gt4r/race/driver_figure.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/formats/course/course_recipe.h"
#include "gt4r/net/course_package.h"
#include "gt4r/net/gamebanana_package.h"
#include "net/relay_server.h"
#include "vfs/gamebanana_install.h"
#include "vfs/mod_archive.h"
#include "tt/bike_tire.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <thread>

namespace tt::online {
// Follows a guest's guesses and can spoil the results it may take again.
struct RaceProbe {
    using State = tt::race::Session::Snapshot;
    Race& race;
    tt::race::Session& world;
    static bool same(const State& a, const State& b) {
        auto equal = [](const auto& x, const auto& y) { return !std::memcmp(&x, &y, sizeof(x)); };
        for (size_t i = 0; i < a.bikes.size(); ++i) {
            const auto &m = a.bikes[i], &n = b.bikes[i];
            const auto &r = a.riders[i], &s = b.riders[i];
            if (m.state.bytes != n.state.bytes || m.driver.bytes != n.driver.bytes || m.view.bytes != n.view.bytes ||
                m.feedback.bytes != n.feedback.bytes || m.profile.bytes != n.profile.bytes || m.hull.bytes != n.hull.bytes ||
                m.pace != n.pace || m.limit != n.limit || !(m.patch == n.patch) || r.seed != s.seed ||
                !equal(r.riding.pose, s.riding.pose) || !equal(r.seated, s.seated) || !equal(r.motion, s.motion)) return false;
        }
        return a.seed == b.seed && a.steps == b.steps && a.clock.race == b.clock.race;
    }
    const State& confirmed() const { return race.predicted_.front().before; }
    size_t ahead() const { return race.predicted_.size(); }
    // The guesses of the moment, every pass simulated.
    State full() {
        const auto shown = world.capture();
        const auto tick = race.tick_;
        world.restore(confirmed());
        race.tick_ = race.confirmed_;
        for (const auto& p : race.predicted_) race.simulate(p.frame);
        auto result = world.capture();
        world.restore(shown);
        if (race.tick_ != tick) throw std::runtime_error("guesses do not reach the current step");
        return result;
    }
    // Passes taken from an earlier simulation, out of three a bike and step.
    std::pair<unsigned, unsigned> reused() const {
        std::pair<unsigned, unsigned> n{};
        for (const auto& p : race.predicted_) {
            if (p.record) n.first += p.record->reused;
            n.second += 3 * unsigned(world.field.bikes.size());
        }
        return n;
    }
    // Simulates one step, then again with one input or one bike changed.
    // The results it takes the second time must not hide the change.
    void repeat(Race::Pad pad) {
        const auto shown = world.capture();
        const auto tick = race.tick_;
        const auto frame = race.predicted_.back().frame;
        tt::motion::StepRecord record;
        auto run = [&](const State& from, const Race::Frame& f, tt::motion::StepRecord* r) {
            world.restore(from);
            race.tick_ = tick;
            race.simulate(f, r);
            return world.capture();
        };
        auto again = [&](const State& from, const Race::Frame& f, const char* changed) {
            record.filled = false;
            run(shown, frame, &record);
            record.filled = true;
            record.reused = 0;
            const auto taken = run(from, f, &record);
            if (!record.reused || !same(taken, run(from, f, nullptr))) throw std::runtime_error(std::string("a repeated step missed another ") + changed);
        };
        auto other = frame;
        other.controls[0] = Race::encode(pad, false);
        again(shown, other, "control");
        for (size_t i = 0; i < shown.bikes.size(); ++i) {
            auto moved = shown;
            moved.bikes[i] = confirmed().bikes[i];
            moved.contacts[i] = confirmed().contacts[i];
            moved.riders[i] = confirmed().riders[i];
            again(moved, frame, "bike");
        }
        // A computer rider follows the bike in driver slot 0x51 and looks at
        // the nearest one. Moving either costs one of its passes, even
        // when the move does not change what the rider does.
        const size_t rider = race.round_.humans;
        auto skipped = [&](bool leader, bool looks) {
            unsigned total = 0;
            for (size_t i = 0; i < shown.bikes.size(); ++i) if (i != rider) {
                auto from = shown;
                from.bikes[rider].driver.byte(0x51, leader ? int(i) : 0xff);
                from.bikes[rider].state.byte(0x486, looks);
                auto moved = from;
                moved.bikes[i] = confirmed().bikes[i];
                moved.contacts[i] = confirmed().contacts[i];
                record.filled = false;
                run(from, frame, &record);
                record.filled = true;
                record.reused = 0;
                run(moved, frame, &record);
                total += record.reused;
            }
            return total;
        };
        const auto alone = skipped(false, false);
        if (skipped(true, false) + unsigned(shown.bikes.size()) - 1 != alone || skipped(false, true) + 1 != alone)
            throw std::runtime_error("a computer rider's step missed another bike's move");
        world.restore(shown);
        race.tick_ = tick;
    }
    bool reusing() const { return race.reuse_; }
    size_t records() const { return std::ranges::count_if(race.predicted_, [](const auto& p) { return p.record != nullptr; }); }
    // Broken ones make the step they end up in fail.
    void spoil(bool broken) {
        for (auto& p : race.predicted_) if (p.record) for (auto& seat : p.record->seats) {
            ++seat.forces.after.bytes[1]; // the bike's position
            ++seat.wheels.after.bytes[5];
            // A wheel's angle, far too large
            if (broken) for (int i = 0; i < 2; ++i) seat.forces.after.bytes[tt::motion::wheel_offset(i) + 0x27] = 0x4b;
            tt::RiderState rider;
            std::memcpy(&rider, seat.pose_after.data(), sizeof(rider));
            ++rider.seed;
            std::memcpy(seat.pose_after.data(), &rider, sizeof(rider));
        }
    }
};
} // namespace tt::online

namespace {
using namespace tt::online;
using namespace std::chrono_literals;

void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

// Emulate the TT catalog and a multi-course ZIP without opening a network connection.
void gamebanana_course(gt3r::Volume& disc, gt4r::db::SpecDb& db) {
    namespace gb = gt3r::gb;
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("ttr-course-" + std::to_string(net::now_ms()));
    check(fs::create_directory(root), "temporary course profile");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{root};
    const auto owner = root.generic_string() + "/", guest = owner + "guest/";
    fs::create_directory(guest);
    const auto bytes = [](std::string_view s) { return Bytes(s.begin(), s.end()); };
    const auto zip = gt3r::write_zip({
        {"club/mod.ini", bytes("[mod]\nname = Club\n")},
        {"club/courses/club_ring.ini", bytes("[course]\nname = Club Ring\nbase = tsukuba\n")},
        {"extra/mod.ini", bytes("[mod]\nname = Extra\n")},
        {"extra/courses/extra_ring.ini", bytes("[course]\nname = Extra Ring\nbase = tt_tsukuba\n")}});
    const auto profile = bytes(R"({"_idRow":42,"_sName":"Course pack","_sInitialVisibility":"show","_aGame":{"_idRow":26838},
        "_aFiles":[{"_idRow":99,"_sFile":"pack.zip","_sDownloadUrl":"https://gamebanana.com/dl/99",
        "_sAvState":"done","_sAvResult":"clean","_sAnalysisState":"done","_sAnalysisResult":"ok","_nFilesize":)" +
        std::to_string(zip.size()) + "}]}");
    gb::Job job;
    gb::Client client(26838, [&](const std::string& url, const gb::Job&, const gb::Sink& sink) -> gb::Response {
        if (url.ends_with("/42/ProfilePage")) sink(profile);
        else if (url == "https://gamebanana.com/dl/99") sink(zip);
        else return {404, {}};
        return {200, {}};
    });
    const auto mod = client.detail(job, 42);
    auto preview = gb::prepare(job, client, owner, mod, mod.files.at(0));
    gb::commit(job, owner, *preview);
    gt3r::Vfs vfs(&disc);
    vfs.set_course_recipes(gt4r::course::mod_course_recipes(&disc));
    vfs.scan_mods(owner + "mods", nullptr);
    gt4r::net::Member host;
    host.course = "club_ring";
    const auto course = gt3r::game::build_course_package(vfs, gt4r::net::gt4_course_format(), host.course);
    // A course made for GT4 names its base as that game does. Each player's own disc gives it.
    const auto received = gt3r::game::read_course_package(course.blob, vfs, gt4r::net::gt4_course_format(), host.course);
    check(received.label == host.course, "a GT4 course's package");
    const auto source = gt4r::net::GameBananaSources(owner).describe(host, db, vfs, course.offer.hash).course;
    check(source == gb::Source{42, 99}, "TT browser receipt");
    gt4r::net::GameBananaRequest request{gt4r::net::PackageKind::Course, source, false,
                                         {{host.course, course.offer.hash, course.offer.size}}};
    std::shared_ptr<gb::Preview> archive;
    auto result = gt4r::net::download_packages(job, client, guest, disc, request, archive);
    check(result.size() == 1 && result.front() == course.blob, "selected course from original ZIP");
    check(!fs::exists(guest + "mods"), "ZIP contents installed before verification");
    request.items.front().hash = std::string(64, '0');
    try {
        gt4r::net::download_packages(job, client, guest, disc, request, archive);
    } catch (const gt3r::FormatError&) {
        return;
    }
    throw std::runtime_error("accepted a different version of a course");
}

// Pump until ready() holds, failing with why after timeout_ms.
auto waiter(auto pump, int timeout_ms) {
    return [pump, timeout_ms](auto ready, const char* why) {
        const auto end = net::now_ms() + timeout_ms;
        while (!ready()) {
            pump();
            check(net::now_ms() < end, why);
            std::this_thread::sleep_for(1ms);
        }
    };
}

struct Peer {
    net::Session session;
    Lobby lobby;
    std::optional<Round> match;
    std::unique_ptr<tt::race::Session> world;
    std::unique_ptr<Race> race;
    std::string error;

    Peer(gt4r::db::SpecDb& db, const tt::game::Catalog& catalog, const gt4r::DiscInfo& info)
        : lobby(session, db, catalog, info) {}
    void poll() {
        if (race) return race->poll();
        session.poll();
        while (auto e = session.next_event()) {
            using K = net::Event::Kind;
            if (e->kind == K::Load) {
                match = lobby.load(*e);
                break;
            }
            if (e->kind == K::Rejected || e->kind == K::Disconnected) error = e->text;
        }
        lobby.refresh();
    }
    void enter(const gt3r::Volume& disc, gt4r::db::SpecDb& db, const gt4r::course::Runway& road,
               gt3r::ByteSpan section, gt3r::ByteSpan ad, bool demo) {
        tt::race::Rules rules;
        match->prepare(rules);
        world = std::make_unique<tt::race::Session>(road, section, ad, rules);
        std::vector<tt::race::RiderSetup> mounts;
        for (const auto& seat : match->seats) {
            const auto data = tt::require(disc, "car/open/" + seat.bike.choice.model);
            auto& bike = world->field.bikes.emplace_back();
            bike.equip(tt::bike_spec(db, seat.bike.equipment), data);
            match->prepare(bike.start, mounts.size());
            mounts.push_back({tt::BikeRig::from_car(data), tt::RiderDimensions(175).skeleton(), 175});
        }
        world->seats(std::move(mounts), tt::fall::recovery_clip(tt::require(disc, "pit/getupTEST")));
        world->begin(demo);
        race = std::make_unique<Race>(session, *match, *world, 90);
    }
    void back() {
        race.reset();
        world.reset();
        match.reset();
        session.set_ready(false);
    }
};

// Test the whole grouping policy even when the runner only has one disc.
struct Release {
    const char* key;
    const char* version;
    const char* wire;
    const char* name;
    gt4r::DiscInfo info() const {
        gt4r::DiscInfo d;
        d.key = key;
        d.version = version;
        d.verified = true;
        return d;
    }
};
constexpr Release releases[] = {
    {"SCUS-97502", "1.00", "ttr-us-1.00/4", "US 1.00"},
    {"SCES-53372", "1.00", "ttr-eu-1.00/4", "Europe 1.00"},
    {"SCPS-15105", "1.02", "ttr-jp-1.02/4", "Japan 1.02"},
};

void disc_checks(const gt4r::DiscInfo& loaded) {
    const auto unsupported = [](const gt4r::DiscInfo& d) {
        try { (void)online_disc(d); }
        catch (const gt3r::FormatError&) { return; }
        throw std::runtime_error("unsupported disc matched a retail group");
    };
    for (const auto& r : releases) {
        auto d = r.info();
        const auto group = online_disc(d);
        check(group.id == r.wire && group.name == r.name, "wrong release group");
        if (loaded.key == d.key) check(online_disc(loaded).id == r.wire, "loaded disc assigned to the wrong group");
        if (d.key == "SCES-53372") for (const auto* language : {"GB", "FR", "DE", "IT", "ES"}) {
            d.language = language;
            check(online_disc(d).id == group.id, "European menu language split the online group");
        }
        d.version = "9.99";
        unsupported(d);
    }
    auto unknown = loaded;
    unknown.key = "Unknown";
    unsupported(unknown);
    unknown = loaded;
    unknown.verified = false;
    unsupported(unknown);
}

// A guest a few steps ahead of a host who keeps steering. Results it takes
// again must match a full simulation. Wrong ones may only show until they
// are simulated again, and never in a confirmed state, even when the guess
// they came from was right. One that makes a step fail does not end the race.
void reuse(Peer& host, Peer& guest, auto wait) {
    RaceProbe probe{*guest.race, *guest.world};
    Race::Pad mine, theirs;
    mine.flags = theirs.flags = 3;
    mine.throttle = theirs.throttle = 4096;
    unsigned taken = 0, passes = 0;
    int wrong = 0, failed = 0, turn = 0;
    auto ride = [&](int steps, int change, bool spoil) {
        for (int i = 0; i < steps; ++i) {
            while (probe.ahead() < 8) guest.race->step(mine, false);
            const bool broken = spoil && i % 10 == 9, reusing = probe.reusing();
            if (spoil) probe.spoil(broken);
            if (change && i % change == 0) theirs.steer = ++turn % 60 * 20 - 590;
            host.race->step(theirs, false);
            const auto truth = host.world->capture();
            wait([&] { return guest.race->confirmed() == host.race->confirmed(); }, "host decision");
            check(probe.ahead() == 7 && RaceProbe::same(probe.confirmed(), truth), "confirmed state differs from the host's");
            const auto n = probe.reused();
            taken += n.first;
            passes += n.second;
            const bool same = RaceProbe::same(probe.full(), guest.world->capture());
            check(same || spoil, "a reused result differs from its simulation");
            wrong += !same;
            // The guest drops its records when a guess fails.
            if (broken && reusing && !probe.reusing()) ++failed, check(same && !probe.records(), "guesses not ridden again after one failed");
        }
    };
    ride(90, 1, false);
    check(taken * 2 > passes, "guest simulated unchanged bikes again");
    mine.steer = 2000;
    probe.repeat(mine);
    mine.steer = 0;
    ride(60, 2, true);
    check(wrong > 0 && failed > 0, "spoiled results were never used");
    ride(20, 0, false);
    const auto corrections = guest.race->corrections();
    ride(20, 0, false);
    check(guest.race->corrections() == corrections && !probe.records(), "records kept while every guess is right");
    std::cout << "guest: " << taken << " of " << passes << " passes reused, confirmed states unchanged\n";
}

void run(gt4r::Disc& image, gt4r::db::SpecDb& db, const tt::game::Catalog& catalog, bool via) {
    const auto& disc = image.volume();
    const auto& info = image.info();
    Peer host(db, catalog, info), guest(db, catalog, info);
    net::RelayServer relay;
    std::string server;
    if (via) {
        check(relay.open(0), "relay socket");
        server = "127.0.0.1:" + std::to_string(relay.port());
        for (auto* peer : {&host, &guest}) {
            peer->session.set_block_direct(true);
            peer->session.set_punch_give_up_ms(50);
        }
    }
    double next_delivery = 0, interval = 0;
    auto pump = [&] {
        if (via && net::now_ms() >= next_delivery) {
            relay.step(0);
            next_delivery = net::now_ms() + interval;
        }
        host.poll();
        guest.poll();
        if (!guest.error.empty()) throw std::runtime_error("guest: " + guest.error);
        if (!host.error.empty()) throw std::runtime_error("host: " + host.error);
    };
    auto wait = waiter(pump, 6000);
    BikeChoice a, b;
    b.model = "ttya0030";
    b.control = 2;
    b.steering = 1;
    b.active = true;
    Rules rules;
    rules.laps = 1;
    if (via) rules.ghost_ms = 20;
    rules.hud_overlays = via ? net::HudPolicy::Player : net::HudPolicy::Full;
    rules.cpu.resize(2);
    rules.cpu[0].bike.model = "ttho0035";
    rules.cpu[1].bike.model = "ttka0017";
    rules.cpu[0].skill = 2;
    rules.cpu[1].skill = 0;
    rules.before = 1;
    rules.wear = 1;
    rules.boost = 1;
    check(via ? host.session.host_via(server, "Host", a.model, 0)
              : host.session.host(0, "Host", a.model, 0), "host");
    host.lobby.select(a);
    host.lobby.publish(rules);
    if (via) wait([&] { return !host.session.code().empty(); }, "register code");
    const std::string address = "127.0.0.1:" + std::to_string(host.session.port());
    for (const auto& release : releases) {
        if (info.key == release.key) continue;
        Peer other(db, catalog, release.info());
        other.session.set_block_direct(via);
        check(via ? other.session.join_code(server, host.session.code(), "Other", b.model, 0)
                  : other.session.join(address, "Other", b.model, 0), "check incompatible disc");
        wait([&] { other.poll(); return !other.error.empty(); }, "no refusal for another disc");
        check(other.error == net::disc_mismatch(host.lobby.disc(), other.lobby.disc()), "wrong disc refusal");
        check(other.lobby.refusal_text(other.error) == "This lobby requires " + host.lobby.disc().name +
              ". Your disc is " + release.name + ".", "incorrect release names in refusal");
        check(host.session.players().size() == 1, "incompatible disc occupied a place");
    }
    guest.session.set_clock_skew(120);
    if (!via) guest.session.set_caps(net::kCaps); // older TT guest, strict settings length
    check(via ? guest.session.join_code(server, host.session.code(), "Guest", b.model, 0)
              : guest.session.join(address, "Guest", b.model, 0), "join");
    guest.lobby.select(b);
    wait([&] { return host.session.players().size() == 2 && host.lobby.grid_problem().empty() &&
                     guest.lobby.grid_problem().empty(); }, "lobby records");
    check(host.lobby.bike(1)->choice == b && guest.lobby.bike(0)->choice == a, "bike transfer");
    check(!host.lobby.all_ready(), "unready player");
    check(guest.lobby.rules().cpu == rules.cpu && guest.lobby.rules().wear == 1 &&
          guest.lobby.rules().boost == 1 && guest.lobby.rules().hud_overlays == rules.hud_overlays, "host rules");
    if (via) check(!guest.session.link(0).direct && guest.session.via_server(), "relay path");
    guest.lobby.ready(true);
    wait([&] { return host.lobby.all_ready(); }, "ready");
    host.lobby.publish(rules);
    check(host.lobby.all_ready(), "an unchanged setting cancelled a vote");
    // A changed package for the same course invalidates both votes and confirmations.
    // A guest that has the right files can confirm even above the relay transfer limit.
    check(guest.session.package_limit(0) == (via ? 32u : 128u) * 1024 * 1024, "course transfer limit");
    net::CourseMod offer{std::string(64, 'a'), 33u << 20, "Club Circuit"};
    rules.wear = 2;
    rules.strict = true;
    const gt3r::gb::Source source{42, 99};
    host.lobby.publish(rules, false, offer, source);
    wait([&] { return guest.session.settings().course_mod == offer; }, "required course settings");
    check(guest.session.settings().tt_course_source == (via ? source : gt3r::gb::Source{}), "course source negotiation");
    check(guest.lobby.rules() == rules && !guest.session.course_ready() && !host.lobby.all_ready(),
          "course and rider rules must change together");
    guest.session.set_ready(true);
    check(!guest.session.player(1)->ready, "ready before confirming the course");
    guest.session.confirm_course(offer.hash);
    guest.lobby.ready(true);
    wait([&] { return host.lobby.all_ready(); }, "installed course");
    const auto previous = offer.hash;
    offer.hash = std::string(64, 'b');
    host.lobby.publish(rules, false, offer);
    wait([&] { return guest.session.settings().course_mod == offer; }, "replacement course");
    check(!guest.session.settings().tt_course_source, "stale course source");
    guest.session.confirm_course(previous);
    check(!guest.session.course_ready() && !host.session.course_ready() && !host.lobby.all_ready(),
          "stale course confirmation");
    rules.wear = 1;
    rules.strict = false;
    host.lobby.publish(rules);
    wait([&] { return !guest.session.settings().course_mod && guest.lobby.rules() == rules; }, "disc course restored");
    guest.lobby.ready(true);
    wait([&] { return host.lobby.all_ready(); }, "disc course ready");
    rules.power = 1;
    host.lobby.publish(rules);
    check(!host.lobby.all_ready(), "stale vote");
    wait([&] { return !guest.lobby.problem(1).empty() && !host.session.all_ready(); }, "power restriction");
    rules.power = 0;
    host.lobby.publish(rules);
    wait([&] { return guest.lobby.grid_problem().empty(); }, "rule relaxed");
    guest.session.set_car_info({1, 255});
    wait([&] { return !host.lobby.bike(1); }, "malformed bike");
    guest.lobby.select(b);
    wait([&] { return host.lobby.bike(1) != nullptr && guest.lobby.grid_problem().empty(); }, "valid bike after malformed one");

    auto bytes = tt::require(disc, "crs/" + rules.course);
    auto section = gt4r::course::CourseFile::parse(bytes).section(bytes, gt4r::course::kSlotRunway);
    auto road = gt4r::course::Runway::parse(section);
    auto ad = tt::require(disc, "crs/" + rules.course + ".ad");
    auto begin = [&](bool demo) {
        guest.lobby.ready(true);
        wait([&] { return host.lobby.all_ready(); }, "ready to load");
        host.session.load();
        wait([&] { return host.match && guest.match; }, "load order");
        check(host.match->local == 0 && guest.match->local == 1 && guest.match->seats.at(0).place == 1 &&
              host.match->seats.at(1).place == 2 && host.match->seats.at(2).place == 0, "starting places");
        host.enter(disc, db, road, section, ad, demo);
        check(host.race->due() == 0, "start before guest loaded");
        guest.enter(disc, db, road, section, ad, demo);
        check(host.world->field.bikes.at(2).driver_grip == 20 && guest.world->field.bikes.at(3).driver_grip == -10,
              "CPU rider skill not applied");
        check(host.race->digest() == guest.race->digest(), "starting worlds differ");
        wait([&] { return host.race->phase() == Race::Phase::Riding && guest.race->phase() == Race::Phase::Riding; },
             "shared Go");
        check(host.session.race_hud_policy() == rules.hud_overlays &&
              guest.session.race_hud_policy() == rules.hud_overlays, "HUD rule changed at race start");
    };
    begin(false);
    Race::Pad pad;
    pad.flags = 3;
    pad.throttle = 4096;
    // Real-time pacing with loss, a skewed clock and changing inputs. A
    // manual shift and TT rider actions must survive a correction too.
    if (via) {
        interval = 65; // deliver in bursts, including clock samples and acknowledgements
        host.session.set_loss(.05f);
        guest.session.set_loss(.1f);
    }
    auto ride = [&](Peer& peer, int steer) {
        const int steps = peer.race->due();
        for (int n = 0; n < steps && peer.race->simulated() < 200; ++n) {
            pad.steer = peer.race->simulated() > 170 ? steer : 0;
            pad.nitrous = steer > 0 ? 5 : 3;
            peer.race->step(pad, steer > 0);
        }
        check(peer.race->phase() != Race::Phase::Over, "race closed: " + peer.race->message());
    };
    wait([&] {
        ride(host, -400);
        ride(guest, 300);
        return guest.race->confirmed() == 200 && host.race->confirmed() == 200;
    }, "racing with packet loss");
    check(host.race->digest() == guest.race->digest(), "controllers did not converge");
    check(host.world->field.bikes[0].state.get(0x55c) > 0 && host.world->field.bikes[1].state.get(0x55c) > 0,
          "live inputs did not move both bikes");
    check(host.world->field.bikes[1].state.bytes[0x462] && !host.world->field.bikes[0].state.bytes[0x462],
          "wrong rider changed gears");
    check(guest.race->corrections() > 0, "no guest prediction was corrected");
    if (via) {
        check(guest.race->result(1).ghost && host.race->result(1).ghost, "slow connection stayed in contact");
        interval = 0;
    }
    host.session.set_loss(0);
    guest.session.set_loss(0);
    if (!via) {
        reuse(host, guest, wait);
        const auto late = host.race->confirmed() + 30;
        // Advance the host without polling, so this control change
        // arrives after its intended step even on a fast loopback link.
        for (int i = 0; i < 6; ++i) host.race->step(pad, false);
        guest.race->step(pad, false);
        wait([&] {
            host.race->step(pad, false);
            check(host.race->confirmed() < late, "late control change lost");
            return !host.world->field.bikes[1].state.bytes[0x462];
        }, "late guest input");
    }
    guest.race->leave();
    guest.back();
    wait([&] { host.race->step(pad, false); return host.race->result(1).out; }, "guest retirement");
    check(!host.race->finished() && host.race->result(1).place == 4, "retired bike still competing");
    host.race->leave();
    host.back();
    host.lobby.publish(rules, true);
    wait([&] { return guest.session.in_lobby() && !guest.session.player(1)->ready &&
                      guest.session.settings().tt_revision == host.session.settings().tt_revision; }, "rematch lobby");
    check(!host.lobby.all_ready(), "rematch inherited readiness");
    if (via) {
        std::cout << "relay: code, rules, loss, racing, retirement and return passed\n";
        return;
    }
    // Use the game's own riders for a repeatable full-lap result. Net
    // stepping is accelerated here, following the real-time test above.
    begin(true);
    for (int i = 0; i < 4; ++i) guest.race->step({}, false);
    for (int tick = 0; tick < 12000 && !host.race->finished(); ++tick) {
        host.race->step({}, false);
        pump();
        guest.race->step({}, false);
        if (tick % 12 == 0) wait([&] { return guest.race->confirmed() == host.race->confirmed(); }, "lap updates");
    }
    wait([&] { return guest.race->confirmed() == host.race->confirmed(); }, "final tick");
    check(host.race->finished() && guest.race->finished() && host.race->result(0).time &&
          host.race->result(1).time, "missing finish");
    check(host.race->digest() == guest.race->digest(), "different finishes");
    check(guest.race->simulated() == guest.race->confirmed(), "rode past the last official tick");
    std::cout << "direct: four-bike finish " << host.race->result(0).time << " / "
              << host.race->result(1).time << " ms on both machines\n";
    host.race->leave();
    wait([&] { return guest.race->phase() == Race::Phase::Over; }, "host sent everyone back");
}
// A full lobby on a full grid: sixteen independent sessions and controls, the
// rest of the 32 places CPU bikes. Keep a dropped peer out of the race without ending it.
void full_room(gt4r::Disc& image, gt4r::db::SpecDb& db, const tt::game::Catalog& catalog) {
    const auto& disc = image.volume();
    const auto& info = image.info();
    std::vector<std::unique_ptr<Peer>> peers;
    auto& host = *peers.emplace_back(std::make_unique<Peer>(db, catalog, info));
    auto pump = [&] {
        for (auto& peer : peers) if (peer) {
            peer->poll();
            if (!peer->error.empty()) throw std::runtime_error(peer->error);
            if (host.session.active() && peer->race && !peer->race->message().empty()) throw std::runtime_error(peer->race->message());
        }
    };
    auto wait = waiter(pump, 90000);
    BikeChoice bike;
    check(host.session.host(0, "Host", bike.model, 0), "open full room");
    host.lobby.select(bike);
    Rules rules;
    rules.boost = 2;
    rules.ghost_ms = 0;
    rules.strict = true;
    for (int i = kPlayers; i < kRiders; ++i) rules.cpu.push_back({{catalog.bikes.at(size_t(i) * 2).model}, i % 3});
    rules.before = 10;
    host.lobby.publish(rules);
    const auto address = "127.0.0.1:" + std::to_string(host.session.port());
    for (int i = 1; i < kPlayers; ++i) {
        auto& guest = *peers.emplace_back(std::make_unique<Peer>(db, catalog, info));
        bike.model = catalog.bikes.at(i * 3).model;
        bike.control = i % 3;
        bike.steering = (i + 1) % 3;
        bike.manual = i % 2;
        guest.session.set_clock_skew(i * 53. - 190.);
        check(guest.session.join(address, "Guest" + std::to_string(i), bike.model, 0), "join full room");
        guest.lobby.select(bike);
        wait([&] { return guest.session.joined() && guest.lobby.grid_problem().empty(); }, "all bikes received");
    }
    auto all = [&](auto pred) {
        return std::ranges::all_of(peers, [&](const auto& peer) { return !peer || pred(*peer); });
    };
    wait([&] { return all([](const Peer& p) { return p.session.players().size() == kPlayers && p.lobby.grid_problem().empty(); }); }, "roster");
    Peer extra(db, catalog, info);
    check(extra.session.join(address, "Extra", bike.model, 0), "ask to enter full room");
    wait([&] { extra.poll(); return !extra.error.empty(); }, "no refusal for extra rider");
    check(extra.error.find("full") != std::string::npos, "seventeenth rider refused for wrong reason");
    for (int i = 1; i < kPlayers; ++i) peers[i]->lobby.ready(true);
    wait([&] { return host.lobby.all_ready(); }, "all ready");
    host.session.load();
    wait([&] { return all([](const Peer& p) { return p.match.has_value(); }); }, "all load");
    auto bytes = tt::require(disc, "crs/" + rules.course);
    auto section = gt4r::course::CourseFile::parse(bytes).section(bytes, gt4r::course::kSlotRunway);
    auto road = gt4r::course::Runway::parse(section);
    auto ad = tt::require(disc, "crs/" + rules.course + ".ad");
    for (int i = 0; i < kPlayers; ++i) {
        check(peers[i]->match->local == i, "unexpected local rider");
        peers[i]->enter(disc, db, road, section, ad, false);
    }
    wait([&] { return all([](const Peer& p) { return p.race->phase() == Race::Phase::Riding; }); }, "all start");
    auto drive = [&](u32 until) {
        wait([&] {
            for (int i = 0; i < kPlayers; ++i) if (peers[i]) {
                auto& race = *peers[i]->race;
                Race::Pad pad;
                pad.flags = 2;
                pad.throttle = 4096 - i * 35;
                pad.steer = race.simulated() >= 120 ? i * 45 - 110 : 0;
                const int steps = race.due();
                for (int k = 0; k < steps && race.simulated() < until; ++k) race.step(pad, i % 2);
            }
            return all([&](const Peer& p) { return p.race->confirmed() == until; });
        }, "all inputs");
        check(all([&](const Peer& p) { return p.race->digest() == host.race->digest(); }), "different worlds");
    };
    check(all([](const Peer& p) { return p.match->seats.size() == kRiders && p.match->humans == kPlayers; }), "CPU bikes missing");
    // One copy moves its riders in turn: the others' threads have to give the same race, and the same riders.
    peers[1]->world->field.side_by_side = false;
    drive(150);
    for (size_t i = 0; i < size_t(kRiders); ++i) {
        const auto& a = host.world->pose(i).riding.pose.values;
        const auto& b = peers[1]->world->pose(i).riding.pose.values;
        check(std::ranges::equal(a, b, [](auto x, auto y) { return x.bits == y.bits; }), "riders differ between threads");
    }
    for (int i = 0; i < kPlayers; ++i) {
        const auto& s = host.world->field.bikes.at(i).state;
        check(s.bytes[0x462] == i % 2 && s.bytes[0x6b9], "per-rider controls or shared judgment lost");
    }
    peers[2]->session.close();
    peers[2].reset();
    drive(180);
    check(all([](const Peer& p) { return p.race->result(2).out && p.race->result(2).place == kRiders; }),
          "dropped rider still on grid");
    host.session.close();
    wait([&] { return all([](const Peer& p) { return p.race->phase() == Race::Phase::Over; }); }, "host disconnect");
    std::cout << "sixteen riders and sixteen CPU bikes: seventeenth refused, all controls, disconnect and remaining riders passed\n";
}

// The riders past the painted marks need a real place on TT's starting grids. Exercise
// the course loader and the first collision/clock steps for every layout.
// The picture's quicker skinning against the program's own arithmetic, on every rider and suit.
void skins(const gt3r::Volume& disc) {
    size_t vertices = 0;
    double exact = 0, quick = 0;
    float off = 0, turned = 0;
    for (const auto& e : disc.entries()) {
        if (!e.path.starts_with("rider/lod/")) continue;
        const auto set = disc.read(e);
        for (const auto& part : gt4r::race::driver_parts(set)) {
            if (!part.skinned) continue;
            const tt::RiderSkin skin(set, int(part.model), 0);
            gt4r::mdls::Palette palette(gt4r::mdls::read_bones(set).size());
            for (size_t i = 0; i < palette.size(); ++i)
                palette[i] = gt3r::render::translate({.01f * float(i), -.02f * float(i), .3f}) * gt3r::render::rotate_y(.07f * float(i)) * gt3r::render::rotate_x(.05f * float(i));
            const auto start = std::chrono::steady_clock::now();
            auto a = skin.pose(palette);
            const auto middle = std::chrono::steady_clock::now();
            auto b = a;
            skin.apply(palette, b);
            const auto end = std::chrono::steady_clock::now();
            exact += std::chrono::duration<double, std::milli>(middle - start).count();
            quick += std::chrono::duration<double, std::milli>(end - middle).count();
            for (size_t i = 0; i < a.vertices.size(); ++i)
                for (int k = 0; k < 3; ++k) {
                    off = std::max(off, std::fabs(a.vertices[i].pos[k] - b.vertices[i].pos[k]));
                    turned = std::max(turned, std::fabs(a.vertices[i].normal[k] - b.vertices[i].normal[k]));
                }
            vertices += a.vertices.size();
        }
    }
    std::cout << vertices << " rider vertices: " << exact << " ms exact, " << quick << " ms for the picture, apart by "
              << off * 1000 << " mm and " << turned << " of a normal\n";
    check(vertices && off < 1e-4f && turned < 1e-2f, "rider skinning");
}

void layouts(const gt3r::Volume& disc, gt4r::db::SpecDb& db, const tt::game::Catalog& catalog, Lobby& lobby) {
    const auto bike = lobby.build({});
    tt::motion::Machine machine;
    machine.equip(tt::bike_spec(db, bike.equipment), tt::require(disc, "car/open/" + bike.choice.model));
    for (auto index : catalog.circuits) {
        const auto& name = catalog.tracks.at(index).label;
        auto bytes = tt::require(disc, "crs/" + name);
        auto section = gt4r::course::CourseFile::parse(bytes).section(bytes, gt4r::course::kSlotRunway);
        auto road = gt4r::course::Runway::parse(section);
        auto ad = tt::require(disc, "crs/" + name + ".ad");
        tt::race::Rules rules;
        rules.online = rules.standing = true;
        rules.players = kPlayers;
        for (int i = 0; i < kRiders; ++i) rules.places.push_back((i + 4) % kRiders);
        rules.battle(0, 0, 0);
        tt::race::Session world(road, section, ad, rules);
        auto& field = world.field.bikes;
        field.assign(kRiders, machine);
        world.begin();
        for (int i = 0; i < kRiders; ++i) {
            const auto& a = field[i].start;
            check(std::isfinite(a.x + a.y + a.z + a.heading), "invalid online grid on " + name);
            for (int j = 0; j < i; ++j) {
                const auto& b = field[j].start;
                check(std::hypot(a.x - b.x, a.z - b.z) >= 2, "overlapping bikes on " + name + ": " + std::to_string(field[j].start.slot) + " and " + std::to_string(field[i].start.slot));
            }
        }
        std::array<Race::Pad, kPlayers> pads{};
        world.hold(pads, 1);
        world.tick(pads);
    }
    std::cout << catalog.circuits.size() << " circuits: full-grid starts passed\n";
}

void catalog_checks(gt4r::db::SpecDb& db, const tt::game::Catalog& catalog, Lobby& lobby) {
    int setups = 0;
    for (const auto& b : catalog.bikes) {
        BikeChoice choice;
        choice.model = b.model;
        choice.paint = int(b.paints - 1);
        const auto bike = lobby.build(choice);
        Rules rules;
        check(rules.problem(bike).empty(), "stock bike refused: " + b.model);
        rules.category = b.racing ? 1 : 2;
        check(!rules.problem(bike).empty(), "category ignored");
        rules.category = 0;
        rules.tires &= ~(1u << bike.front);
        check(!rules.problem(bike).empty(), "front compound ignored");
        for (const auto& item : tt::tour::sheet_controls(db, b.label, {})) {
            if (item.low == item.high) continue;
            for (int n : {item.low, item.high}) {
                choice.tune = item.change(n);
                try { lobby.build(choice); }
                catch (const std::exception& e) {
                    throw std::runtime_error(b.model + " " + item.name + " " + std::to_string(n) + ": " + e.what());
                }
                ++setups;
            }
        }
    }
    check(setups > 0, "no bike adjustments tested");
    std::cout << catalog.bikes.size() << " bikes: " << setups << " setup limits passed\n";
    BikeChoice invalid;
    invalid.tune.ratios[0] = 32767;
    try { lobby.build(invalid); }
    catch (const gt3r::FormatError&) { return; }
    throw std::runtime_error("invalid ratio accepted");
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) throw std::runtime_error("usage: tt_online_test DISC");
    net::Session::set_advertise_lan(false);
    auto image = gt4r::Disc::open(argv[1]);
    disc_checks(image->info());
    auto& disc = image->volume();
    auto db = tt::database(disc);
    gt3r::Vfs vfs(&disc);
    tt::game::Catalog catalog(db, vfs);
    net::Session session;
    Lobby lobby(session, db, catalog, image->info());
    std::cout << "Online group " << lobby.disc().name << " (" << lobby.disc().id << ")\n";
    gamebanana_course(disc, db);
    catalog_checks(db, catalog, lobby);
    skins(disc);
    layouts(disc, db, catalog, lobby);
    full_room(*image, db, catalog);
    run(*image, db, catalog, false);
    run(*image, db, catalog, true);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "online: " << e.what() << '\n';
    return 1;
}
