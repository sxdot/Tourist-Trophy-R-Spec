#pragma once

#include "tt/bike_motion.h"
#include <array>
#include <optional>
#include <span>
#include <string>

namespace tt::timing {
inline constexpr int kField=32; // the most riders of a race
using motion::Record;
using motion::F;
using gt3r::u32;
using gt3r::u8;

// 3A3838 → 2F1538, 30B800. Keep the integer grid position and
// positive lap count separate from the fractional timing gate.
struct TestGrid {
    int distance;
    int crossings;
    static TestGrid from(F length,F start,int offset);
};

// A preview uses the simple pause dialog. While the dialog is open
// it owns the pad (378000). During the ride Start wins over Select
// because the new fade is already active at 33D9B0.
enum class PreviewAction { None, Pause, Resume, Exit };
constexpr PreviewAction preview_action(bool paused,bool start,bool select,bool cancel) {
    if(paused)return select || cancel?PreviewAction::Resume:PreviewAction::None;
    if(start)return PreviewAction::Exit;
    return select?PreviewAction::Pause:PreviewAction::None;
}

// RaceOrganization +D4/+D8. A nonnegative countdown owns the exit,
// even if another request changes the result code while it is running.
struct ExitFade {
    F remaining=F(-1.f),duration=F(1.f);
    bool active() const {return remaining>=F(0.f);}
    bool done() const {return remaining==F(0.f);}
    void start(float seconds=.5f);
    void replay(u32 steps_left);
    void step();
    F light() const;
    int black() const; // black overlay weight, 0..128
};

// RaceDisplay::vf54 and vf55. Keep all three timers in each entry
// so a replay seek or spectator change can restore a partially faded
// panel. Normal mode uses only the lap/section notice.
struct PanelFade {
    F level=F(1.f),remaining{};
    void step(F fade_time=F::raw(0x3e199999));
};

// RaceDisplay+224C. The MM:SS clocks and the lower warning line
// have independent lifetimes. Keep both the message and its oscillator
// in the entry so rendering a paused frame cannot advance either.
struct StatusLine {
    enum Kind { None, WrongWay, Throttle, Ready, Penalty };
    Kind kind=None;
    int seconds=0;
    F phase{},blink{},remaining{};
    int cycles=-1;
    bool visible=false,soft=false;
    void step(Record state,bool allowed,bool cone_test);
    F level() const { return visible?blink:F{}; }
};

// RaceChallengeDisplay owns a three-line pit board beside the clocks.
// Only changes to the seconds counter replace its cards and play a tone.
struct ChallengeBoard {
    enum Tone { Silent=0, Final=0x28, Zero=0x29, Lost=0x2a, Gap=0x3d, Count=0x3e, Lead=0x3f };
    static const char* effect(Tone);
    PanelFade fade{F{}};
    int seconds=-1;
    std::string order,value;
    bool urgent=false;
    Tone interval=Silent,count=Silent;
    // 38CF74 gates only the split chime on display mask 0x10.
    std::array<Tone,2> tones(bool show_time) const {return {show_time?interval:Silent,count};}
    void step(int laps,int crossing,int place,int limit,int ticks,std::optional<int> gap_ms={});
};

struct RacePanels {
    PanelFade times,place,notice{F{}},gap{F{}};
    int gap_ms=0,gap_laps=0;
    void difference(int ms,int laps=0);
    int section=0; // 1-based for the T label, zero for a lap
    enum class Cue { Start, Lap, Split };
    void call(Cue,int number=0);
    void step();
};

// RaceOrganization +C0..CC, separate from the lap clock. A caller
// running fixed simulation ticks omits the opening hold (RO+BC).
struct ArcadeClock {
    F remaining{};
    bool enabled=false;
    ExitFade fade;
    void arm(int seconds);
    void step(Record player);
    int display() const;
    int ticks() const;
    bool warning() const {return enabled && remaining<=F(180.f);}
    bool expired() const {return enabled && remaining<=F{};}
};

struct Rider {
    F station,previous,share,scale;
    int crossings,back;
    u32 stamp;
    u8 type,source,driver;
    bool pit,finished;
    static Rider read(Record state);
    int laps() const { return crossings-(finished?0:back); }
    // 2E5E70, sampled at zero for rank and the crowd sound gates.
    F distance() const {
        const F w=F{}+share;
        return previous*w+station*(F(1.f)-w);
    }
};

// 2FCE50, immediately after the crossing callbacks. The accumulated
// count and the visible wrong-way signal have different gates.
struct Direction {
    int count;
    u8 flags,warning;
};
Direction direction(Record state,bool backwards,bool contact);

struct Gap { int laps; F metres; };
struct Pace {
    F slow,start_slow,full_slow,fast,start_fast,full_fast,overall;
    F interval,dead,span,adjust;
    static Pace setup(Record event,bool enabled);
    static Pace read(Record values);
    std::array<F,11> values() const;
};
struct Scales {
    std::array<F,kField> factor{};
    int player=-1,anchor=-1;
    F carry{1.f};
};

struct Field {
    int count;
    F length;
    bool finish_first,rolling;
    std::array<int,kField> order;
    std::array<Rider,kField> riders;
    Gap gap(int a,int b) const;
    int compare(int a,int b) const;
    void rank();
    // Modes 0..2 compare riders in pairs. Modes 3 and 4 first choose a
    // computer rider and then adjust around its time scale.
    Scales pace(const Pace& rule,int mode) const;
    F pair(const Pace& rule,int reference,int bike,F chain,F& scale) const;
};

struct Clock {
    u32 race,elapsed;
    bool await_line=false; // C+20A2B, separate from the per-rider crossing count
    void advance(bool held,bool before_line);
};

struct Course {
    F length,start,goal;
    std::array<F,15> sector{};
    unsigned sectors=0;
};
struct Gate {
    enum Kind { Split, Start, Lap, Section, Goal } kind;
    int index,sector;
    u32 ticks,ms,duration,left;
    F fraction;
};
struct Progress {
    F history,speed;
    int crossings;
    u8 sector,back,mark;
    bool reverse=false,wrapped=false;
    std::array<Gate,3> gates{};
    unsigned count=0;
};
Progress cross(const Course& course,const Rider& rider,F previous,u8 sector,u8 mark,u32 clock,u32 offset=0);
bool ends(int lap,u32 ms,u32 laps,u32 minutes,bool leading,bool leader_done);
int finish_driver(int mode,const Rider& rider,bool open);


struct Lap {
    u32 stamp,best;
    int number,driver;
    bool finish;
};
Lap score(const Rider& r,u32 stamp,u32 elapsed,u32 best,int number,u8 flags,int lap,
          u32 laps,u32 minutes,bool leading,bool leader_done,bool open);

constexpr u32 no_time=359999999;
// The previous gate belongs to a rider. The sorted arrivals belong
// to a gate and its newest lap. The best interval belongs to a pair.
struct SectorTime {
    u32 delta=no_time,best=no_time;
    int best_lap=-1;
};
struct Split {
    int lap=-1,count=0,frozen=0;
    std::array<u32,kField> time;
    // 2FB768 never initializes the unused IDs. A shorter time
    // inserted earlier on the same tick can expose such a byte.
    static constexpr u8 unused=0xff;
    std::array<u8,kField> slot;
    Split(int index=-1,int riders=0,int posted=0):lap(index),count(riders),frozen(posted) {
        time.fill(no_time);
        slot.fill(unused);
    }
    int record(int rider,int index,u32 ms,u32& last,SectorTime& sector);
    struct Differences {
        struct Event {int rider,ms;};
        std::array<Event,kField> events{};
        int count=0;
    };
    Differences post(std::span<const int> places);
};

// 36BBF8, 36BC28 and 3708F0 store elapsed times from the start
// of one lap. These are different from the individual sector records.
struct LapTimes {
    std::array<u32,16> elapsed;
    u32 total=no_time;
    LapTimes() {elapsed.fill(no_time);}
    void improve(const LapTimes& lap) {
        if(total==no_time || lap.total<total)*this=lap;
    }
};

} // namespace tt::timing
