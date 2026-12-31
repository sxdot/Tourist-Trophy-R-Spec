#pragma once

#include "tt/bike_ground.h"
#include "tt/bike_parameters.h"
#include "tt/riding_form.h"
#include "tt/bike_traffic.h"
#include "tt/bike_contact.h"
#include "tt/bike_driver.h"
#include "gt4r/sim/collide.h"
#include "gt4r/sim/rules_input.h"
#include <functional>

namespace tt::motion {
using PadFrame = gt4r::sim::rules::PadFrame;
// 30AA90 runs at both placement and recovery. Only an automatic
// transmission, a computer driver or source 1 starts with the delay.
inline gt3r::u8 reset_shift_lock(Record state) {
    const auto transmission=state.byte(0x462);
    return state.byte(0x486)==1 || state.byte(0x487) || transmission==0 || transmission==2?12:0;
}
struct BalanceGains { F error,rate; };
BalanceGains form_balance(const Form& form,const Fields& tuning);

struct Start {
    // Renderer coordinates at the surface. Heading 0 looks along -Z.
    float x{}, y{}, z{}, heading{}, speed{};
    unsigned slot{};
    bool manual{}, separate{}, auto_tuck=true;
    Form form{};
};
struct DriverFrame {
    const gt4r::sim::ai::CourseLines& lines;
    const RoadGround& road;
    int elapsed;
    bool front, rear;
    F leader_speed, leader_contact;
};
struct StepRecord;
struct Machine {
    BikeParameters params;
    Fields state{0x90c}, driver{0xf0}, view{0x30}, feedback{16}, profile{0xe0};
    Fields hull{0x60};
    gt3r::Bytes points;
    Start start{};
    ContactPatch patch{};
    int pace=0, limit=0;
    bool signal_pit=true; // conductor slot 51, false in License and Training
    bool inhibit_weight_shift=false; // C+20A35, independent of the rider's strict judgment
    int driver_grip=0; // signed extra grip, only under automatic control
    const BikeRules* rules=&default_rules();
    bool event_setup=true; // pre-event-equipment logs skipped wear on driver targets
    gt3r::rules::Driving event_driver; // rebuilt each tick for custom offline riders
    const Fields* wear=nullptr; // points to the session's event settings
    Conditions conditions()const;
    Input input() const;
    void equip(const gt4r::sim::Spec& spec, ByteSpan car);
    void place(const RoadGround& ground, Start at);
    void configure(const gt4r::course::AiData& data,const gt4r::sim::ai::CourseLines& lines,bool cpu,Record event,bool experience=true);
    void start_pace(int kmh,F length);
    void handover(const gt4r::sim::ai::CourseLines& lines);
    void time_limit(const gt4r::sim::ai::CourseLines& lines);
    void finish(int mode,Record event);
    void plan(const DriverFrame& context,unsigned kind);
    void prepare(const PadFrame& frame,float lap,const DriverFrame* context=nullptr);
    void track(const RoadGround& ground);
    void distance(const RoadGround& ground);
    void accept(Fields& pose,const RoadGround& ground);
};

// The runway must outlive a Field. All slots sample the same preceding
// state before the simultaneous wall / vehicle collision pass.
struct Field {
    explicit Field(const gt4r::course::Runway& road);
    RoadGround ground;
    gt4r::sim::collide::Walls walls;
    gt4r::sim::ai::CourseLines lines;
    float length;
    bool ghost_slot=false;
    unsigned no_contact=0; // high-latency online entries, one bit per bike
    u32 ghost_seed=1; // before the second slot's two wheel draws this tick
    void ghost_draws();
    u32 seed=1,steps=0;
    Pairs pairs{};
    std::vector<Machine> bikes;
    std::vector<gt4r::sim::collide::Body> bodies;
    std::vector<gt4r::sim::collide::Hit> hits;
    RaceLimits penalties{};
    bool judging=false, pursuit=false;
    bool side_by_side=true; // a large grid's bikes on several threads. The result is the same either way
    // work(i) for every bike, side by side in a grid of more than six. It may write to bike i alone.
    void each(const std::function<void(size_t)>& work) const;
    void course(const gt4r::course::AiData& data);
    void rebuild();
    void reset(size_t index,const ContactPose* pose=nullptr);
    void report_contact(size_t index,int kind,int part,F strength);
    void integrate();
    void near();
    // A record takes the results of its last simulation of this step.
    void tick(std::span<const PadFrame> frames,StepRecord* record=nullptr);
};
} // namespace tt::motion
