#include "online/race.h"
#include "gt4r/save/codec.h"
#include "base/log.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace tt::online {
namespace {
constexpr u32 kRate = 60, kRunout = 30 * kRate;
constexpr double kLoadTimeout = 30000, kFrameTimeout = 8000;
bool trace() { return std::getenv("TTR_TRACE_ONLINE") != nullptr; }
} // namespace

Race::Race(net::Session& s, const Round& round, tt::race::Session& race, int hold)
    : session_(s), round_(round), race_(race), hold_(u32(hold)), opened_(s.now()), last_heard_(opened_) {
    if (hold < 0 || !s.joined() || s.in_lobby() || !race.rules.online ||
        race.entries.size() != round.seats.size() || round.seats.size() > kRiders ||
        round.humans > kPlayers || round.local < 0 || round.local >= round.humans || round.humans != race.rules.players ||
        round.seats.at(round.local).id != s.my_id()) throw gt3r::FormatError("Incomplete online race");
    for (int i = 0; i < round.humans; ++i)
        last_.controls[i] = encode({}, round.seats[i].bike.choice.manual);
    for (size_t i = 0; i < round.seats.size(); ++i)
        official_.riders[i].place = round.seats[i].place + 1;
    if (trace()) LOG_INFO("TT online loaded seat=%d riders=%zu players=%d course=%s laps=%d hold=%d",
        round.local, round.seats.size(), round.humans, round.rules.course.c_str(), round.rules.laps, hold);
    session_.loaded();
    session_.poll();
}

Race::Input Race::encode(Pad p, bool manual) {
    p.flags &= 31;
    if (p.kind > 6) p.kind = 0;
    p.steer = std::clamp<int>(p.steer, -4096, 4096);
    p.shift = std::clamp<int>(p.shift, -1, 1);
    p.throttle = std::min<u16>(p.throttle, 4096);
    p.brake = std::min<u16>(p.brake, 4096);
    p.back = std::min<u16>(p.back, 4096);
    p.third = std::min<u16>(p.third, 4096);
    p.nitrous &= 15; // tuck, lean forward/back, look behind
    p.b6 = 0;
    p.count = u8(manual); // TT has no pit mailbox
    std::array<u8,32> data{};
    p.to_bytes(data.data());
    Input out{};
    std::copy_n(data.begin(), out.size(), out.begin());
    return out;
}

Race::Pad Race::decode(const Input& in) {
    std::array<u8,32> bytes{};
    std::copy(in.begin(), in.end(), bytes.begin());
    bytes[3] = 0;
    return Pad::from_bytes(bytes.data());
}

void Race::send(const Input& in) {
    sent_.push_front(in);
    if (sent_.size() > kHistory) sent_.pop_back();
    net::Writer w;
    w.u32_(round_.revision);
    w.u32_(tick_);
    for (const auto& p : sent_) w.bytes(p);
    session_.send_race_data(w.data);
}

void Race::receive(const net::Event& e) {
    net::Reader r(e.race_data);
    if (r.u32_() != round_.revision) return;
    const auto tick = r.u32_();
    auto sample = [&]() {
        Input input{};
        const auto bytes = r.bytes(input.size());
        if (r.ok()) std::copy(bytes.begin(), bytes.end(), input.begin());
        return encode(decode(input), input[3] != 0);
    };
    if (session_.is_host()) {
        const int i = round_.slot(e.player);
        if (i <= 0 || i >= round_.humans || !r.ok() || tick > tick_ + kWindow ||
            (tick < tick_ && tick_ - tick > kWindow) || !r.remaining() ||
            r.remaining() % sizeof(Input) || r.remaining() > kHistory * sizeof(Input)) return;
        for (u32 j = 0; j <= tick && tick - j >= next_input_[i] && r.remaining(); ++j)
            pending_[i].try_emplace(tick - j, sample());
    } else {
        // This is the host's ordered channel. A gap here cannot be
        // repaired by guessing positions or continuing a different race.
        if (e.player || tick != confirmed_ + received_.size() || received_.size() >= 512)
            return abort("Lost the host's race sequence");
        Decision d;
        d.frame.out = r.u16_();
        d.frame.ghost = r.u16_();
        const u16 changed = r.u16_();
        for (int i = 0; i < round_.humans; ++i)
            if (changed & (1u << i)) wire_[i] = sample();
        d.frame.controls = wire_;
        d.checksum = r.u32_();
        if (!r.ok() || !r.at_end() || (d.frame.out | d.frame.ghost | changed) >= (1 << round_.humans))
            return abort("Invalid race update");
        received_.push_back(d);
        last_heard_ = session_.now();
    }
}

void Race::read(const net::Event& e) {
    using K = net::Event::Kind;
    switch (e.kind) {
    case K::Go:
        if (phase_ == Phase::Loading) {
            start_ = e.start_at_ms;
            last_heard_ = session_.now();
            phase_ = Phase::Countdown;
        }
        break;
    case K::RaceData: receive(e); break;
    case K::Retire:
        if (const int i = round_.slot(e.player); i >= 0 && i < round_.humans && !result(i).time)
            retired_ |= u16(1u << i);
        break;
    case K::Disconnected:
    case K::Rejected:
        message_ = e.text.empty() ? "Connection lost" : e.text;
        phase_ = Phase::Over;
        break;
    case K::Lobby:
        phase_ = Phase::Over;
        break;
    default: break;
    }
}

void Race::poll() {
    if (phase_ == Phase::Over) return;
    session_.poll();
    while (phase_ != Phase::Over) {
        const auto e = session_.next_event();
        if (!e) break;
        read(*e);
    }
    if (phase_ == Phase::Over) return;
    if (!session_.joined()) return abort("Connection lost");
    const double now = session_.now();
    if (phase_ == Phase::Loading) {
        if (now - opened_ > kLoadTimeout) return abort("Timed out waiting for the grid");
        if (session_.is_host() && !go_) {
            if (int(session_.players().size()) != round_.humans || retired_) return abort("A player left during loading");
            if (session_.all_loaded()) {
                session_.go(u32(std::clamp(600.0 + 2 * session_.rtt_ms(), 1000.0, 3000.0)));
                go_ = true;
                session_.poll();
            }
        }
        return;
    }
    if (phase_ == Phase::Countdown) {
        if (session_.race_start_ms() > 0) start_ = session_.race_start_ms();
        if (now >= start_) phase_ = Phase::Riding;
    }
    if (!session_.is_host()) {
        reconcile();
        if (!finished() && now - last_heard_ > kFrameTimeout) abort("Host stopped sending race updates");
    }
}

int Race::due() const {
    if (phase_ != Phase::Riding || finished()) return 0;
    // Predict far enough ahead for the sample to reach the host. The
    // opening absorbs the initial lead. Never run an unbounded catch-up.
    const int lead = session_.is_host() ? 0 : std::clamp(int(std::ceil(session_.rtt_ms() * .03)) + 2, 2, 15);
    const double elapsed = (session_.now() - start_) * .001 * kRate;
    const double target = std::max(elapsed + lead, double(confirmed_ + received_.size()));
    int count = int(std::clamp(target - tick_, 0., 12.));
    if (!session_.is_host()) count = std::min(count, int(kWindow - predicted_.size()));
    return count;
}

Race::Frame Race::forecast() const {
    auto f = last_;
    // Hold the last known axes and rider buttons. A gear change is an edge.
    for (auto& control : f.controls) control[2] = 0;
    return f;
}

u32 Race::digest() const {
    net::Writer w;
    w.u32_(race_.clock.race);
    w.u32_(race_.field.seed);
    for (size_t i = 0; i < round_.seats.size(); ++i) {
        const auto& b = race_.field.bikes[i];
        w.u32_(gt4r::save::crc32(b.state.bytes));
        w.u32_(gt4r::save::crc32(b.driver.bytes));
        w.u32_(race_.entries[i].time);
        w.u32_(race_.entries[i].best);
    }
    return gt4r::save::crc32(w.data);
}

Race::Outcome Race::simulate(const Frame& f, tt::motion::StepRecord* record) {
    std::array<Pad,kRiders> pads{};
    race_.field.no_contact = f.ghost | f.out;
    for (int i = 0; i < round_.humans; ++i) {
        auto& b = race_.field.bikes[i];
        const bool out = (f.out >> i) & 1;
        b.state.byte(0x461, u8(out));
        if (!out && !race_.entries[i].finished) {
            pads[i] = decode(f.controls[i]);
            b.start.manual = f.controls[i][3];
            b.state.byte(0x462, u8(b.start.manual));
        }
    }
    const auto frames = std::span(pads).first(round_.humans);
    if (tick_ < hold_) race_.hold(frames, int(hold_ - tick_), record);
    else race_.tick(frames, record);
    ++tick_;
    Outcome outcome{};
    bool check = tick_ == 1 || tick_ % kRate == 0;
    for (size_t i = 0; i < round_.seats.size(); ++i) {
        const auto& e = race_.entries[i];
        auto& row = outcome.riders[i];
        row = {e.place, e.laps, e.time, e.best, bool((u32(f.out) >> i) & 1), bool((u32(f.ghost) >> i) & 1)};
        if (e.finished && !official_.riders[i].time) check = true;
    }
    if (check) outcome.checksum = digest();
    return outcome;
}

void Race::confirm(const Frame& f, const Outcome& o, u32 checksum) {
    if (checksum && checksum != o.checksum) return abort("Race out of sync. Check both copies and mods.");
    last_ = f;
    ++confirmed_;
    for (int i = 0; i < round_.humans; ++i) {
        const auto& row = o.riders[i];
        if (row.time && !result(i).time && !first_finish_) first_finish_ = confirmed_;
        if (trace() && (row.out != result(i).out || (row.time && !result(i).time)))
            LOG_INFO("TT online seat=%d rider=%d tick=%u time=%u out=%d", round_.local, i, confirmed_, row.time, int(row.out));
    }
    official_ = o;
    if (trace() && (confirmed_ == 1 || confirmed_ % 120 == 0 || finished()))
        LOG_INFO("TT online seat=%d tick=%u hash=%08x corrections=%u", round_.local, confirmed_, o.checksum, corrections_);
}

void Race::predict(const Frame& f, std::unique_ptr<tt::motion::StepRecord> record) {
    if (!reuse_) record.reset();
    else if (!record) record = std::make_unique_for_overwrite<tt::motion::StepRecord>();
    auto before = race_.capture();
    if (record) record->reused = 0;
    Outcome after;
    try {
        after = simulate(f, record.get());
    } catch (const std::exception&) {
        // Nothing but a result taken again may be to blame. Then ride all
        // the guesses in full, from the last confirmed state.
        if (!(record && record->reused) && std::ranges::none_of(predicted_, &Prediction::reused)) throw;
        reuse_ = false;
        missed_ = 0;
        const auto steps = std::exchange(predicted_, {});
        if (!race_.restore(steps.empty() ? before : steps.front().before)) return abort("Could not restore race");
        tick_ = confirmed_;
        for (const auto& step : steps) predict(step.frame, nullptr);
        return predict(f, nullptr);
    }
    if (record) record->filled = true;
    predicted_.push_back({std::move(before), f, after, std::move(record)});
}

void Race::reconcile() {
    // Records pay off only while most guesses are wrong. Otherwise steps
    // are simulated in full and the host's decisions confirm them for free.
    auto judge = [&](bool missed) {
        missed_ = u8(missed_ << 1 | u8(missed));
        const int count = std::popcount(missed_);
        if (count >= 4) reuse_ = true;
        else if (count <= 1) reuse_ = false;
    };
    // Consume every matching step without touching the live world. On
    // the first difference restore once, even when a burst arrived.
    // A step that took earlier results is simulated again in full, and
    // the ones after it from there. The state before the first prediction,
    // and every state checked with the host, is the work of full steps.
    while (!predicted_.empty() && !received_.empty()) {
        const auto& d = received_.front();
        const auto& p = predicted_.front();
        if (p.frame != d.frame || p.reused()) break;
        judge(false);
        confirm(d.frame, p.after, d.checksum);
        if (phase_ == Phase::Over) return;
        predicted_.pop_front();
        received_.pop_front();
    }
    if (predicted_.empty() || (received_.empty() && !finished())) return;
    if (!race_.restore(predicted_.front().before)) return abort("Could not restore race");
    bool missed = received_.empty();
    tick_ = confirmed_;
    auto previous = std::exchange(predicted_, {});
    for (auto& sample : previous) {
        // The client may already have ridden several steps beyond the
        // last official finish. Keep the world on the host's last step.
        if (finished()) break;
        if (!received_.empty()) {
            const auto d = received_.front();
            received_.pop_front();
            judge(sample.frame != d.frame);
            missed |= sample.frame != d.frame;
            confirm(d.frame, simulate(d.frame), d.checksum);
            if (phase_ == Phase::Over) return;
        } else {
            auto f = forecast();
            f.controls[round_.local] = sample.frame.controls[round_.local];
            predict(f, std::move(sample.record));
        }
    }
    corrections_ += missed;
}

void Race::step(const Pad& pad, bool manual) {
    if (phase_ != Phase::Riding || finished()) return;
    const auto mine = encode(pad, manual);
    auto f = forecast();
    f.controls[round_.local] = mine;
    if (!session_.is_host()) {
        send(mine);
        if (!received_.empty()) {
            const auto d = received_.front();
            received_.pop_front();
            confirm(d.frame, simulate(d.frame), d.checksum);
        } else if (predicted_.size() < kWindow) {
            predict(f, nullptr);
        }
        return;
    }
    f.ghost = 0;
    for (int i = 1; i < round_.humans; ++i) {
        const auto id = round_.seats[i].id;
        if (!session_.player(id) && !result(i).time) retired_ |= u16(1u << i);
        auto& q = pending_[i];
        if (const auto next = q.upper_bound(tick_); next != q.begin()) {
            // A burst can arrive entirely behind the predicted lead.
            // Use the freshest axes, preserving a missed shift edge once.
            const auto latest = std::prev(next);
            f.controls[i] = latest->second;
            for (auto edge = latest; edge != q.begin() && !f.controls[i][2];)
                f.controls[i][2] = (--edge)->second[2];
            next_input_[i] = latest->first + 1;
            q.erase(q.begin(), next);
        }
        const auto silent = tick_ + 1 - next_input_[i];
        if (silent > kRate / 2) f.controls[i] = encode({}, last_.controls[i][3]);
        const auto limit = round_.rules.ghost_ms;
        if (silent > kRate / 2 || (limit && session_.link(id).rtt_ms > limit)) f.ghost |= u16(1u << i);
    }
    f.out = retired_;
    const auto outcome = simulate(f);
    net::Writer w;
    w.u32_(round_.revision);
    w.u32_(tick_ - 1);
    w.u16_(f.out);
    w.u16_(f.ghost);
    // Sixteen riders send to fifteen copies 60 times a second: only the controls that moved.
    u16 changed = 0;
    for (int i = 0; i < round_.humans; ++i)
        if (f.controls[i] != wire_[i]) changed |= u16(1u << i);
    w.u16_(changed);
    for (int i = 0; i < round_.humans; ++i)
        if (changed & (1u << i)) w.bytes(f.controls[i]);
    wire_ = f.controls;
    w.u32_(outcome.checksum);
    session_.send_race_data(w.data);
    confirm(f, outcome, outcome.checksum);
}

bool Race::results() const {
    return result(round_.local).time || result(round_.local).out || finished();
}

bool Race::finished() const {
    if (first_finish_ && confirmed_ - first_finish_ >= kRunout) return true;
    for (int i = 0; i < round_.humans; ++i)
        if (!result(i).time && !result(i).out) return false;
    return true;
}

int Race::seconds_left() const {
    if (!first_finish_ || finished()) return 0;
    return int((kRunout - (confirmed_ - first_finish_) + kRate - 1) / kRate);
}

void Race::abort(std::string reason) {
    message_ = std::move(reason);
    LOG_WARN("TT online: %s", message_.c_str());
    leave();
}

void Race::leave() {
    if (phase_ == Phase::Over) return;
    if (session_.joined() && !session_.in_lobby()) {
        if (session_.is_host()) session_.lobby();
        else if (!result(round_.local).time) session_.retire();
        session_.poll();
    }
    phase_ = Phase::Over;
}
} // namespace tt::online
