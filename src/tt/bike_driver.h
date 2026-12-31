#pragma once

#include "tt/bike_motion.h"
#include "game/data/driver_profile.h"
#include "gt4r/sim/ground.h"
#include "gt4r/sim/ai/course_lines.h"

namespace tt::motion {
// 437788. Race starts use line 6 on all US courses.
bool line_start(const gt4r::sim::ai::CourseLines&,F station,gt4r::sim::ai::CourseLines::StartPlace&);

// US driver profile from a course set or a built-in set, the bike
// specification, event percentages (C+238E0) and initialized tuning.
// Preserve bytes outside the fields TT actually writes.
struct DriverSetup {
    gt3r::Bytes profile;
    F corner,brake,alongside;
};
void apply_driver_event(DriverSetup& setup, Record event, unsigned cls);
DriverSetup driver_setup(Record set, Record previous, Record parameters, Record settings, Record event, bool apply_event);
struct RaceDriver {
    Input bike;
    Record profile; // C+240FC table, indexed by F+460
    const gt4r::sim::ai::CourseLines& course;
    int elapsed_ms,delay_s;
    bool solo,wear,hit_front,hit_rear;
    int limit_kmh;
    F leader_speed,leader_contact;
    bool before_clearance=false;
    const gt3r::rules::Driving* event_driver=nullptr;
    const gt4r::sim::RoadGround* road=nullptr;
};

struct Decision {
    gt3r::Bytes driver,state;
    F look,yaw,ratio,brake_distance,brake_to;
    bool advanced=false,banked=false,braking=false,corner=false,shadow=false,following=false;
};
Decision decide(const RaceDriver& race);
Decision idle_driver(const RaceDriver& race);
// 434290. Resolve both speed targets when entering a line, before
// the first decision. Also used when the driver changes lines.
gt3r::Bytes enter_line(const RaceDriver& race);
F hold_speed(const Input& b,F speed);
struct Suggestion {
    u8 gear,braking;
};
int gear_for_speed(const Input& b,F speed);
Suggestion suggestion(const Input& b);
struct Runup {
    F throttle;
    u8 rising;
};
Runup launch_throttle(const Input& b,int countdown);
struct Applied {
    F throttle,rate,steer,brake;
    u8 reverse,flags,lock;
};
Applied apply_driver(const Input& b);

struct BankRequest {
    F request,ratio,stick;
};
BankRequest aim_bank(const Input& b,F yaw);
} // namespace tt::motion
