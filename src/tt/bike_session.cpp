#include "tt/bike_session.h"
#include "tt/bike_recovery.h"
#include "tt/step_record.h"
#include "tt/bike_body.h"
#include "tt/bike_events.h"
#include "tt/bike_hull.h"
#include "tt/rider_torso.h"
#include "tt/race_judge.h"
#include "tt/bike_tire.h"
#include "gt4r/base/program_random.h"
#include "gt4r/race/posture_math.h"
#include "base/ee_math.h"
#include "base/parallel_for.h"

#include <algorithm>
#include <exception>

namespace tt::motion {
namespace collide=gt4r::sim::collide;
namespace ee=gt3r::ee;
// 30B284..30B40C. Use the same decimal precision and units as
// 3824F0, 3825F8 and 382580 in the rider pose path.
BalanceGains form_balance(const Form& form,const Fields& tuning) {
    const F angle=F::raw(0x3f490fd9)-riding::angle_setting(form,6);
    const F x=riding::length_setting(form,10)+ee::sin(angle)*F(.5f);
    const F y=ee::cos(angle)*F(.5f)-riding::length_setting(form,8);
    const F reach=ee::sqrt(x*x+y*y);
    const F mid=F::raw(0x3f15c28f),lo=F::raw(0x3f0e147a);
    u32 slot=0;
    F mix{};
    if(reach<mid) {
        slot=4;
        mix=reach<lo?F(1):F(1)-(reach-lo)/F::raw(0x3cf5c2a0);
    } else if(reach<F::raw(0x3f228f5c))
        mix=F(1)-(reach-mid)/F::raw(0x3d4cccd0);
    const auto blend=[&](u32 base) {return (F(1)-mix)*tuning(base+slot)+mix*tuning(base+slot+4);};
    return {blend(0x3360),blend(0x3370)};
}

Input Machine::input() const {
    return {state.read(),{params.bytes},driver.read(),rules->tuning.read(),rules->direct.read()};
}

void Machine::equip(const gt4r::sim::Spec& spec,ByteSpan car) {
    params=bike_parameters(spec,car);
    const auto start=gt3r::rd32(car,0x14);
    if(!start || start>=car.size() || !car[start] || car[start]>=128 || car.size()-start<4u+24u*car[start])
        throw gt3r::FormatError("Invalid motorcycle collision geometry");
    points.assign(car.begin()+start,car.begin()+start+4+24*car[start]);
}

void Machine::place(const RoadGround& road,Start at) {
    start=at;
    patch={};
    pace=limit=0;
    for (auto* q:{&state,&view,&driver,&feedback,&hull}) std::fill(q->bytes.begin(),q->bytes.end(),0);
    auto& s=state;
    const auto p=input().params;
    const F speed=ee::min(F(at.speed),p(0x101c));
    start.speed=speed.host();
    s.byte(0x460,at.slot);
    s.byte(0x462,at.manual);
    s.byte(0x463,1);
    s.put(0x464,1);
    s.put(0x468,s(0x464)*F::raw(0x3c888888));
    s.put(0x46c,60);
    s.put(0x4b8,-p(0x58));
    s.put(0x4bc,p(0x58));
    s.byte(0x4dd,1);
    s.put(0x4f4,p(0x48));
    s.put(0x4f8,p(0x4c));
    s.byte(0x546,reset_shift_lock(s.read()));
    s.half(0x620,0x7f7f);
    s.number(0x634,0x157529ff);
    s.half(0x66a,0xffff);
    s.put(0x6b0,-(rules->tuning(0x323c)*F::raw(0x411ccccc)));
    s.byte(0x4cc,1);
    s.byte(0x4cf,4);
    s.byte(0x4d7,8-at.slot);
    s.byte(0x505,17);
    s.byte(0x608,1);
    s.byte(0x69c,at.auto_tuck);
    s.byte(0x6b8,at.separate);
    const auto balance=form_balance(at.form,rules->tuning);
    s.put(0x6c0,balance.error);
    s.put(0x6c4,balance.rate);
    s.put(0x694,1);
    s.put(0x6a8,1);
    driver.byte(0x6f,128);
    s.put(0,at.x);
    s.put(4,-at.z);
    // 30A654 -> 34B3E0. First cast through the chassis origin.
    // The grid's height is only a hint (often zero). Use this contact
    // for both unloaded wheel queries, including on a sloping grid.
    const F probe[]{F(at.x),F(at.y)+F(2),F(at.z)};
    gt4r::sim::GroundHit centre;
    if(road.query(probe,centre)) {
        at.y=centre.point.y;
        s.number(0x4c8,(centre.cluster<<16)|(centre.triangle&0xffff)); // 30A66C
    }
    s.put(8,F(at.y)+p(0x3c));
    s.put(0x590,at.heading);
    view.put(0,at.heading);

    // 30A5D0 queries each end of the wheelbase once at zero camber.
    // 302AA0 supplies the road basis. Apply the ride-height difference
    // to the chassis only, then recalculate hub offsets (2E79D8).
    const auto matrix=[&](u32 offset,const Axes& basis) {
        for(u32 i=0;i<3;++i)
            for(u32 k=0;k<3;++k)s.put(offset+12*i+4*k,basis[i][k]);
    };
    matrix(0xc,axes({},{},s(0x590)));
    patch=find_ground(s,input(),road,true,signal_pit);
    for (u32 i=0;i<2;++i) {
        const u32 w=wheel_offset(i);
        if(s.bytes[0x750+0x34*i])s.put(w+0x8c,at.y);
        const F load=p(0x108c+4*i)/F(1)+p(0x358+0x74*i);
        s.put(w+0x3c,1);
        s.put(w+0x48,load);
        s.put(w+0x4c,load);
        // 30A368 initializes wear from the event before 434290
        // computes the two speed targets. P+32 == 4 bypasses it.
        const bool tread=event_setup && wear && p.byte(0x32)!=4;
        s.put(w+0x50,tread?F(1)-(*wear)(4):F(1));
        if(tread) {
            s.put(w+0xac,(*wear)(0));
            if((*wear)(0)<F{})s.byte(w+0xb1,0xc1);
        }
        s.put(w+0x90,0);
        s.put(w+0x94,p(0x324+i*0x74));
        s.byte(w+0xb2,255);
        s.put(w+0xb8,1);
    }
    settle(*this);
    // 2E6FE0 -> 2EC7F8 / 2EC9C0. Seed the camera filters from
    // the settled bike before any feedback or vibration calculations.
    view.put(0xc,s(0x588));
    view.put(0x18,s(0x588)-s(0x594));
    view.put(0x2c,s(0x58c)*rules->tuning(0x2e58));
    feedback.byte(2,128);
    for(u32 k=0;k<3;++k)s.put(0x638+4*k,s(0x30+4*k));
    s.number(0x644,s.read().word(0x4c8));
    s.byte(0x540,1);
    if(speed>F{}) {
    // 30AE38. +538 is the continuously variable multiplier, initially
    // one, separate from the fixed reduction at +280. 39F0B8 first
    // limits the engine to the CVT's control speed, then to the rev band.
    const int gear=gear_for_speed(input(),speed);
    constexpr auto scale=F::raw(0x3dd6774e);
    const auto rad=[&](u32 a){return ee::int_to_f(gt3r::u16(p.half(a)))*scale;};
    F ratio(1.f),omega=speed*p(0x2a8+gear*4);
    if(p.byte(0x252)==7 && rad(0x270)<omega) {
        ratio=ee::max(p(0x280+4*p.byte(0x242)),rad(0x270)/omega);
        omega=ratio*omega;
    }
    omega=ee::min(rad(0x20c),ee::max(rad(0x20e),omega));
    const auto rpm=omega*F(60.f)/F::raw(0x40c90fda);
    s.half(0x51a,ee::to_int(rpm.bits));
    s.put(0x51c,omega);
    s.put(0x650,ee::int_to_f(ee::to_int(rpm.bits)));
    s.byte(0x540,gear);
    s.byte(0x542,1);
    s.put(0x534,1);
    s.put(0x538,ratio);
    s.put(0x55c,speed);
    for(u32 a:{0x5e0,0x5e4,0x5e8})s.put(a,speed);
    for(u32 i=0;i<3;++i)s.put(0x564+4*i,s(0xc+4*i)*speed);
    for(u32 i=0;i<2;++i) {
        s.put(0x54c+4*i,speed*p(0x2d8+4*i));
        s.put(wheel_offset(i)+0x20,speed);
        s.put(wheel_offset(i)+0x28,speed);
    }
    } else s.byte(0x69d,1);
    // 2F1F6C: sample before the first wheel rotation. No suspension,
    // aero, weight transfer, wear or rider input until the first tick.
    distance(road);
    for(const auto v:history(input())) s.put(v.offset,v.value);
    s.bytes=display_step(input());
}

void Machine::configure(const gt4r::course::AiData& data,const gt4r::sim::ai::CourseLines& lines,bool cpu,Record event,bool experience) {
    using Data=gt4r::course::AiData;
    // The two standard fallback setups cover the road and competition classes.
    static constexpr Data::Set road{130,97,100,40,100,0,55,3,25,100,0,0,0,30,100,0,9,0,80,85,100,150,0,100,50,63,6,32,0,0,0,0,0,0,0,0,0,0,0,6,15,40};
    static constexpr Data::Set race{100,100,100,40,100,0,60,2,30,255,10,0,0,0,100,0,9,0,80,85,70,230,0,190,50,63,6,32,0,0,0,0,0,0,0,0,0,0,0,6,15,40};
    const auto p=input().params;
    const unsigned cls=p.byte(0x31);
    const auto& choice=data.sets.at(cls);
    const Record set{choice?*choice:cls<2?road:race};
    auto setup=driver_setup(set,profile.read(),p,rules->tuning.read(),event,cpu);
    profile.bytes=std::move(setup.profile);
    // 437A58 checks both pit lanes. 438C38 supplies no grid
    // target on a track with either lane missing (the circle).
    state.byte(0x4d7,lines.has(3) && lines.has(4)?8-start.slot:0);
    const auto line=lines.resolve(6);
    if(line<0) {
        if(cpu) throw gt3r::FormatError("No racing line");
        return;
    }
    state.byte(0x486,cpu?2:0);
    state.byte(0x505,cpu?0:17);
    auto& d=driver;
    d.byte(0x1a,1);
    d.byte(0x1c,line);
    d.byte(0x21,line);
    d.byte(0x40,255);
    d.byte(0x51,255);
    d.byte(0x53,255);
    d.values(0x58,{1000,1000,1000,-1000});
    const u32 initial=cpu?start.slot+1:1;
    d.half(0x68,((initial*0x41c64e6du+0x3039u)>>16)&0x7fff);
    d.values(0x70,{1,1});
    d.byte(0x6d,2);
    d.byte(0x6e,cpu);
    d.byte(0x6f,128); // 2E3F80, level two on both sides
    // 43386C and 433898. Bike layout bypasses the grid-dependent
    // adjustments, and the three driver rows are 100 in every TT race.
    if(cpu) {
        std::fill(d.bytes.begin()+0x78,d.bytes.begin()+0xb8,0xff);
        d.put(0xb8,setup.corner);
        d.put(0xbc,setup.brake);
        d.put(0xc0,setup.alongside);
    } else {
        // 39EF30 -> 435490. A zeroed 64-byte experience record
        // selects zero except on courses with C+20A39 clear. There
        // 435280 returns -1 and 435490 keeps 255 for both high bytes,
        // contributing 300 per mille to 435408.
        std::fill(d.bytes.begin()+0x78,d.bytes.begin()+0xb8,0);
        const F ratio=experience?F{}:F(300)/F(1000);
        const F corner=F(90)/F(100)+(F(10)/F(100))*ratio;
        d.put(0xb8,corner);
        d.put(0xbc,corner);
        d.put(0xc0,F(130)/F(100)+(F(-30)/F(100))*ratio);
    }
    // 433DF8 -> 30FEB8 also tests wear while resolving the
    // opening targets. The wheel grip at +50 can already be below one.
    d.bytes=enter_line({.bike=input(),.profile=profile.read(),.course=lines,.wear=event_setup && wear,.before_clearance=event_setup});
    // 30AFF4 opens the throttle only when the current line segment
    // is a straight. On kinds 1 and 2 the throttle ramps at dt.
    if(start.speed>0 && !d.bytes[0x1e]) {
        state.put(0x4a8,1);
        state.put(0x4b4,1);
        state.put(0x660,1);
        state.put(0x6d8,F(1)*rules->tuning(0x2e8c));
    }
}

// 2EF258, after placement and before the first throttle request.
// The speed byte survives even if the line is already within three
// seconds. The controller looks at it only with a nonzero pace byte.
void Machine::start_pace(int kmh,F length) {
    pace=limit=0;
    const auto s=state.read();
    if(!kmh || s.half(0x4cc)>0 || s.byte(0x487)!=1)return;
    limit=kmh;
    const F until=length-s(0x4c4);
    const F three=ee::int_to_f(3*kmh)*F::raw(0x3e8e38e3);
    if(three+three<until)pace=1;
    else if(three<until)pace=2;
}

// 30E838 (Online 22AA28). Switch only unfinished human entries.
// 42FE00 with a2=1 resolves line six immediately via 42FDD8.
// The slide/recovery drivers keep their current line.
void Machine::time_limit(const gt4r::sim::ai::CourseLines& lines) {
    if(state.bytes[0x4d2])return;
    state.byte(0x64e,1); // 30E8C8 is also executed for CPU bikes
    if(state.bytes[0x486])return;
    state.byte(0x486,2);
    const auto mode=state.bytes[0x487];
    if(mode>=2 && mode<=4)return;
    const int line=lines.resolve(6);
    if(line<0)return;
    driver.byte(0x21,line);
    driver.byte(0x1c,line);
    driver.put(0x2c,F{});
    driver.put(0x54,F{});
    driver.bytes=enter_line({.bike=input(),.profile=profile.read(),.course=lines,.wear=event_setup && wear});
}

// 2E6C08 -> 430068 / 42FE00. Even when the riding line is still
// number six, 434290 refreshes both speed targets and the driver RNG.
void Machine::handover(const gt4r::sim::ai::CourseLines& lines) {
    driver.byte(0x1b,0);
    const auto mode=state.bytes[0x487];
    if(!state.bytes[0x486] || (mode>=2 && mode<=4)) {
        const int line=lines.resolve(6);
        if(line<0)return;
        driver.put(0x2c,driver.bytes[0x21]==6?F(1)-driver(0x2c):F(1));
        driver.byte(0x21,driver.bytes[0x1c]);
        driver.byte(0x1c,line);
        driver.bytes=enter_line({.bike=input(),.profile=profile.read(),.course=lines,.wear=event_setup && wear});
    }
    state.byte(0x487,0);
}

// 2E4EF0. The input source stays put. The finish driver inherits
// the existing steering, path, per-rider random state and experience.
void Machine::finish(int mode,Record event) {
    const int old=state.bytes[0x487];
    if (!state.bytes[0x486]) {
        DriverSetup settings{std::move(profile.bytes),driver(0xb8),driver(0xbc),driver(0xc0)};
        apply_driver_event(settings,event,input().params.byte(0x31));
        profile.bytes=std::move(settings.profile);
        driver.put(0xb8,settings.corner);
        driver.put(0xbc,settings.brake);
    }
    // 430E70. The 120-step transition is skipped on 4 -> 5.
    state.byte(0x487,mode);
    if (mode==6 || (mode==5 && old!=4)) driver.byte(0x52,120);
}

void Machine::plan(const DriverFrame& x,unsigned kind) {
    auto& s=state;
    auto& d=driver;
    const auto b=input();
    if(b.alternate()) {
        s.put(0x4b0,0);
        s.half(0x482,0);
        s.byte(0x485,kind==2?2:1); // 3A0630, including the temporary driver
        const auto rpm=s.read().half(0x51a);
        const bool ready=s.bytes[0x542]?rpm>=b.params.half(0x20e):rpm>((3*b.params.half(0x26e))>>2);
        s.put(0x534,ready?1.f:0.f);
    }
    // 3A07C0. Once the finish driver has stopped (430EB8 -> 2E6F50),
    // 3A0600 bypasses 4313B8. A CVT still gets its 306C50 update below.
    const bool parked=s.bytes[0x487]==8 && !s.bytes[0x4dc];
    if(parked)s.put(0x534,0);
    const RaceDriver frame{b,profile.read(),x.lines,x.elapsed,0,false,event_setup && wear,
                           x.front,x.rear,0,x.leader_speed,x.leader_contact,false,
                           event_driver==gt3r::rules::Driving{}?nullptr:&event_driver,&x.road};
    auto z=parked?idle_driver(frame):decide(frame);
    s.bytes=std::move(z.state);
    d.bytes=std::move(z.driver);
    if(input().alternate()) {
        if(input().params.byte(0x252)==7)
            s.put(0x534,(!s.bytes[0x542] || s.read().half(0x51a)>=input().params.half(0x20e))?1.f:0.f);
        s.put(0x690,s(0x488));
        const auto r=apply_driver(input());
        d.put(0x14,r.rate);
        s.put(0x4a8,r.throttle);
        s.put(0x4b4,r.throttle);
        s.put(0x488,r.steer);
        for(u32 off:{0x4ac,0xc4,0x1b8}) s.put(off,r.brake);
        s.put(0x6ac,0);
        s.byte(0x482,r.reverse);
        s.byte(0x69d,r.flags);
        s.byte(0x546,r.lock);
        if(s.bytes[0x487]==8) s.put(0x4b0,1);
        s.put(0x47c,ee::max(F(-1),ee::min(F(1),r.steer*F::raw(0x40747648)))*F::raw(0x3f2aacd9));
    }
    // 2EC524 and 2EC540. The player's shift cue is updated on
    // both sides of handover, including the finish driver.
    if(!s.bytes[0x486]) {
        const auto r=suggestion(input());
        d.byte(0x40,r.gear);
        d.byte(0x41,r.braking);
    }
    // Rider gaze follows the racing line at road level, including slopes.
    // 2F5408 raises the sample by 2 m before 34B3E0 adds another
    // 2 m. Preserve the old height on a miss and negate the hint.
    const Triple at{s(0x638),(s(0x640)+F(2))+F(2),-s(0x63c)};
    gt4r::sim::GroundHit hit;
    if(x.road.query(at.data(),hit)) {
        s.put(0x640,hit.point.y);
        s.number(0x644,hit.cluster<<16 | (hit.triangle&0xffff));
    } else s.number(0x644,0u-s.read().word(0x644));
}

Conditions Machine::conditions()const {
    auto event=rules->race();
    if(wear)event.wear=wear->read();
    event.handicap=driver_grip;
    return event;
}

void Machine::prepare(const PadFrame& frame,float lap,const DriverFrame* context) {
    auto& s=state;
    for(const auto x:history(input())) s.put(x.offset,x.value);
    // 3067D8 consumes the penalty once, in speed_cap after pad input.
    auto event=conditions();
    if(context) for(u32 i=0;i<3;++i) event.driver[i]=profile(0xa8+i*4);
    s.bytes=preparation_step(input(),event);
    std::array<u8,32> bytes{};
    frame.to_bytes(bytes.data());
    const Record pad{bytes};
    // 2EC4BC starts with full throttle indicated. Only ports 0/3
    // sample the gauge, including while the rolling driver is active.
    if(s.bytes[0x486]==0 || s.bytes[0x486]==3) {
        const auto g=gauges(pad);
        s.byte(0x480,g.steer);
        s.byte(0x481,g.full);
    } else s.byte(0x481,1);
    s.byte(0x69d,rider_flags(input(),pad,inhibit_weight_shift));
    if(context) plan(*context,frame.kind);
    if(!input().alternate()) s.bytes=pad_step(input(),pad);
    auto assist=rules->rider(lap);
    if(context) assist.driver={profile.read().data.subspan(0x24,0x34)};
    assist.limits.pace=pace;
    assist.limits.speed=limit;
    auto z=control_to_force(input(),assist,event);
    s.bytes=std::move(z.state);
    pace=z.pace;
    limit=z.speed;
    for(u32 i=0;i<2;++i) s.put(wheel_offset(i)+0xa4,heat(input(),i,rules->heat.read()));
    s.number(0x624,last_hit(input()));
}

void Machine::accept(Fields& pose,const RoadGround& road) {
    // The conversion through body-local angular velocity runs even on a
    // clean lap. A fallen bike additionally sweeps CAR4 collision points.
    const auto h=hull_step(input(),pose.read(),hull.read(),{points},road);
    u32 a=0;
    for(auto v:{h.position.x,-h.position.z,h.position.y,h.velocity.x,-h.velocity.z,h.velocity.y}) {
        pose.put(a,v); a+=4;
    }
    pose.put(0x24,h.rates.x);pose.put(0x28,h.rates.y);pose.put(0x2c,h.rates.z);
    hull.put(0x10,h.position.x);hull.put(0x14,h.position.y);hull.put(0x18,h.position.z);
    for(u32 i=0;i<9;++i)hull.put(0x20+4*i,h.orientation.m[i]);
    hull.number(0x50,h.touching);
    hull.number(0x54,!points.empty());
    hull.number(0x58,1);
    const auto z=receive(input(),pose.read(),view.read());
    for(u32 k=0;k<3;++k) {
        state.put(4*k,z.position[k]);
        state.put(0x564+4*k,z.velocity[k]);
    }
    state.put(0x590,z.yaw);
    state.put(0x59c,z.yaw_rate);
    state.put(0x5a0,z.pitch_rate);
    state.put(0x5a4,z.roll_rate);
    view.put(0x1c,z.kick_forward);
    view.put(0x20,z.kick_side);
    view.number(0x24,z.kicked);
}

void Machine::track(const RoadGround& road) {
    auto& s=state;
    const auto part=speed_part(input());
    s.byte(0x5b2,part.mode);
    s.byte(0x5b3,part.side);
    s.put(0x5b4,part.position);
    s.put(0x5b8,part.offset);
    patch=find_ground(s,input(),road,false,signal_pit);
    auto z=body_step(input(),{view.read(),feedback.read(),rules->gains.read(),0,true,false,&rules->effects.slides},F{});
    s.bytes=std::move(z.state);
    feedback.byte(0,z.pad[0]);
    feedback.byte(1,z.pad[1]);
    const auto& v=z.view;
    u32 offset=0;
    for(auto x:{v.yaw,v.rate,v.acceleration,v.pitch,v.pitch_rate}) {
        view.put(offset,x);
        offset+=4;
    }
    view.put(0x28,z.roll.rate);
    view.put(0x2c,z.roll.angle);
    s.bytes=wear_step(input(),conditions());
}

void Machine::distance(const RoadGround& road) {
    auto& s=state;
    const Triple pos{s(0),s(8),-s(4)};
    // 2FC400 -> 34B268 -> 384F38. A failed query returns zero. Both
    // 30A9F0 (placement) and 2F2A10 (running) store the result unconditionally.
    s.put(0x4c4,road.course_distance(pos.data(),int(s.read().word(0x4c8))));
}

Field::Field(const gt4r::course::Runway& road):ground(road),walls(road,ground),length(road.length) {}

void Field::course(const gt4r::course::AiData& data) {
    gt4r::sim::ai::Tables t{};
    t.online_test=true;
    t.fallback={{{-1},{1,6,2,-1},{2,6,1,-1},{3,-1},{4,-1},{-1},{6,1,2,-1},{7,6,-1}}};
    lines=gt4r::sim::ai::CourseLines(data,ground,t);
}

// 2E72F0 exports the same 13 words for the collision step and for
// the single slot being rejoined. Keep the pre-display angles.
static void export_contact(collide::Body& body,const ContactPose& a) {
    auto value=[&](int k){return F::raw(a[k]);};
    body.cx=value(0);body.cy=value(1);body.cz=value(2);
    body.cvx=value(3);body.cvy=value(4);body.cvz=value(5);
    body.pitch=value(6);body.roll=value(7);body.heading=value(8);
    body.pitch_rate=value(9);body.roll_rate=value(10);body.yaw_rate=value(11);
    body.hint=int(a[12]);
}
void Field::reset(size_t i,const ContactPose* pose) {
    const auto p=bikes.at(i).input().params;
    auto& b=bodies.at(i);
    collide::build(b,int(i),p(0),p(4),p(8),p(0x48),p(0x118));
    if(pose)export_contact(b,*pose);
    b.enabled=1;
    // 425BE0 -> 42A398 invalidates only the rider's hull contact flags.
    auto& hull=bikes[i].hull;
    for(u32 at:{0x50u,0x54u,0x58u})hull.number(at,0);
}
void Field::rebuild() {
    if(bikes.empty() || bikes.size()>size_t(Pairs::kCars)) throw gt3r::FormatError("Invalid starting grid");
    bodies.resize(bikes.size());
    for(size_t i=0;i<bikes.size();++i) reset(i);
    collide::pair_tables(bodies);
    pairs={};
}

// 2F4CF0 receives both rigid-body contacts and scene contacts. A
// pylon only produces the impact cue in a counted-pylon event.
void Field::report_contact(size_t index,int kind,int part,F strength) {
    auto& b=bikes.at(index);
    auto& s=b.state;
    race::mark_contact(s,pursuit,kind);
    const auto q=penalty(b.input(),penalties,judging,kind,part,strength);
    s.half(0x62a,q.ticks);
    s.byte(0x64a,q.flagged);
    s.byte(0x4d3,q.invalid);
    penalties.objects=q.objects;
    const auto z=impact({s(0x624),s.bytes[0x628],s.bytes[0x629]},kind,part,strength,penalties.max_objects>0);
    s.put(0x624,z.level);
    s.byte(0x628,z.kind);
    s.byte(0x629,z.other);
}

void Field::integrate() {
    std::array<F,Pairs::kCars> rumble{};
    std::vector<collide::CarIn> cars(bikes.size());
    for(size_t i=0;i<bikes.size();++i) {
        auto& body=bodies.at(i);
        race::contact_countdown(bikes[i].state);
        const auto b=bikes[i].input();
        const auto s=b.state;
        export_contact(body,contact_pose(b));
        rumble[i]=s(0x62c);
        cars[i]={s(0x468),excluded(b) || (no_contact & (1u<<i)),!b.alternate(),s(0x47c),&rumble[i]};
    }
    hits.clear();
    collide::step_all(bodies,cars,walls,&hits);
    for(const auto& h:hits)report_contact(size_t(h.car),h.kind,h.part,h.strength);
    Fields pose(0x34);
    for(size_t i=0;i<bikes.size();++i) {
        auto& b=bikes[i];
        auto& x=bodies[i];
        x.roll+=x.roll_rate*x.dt;
        x.pitch+=x.pitch_rate*x.dt;
        b.state.put(0x62c,rumble[i]);
        u32 k=0;
        for(auto v:{x.cx,x.cy,x.cz,x.cvx,x.cvy,x.cvz,x.pitch,x.roll,x.heading,x.pitch_rate,x.roll_rate,x.yaw_rate}) {
            pose.put(k,v);
            k+=4;
        }
        b.accept(pose,ground);
    }
}
void Field::near() {
    std::array<Input,Pairs::kCars> data{};
    for(size_t i=0;i<bikes.size();++i) data.at(i)=bikes[i].input();
    const auto z=traffic(std::span(data).first(bikes.size()),pairs,F(length),1);
    pairs=z.pairs;
    for(size_t i=0;i<bikes.size();++i) {
        auto& b=bikes[i];
        const auto& x=z.driver[i];
        auto& d=b.driver;
        d.put(0x44,x.contact);
        for(int j=0;j<8;++j) d.byte(0x48+j,x.zone[j]);
        d.byte(0x51,x.follow);
        d.byte(0x53,x.threat);
        d.put(0x58,x.gap_left);d.put(0x5c,x.gap_right);
        d.put(0x60,x.threat_gap);d.put(0x64,x.threat_rate);d.byte(0x6a,x.chain);
        b.state.put(0x5bc,z.draft[i]);
    }
}

void Field::each(const std::function<void(size_t)>& work) const {
    std::array<std::exception_ptr,Pairs::kCars> failed{};
    gt3r::parallel_for(bikes.size(),side_by_side && bikes.size()>6?4:1,[&](size_t i) {
        try {work(i);}
        catch(...) {failed.at(i)=std::current_exception();}
    });
    for(const auto& e:failed)if(e)std::rethrow_exception(e);
}

void Field::tick(std::span<const PadFrame> frames,StepRecord* record) {
    if(frames.size()!=bikes.size() || bodies.size()!=bikes.size()) throw gt3r::FormatError("Incomplete race inputs");
    // 2F24E4 finishes 2EC158 for the whole grid before the later
    // force passes change F+55C. A following driver reads that earlier
    // speed at 432AC0 even when the leader has a lower slot number.
    std::array<F,Pairs::kCars> speed{};
    std::array<F,Pairs::kCars> contact{};
    for(size_t i=0;i<bikes.size();++i)speed.at(i)=bikes[i].state(0x55c),contact.at(i)=bikes[i].driver(0x44);
    each([&](size_t i) {
        auto& b=bikes[i];
        const auto id=b.driver.bytes[0x51];
        const auto& body=bodies[i];
        DriverFrame x{lines,ground,int(steps*50/3),body.front!=0,body.rear!=0,{},{}};
        if(id<bikes.size()) x.leader_speed=speed[id],x.leader_contact=contact[id];
        const auto run=[&] {b.prepare(frames[i],length,lines.has(b.driver.bytes[0x1c])?&x:nullptr);};
        if(record) {
            auto& seat=record->seats[i];
            StepRecord::Request request{{},x.elapsed,x.front,x.rear,x.leader_speed.bits,x.leader_contact.bits};
            frames[i].to_bytes(request.pad.data());
            const bool same=record->filled && request==seat.request;
            seat.request=request;
            record->bike(seat.forces,b,same,run);
        } else run();
    });
    integrate();
    near();
    each([&](size_t i) {
        auto& b=bikes[i];
        if(record)record->bike(record->seats[i].wheels,b,true,[&] {b.track(ground);});
        else b.track(ground);
        // 2F29D4 skips the entire station query when wheel 0 missed.
        if (!b.state.bytes[0x750]) b.distance(ground);
    });
    for(auto& b:bikes) {
        if(b.patch.notify) {
            auto& player=bikes.front().state;
            player.byte(0x4d3,player.bytes[0x4d3]|1);
        }
        auto& s=b.state;
        const auto noise=flaps(b.input(),seed,{});
        seed=noise.seed;
        for(u32 i=0;i<2;++i) {
            const auto w=wheel_offset(i);
            s.put(w+0xc0,noise.wheels[i].displacement);
            s.put(w+0xc4,noise.wheels[i].velocity);
        }
        auto delta=s(0x4c4)-s(0x908);
        if(delta>F(length*.5f)) delta=s(0x4c4)-(s(0x908)+F(length));
        if(delta<F(length*-.5f)) delta=(s(0x4c4)+F(length))-s(0x908);
        s.put(0x66c,delta*F(60));
    }
    // Free Run and School with a second entry both visit the ghost's
    // wheels. A zero-length controller still consumes the two draws.
    if(ghost_slot)ghost_draws();
    ++steps;
}
void Field::ghost_draws() {
    ghost_seed=seed;
    gt4r::ProgramRandom rng{seed,true};
    rng.step();
    rng.step();
    seed=rng.s;
}
} // namespace tt::motion
