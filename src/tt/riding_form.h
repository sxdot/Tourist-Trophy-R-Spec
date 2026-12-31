#pragma once
#include "base/bytes.h"
#include <algorithm>
#include <array>
#include <cstddef>

namespace tt {
// The menu, rider skeleton and balance controller share one profile.
// Angles are in degrees and the three seat offsets are metres.
struct Form {
    float knee=.4f, elbow=.5f, seat=0, level=.63f, head=3.8f, lean=9;
    float low=9, high=10, vertical=0, hang=.13f, twist=-6;
    float head_yaw=.5f;
    int type=1; // IN, WITH, OUT or DIRT. DIRT changes two length scales.
    bool operator==(const Form&) const = default;
};

// Stored riding-form indices, shared by new cards and MRidingForm.
namespace riding {
struct Style {
    int type=1,height=175;
    std::array<int,12> values{};
};

// 381B28..381E14. The third value is the number of decimal places
// the Adhoc editor uses to display the signed integer index.
struct Slider {
    const char* label;
    int min,max,precision;
    float Form::* member;
    float scale;
};
inline constexpr Slider sliders[]{
    {"RFELeg",0,80,0,&Form::knee,100},
    {"RFEArmpit",30,80,0,&Form::elbow,100},
    {"RFESeatPosition",-30,50,1,&Form::seat,1000},
    {"RFEHeadRoll",0,100,0,&Form::level,100},
    {"RFEHeadYaw",0,100,0,&Form::head_yaw,100},
    {"RFEHeadPitch",-80,80,1,&Form::head,10},
    {"RFESwing",-8,25,0,&Form::lean,1},
    {"RFEInclination",8,25,0,&Form::high,1},
    {"RFESlidedown",0,5,0,&Form::vertical,100},
    {"RFEUpInclination",8,25,0,&Form::low,1},
    {"RFESlide",5,25,0,&Form::hang,100},
    {"RFEYaw",-25,0,0,&Form::twist,1},
};
inline Slider limits(std::size_t i,int type) {
    Slider s=sliders[i];
    if(type==3)switch(i){
        case 0:s.min=50;break;
        case 1:s.min=40;s.max=100;break;
        case 2:s.min=-50;s.max=0;break;
        case 6:s.min=5;break;
        case 7:case 9:s.min=5;s.max=10;break;
        case 8:s.max=10;s.precision=1;s.scale=1000;break;
        case 10:s.min=30;s.max=50;s.precision=1;s.scale=1000;break;
    }
    return s;
}

inline Style preset(int type,int height=175) {
    // Indices returned by TT preset routine 3826E0 for IN,
    // WITH, OUT and DIRT. Changing type leaves riderHeight alone.
    type=std::clamp(type,0,3);
    static constexpr std::array<int,12> values[]{
        {40,55,8,88,50,70,-2,17,0,9,17,-2},
        {40,50,0,63,50,38,9,10,0,9,13,-6},
        {40,55,0,79,50,3,23,9,0,9,14,-25},
        {60,84,-50,62,50,-12,9,10,0,10,50,-6}};
    return {type,height,values[type]};
}
inline Form form(const Style& style) {
    Form out;
    out.type=style.type;
    for(std::size_t i=0;i<std::size(sliders);++i) {
        auto s=limits(i,style.type);
        if(s.member)out.*s.member=float(style.values[i])/s.scale;
    }
    return out;
}
// 382A88 reads the same indices from the current profile and from
// a race entry at +11D0. The seat and the last seven sliders are signed.
inline Style read_indices(gt3r::ByteSpan bytes) {
    if(bytes.size()<20)throw gt3r::FormatError("Incomplete TT riding form");
    Style out;
    out.type=bytes[0];
    for(unsigned j=0;j<5;++j)out.values[j]=j==2?gt3r::s8(bytes[3]):bytes[1+j];
    for(unsigned j=5;j<12;++j)out.values[j]=gt3r::read_le<gt3r::s16>(bytes,6+2*(j-5));
    return out;
}
} // namespace riding

inline Form riding_form(gt3r::ByteSpan entry) {
    if(entry.size()<0x11e4)throw gt3r::FormatError("Incomplete TT race entry");
    return tt::riding::form(tt::riding::read_indices(entry.subspan(0x11d0)));
}

} // namespace tt

