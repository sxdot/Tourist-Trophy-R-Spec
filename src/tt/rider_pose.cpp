#include "tt/rider_pose.h"
#include "tt/rider_spring.h"
#include "tt/rider_opening.h"
#include "base/ee_math.h"

namespace tt {
namespace {
using motion::F;
using riding::length_setting;
} // namespace

posture::V3 RiderPose::seat_base(const BikeRig& rig)const {
    const auto& saddle=rig.seats[1];
    return fall::seat_base(!passenger,F(saddle.x),F(saddle.y),F(saddle.z),length_setting(form,2));
}

void RiderPose::clear() {
    const auto previous=form;
    const int stature=height;
    const bool two=tandem,rear=passenger;
    *this={};
    tandem=two;
    passenger=rear;
    form=previous;
    height=stature;
}

NearestBike nearest_bike(const motion::Field& field,unsigned slot,posture::V3 from) {
    NearestBike result;
    F best{};
    for(const auto& m:field.bikes) {
        const auto v=m.state.read();
        if(v.byte(0x460)==slot || v.byte(0x461))continue;
        const posture::V3 position{v(0x7f0),v(0x7f4),v(0x7f8)};
        const auto d=position-from;
        const auto distance=posture::dot(d,d);
        if(!result.found || distance<best) {
            best=distance;
            result={true,position};
        }
    }
    return result;
}

// 3B2CB8 and 3B4010 read the previous fitted skeleton. Keep the
// knee angles, world coordinates and signed head angle across ticks.
void RiderPose::observe(const posture::Skeleton& previous) {
    using namespace gt4r::race::posture;
    if(form.type==3)history.dirt.observe(previous);
    const auto& skull=previous[kCranium];
    const auto axis=z_axis(skull.q);
    const auto d=without(skull.pos-previous[kPelvis].pos,axis);
    neck_angle=dot(d,d)>F::raw(0x3a83126e)?signed_angle_about(axis_y(),normalized(d),axis):F{};
    for(unsigned i=0;i<2;++i) {
        history.knees[i]=previous[i?kRShank:kLShank].pos;
        const auto thigh=bone_direction(previous[i?kRThigh:kLThigh]);
        const auto shank=bone_direction(previous[i?kRShank:kLShank]);
        const auto angle=posture::asin(dot(thigh,shank));
        history.knee_angle[i]=F::raw(0x40490fda)-(F::raw(0x3fc90fda)-angle);
    }
}

// 3B0F80, one pass for each active seat. Maintain the riding record independently of
// render interpolation and of the balance controller on the bike.
void RiderPose::update(const motion::Machine& bike,const BikeRig& rig,const motion::Field* field,
                       const fall::SeatedMotion& movement,posture::V3 base,
                       posture::V3 velocity,F signed_speed,std::uint32_t& seed,bool placed,
                       posture::V3 driver_shift) {
    const auto* road=field?&field->ground:nullptr;
    const auto b=bike.input();
    // 3B2624..3B27B8. Only the driver stands. Two seats inhibit tucking.
    const bool low=b.flag(1)&&!passenger,down=b.flag(2)&&!low&&!tandem;
    if(history.torso.mode!=3)history.torso.mode=low?1:0;
    const auto bars=grips::targets(rig.bars,b.state(0x680),!passenger);
    auto& impact=history.impact;
    fall::SeatShiftInput input;
    input.mode_at_least_two=tandem;
    input.seat_zero=!passenger;
    input.shift_source=b.state(0x808);
    input.weight_request=fall::weight_request(b.state.byte(0x69d));
    input.hang_limit=length_setting(form,10);
    input.vertical_scale=length_setting(form,8);
    input.seat_z=base.z;
    input.grip_z[0]=bars.grip[0].z;
    input.grip_z[1]=bars.grip[1].z;
    input.reset=placed;
    input.acceleration=impact.advance({b.state(0x564),b.state(0x56c),-b.state(0x568)},placed);
    input.impact=impact.remaining;
    const auto a=movement.angles;
    input.bike_rotation=posture::from_euler(a.x,a.y,a.z);
    input.tuck_requested=down;
    input.steep_previous_pitch=movement.previous_angles.x<F::raw(0xbf490fda);
    const auto shift=fall::seat_shift(history.shift,input);
    pose.put(0x14,movement.origin);
    pose.put(0x20,a);

    // 3B5D74..3B6550. The support flags use frame+10C, but the
    // distance in 3D14B8 uses the unmodified B+6E4.
    const F pedal=b.params.byte(0x30)==1?b.rear_pedal():F{};
    const bool steep=FootReturn::steep(b.state(0x58c),b.state(0x598));
    const int gesture=history.gesture.gesture;
    const bool raised=gesture==14 || gesture==4;
    history.arms.advance(pose,bars,base,length_setting(form,1),down,input.steep_previous_pitch,
                         low,steep,raised);
    auto& controls=history.controls;
    auto levers=passenger?riding::Controls::Targets{}:controls.prepare(b,pose,!low,raised);
    stride::Call walk;
    walk.standing=low && road;
    walk.spread=rig.wide_stance();
    walk.height=gt3r::ee::min(F(1.f),gt3r::ee::max(F{},F::raw(0x3d088888)*F(float(height))+F::raw(0xc0aaaaaa)));
    walk.input.velocity=movement.velocity;
    walk.input.speed=b.state(0x5e0);
    walk.input.origin=movement.origin;
    walk.input.angles=a;
    walk.input.seat=base;
    for(int i=0;i<2;++i) {
        auto& p=rig.pegs[i];
        walk.input.pegs[i]=fall::peg_point({F(p.x),F(p.y),F(p.z)},!passenger,false);
        walk.input.support[i]=!FootReturn::peg(i,signed_speed,shift.shift,pedal);
    }
    // The Dirt pass rewrites the peg used by the stride, boot and knee
    // solvers. Entering or leaving phase 4 takes effect on the next tick.
    const auto plane=road?stride::cast_down(*road,movement.origin,&history.hint)
                         :stride::Plane{posture::axis_y(),F{}};
    const bool dirt=form.type==3;
    DirtFeet::Ground terrain{};
    bool extended[2]{},edge[2]{};
    if(dirt) {
        const auto q=input.bike_rotation;
        // 3B2D90 saves the old inverse before replacing the record
        // angles. 3B55F8/5BBC reuse it with the current origin.
        const auto old=movement.previous_angles;
        const auto back=posture::conjugate(posture::from_euler(old.x,old.y,old.z));
        terrain={movement.origin,posture::rotate(q,base+shift.seat)+movement.origin,
                 a,plane.normal,back,plane.d,DirtFeet::bank(a.z,q,plane.normal)};
        for(unsigned i=0;i<2;++i) {
            extended[i]=history.feet[i].phase==FootReturn::Extended;
            if(!extended[i])continue;
            const auto plant=history.dirt.plant(i,walk.input.pegs[i],base,terrain);
            walk.input.pegs[i]=plant.target;
            edge[i]=plant.edge;
        }
    }
    if(!low)history.walk.distance={};
    const auto stride_call=stride::seat_stride(history.walk,walk,
        walk.standing?stride::road_ground(*road):stride::Ground{});
    bool swing=false;
    fall::KneeInput knees;
    knees.seated=!low;
    knees.standing=low;
    knees.spread=walk.spread;
    knees.origin=movement.previous_origin;
    knees.angles=movement.previous_angles;
    knees.opening=history.opening;
    knees.reach=length_setting(form,0);
    if(placed)fall::snap_knees(history.knee_spread,knees.opening);
    // 3B2844 writes the current plane to J+C2C. 3B6A28 measures
    // last tick's fitted knees against it, using J+C38 for the offset.
    knees.ground_normal=plane.normal;
    knees.ground_offset=plane.d;
    auto hold=fall::road_holds(a.z,down,std::int8_t(b.state.byte(0x6cb)));
    if(dirt) {
        hold={};
        for(unsigned i=0;i<2;++i)hold.lean[i]=extended[i];
        knees.held_stiffness=posture::f(100);
        knees.held_damping=posture::f(20);
    }
    for(unsigned i=0;i<2;++i) {
        const auto peg=walk.input.pegs[i];
        auto& target=history.walk.boots[i];
        if(placed && !stride_call.stride.ran)target=peg;
        bool on_peg=!walk.input.support[i];
        if(!on_peg && F::raw(0xbe4ccccc)<target.y-base.y) {
            target.y=base.y-F::raw(0x3e4ccccc);
            on_peg=true;
        }
        walk.input.support[i]=!on_peg;
        knees.leg[i]={history.knees[i],peg.x,on_peg,!walk.input.support[1-i],hold.lean[i],hold.turn[i]};
        // 3B62E0 clears the rear foot phase without running the timer.
        const auto phase=passenger?FootReturn::Peg:history.feet[i].advance(on_peg,steep,seed);
        swing|=history.feet[i].swung;
        const bool ground=phase==FootReturn::Support;
        if(phase==FootReturn::Hold) {
            const auto offset=0x50+12*i;
            target={pose.at(offset),pose.at(offset+4),pose.at(offset+8)};
        } else if(phase==FootReturn::Swing) {
            target=peg;
            target.x=target.x+(i?F::raw(0x3e199999):F::raw(0xbe199999));
        } else if(!ground) {
            target=peg;
            if(!i && !walk.spread && form.type!=3 && pose.at(0x0c)<F::raw(0x3d4ccccc)
                  && down && !controls.foot) {
                target.y=target.y+F::raw(0x3da3d70a);
                target.z=target.z+F::raw(0x3e199999);
            }
        }
        if(i && ground) {
            // 3B6964 overrides the standing and lever gates.
            levers.throttle=b.state(0x4b4);
            levers.front=b.params.byte(0x30)==1?b.state(0x4ac):F{};
        }
        // 3B3BE4 loads both ordinary rates from the pair of tables.
        // Support (3B6930) and the separate pedal (3B5DF0) can
        // override the rates independently on this very tick.
        const bool braking=i && F::raw(0x3dcccccc)<pedal;
        const bool at_peg=phase==FootReturn::Peg || phase==FootReturn::Extended ||
                          phase==FootReturn::Returning;
        const bool active=at_peg && !walk.spread &&
            (i?F::raw(0x3dcccccc)<pose.at(8):F::raw(0x3d4ccccc)<=pose.at(0x0c)
              && F{}<controls.velocity[3]);
        riding::Rate rate=active?riding::Rate{200,20}:
                          ground || braking || extended[i]?riding::Rate{400,40}:riding::Rate{64,16};
        if(dirt && at_peg) {
            history.dirt.advance(i,history.feet[i],a,terrain.bank,down,steep,active,edge[i]);
            if(history.feet[i].phase==FootReturn::Returning || phase==FootReturn::Returning)
                rate={400,40};
        }
        auto& shank=pose.values[0x88/4+i];
        auto& bias=history.shank_rate[i];
        const auto inward=extended[i]?F::raw(0x3e4ccccc):F(1.f);
        riding::follow(shank,bias,inward,posture::f(rate.k),posture::f(rate.damping));
        if(F(1.f)<shank || shank<F{}) {shank=posture::clamp(shank,F{},F(1.f));bias={};}
        if(low && F::raw(0x4046d3f0)<history.knee_angle[i])
            target.y=target.y-F::raw(0x3e199999);
        rate.track(pose,0x50+12*i,history.boots[i],target,placed);
        pose.put(0x68+12*i,bars.axis[i]);
        pose.values[0xf0/4+i]=F(.5f);
    }
    const auto open=fall::knee_spread(history.knee_spread,knees);
    for(unsigned i=0;i<2;++i)pose.values[0x98/4+i]=open.spread[i];
    if(!passenger)controls.advance(pose,levers);
    else {
        // 3B8610..3B87A8 reaches around the other rider. The source
        // record at sp+150 is selected by seat index XOR 1.
        const auto& s=rig.seats[1];
        for(unsigned i=0;i<2;++i)
            pose.put(0x38+12*i,{(F(s.x)+driver_shift.x)+F::raw(i?0x3d4ccccc:0xbd4ccccc),
                (F(s.y)+driver_shift.y)+F(.25f),(F(s.z)-driver_shift.z)-F::raw(0x3e199999)});
    }
    // 3B8850..3B8B70, 3B9318..3B9484. The gear lever changes
    // the left heel in opposite directions on the two shift layouts.
    for(unsigned i=0;i<2;++i) {
        constexpr F thirty=F::raw(0x3f060a90),limit=F::raw(0x3f860a90);
        F goal=i?F{}:F::raw(0xbe32b8c1);
        if(low) {
            if(F::raw(0x4046d3f0)<history.knee_angle[i])goal=thirty;
        } else if(walk.spread)goal={};
        else if(i)goal=goal+pose.at(8)*thirty;
        else if(rig.category==0x50)goal=goal+levers.change*thirty;
        else goal=goal-levers.change*thirty;
        auto& heel=pose.values[0x90/4+i];
        auto& v=history.heel_rate[i];
        if(low || !dirt || !history.dirt.heel(i,plane.normal,plane.d,heel,v))
            riding::follow(heel,v,goal,posture::f(400),posture::f(40));
        if(limit<heel || heel<-limit) {heel=posture::clamp(heel,-limit,limit);v={};}
    }
    history.torso.advance(pose,form,{base,movement.previous_angles,signed_speed,
        shift.shift,history.shift.follow,stride_call.hip_turn,low,down,input.steep_previous_pitch,
        steep,F::raw(0x3e800000)<pedal,raised,swing,placed});
    const F head_limit=F::raw(0x3eb2b8c1);
    const auto neck=posture::clamp(-neck_angle*length_setting(form,3),-head_limit,head_limit);
    riding::follow(pose.values[0xb8/4],history.head_turn_rate,neck,posture::f(100),posture::f(20));

    // 2F54E8, 3B2D18 and 3BA280. The line point comes from the
    // physics step. It is transformed into the rider's frame once.
    fall::RiderGazeInput gaze;
    gaze.steer=b.state(0x680);
    gaze.pitch=a.x;
    gaze.roll=a.z;
    gaze.position=movement.origin;
    gaze.to_bike=posture::conjugate(input.bike_rotation);
    gaze.line_found=std::int32_t(b.state.word(0x644))>=0;
    if(gaze.line_found) {
        const posture::V3 line{b.state(0x638),b.state(0x640),-b.state(0x63c)};
        gaze.line_point=posture::rotate(gaze.to_bike,line-gaze.position);
        gaze.line_azimuth=posture::atan2(gaze.line_point.x,-gaze.line_point.z);
    }
    // 3BA628 can still look at a named slot even when it was
    // skipped as the nearest bike.
    fall::RiderGestureInput g;
    g.seat_zero=!passenger;
    g.countdown=b.state.byte(0x4dc)!=0;
    g.near_bank_limit=steep;
    g.riding=!low;
    g.solo=b.state.byte(0x486)==0;
    g.flag_40=b.flag(0x40);
    g.roll=a.z;
    g.longitudinal=b.state(0x570);
    g.lateral=b.state(0x574);
    g.record_4=pose.at(4);
    g.record_8=pose.at(8);
    g.line_azimuth=gaze.line_azimuth;
    g.speed=signed_speed;
    g.local_z=posture::rotate(gaze.to_bike,velocity).z;
    std::array<fall::GazeBike,motion::Pairs::kCars> bikes{};
    if(field && (!g.solo || gesture==6)) {
        unsigned n=0;
        for(const auto& m:field->bikes) {
            const auto v=m.state.read();
            bikes.at(n++)={v.byte(0x460),{v(0x7f0),v(0x7f4),v(0x7f8)}};
        }
        if(!g.solo) {
            const auto other=nearest_bike(*field,b.state.byte(0x460),gaze.position);
            g.nearest_found=other.found;
            if(other.found)g.nearest=posture::rotate(gaze.to_bike,other.position-gaze.position);
        }
        gaze.bikes=std::span(bikes).first(n);
    }
    const auto action=fall::rider_gesture(history.gesture,g);
    history.gesture=action.state;
    gaze.gesture_seen=action.seen;
    gaze.target_id=action.state.target_id;
    gaze.side=action.state.side;
    history.gaze.gesture=action.state.gesture;
    history.gaze=fall::rider_gaze(history.gaze,gaze).state;
    history.gesture.gesture=history.gaze.gesture;
    pose.put(0xc0,history.gaze.point);
    pose.put(0xcc,shift.seat);
    pose.put(0xd8,{shift.chest_x,shift.chest_y,shift.chest_z});
    if(!passenger)controls.finish(pose,b,levers,raised);
    else {
        // 3BAFD8..3BB080 sets these after the leg springs have advanced.
        for(unsigned i=0;i<2;++i) {
            pose.values[0x80/4+i]=pose.values[0x98/4+i]=F::raw(0x3eb33333);
            pose.values[0x90/4+i]=F::raw(0x3f060a90);
            pose.values[0xe8/4+i]=F(1.f);
        }
    }
    pose.values[0x100/4]=F::raw(form.type==3?0x3f733333:0x3f6b851e);
    pose.values[0x104/4]=F::raw(form.type==3?0x3f7ae147:0x3f733333);
}
} // namespace tt
