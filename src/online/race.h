#pragma once
#include "online/lobby.h"
#include "tt/step_record.h"
#include <deque>

namespace tt::online {

// The TT simulation is repeatable from a checkpoint. The host decides one
// set of controls per step. Guests ride immediately, then replay only the
// unconfirmed steps if the host saw different controls or a retirement.
class Race {
public:
    using Pad = tt::motion::PadFrame;
    enum class Phase { Loading, Countdown, Riding, Over };
    struct Result {
        int place = 0, laps = 0;
        u32 time = 0, best = 0;
        bool out = false, ghost = false;
    };
    Race(net::Session&, const Round&, tt::race::Session&, int hold);
    void poll(); // once a displayed frame, even over the menu and results
    int due() const;
    void step(const Pad&, bool manual);
    void leave();
    Phase phase() const { return phase_; }
    const std::string& message() const { return message_; }
    const Round& round() const { return round_; }
    const Result& result(int i) const { return official_.riders.at(i); }
    bool results() const;
    bool finished() const;
    u32 simulated() const { return tick_; }
    u32 confirmed() const { return confirmed_; }
    u32 corrections() const { return corrections_; }
    u32 digest() const;
    int seconds_left() const;
private:
    friend struct RaceProbe; // tests/test_online.cpp
    // Only the first 16 bytes drive TT. The 16 button bytes are
    // four-wheel commands. No part of an in-memory object is sent.
    using Input = std::array<u8,16>;
    struct Frame {
        std::array<Input,kPlayers> controls{};
        u16 out = 0, ghost = 0; // a bit per player
        bool operator==(const Frame&) const = default;
    };
    struct Decision {
        Frame frame;
        u32 checksum = 0;
    };
    struct Outcome {
        std::array<Result,kRiders> riders{};
        u32 checksum = 0;
    };
    struct Prediction {
        tt::race::Session::Snapshot before;
        Frame frame;
        Outcome after;
        std::unique_ptr<tt::motion::StepRecord> record;
        // A step that took earlier results is never confirmed as it stands.
        bool reused() const { return record && record->reused; }
    };
    net::Session& session_;
    const Round& round_;
    tt::race::Session& race_;
    const u32 hold_;
    Phase phase_ = Phase::Loading;
    std::string message_;
    double opened_, last_heard_, start_ = 0;
    u32 tick_ = 0, confirmed_ = 0, corrections_ = 0, first_finish_ = 0;
    bool go_ = false;
    bool reuse_ = false; // corrections are frequent enough to keep step records
    u8 missed_ = 0; // the last eight decisions, a set bit for each wrong guess
    u16 retired_ = 0;
    Outcome official_;
    Frame last_;
    std::array<Input,kPlayers> wire_{}; // the controls of the last decision on the ordered channel
    // Guest datagrams repeat recent samples. A delayed change may be
    // applied on the next step, never to a step already committed.
    static constexpr u32 kHistory = 6, kWindow = 30;
    static_assert(kPlayers <= 16);
    std::array<std::map<u32,Input>,kPlayers> pending_;
    std::array<u32,kPlayers> next_input_{};
    std::deque<Input> sent_;
    std::deque<Decision> received_;
    std::deque<Prediction> predicted_;
    void read(const net::Event&);
    void receive(const net::Event&);
    void send(const Input&);
    void reconcile();
    Frame forecast() const;
    void predict(const Frame&, std::unique_ptr<tt::motion::StepRecord>);
    Outcome simulate(const Frame&, tt::motion::StepRecord* = nullptr);
    void confirm(const Frame&, const Outcome&, u32 checksum);
    void abort(std::string reason);
    static Input encode(Pad pad, bool manual);
    static Pad decode(const Input&);
};
} // namespace tt::online
