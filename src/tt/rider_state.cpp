#include "tt/rider_state.h"
#include "tt/rider_clip.h"
#include "tt/rider_opening.h"

namespace tt {
using namespace posture;
static_assert(RiderState::draw(0x6d6)==0x8ba29f87u); // 3B07E4, primary seat

// 345840..3458C0. The selected buffer has already changed at 3700A8.
bool RiderState::full_solve(unsigned slot,unsigned count,bool buffer,bool forced,
                            bool reduced,bool override_slot) {
    return forced || (count<3 && !reduced) || ((count&1) && slot==0)
        || (slot&1u)==unsigned(buffer) || override_slot;
}

// Each positive angle draws again at 3BAAE4, after the foot timers.
// Only the riding path reaches the last draw and store at 3BAC18.
std::uint32_t RiderState::finish_seed(std::uint32_t seed,V3 angles) {
    for(auto a:{angles.x,angles.y,angles.z})if(F{}<a)seed=draw(seed);
    return draw(seed);
}

// 3D1290 -> 3D7318, after placement. The velocity is computed before
// 3B29B0 rolls J+190 forward. F+540 is a gear index.
F RiderState::signed_speed(V3 angles,V3 velocity,F speed) {
    const auto front=rotate(from_euler(angles.x,angles.y,angles.z),{F{},F{},f(-1)});
    return dot(front,velocity)<F{}?-speed:speed;
}

// 3AF120. Placement can precede the first simulation tick. In a
// rolling start the machine will have moved by the time 3B0F80 runs.
void RiderState::place(const motion::Machine& bike,const BikeRig& rig,
                       const Skeleton& rest,const motion::Field* field) {
    riding.clear();
    detached={};
    motion={};
    // 3B07E4 computes 0x6D6 + ((slot * 255) * 32 + slot).
    seed=draw(0x6d6+(riding.passenger?8161:0));
    // 345630 calls 3458F0 twice. A rejoin does not reset the active
    // member of the skeleton pair, even though both poses are rebuilt.
    ready=placed=true;
    seated=rest;

    const auto s=bike.state.read();
    const auto base=riding.seat_base(rig);
    auto bars=grips::targets(rig.bars,s(0x680));
    if(riding.passenger) {
        // 3AFCD4..3AFDBC places the hands on either side of the saddle.
        const auto& seat=rig.seats[1];
        for(unsigned i=0;i<2;++i) {
            bars.grip[i]={F(seat.x)+F::raw(i?0x3e4ccccc:0xbe4ccccc),F(seat.y),F(seat.z)};
            bars.axis[i]={F::raw(i?0x3f34fdf3:0xbf34fdf3),F{},F::raw(0x3f34fdf3)};
        }
    }
    auto& h=riding.history;
    auto& r=riding.pose.values;
    h.controls.selected=h.controls.last=s.byte(0x540);
    h.torso.mode=4;
    const auto p=motion.origin=motion.previous_origin={s(0x7f0),s(0x7f4),s(0x7f8)};
    const auto a=motion.angles=motion.previous_angles={s(0x588),s(0x590),-s(0x58c)};
    motion.point=p+rotate(from_euler(a.x,a.y,a.z),base+V3{F{},F(.5f),F{}});
    riding.pose.put(0x14,p);
    riding.pose.put(0x20,a);
    riding.pose.put(0x2c,base);
    stride::Input walk;
    walk.speed=s(0x5e0);
    walk.origin=p;
    walk.angles=a;
    walk.seat=base;
    for(unsigned i=0;i<2;++i) {
        const auto& peg=rig.pegs[i];
        h.walk.boots[i]=walk.pegs[i]=fall::peg_point({F(peg.x),F(peg.y),F(peg.z)},!riding.passenger,false);
        walk.support[i]=true;
        riding.pose.put(0x38+12*i,bars.grip[i]);
        riding.pose.put(0x50+12*i,walk.pegs[i]);
        riding.pose.put(0x68+12*i,bars.axis[i]);
        r[0x80/4+i]=riding::length_setting(riding.form,1);
        r[0x88/4+i]=f(1);
        r[0x98/4+i]=F(.5f);
        r[0xe8/4+i]=f(1);
    }
    h.torso.lean.pitch=h.torso.lean.pitch_alt=riding::angle_setting(riding.form,7);
    r[0xa0/4]=riding::angle_setting(riding.form,5);
    // 3B0290 keeps the turn but replaces both boot positions with
    // the pegs and clears the distance before the next stride.
    F distance{};
    const auto ground=field?stride::road_ground(field->ground):
        stride::Ground([](V3){return stride::Plane{axis_y(),F{}};});
    r[0xb0/4]=stride::advance(distance,walk,ground).turn;
    h.gaze.point={F{},F{},f(-10)};
    riding.pose.put(0xc0,h.gaze.point);
    r[0x100/4]=F::raw(riding.form.type==3?0x3f733333:0x3f6b851e);
    r[0x104/4]=F::raw(riding.form.type==3?0x3f7ae147:0x3f733333);
    solve_rider(seated,rider_targets(riding.pose,seated));
    riding.observe(seated);
    // 3B31DC uses only the fixed dimensions of the previous fit.
    h.opening=fall::knee_opening(fall::opening_input(rest,base,walk.pegs[0])).opening;
}

void RiderState::advance(const motion::Machine& bike,const BikeRig& rig,
                         const Skeleton& rest,bool reset,const motion::Field* field,
                         const fall::RecoveryClip* clip,V3 driver_shift) {
    const auto state=bike.state.read();
    const V3 position{state(0x7f0),state(0x7f4),state(0x7f8)};
    const V3 angles{state(0x588),state(0x590),-state(0x58c)};
    const unsigned count=field?unsigned(field->bikes.size()):1;
    const bool falling=field && state.half(0x69e)>0; // 2FE598 -> 3B1AD0
    // The forced fit at 345740 precedes the first 3B0F80 update.
    // A placed frame must not consume a tick of springs or random draws.
    if(reset || !ready) {
        place(bike,rig,rest,field);
        if(!falling)return;
    }
    if(detached.active && !falling)place(bike,rig,rest,field);
    reset=placed;
    placed=false;
    buffer=!buffer;
    // A new display starting mid-fall still needs a previous fitted pose.
    if(!falling || reset) {
        const auto& record=riding.pose;
        const auto base=riding.seat_base(rig);
        const V3 velocity=reset?V3{state(0x564),state(0x56c),-state(0x568)}
                               :(position-motion.previous_origin)*f(60);
        const F speed=signed_speed(angles,velocity,state(0x5e0));
        if(reset) {
            const auto bars=grips::targets(rig.bars,state(0x680));
            const auto r=fall::clearance::reach(fall::clearance::reach_input(seated,bars.grip[0],bars.grip[1],base));
            auto& h=riding.history;
            h.pitch=r.pitch;
            h.limit=r.limit;
            h.torso_length=r.torso;
        }
        fall::remember(motion);
        fall::seated_motion(motion,{angles,position,
            {record.at(0xcc),record.at(0xd0),record.at(0xd4)},base,reset});
        if(!riding.passenger)seed=draw(seed); // 3B1A1C
        riding.update(bike,rig,field,motion,base,velocity,speed,seed,reset,driver_shift);
        if(full_solve(state.byte(0x460),count,buffer,reset,reduced)) {
            seated=rest;
            solve_rider(seated,rider_targets(record,seated));
        } else {
            carry_rider(seated,{motion.previous_origin,motion.previous_angles},{position,angles});
        }
        riding.observe(seated);
        seed=finish_seed(seed,angles);
    }
    if(!falling)return;

    if(riding.history.torso.mode!=3)riding.history.torso.mode=2;
    fall::Scene scene;
    scene.road(field->ground,field->walls);
    if(!detached.active) {
        // J+C4C is still the previous bike's ground hint on entry.
        scene.locate(field->ground,motion.origin);
        fall::LaunchInput input;
        input.velocity=motion.velocity;
        input.spin=motion.spin;
        input.origin=motion.origin;
        input.angles=motion.angles;
        input.bike_angles=angles;
        input.speed=signed_speed(angles,(position-motion.previous_origin)*f(60),state(0x5e0));
        input.gain=f(1);
        input.seat_zero=!riding.passenger;
        input.field_count=int(count);
        input.base_seat_flag=reduced;
        input.seed=riding.passenger?seed:draw(seed);
        // D=J+C60. A prior wall contact has already written style 1,
        // skipping the selection draw at 3B21D8 but keeping the delay draw.
        input.descriptor=detached.doll.clock.style;
        detached.launch(seated,input,scene);
    }
    scene.detail=detached.doll.substeps==3;
    scene.locate(field->ground,detached.origin);
    const auto* sequence=clip && !clip->sequences.empty()?&clip->sequences.front():nullptr;
    const F hold=sequence && !sequence->entries.empty()?f(sequence->entries.front().duration):F{};
    detached.advance(scene,position,[&](F time){
        if(!sequence)throw gt3r::FormatError("Missing TT rider recovery motion");
        return fall::clip_rotations(*clip,time);
    },hold);
}

// 32EF68 tail-calls 3BB810 for the primary seat. The fall starts here,
// but launch reads the clipped velocity during the next producer call.
fall::clearance::Clearance RiderState::check_wall(motion::Machine& bike,const BikeRig& rig,
                                                  const fall::walls::EdgeQuery& edges) {
    auto& h=riding.history;
    if(detached.active || h.torso.mode!=0)return {};
    const auto s=bike.state.read();
    const auto& r=riding.pose;
    const auto& saddle=rig.seats[1];
    fall::clearance::ClearanceInput in;
    in.bike_angles={s(0x588),s(0x590),-s(0x58c)};
    in.bike_origin={s(0x7f0),s(0x7f4),s(0x7f8)};
    in.seat_shift={r.at(0xcc),r.at(0xd0),r.at(0xd4)};
    in.gx=F(saddle.x);
    in.gy=F(saddle.y);
    in.gz=F(saddle.z);
    in.fit=riding::length_setting(riding.form,2);
    for(size_t i=0;i<2;++i) {
        in.peg_x[i]=F(rig.pegs[i].x);
        in.peg_y[i]=F(rig.pegs[i].y);
    }
    in.torso=h.torso_length;
    in.pitch=h.pitch;
    in.limit=h.limit;
    in.pitch_alt=h.torso.lean.pitch_alt;
    in.lean_alt=h.torso.lean.lean_alt;
    in.hint=h.hint;
    in.velocity=motion.velocity;
    auto out=fall::clearance::clearance(in,edges);
    if(out.hit) {
        const auto g=bike.input().tuning;
        auto flags=s.byte(0x69d);
        auto timer=std::int16_t(s.half(0x69e));
        if(fall::clearance::start_fall(g.word(0x2d1c)!=0,std::int8_t(s.byte(0x486)),flags,timer,g.half(0x333c))) {
            bike.state.byte(0x69d,flags);
            bike.state.half(0x69e,timer);
        }
        motion.velocity=out.velocity;
        detached.doll.clock.style=1; // J+1D34 aliases D+10D4
    }
    return out;
}
} // namespace tt
