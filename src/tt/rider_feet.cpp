#include "tt/rider_feet.h"
#include "tt/rider_constraints.h"
#include "base/ee_math.h"

namespace tt {
using namespace posture;

// 3B5D74. The two decisions are independent, including the brake
// threshold while moving backward. 3B62B8 can still veto support.
bool FootReturn::peg(unsigned side,F speed,F shift,F rear) {
    if(side==0)return F::raw(0x4031c71c)<=speed || shift<F::raw(0xbd4ccccc);
    return F::raw(0xbce38e37)<=speed || F::raw(0x3dcccccc)<rear;
}

// 2E57A8 and 3B2654. Near the bank limit, finish both phases now.
// The draws still take place.
bool FootReturn::steep(F bank,F road_bank) {
    const auto difference=bank-road_bank;
    return F::raw(0x3fb5c9fb)-(difference<F{}?-difference:difference)<F::raw(0x3e32b8c1);
}

// 3B62F0..3B6550 and 3B6930. A new timer is decremented on the
// very tick it is drawn. Transitions can run through both blocks.
unsigned FootReturn::advance(bool on_peg,bool steep,std::uint32_t& seed) {
    constexpr F dt=F::raw(0x3c888888),tenth=F::raw(0x3dcccccc);
    swung=false;
    if(!on_peg) {
        time={};
        return phase=Support;
    }
    if(phase==Support) {
        time=F::raw(0x3ecccccc)*fall::unit_draw(seed);
        phase=Hold;
    }
    if(phase==Hold) {
        time=time-dt;
        if(time<F{} || steep) {
            time=tenth*fall::unit_draw(seed)+tenth;
            phase=Swing;
        }
    }
    if(phase==Swing) {
        swung=true;
        time=time-dt;
        if(time<F{} || steep) {
            time={};
            phase=Peg;
        }
    }
    return phase;
}
namespace ee=gt3r::ee;
namespace {
constexpr F tick=F::raw(0x3c888888),five_cm=F::raw(0x3d4ccccc);
constexpr F pitch_limit=F::raw(0x3f060a90);
}

void DirtFeet::observe(const Skeleton& s) {
    for(unsigned i=0;i<2;++i) {
        const auto& thigh=s[i?kRThigh:kLThigh];
        auto& l=leg[i];
        l.tip=bone_end(s[i?kRFoot:kLFoot]);
        l.direction=bone_direction(thigh);
        l.thigh=thigh.len;
        l.shank=s[i?kRShank:kLShank].len;
    }
}

// 3B3AA8. Use the projected road normal about the bike's forward
// axis. This is independent of the steering controller's bank limit.
F DirtFeet::bank(F roll,Quat q,V3 normal) {
    return roll+signed_angle_about(axis_y(),normal,rotate(q,-axis_z()));
}

// Shared with the static form editor. Racing applies the sign before
// evaluating the forward reach, then adjusts the spread for leg length.
V3 DirtFeet::extension(unsigned i,F thigh,F peg_x,F lean) {
    constexpr F spread=F::raw(0x3e199999);
    const F x=i?ee::max(thigh*f(.5f),peg_x+spread):ee::min(-thigh*f(.5f),peg_x-spread);
    const F ahead=clamp(F::raw(0x3ea002ef)*lean+F::raw(0xbe437da7),F{},F::raw(0x3e999999));
    return {x,F{},F::raw(0xbeb33333)-ahead};
}

// 3B51B0..3B5D60. Only the incoming phase controls placement. Work
// from the displaced seat in world space and return a local boot target.
DirtFeet::Contact DirtFeet::plant(unsigned i,V3 peg,V3 base,const Ground& g) {
    auto& l=leg[i];
    auto p=extension(i,l.thigh,peg.x,i?-g.bank:g.bank);
    p.x=i?p.x+l.reach:p.x-l.reach;
    F sn,cs;
    ee::sincos(g.angles.y,sn,cs);
    const V3 forward{sn,F{},cs},side{-cs,F{},sn};
    auto boot=g.seat+(side*(-p.x)+forward*p.z);
    const auto height=[&](V3 v) {
        return -((g.normal.x*v.x+g.normal.z*v.z)+g.offset)/g.normal.y;
    };
    const F cosine=ee::max(F{},dot(-l.direction,g.normal));
    boot.y=height(boot)+ee::sqrt(f(1)-cosine*cosine)*five_cm;
    const auto result=rotate(g.previous_inverse,boot-g.origin);
    const auto d=base-result;
    const F length=dot(d,d);
    const F reach=(l.thigh*l.thigh+l.shank*l.shank)+l.thigh*F::raw(0x3cf5c28f);
    if(reach<length)l.reach=ee::max(-five_cm,l.reach-tick);
    else if(length<reach || (i?result.x<peg.x+five_cm:peg.x-five_cm<result.x))
        l.reach=ee::min(five_cm,l.reach+tick);
    return {result,F::raw(0x3ecccccc)<ee::abs(boot.y-height(g.origin))};
}

// 3B66AC..3B692C. One timer, visited left then right. At 40° the
// timer clears only on the inside. The exit threshold is 35°.
void DirtFeet::advance(unsigned i,FootReturn& foot,V3 a,F slope,bool tuck,bool steep,
                       bool braking,bool edge) {
    constexpr F enter=F::raw(0x3f32b8c1),leave=F::raw(0x3f1c61a8),limit=F::raw(0x3f860a90);
    const F banked=-(i?f(1):f(-1))*slope;
    auto& phase=foot.phase;
    if(phase==FootReturn::Peg) {
        const bool inside=i?a.z<F{}:F{}<a.z;
        if(enter<banked && -pitch_limit<a.x && a.x<pitch_limit) {
            if(inside)duration=ee::min(f(10),duration+tick);
        } else if(inside)duration={};
        if(F::raw(0x3e800000)<duration && !tuck) {
            phase=FootReturn::Extended;
            foot.time={};
            duration={};
        }
    }
    if(phase==FootReturn::Extended) {
        if(tuck || banked<leave || edge) {
            foot.time={};
            phase=FootReturn::Peg;
        } else if(steep || (i && braking) || limit<banked ||
                  a.x<-pitch_limit || pitch_limit<a.x) {
            foot.time={};
            phase=FootReturn::Returning;
        }
    }
    if(phase==FootReturn::Returning) {
        foot.time=foot.time+tick;
        if(f(1)<=foot.time) {
            phase=FootReturn::Peg;
            foot.time={};
        }
    }
}

// 3B89AC..3B8AA4. At 5 cm TT discards the spring and velocity.
// Both 1 cm tests use the LEFT tip (f5), including 3B8A7C on the right.
bool DirtFeet::heel(unsigned i,V3 normal,F offset,F& angle,F& velocity) const {
    const auto clearance=[&](unsigned k){return dot(leg[k].tip,normal)+offset;};
    if(!(clearance(i)<five_cm))return false;
    const auto drive=clearance(0)<F::raw(0x3c23d70a)?F::raw(0xc18ba057):F{};
    velocity=drive*tick;
    angle=angle+velocity*tick;
    return true;
}

} // namespace tt
