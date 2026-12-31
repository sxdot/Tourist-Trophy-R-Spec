#include "tt/bike_recovery.h"

#include "tt/bike_body.h"
#include "tt/bike_driver.h"
#include "tt/bike_events.h"
#include "tt/bike_tire.h"
#include "gt4r/race/posture_math.h"

#include <algorithm>

namespace tt::motion {
namespace ee=gt3r::ee;
namespace {
using gt4r::sim::GroundHit;
constexpr F zero{},one=F::raw(0x3f800000);

void matrix(Fields& s,u32 offset,const Axes& basis) {
    for (u32 i=0;i<3;++i) s.put(offset+12*i,basis[i][0]),s.put(offset+12*i+4,basis[i][1]),s.put(offset+12*i+8,basis[i][2]);
}

// 34B3E0. The road under a course-frame point, searched from 2 m above.
// The hint word is not used by the search, only replaced on a hit.
bool road_under(const RoadGround& road,F x,F height,F z,GroundHit& hit) {
    const F at[3]{x,height+F(2),z};
    return road.query(at,hit);
}

u32 hint_word(const GroundHit& hit) {
    return u32(hit.cluster<<16)|u32(hit.triangle&0xffff);
}

// 2E9140 reads one word per material from 582D50.
bool off_course(int material) {
    return material==2 || material==3 || material==4 || material==6;
}

// 2E79D8 on layout 1, from the current axes.
void hubs(Machine& m) {
    for (u32 i=0;i<2;++i) {
        const auto h=hub_offset(m.input(),i);
        for (u32 k=0;k<3;++k) m.state.put(wheel_offset(i)+0xc+4*k,h[k]);
    }
}

} // namespace

void settle(Machine& m) {
    auto& s=m.state;
    const auto p=m.input().params;
    const auto g=ground(m.input(),true); // 302AA0
    for (u32 k=0;k<3;++k) s.put(0x30+4*k,g.position[k]);
    matrix(s,0x3c,g.basis);
    s.put(0x594,g.pitch);
    s.put(0x598,g.bank);
    s.put(0x58c,s(0x598));
    s.put(0x6a8,one);
    s.put(0x588,s(0x594));
    s.put(0x588,s(0x588)+gt4r::race::posture::atan2(p(0x40)-p(0x44),p(0x18)));
    matrix(s,0xc,axes(s(0x588),s(0x58c),s(0x590)));
    s.put(8,s(0x38)+p(0x3c)/s(0x2c));
    hubs(m);
}

namespace {
// 30AA68.
void peak(Fields& s,F v) {
    const F high=s(0x5e4);
    s.put(0x5e0,v);
    s.put(0x5e8,v);
    if (high<v) s.put(0x5e4,v);
}

// 314618.
void select(Machine& m,int gear) {
    if (m.input().params.byte(0x32)!=4 || gear) m.state.byte(0x540,gear);
}

// 2EF9C8 with no steering input on layout 1. The rear wheel takes the
// rear-steer factor only when it is enabled. Neither wheel adds toe.
F rest_steer(Record p,unsigned i) {
    if (i && p.byte(0x111c)==1) return (-zero)*p(0x1118);
    return zero;
}

// 312A68 with zero travel and zero load on layout 1.
F rest_camber(Record p,unsigned i) {
    F camber=p(0x1028+4*i)+p(0x1030+4*i)*zero;
    if (!i && p(0x1050)!=zero) camber=camber+zero*p(0x1050);
    return camber;
}

struct Placement {
    bool lost=false;
    int off=0,pit=0;
};

// 30A5D0. Height, axes and hubs from the chassis query, then the
// wheel queries at the unloaded hubs, the rest loads and geometry,
// the road frame and finally the settled chassis.
Placement position(Machine& m,const RoadGround& road,F x,F y,F h,F heading,u32 hint,int course_type) {
    auto& s=m.state;
    const auto p=m.input().params;
    GroundHit hit;
    // A miss leaves the native record's height unwritten. Use the
    // height asked for, as Machine::place does.
    F base=h;
    if (road_under(road,x,h,-y,hit)) {
        base=F(hit.point.y);
        hint=hint_word(hit);
    }
    s.put(0,x);
    s.number(0x4c8,int(hint));
    s.put(4,y);
    s.put(0x588,zero);
    s.put(0x58c,zero);
    s.put(0x590,heading);
    s.put(8,base+p(0x3c));
    matrix(s,0xc,axes(s(0x588),s(0x58c),s(0x590)));
    hubs(m);

    Placement out{};
    for (u32 i=0;i<2;++i) {
        const u32 w=wheel_offset(i),a=0x720+0x34*i;
        const F px=s(0)+s(w+0xc),py=s(4)+s(w+0x10),pz=s(8)+s(w+0x14);
        s.put(a,px);
        s.put(a+4,pz);
        s.put(a+8,-py);
        s.number(a+0xc,int(s.read().word(0x4c8)));
        GroundHit g;
        if (road_under(road,px,pz,-py,g)) {
            // 34B378
            s.put(a+0x10,g.point.y);
            s.values(a+0x1c,{g.normal.x,g.normal.y,g.normal.z,g.plane_d});
            s.number(a+0xc,int(hint_word(g)));
            s.byte(a+0x30,0);
            s.byte(a+0x31,g.material);
            s.byte(a+0x32,0);
            s.byte(a+0x33,g.flags);
            s.values(a+0x14,{g.attr_a,g.attr_b});
            s.put(w+0x8c,s(a+0x10));
            s.byte(w+0x89,gt4r::sim::surface_index(g.material,g.flags));
            s.byte(w+0x8a,s.read().byte(a+0x32));
            s.byte(w+0x8b,s.read().byte(a+0x33));
            out.pit+=g.flags&1;
            out.off+=off_course(g.material);
        } else {
            s.byte(a+0x30,1);
            out.lost=true;
            s.byte(w+0x89,0);
            s.byte(w+0x8a,0);
            s.byte(w+0x8b,0);
            s.put(w+0x8c,base+s(w+0x14));
        }
    }
    surface_status(s,out.off,out.pit,m.signal_pit);

    const auto d=m.input().direct;
    for (u32 i=0;i<2;++i) {
        const u32 w=wheel_offset(i);
        // The layout's single wheel per group divides the axle load by one.
        const F load=p(0x108c+4*i)/ee::int_to_f(1)+p(0x358+0x74*i);
        s.byte(w+0xb3,0);
        s.put(w+0x4c,load);
        s.put(w+0x48,load);
        s.put(w+0x94,p(0x324+0x74*i));
        s.put(w,rest_steer(p,i));
        s.put(w+0x1c,zero);
        s.put(w+0x18,zero);
        if (d.word(0x98)==2) s.put(w+0x1c,s(w)); // 2EF9A0
        s.put(w+4,rest_camber(p,i));
        s.put(w+8,zero); // 312B78
    }

    settle(m);
    if (course_type==2) s.put(0x4c4,zero);
    else m.distance(road);
    s.number(0x644,int(s.read().word(0x4c8)));
    s.put(0x640,s(0x38));
    s.put(0x638,s(0x30));
    s.put(0x63c,s(0x34));
    s.put(0x66c,zero);
    return out;
}

// 30AA90 and its callees 30A528, 2F8670 and 2FEF78.
void reset(Machine& m) {
    auto& s=m.state;
    const auto p=m.input().params;
    for (u32 i=0;i<2;++i) {
        const u32 w=wheel_offset(i);
        for (u32 a:{0x30u,0x60u,0x6cu,0x68u,0x70u,0x74u,0x28u,0x2cu,0x20u}) s.put(w+a,zero);
        s.byte(w+0x46,0);
        s.put(w+0x3c,one);
        s.put(0x450+4*i,zero);
    }
    for (u32 i=0;i<2;++i) {
        s.byte(0x544+i,u8(p.byte(0x250+i)-3)<2);
        s.put(0x54c+4*i,zero);
    }
    const u8 shape=p.byte(0x240);
    s.byte(0x543,u8(shape-4)<3 || shape==9 || shape==11);
    s.put(0x53c,zero);
    s.put(0x464,one);
    for (u32 a:{0x4a0u,0x690u,0x488u}) s.put(a,zero);
    s.put(0x4b8,-p(0x58));
    s.put(0x59c,zero);
    s.put(0x4bc,p(0x58));
    for (u32 a:{0x4a4u,0x688u,0x684u,0x680u,0x4c0u,0x48cu,0x5bcu,0x5c0u,0x564u,0x568u,0x56cu,0x47cu}) s.put(a,zero);
    s.byte(0x480,0);
    for (u32 a:{0x4a8u,0x4b4u,0x4acu,0x4b0u,0x6acu}) s.put(a,zero);
    for (u32 i=0;i<2;++i) s.put(wheel_offset(i)+0x64,zero);
    s.put(0x528,zero);
    s.byte(0x481,0);
    s.half(0x516,0);
    for (u32 a:{0x520u,0x524u,0x508u,0x50cu,0x510u}) s.put(a,zero);
    s.half(0x514,0);
    s.half(0x518,0);
    s.byte(0x623,0);
    s.byte(0x541,0);
    s.put(0x5e4,zero);
    peak(s,zero);
    select(m,1);
    s.half(0x51a,0);
    s.byte(0x614,0);
    s.byte(0x615,0);
    s.put(0x62c,zero);
    m.feedback.byte(3,0);
    m.feedback.byte(2,0x80);
    m.feedback.byte(1,0);
    m.feedback.byte(0,0);
    for (u32 a:{0x474u,0x476u,0x478u,0x47au}) s.half(a,0);
    s.byte(0x621,0x7f);
    s.byte(0x620,0x7f);
    s.byte(0x622,0);
    for (u32 i=0;i<2;++i) {
        const u32 w=wheel_offset(i);
        s.put(w+0xbc,zero);
        s.byte(w+0xb2,0xff);
        s.put(w+0xb4,zero);
        s.put(w+0xb8,one);
        for (u32 a:{0x24u,0x40u,0x38u,0x58u,0x90u,0x98u,0x9cu,0xa0u,0xc0u,0xc4u,0x5cu,0xccu,0xd0u,0xd4u}) s.put(w+a,zero);
    }
    s.put(0x55c,zero);
    s.put(0x5a4,zero);
    s.put(0x560,zero);
    s.byte(0x542,0);
    s.put(0x534,zero);
    s.put(0x51c,zero);
    s.put(0x5a0,zero);
    s.byte(0x4d5,0);
    s.byte(0x546,reset_shift_lock(s.read()));
    for (u32 a:{0x5c8u,0x5ccu,0x570u,0x574u,0x578u,0x5acu,0x5a8u,0x584u,0x5d8u}) s.put(a,zero);
    for (u32 i=0;i<2;++i) s.put(wheel_offset(i)+0xdc,zero);
    s.byte(0x69d,1);
    s.put(0x694,one);
    for (u32 a:{0x490u,0x498u,0x494u,0x49cu,0x6a4u,0x678u,0x67cu}) s.put(a,zero);
    s.byte(0x6cb,0);
    s.put(0x6bc,zero);
    s.put(0x6b4,zero);
    s.byte(0x6ca,0);
    s.byte(0x6c9,0);
    s.put(0x6b0,-(m.rules->tuning(0x323c)*F::raw(0x411ccccc)));
    std::fill(s.bytes.begin()+0x6cc,s.bytes.begin()+0x6e0,u8(0));
    s.half(0x69e,0);
}

// 30AE38 with 39F0B8. The speed is already capped by the caller's
// conversion, then by the bike's top speed.
void launch(Machine& m,F v) {
    auto& s=m.state;
    const auto p=m.input().params;
    if (p(0x101c)<v) v=p(0x101c);
    s.put(0x59c,zero);
    for (u32 k=0;k<3;++k) s.put(0x564+4*k,s(0xc+4*k)*v);
    peak(s,v);
    select(m,gear_for_speed(m.input(),v));
    const u8 gear=s.read().byte(0x540);
    s.put(0x538,one);
    s.put(0x51c,v*p(0x2a8+4*gear));
    constexpr F radians=F::raw(0x3dd6774e);
    const auto engine=[&](u32 a){return ee::int_to_f(int(gt3r::u16(p.half(a))))*radians;};
    const u8 kind=p.byte(0x252);
    if (kind==1 || kind==7) { // 39F048
        const F omega=s(0x51c),limit=engine(0x270);
        if (!(omega<limit)) {
            s.put(0x538,limit/omega);
            const F lowest=p(0x280+4*p.byte(0x242));
            if (s(0x538)<lowest) s.put(0x538,lowest);
            s.put(0x51c,s(0x538)*omega);
        }
    }
    const F omega=s(0x51c),idle=engine(0x20e);
    if (omega<idle) s.put(0x51c,idle);
    else if (engine(0x20c)<omega) s.put(0x51c,engine(0x20c));
    const int rpm=ee::to_int(s(0x51c)*F(60.f)/F::raw(0x40c90fda));
    s.half(0x51a,rpm);
    // The forced-induction branch (2F3380) never applies to TT bikes.
    if (p(0x23c)!=zero) throw gt3r::FormatError("Unsupported forced induction at a rolling restart");
    if (!m.driver.read().byte(0x1e)) { // 42FD70
        s.put(0x4b4,one);
        s.put(0x4a8,one);
    }
    s.byte(0x542,1);
    s.put(0x534,one);
    s.put(0x55c,v);
    s.put(0x560,zero);
    for (u32 i=0;i<2;++i) {
        s.put(wheel_offset(i)+0x20,v);
        s.put(wheel_offset(i)+0x28,v);
    }
    for (u32 i=0;i<2;++i) {
        const u32 ratio=p.byte(0x241)?0x2d8+4*p.byte(0x243):0x2d8+4*i;
        s.put(0x54c+4*i,p(ratio)*v);
    }
    s.byte(0x69d,(s.read().byte(0x69d)|1)^1);
}
} // namespace

// 2E6FE0 with 2EC7F8 and 2EC9C0.
void reset_view(Machine& m) {
    auto& s=m.state;
    auto& v=m.view;
    v.put(0,s(0x590));
    s.put(0x618,zero);
    s.put(0x61c,zero);
    v.put(8,zero);
    v.put(4,zero);
    v.put(0x10,zero);
    v.put(0xc,s(0x588));
    // 2E5F00, 2E6020 and 2E5F30 blend the last recorded angles in.
    const F t=zero+s(0x470),rest=one-t;
    const auto blend=[&](u32 previous,u32 current){return s(previous)*t+s(current)*rest;};
    v.put(0x14,zero);
    v.put(0x18,blend(0x824,0x588)-blend(0x830,0x594));
    v.put(0x1c,zero);
    v.put(0x24,zero);
    v.put(0x20,zero);
    v.put(0x28,zero);
    // 2FD3A0. Layout 1 starts with one.
    v.put(0x2c,blend(0x828,0x58c)*m.rules->tuning(0x2e58));
}

bool return_point(const gt4r::sim::ai::CourseLines& lines,const RoadGround& road,
                  int line,F s,bool one_way,ReturnPoint& out) {
    out={};
    const int k=lines.resolve(line);
    if (k<0) return false;
    const auto& points=lines.line(k);
    const size_t n=points.size();
    const F lap(lines.lap());
    if (one_way) {
        const F last=F(points[n-1].dist)-lap;
        if (s<last) s=last;
    }
    // Native wraps without a guard. A course has a positive lap.
    if (zero<lap) {
        while (s<zero) s=s+lap;
        while (lap<=s) s=s-lap;
    }
    size_t i=0;
    while (i<n && !(s<=F(points[i].dist))) ++i;
    if (i==n) i=n-1;
    F x,y,h,x1,y1,h1;
    if (!lines.place_cyclic(k,int(i),s,x,y,h)) return false;
    if (!lines.place_cyclic(k,int(i),s+F(10.f),x1,y1,h1)) x1=x,y1=y;
    out.x=x;
    out.y=y;
    GroundHit hit;
    F from=h;
    out.found=road_under(road,x,from,-y,hit);
    out.tries=1;
    while (!out.found && out.tries<4) {
        from=from+one;
        out.found=road_under(road,x,from,-y,hit);
        ++out.tries;
    }
    // With no road the native hint is the point's road segment halfword,
    // which CourseLines does not keep. It is 0xFFFF when absent.
    out.h=out.found?F(hit.point.y):zero;
    if (out.found) out.hint=gt3r::s32(hint_word(hit));
    out.heading=gt4r::race::posture::atan2(x-x1,y1-y);
    return true;
}

void relocate(Machine& m,const RoadGround& road,const gt4r::sim::ai::CourseLines& lines,
              int course_type,int line,bool keep,ContactPose* exported) {
    if (m.params.bytes[0x30]!=1) throw gt3r::FormatError("Recovery expects the motorcycle wheel layout");
    auto& s=m.state;
    // 4389E0 here and again inside 437788. A signal line is not resolved
    // here, but the second resolution is the same for every request.
    const int k=lines.resolve(line);
    ReturnPoint at{};
    const bool from_line=k>=0 && course_type!=2 && return_point(lines,road,k,s(0x4c4),course_type==1,at);
    // Without a line the native placement hint is left from an earlier
    // call. The current chassis hint is the closest retained value.
    u32 hint=from_line?u32(at.hint):s.read().word(0x4c8);
    F heading=from_line?at.heading:s(0x590);
    F x=at.x,y=at.y,h=at.h;
    if (keep || !from_line) x=s(0),y=s(4),h=s(8);
    const auto placed=position(m,road,x,y,h,heading,hint,course_type);
    reset_view(m);
    reset(m);
    if (const u8 kmh=m.rules->tuning.read().byte(0x39cb))
        launch(m,ee::int_to_f(kmh)*F::raw(0x3e8e38e3));
    if (exported) *exported=contact_pose(m.input());
    for (const auto v:history(m.input())) s.put(v.offset,v.value);
    s.bytes=display_step(m.input());
    m.patch={placed.lost,false,placed.off,placed.pit};
}
} // namespace tt::motion
