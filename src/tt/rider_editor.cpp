#include "tt/rider_editor.h"
#include "tt/rider_torso.h"
#include "tt/rider_feet.h"
#include "tt/rider_opening.h"
#include "base/ee_math.h"

namespace tt::riding {
using namespace posture;
namespace ee=gt3r::ee;
namespace {
constexpr F half_pi=F::raw(0x3fc90fda);
constexpr F quarter_pi=F::raw(0x3f490fda);
constexpr F margin=F::raw(0x3d4ccccc);
F unit(F x){return clamp(x,F{},f(1));}
V3 point(Vec3 v){return {F(v.x),F(v.y),F(v.z)};}

// 3833A0. The inside boot leaves the peg between 20 and 25 degrees.
// Project the extended leg to the stage floor, in world space.
V3 dirt_foot(V3 peg,F thigh,const RiderFrame& frame,Quat rotation,V3 seat,int i,F& inward) {
    const auto roll=frame.angles.z;
    const F weight=unit(F::raw(0x413758b6)*(i?-roll:roll)-f(4));
    const F keep=f(1)-weight;
    inward=unit(keep+weight*F::raw(0x3e4ccccc));
    const auto offset=DirtFeet::extension(i,thigh,peg.x,ee::abs(roll));
    auto foot=rotate(about_y(frame.angles.y),offset)+
              (rotate(rotation,seat)+frame.origin);
    foot.y={};
    foot=rotate(conjugate(rotation),foot-frame.origin);
    return peg*keep+foot*weight;
}
} // namespace

EditorMount::EditorMount(gt4r::ByteSpan block) {
    // ShowRoomCarParamSponsor::vf10 (424FF0). The fork is evaluated
    // directly from the CAR4 points before projecting to the floor.
    auto d=[&](unsigned offset){return F(gt3r::read_le<float>(block,offset));};
    const F rake=ee::atan((d(0x18)-d(0xc))/(d(0x14)-d(8)));
    const F sn=ee::sin(rake),cs=ee::cos(rake);
    wheels[0].y=(d(8)+d(0x1c)*sn)-d(0x20)*cs;
    wheels[0].z=(d(0xc)-d(0x1c)*cs)-d(0x20)*sn;
    wheels[1].y=d(0x38);
    wheels[1].z=d(0x3c);
    for(unsigned i=0;i<2;++i) {
        auto& w=wheels[i];
        w.half=d(0x50+12*i)*f(.5f);
        w.ring=(d(0x4c+12*i)-f(20)*F::raw(0x38d1b715))-w.half;
    }
}

RiderFrame EditorMount::place(F degrees) const {
    constexpr F rad=F::raw(0x3c8efa35),deg=F::raw(0x42652ee0);
    const F roll=-degrees*rad;
    const F sr=ee::sin(roll),cr=ee::cos(roll);
    F pitch{};
    auto contact=[&](const Wheel& w) {
        return V3{sr*w.half,(w.y-ee::cos(pitch)*w.ring)-cr*w.half,w.z-ee::sin(pitch)*w.ring};
    };
    for(int i=0;i<3;++i) {
        const auto d=contact(wheels[1])-contact(wheels[0]);
        pitch=ee::atan((d.x*sr+d.y*cr)/d.z);
    }
    const auto front=contact(wheels[0]),rear=contact(wheels[1]);
    const F h=(rear.x*sr+rear.y*cr)*ee::cos(pitch)-rear.z*ee::sin(pitch);
    // 424E78 returns angles in degrees. 1AC6D8 converts back to
    // radians before the editor updates the spring.
    return {{rear.x*cr-rear.y*sr,F::raw(0xbc23d70a)-h,-(front.z+rear.z)*f(.5f)},
            {-(pitch*deg)*rad,F{},-(roll*deg)*rad}};
}

// 382D00. Taken after the camera group converts degrees to radians.
void EditorMotion::step(F roll) {
    constexpr F dt=F::raw(0x3c888888); // 18B0EC. One ULP below host 1.f/60.
    const F target=clamp(roll/F::raw(0x3f060a90),f(-1),f(1));
    velocity=velocity+((target-bank)*f(100)-velocity*f(20))*dt;
    bank=bank+velocity*dt;
}

// 382E98. Reuse the common reach and posture solver. The editor has
// no throttle, clutch, ground queries or rider reaction delays.
RiderTargets EditorMotion::pose(Skeleton& rider,const BikeRig& rig,const Form& form,
                                const RiderFrame& frame,F steer) const {
    RidingRecord r{};
    const F roll=frame.angles.z;
    const Quat rotation=from_euler(frame.angles.x,frame.angles.y,roll);
    const bool dirt=form.type==3;
    auto seat=point(rig.seats[1]);
    seat.z=seat.z+length_setting(form,2);
    r.put(0x14,frame.origin);
    r.put(0x20,frame.angles);
    r.put(0x2c,seat);
    const auto bars=grips::targets(rig.bars,steer);
    for(unsigned i=0;i<2;++i) {
        auto foot=point(rig.pegs[i]);
        auto inward=f(1);
        if(dirt)foot=dirt_foot(foot,rider[i?kRThigh:kLThigh].len,frame,rotation,seat,i,inward);
        r.put(0x38+12*i,bars.grip[i]);
        r.put(0x50+12*i,foot);
        r.put(0x68+12*i,bars.axis[i]);
        r.values[0x88/4+i]=inward;
    }
    const F magnitude=ee::abs(bank);
    const F shifted=magnitude<=margin?F{}:(bank>F{}?bank-margin:bank+margin)*f(.5f);
    const F hang=length_setting(form,10);
    r.put(0xcc,{clamp(shifted,-hang,hang),-((bank*bank)*length_setting(form,8)),{}});
    r.put(0xc0,{{},f(-2.5f),f(-10)});
    r.values[0xa0/4]=angle_setting(form,5);
    r.values[0xa4/4]=(angle_setting(form,6)*roll)/quarter_pi;
    r.values[0xa8/4]=angle_setting(form,7)*magnitude+angle_setting(form,9)*(f(1)-magnitude);
    r.values[0xac/4]=(angle_setting(form,11)*roll)/quarter_pi;
    r.values[0xb4/4]=bank*pelvis_angle(hang);
    r.values[0x100/4]=F::raw(dirt?0x3f733333:0x3f6b851e);
    r.values[0x104/4]=F::raw(dirt?0x3f7ae147:0x3f7851eb);
    auto targets=rider_targets(r,rider);
    auto& c=targets.controls;
    c.keep_hands=0;
    F sn,cs;
    ee::sincos(roll*length_setting(form,3),sn,cs);
    c.head_up=rotate(rotation,rotate(about_x(F::raw(0xbf20d97a)),{sn,cs,F{}}));
    solve_rider(rider,targets);

    // 383DC4..384174. Determine the minimum opening from the first
    // fit in the bike's XZ plane. Then apply the two editor sliders.
    const auto inverse=conjugate(rotation);
    const F opening=length_setting(form,0);
    const F base=opening*F::raw(dirt?0x3eb2b8c1:0x3e32b8c1);
    const F slope=F::raw(dirt?0x413758b6:0x40b758b5);
    for(unsigned i=0;i<2;++i) {
        const auto hip=rotate(inverse,rider[i?kRThigh:kLThigh].pos);
        const auto knee=rotate(inverse,rider[i?kRShank:kLShank].pos);
        const F x=hip.x-knee.x,z=hip.z-knee.z;
        const F radius=ee::sqrt(x*x+z*z);
        // 382E28. Clamp before the inverse sine, including zero-radius cases.
        const F peg_angle=fall::bounded_acos(hip.x,radius,F(rig.pegs[i].x)+(i?margin:-margin));
        const F actual=fall::bounded_acos(hip.x,radius,knee.x);
        const F minimum=clamp(i?actual-peg_angle:peg_angle-actual,F{},half_pi)/half_pi;
        const F ask=(opening*slope)*(i?-roll:roll)+(-base)*slope;
        c.elbow[i]=unit(length_setting(form,1));
        c.knee[i]=unit(ee::max(minimum,clamp(ask,F{},opening)));
    }
    solve_rider(rider,targets);
    return targets;
}
} // namespace tt::riding
