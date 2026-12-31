#pragma once

#include "tt/tuning.h"
#include "tt/bike_traffic.h"
#include "tt/race_timing.h"
#include "game/data/event_rules.h"
#include "gt4r/base/program_random.h"
#include "gt4r/race/replay_file.h"
#include <string_view>
#include <optional>

namespace tt::motion { struct Start; }

namespace tt::race { class Session; struct Rules; }
namespace tt::game {
enum class Mode { Single, Duel, TimeTrial, Battle, Practice, License, Challenge, Championship, Free };

// Only the part of a ride that determines the starting field and its
// simulation. No callback or open project belongs to a stored replay.
struct RidePlan {
    gt3r::rules::Options behavior; // optional offline Event creator preset
    int event_minutes=0,event_catch_up=-1; // 0 laps-based, -1 disc pace
    Mode mode=Mode::Single;
    std::string track="tt_tsukuba", model="ttsu0020";
    int paint=0, laps=2, opponents=3;
    int level=2; // legacy replay metadata, never a driver multiplier
    std::string second="ttya0030";
    int second_paint=0;
    std::vector<std::string> grid;
    std::vector<int> places;
    bool manual=false, manual2=false, separate=false, auto_tuck=true;
    bool separate2=false, auto_tuck2=true;
    void control_mode(int player,std::string_view name);
    void controls(motion::Start& start,int player) const;
    bool championship=false, photo=false, standing=false, line=false;
    bool course_start=true;
    bool solo_recording=false; // no shadow motorcycle in a one-entry Free Run playback
    bool school_ghost_slot=false; // second School entry consumes wheel draws even when empty
    bool line_start=true; // earlier logs used fractional section starts and one height retry
    bool photo_start=true; // older Photo Ride recordings used the Free Run rollout
    // Older logs predate the event pace and wear paths. They replay
    // with the original fixed time step for every entry.
    bool event_rules=true;
    // New recordings resolve complete event equipment and the opening
    // tire grip. Older logs used the same stock bike in every event.
    bool event_setup=true;
    bool garage_condition=true; // earlier replays set the guard by mode alone
    bool from_garage()const{return mode==Mode::Championship || mode==Mode::Practice || mode==Mode::Free;}
    std::string qualifying_pool;
    gt4r::sim::Equipment equipment(gt4r::db::SpecDb&,const tour::Events&,const std::string& label,
                                    size_t slot,bool preview=false)const;
    // Logs made before the class grip table was connected use 0%.
    bool class_grip=true;
    bool strict_judgment=false;
    unsigned active_steering=0; // one bit per controller
    std::array<unsigned,2> steering_type{}; // entry +1171 for each player
    int handicap=0,boost=1,tire_damage=0;
    int penalty=0; // custom Event Creator duration
    int arcade_penalty=-1; // -1 keeps the event row for older recordings
    bool row_limits=true;
    unsigned signs=0;
    void start_signs(gt4r::ProgramRandom&,gt3r::u32 timer,const RidePlan* recording,bool guide);
    std::string event;
    tour::Gear gear;
    // The disc's events have four entries. A field of our own can use
    // every seat of the traffic and collision tables.
    static constexpr int max_opponents=timing::kField-1;
    std::array<std::optional<tour::Gear>,max_opponents> rider_gear{};
    tour::Tune tune;
    tour::ArcadeTune arcade;
    std::array<int,max_opponents> paints{};
    std::array<int,4> plates{-1,-1,-1,-1}; // by entry, independent of grid order. A larger grid has none past these
    int plate(size_t slot)const {return slot<plates.size()?plates[slot]:-1;}
    std::string mode_name()const;
    int submode()const;
    tt::race::Rules rules(const tour::Events&)const;
    // The timing order can differ from both the starting grid and the
    // challenge verdict. Keep one result per entry, player first.
    std::optional<tour::Finish> result(const tt::race::Session&,const std::string& bike,bool retired=false)const;
    static tour::Distance distance(const tt::race::Session&);
    static std::vector<gt3r::s64> qualifying_laps(const tt::race::Session&);
    // Before timed qualification, the quick grid shows the other
    // entries first and the player last. Race storage keeps slot 0.
    size_t quick_slot(size_t row) const {return row==grid.size()?0:row+1;}
    bool can_restart() const {return mode!=Mode::TimeTrial && (mode!=Mode::Free || photo);}
    bool quick_tune() const {return mode==Mode::Single || mode==Mode::Duel || mode==Mode::TimeTrial;}
    bool split() const {return mode==Mode::Battle;}
    size_t entries()const{return split()?2:1+grid.size();}
    const std::string& entry_model(size_t slot)const {
        if(!slot)return model;
        if(split() && slot==1)return second;
        return grid.at(slot-1);
    }
    bool timed() const {return mode==Mode::TimeTrial || mode==Mode::Practice || mode==Mode::Free;}
    bool allows_lap_ghost() const {return timed() && grid.empty() && !photo;}
};

class GhostLap;
struct RideLog {
    using File=gt4r::race::ReplayFile;
    static constexpr gt3r::u32 kSetup=0x31535454, kPads=0x31505454, kGhost=0x31475454; // TTS1, TTP1, TTG1
    // Sparse zero-based input indices with an extra pair of wheel
    // draws at the line. Older solo files have no TTW1 chunk.
    static constexpr gt3r::u32 kWheels=0x31575454;
    static constexpr gt3r::u32 kGhostStart=0x31425454; // TTB1, copied best run
    // Instant replay restarts the same race manager. A file opened in
    // Theater starts fresh, so these previous bests stay in memory.
    std::vector<timing::LapTimes> lap_records;
    struct Step {
        std::array<motion::PadFrame,2> ports{};
        gt3r::u8 reset=0;
        bool ghost_advance=false;
    };
    RidePlan plan;
    std::vector<Step> countdown, steps;
    gt3r::u32 time=0, best=0;
    size_t first=0,last=0; // input boundaries of the best lap, half-open
    // 376390 has already promoted a lap when Quick opens a full
    // replay. Identify the matching input interval independently of
    // the result measured while playing it back.
    struct Lap {
        size_t first,last;
        gt3r::u32 time;
        bool operator==(const Lap&)const=default;
    };
    struct GhostStart {
        Lap lap;
        // 2FFB48 uses the hardware clock. TT saves these two springs
        // with the crossing. Their previous values are part of the pose.
        static constexpr std::array<gt3r::u32,6> offsets{0x120,0x124,0x8e8,0x214,0x218,0x8ec};
        std::array<gt3r::u32,6> wheels{};
        bool valid()const;
        void restore_wheels(gt3r::Bytes& bike)const;
    };
    std::optional<GhostStart> replay_ghost;
    Lap lap()const{return {first,last,best};}
    Lap ghost_lap()const{return replay_ghost?replay_ghost->lap:lap();}
    std::vector<gt3r::u32> picture;
    bool has_lap()const{return best && first<last && last<=steps.size();}
    bool compatible(const RidePlan&)const;
    bool same_signs(const RidePlan&,int count)const;
    void hold(tt::race::Session&,const Step&,int remaining);
    void begin_playback(tt::race::Session&)const;
    bool play_hold(tt::race::Session&)const;
    void record(tt::race::Session&,const Step&);
    // Shared by live recording and replaying a complete original
    // session. The two start with different numbers of saved steps.
    void observe_lap(const tt::race::Session&,bool was_running);
    // With the matching best attached, its line handler owns the
    // extra wheel draws. Otherwise use the recorded draw schedule.
    bool play(tt::race::Session&,GhostLap* ghost=nullptr)const;
    File file(const tour::Events&,bool ghost)const;
    static RideLog read(const tour::Events&,const File&);
    static RideLog decode(const tour::Events&,gt3r::ByteSpan);
    static RideLog load(const tour::Events&,const std::string& path);
    static void save(File& file,const std::string& directory,const std::string& path,const std::string& title);
private:
    size_t start=0;
};
} // namespace tt::game
