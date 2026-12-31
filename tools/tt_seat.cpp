// Observe the producer before the main seated and reduced paths diverge.
// Start from TT's histories for each call. Check each spring's velocity
// as well as the six seat/chest outputs that reach inverse kinematics.
#include "tt_rider.h"
#include "tt/rider_shift.h"

#include <iostream>
#include <memory>

namespace tt {
namespace {
using namespace posture;
using gt3r::diff::Ee;
using gt3r::u32;

struct SeatCheck {
    u32 seat=0;
    fall::SeatImpact impact;
    fall::SeatShift state;
    fall::SeatShiftResult out;
    V3 acceleration{};
    RiderCheck::Result* result=nullptr;

    static F word(Ee& e,u32 a){return F::raw(e.r32(a));}
    static V3 vec(Ee& e,u32 a){return {word(e,a),word(e,a+4),word(e,a+8)};}

    void compare(Ee& e,u32 a,F value) {
        ++result->shift_words;
        if(value.bits==e.r32(a))return;
        if(++result->shift_mismatches<=4)
            std::cerr<<"TT shift "<<std::hex<<"pc=0x"<<e.cur_pc<<" address=0x"<<a
                     <<" J+0x"<<a-seat<<" native=0x"<<value.bits<<" TT=0x"<<e.r32(a)<<std::dec<<'\n';
    }
    void compare(Ee& e,u32 a,V3 value) {
        compare(e,a,value.x);compare(e,a+4,value.y);compare(e,a+8,value.z);
    }
    void begin(Ee& e) {
        const auto sp=e.g32(29),j=seat=e.r32(sp+0x990),b=e.r32(sp+0x994);
        impact={vec(e,j+0x1b4),vec(e,j+0x29c),word(e,j+0x298)};
        acceleration=impact.advance({word(e,b+0x668),word(e,b+0x670),-word(e,b+0x66c)},e.r32(j+0x10)!=0);
    }
    void predict(Ee& e) {
        const auto sp=e.g32(29),j=e.r32(sp+0x990),b=e.r32(sp+0x994);
        if(!result || j!=seat)throw std::runtime_error("Out of sequence rider shift");
        compare(e,sp+0x3f0,acceleration);
        compare(e,j+0x298,impact.remaining);
        compare(e,j+0x29c,impact.direction);
        auto& s=state;
        state=seated_shift(e,j);
        const auto profile=[&](unsigned k){
            return fall::profile_length(std::int16_t(e.r16(sp+0x410+k)),e.r8(sp+0x420+k/2+6));
        };
        fall::SeatShiftInput in;
        in.shift_source=word(e,b+0x90c);
        in.mode_at_least_two=e.r32(sp+0x9c8)!=0;
        in.seat_zero=e.r32(sp+0x9b8)!=0;
        in.weight_request=fall::weight_request(e.r8(b+0x7a1));
        in.hang_limit=profile(0x10);
        in.vertical_scale=profile(0xc);
        in.seat_z=word(e,sp+0x478);
        in.grip_z[0]=word(e,sp+0x4a8);
        in.grip_z[1]=word(e,sp+0x4b8);
        in.reset=e.r32(j+0x10)!=0;
        in.acceleration=acceleration;
        in.impact=impact.remaining;
        in.bike_rotation=from_euler(word(e,b+0x68c),word(e,b+0x694),-word(e,b+0x690));
        in.tuck_requested=e.r32(sp+0x9e0)!=0;
        in.steep_previous_pitch=e.r32(sp+0x9e8)!=0;
        out=fall::seat_shift(s,in);
    }
    void finish(Ee& e) {
        const auto j=seat,r=j+0x310;
        const auto& s=state;
        compare(e,j+0x278,s.weight);
        compare(e,j+0x27c,s.weight_velocity);
        compare(e,j+0x148,s.lateral);
        compare(e,j+0x154,s.lateral_velocity);
        compare(e,j+0x14c,s.vertical);
        compare(e,j+0x150,s.fore_aft);
        compare(e,j+0x160,s.bounce);
        compare(e,j+0x16c,s.bounce_velocity);
        compare(e,j+0x270,s.follow);
        compare(e,j+0x274,s.follow_velocity);
        compare(e,j+0x17c,s.chest_y_velocity);
        compare(e,j+0x180,s.chest_z_velocity);
        compare(e,r+0xcc,out.seat);
        compare(e,r+0xd8,out.chest_x);
        compare(e,r+0xdc,out.chest_y);
        compare(e,r+0xe0,out.chest_z);
        result=nullptr;
    }
};
} // namespace

fall::SeatShift seated_shift(Ee& e,u32 j) {
    const auto r=j+0x310;
    fall::SeatShift s{};
    s.weight=SeatCheck::word(e,j+0x278);
    s.weight_velocity=SeatCheck::word(e,j+0x27c);
    s.lateral=SeatCheck::word(e,j+0x148);
    s.lateral_velocity=SeatCheck::word(e,j+0x154);
    s.bounce=SeatCheck::vec(e,j+0x160);
    s.bounce_velocity=SeatCheck::vec(e,j+0x16c);
    s.follow=SeatCheck::word(e,j+0x270);
    s.follow_velocity=SeatCheck::word(e,j+0x274);
    s.chest_y=SeatCheck::word(e,r+0xdc);
    s.chest_z=SeatCheck::word(e,r+0xe0);
    s.chest_y_velocity=SeatCheck::word(e,j+0x17c);
    s.chest_z_velocity=SeatCheck::word(e,j+0x180);
    return s;
}

void RiderCheck::attach_seat(Ee& ee,const Race& race) {
    auto check=std::make_shared<SeatCheck>();
    ee.add_probe(0x3b38d4,[this,check,race](Ee& e){
        const auto bike=e.r32(e.g32(29)+0x994);
        for(unsigned i=0;i<race.count;++i)if(bike==race.bike(i)) {
            check->result=&results[i];
            check->begin(e);
            return;
        }
        throw std::runtime_error("Unexpected TT seat");
    });
    ee.add_probe(0x3b4228,[check](Ee& e){check->predict(e);});
    ee.add_probe(0x3b500c,[check](Ee& e){check->finish(e);});
}
} // namespace tt
