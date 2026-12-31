#pragma once

#include "game/catalog.h"
#include "gt4r/disc/disc.h"
#include "net/session.h"
#include "tt/race_session.h"
#include <map>

namespace tt::online {
namespace net = gt3r::net;
using gt3r::u8;
using gt3r::u16;
using gt3r::u32;
using gt3r::Bytes;

constexpr int kRiders = tt::race::kMaxField; // a race's grid: the players' bikes and the CPU bikes
constexpr int kPlayers = net::kMaxPlayers;    // players in a lobby
constexpr u16 kPort = 47654;
// A manual invite link and a Discord Join must point to a lobby with a seat.
inline bool can_invite(const net::Session& s) {
    return s.joined() && s.in_lobby() && s.via_server() && s.players().size() < kPlayers && !s.session_code().empty();
}

// The same release ID is used for LAN advertisements and all session handshakes.
net::OnlineDisc online_disc(const gt4r::DiscInfo& info);

// Send catalog IDs and adjustments, never disc files, editor state or paths.
struct BikeChoice {
    std::string model = "ttsu0020";
    int paint = 0;
    bool manual = false, active = false, garage = false;
    int control = 0, steering = 0; // Normal, Semi-Pro, Pro and the steering preset
    tour::Tune tune;
    bool operator==(const BikeChoice&) const = default;
};

struct BuiltBike {
    BikeChoice choice;
    gt4r::sim::Equipment equipment;
    float ps = 0;
    bool racing = false;
    int front = 0, rear = 0;
    u32 digest = 0;
};

struct Opponent {
    BikeChoice bike;
    int skill = 1;
    bool operator==(const Opponent&) const = default;
};

struct Rules {
    std::string course = "tt_tsukuba";
    int laps = 2, boost = 0, wear = 0, category = 0, power = 0;
    u16 ghost_ms = 150, tires = 31;
    net::HudPolicy hud_overlays = net::HudPolicy::Off;
    bool garage = true, tuning = true, strict = false;
    std::vector<Opponent> cpu;
    int before = 0; // CPU bikes on the grid ahead of the humans
    bool operator==(const Rules&) const = default;
    std::string problem(const BuiltBike& bike) const;
};

struct Seat {
    u8 id;
    std::string name;
    int place;
    BuiltBike bike;
};

// All machines simulate the same indices. Local controls and the camera
// follow 'local', independent of where the host put the riders on the grid.
struct Round {
    Rules rules;
    std::vector<Seat> seats;
    int local = 0, humans = 0;
    u32 revision = 0;
    int slot(u8 id) const;
    void prepare(tt::race::Rules&) const;
    void prepare(tt::motion::Start&, size_t index) const;
};

class Lobby {
public:
    Lobby(net::Session&, gt4r::db::SpecDb&, const game::Catalog&, const gt4r::DiscInfo&);
    const net::OnlineDisc& disc() const { return disc_; }
    std::string refusal_text(const std::string& reason) const;
    BuiltBike build(const BikeChoice&) const;
    void select(const BikeChoice&);
    // A changed course package also invalidates votes if the label stays the same.
    void publish(const Rules&, bool new_round = false, std::optional<net::CourseMod> course = std::nullopt,
                 gt3r::gb::Source source = {});
    void ready(bool);
    bool ready(const net::Player&) const;
    bool all_ready() const;
    // Checks the current session records, including remote equipment hashes.
    // A null bike is never admitted to a race.
    const BuiltBike* bike(u8 id) const;
    const Rules& rules() const { return rules_; }
    std::string problem(u8 id) const;
    std::string grid_problem(bool include_self = true) const;
    void refresh();
    Round load(const net::Event&);

private:
    net::Session& session_;
    gt4r::db::SpecDb& db_;
    const game::Catalog& catalog_;
    const net::OnlineDisc disc_;
    Rules rules_;
    u32 revision_ = 0;
    std::string error_;
    struct Record {
        Bytes wire;
        u32 vote = 0;
        std::optional<BuiltBike> bike;
        std::string error;
    };
    mutable std::map<u8, Record> records_;
    const Record& record(u8 id) const;
    void validate(const Rules&) const;
};
} // namespace tt::online
