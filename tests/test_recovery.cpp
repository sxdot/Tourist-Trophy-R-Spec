// Synthetic checks for the fallen-bike return (3050F0). No disc data:
// a straight road with a raised section, one driving line along it.
#include "tt/bike_recovery.h"
#include "tt/bike_tire.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace tt::motion;
using gt3r::ee::F;
namespace course=gt4r::course;

void check(bool ok,const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}
void near(F value,double expected,double tolerance,const std::string& what) {
    if (!(std::abs(value.host()-expected)<=tolerance))
        throw std::runtime_error(what+": "+std::to_string(value.host())+" vs "+std::to_string(expected));
}
void same(F a,F b,const std::string& what) {
    if (a.bits!=b.bits) throw std::runtime_error(what+": "+std::to_string(a.host())+" vs "+std::to_string(b.host()));
}

constexpr float lap=210, raised=3.5f;

// Road along the course's -z (simulation +y). Stations 40 to 60 are a
// platform with no road beneath it.
course::Runway make_road() {
    course::Runway r{};
    r.length=lap;
    r.min={-20,-5,-230};
    r.max={20,10,30};
    auto slab=[&](float from,float to,float y) {
        const auto n=gt3r::u16(r.vertices.size());
        for (float z:{-from,-to})
            for (float x:{-15.f,15.f}) r.vertices.push_back({{x,y,z}});
        r.triangles.push_back({{gt3r::u16(n),gt3r::u16(n+1),gt3r::u16(n+3)}});
        r.triangles.push_back({{gt3r::u16(n),gt3r::u16(n+3),gt3r::u16(n+2)}});
    };
    slab(-20,40,0);
    slab(40,60,raised);
    slab(60,220,0);
    course::Runway::Cluster c{};
    for (gt3r::u16 i=0;i<r.triangles.size();++i) c.triangles.push_back(i);
    for (int v=0;v<=200;v+=10) {
        const float z=-float(v);
        r.checkpoints.push_back({{-15,0,z},{0,0,z},{15,0,z},float(v)});
        r.checkpoint_lookup.push_back(gt3r::u16(r.checkpoint_lookup.size()));
    }
    c.checkpoint_count=gt3r::u16(r.checkpoints.size());
    // One split near the low x edge. Cluster zero (no road) is empty,
    // so the checkpoint search takes the road's cluster from above.
    r.tree={0};
    r.tree_depth=1;
    r.clusters.push_back({});
    r.clusters.push_back(c);
    return r;
}

course::AiData make_line() {
    course::AiData data{};
    // The file's frame is the simulation's turned half round.
    for (float d:{0.f,20.f,30.f,70.f,80.f,100.f,150.f,200.f}) {
        course::AiLinePoint p{};
        p.y=-d;
        p.heading=F::raw(0xc0490fda).host();
        data.lines[6].push_back(p);
    }
    return data;
}

Machine make_bike() {
    Machine m;
    auto& p=m.params;
    p.put_byte(0x30,1);
    p.put(0x10,F(.7f));
    p.put(0x14,F(.7f));
    p.put(0x18,F(1.4f));
    p.put(0x20,F(.5f));
    p.put(0x3c,F(.5f));
    p.put(0x40,F(.3f));
    p.put(0x44,F(.3f));
    p.put(0x58,F(2.f));
    p.put(0x101c,F(80.f));
    p.put_byte(0x242,6);
    p.put_half(0x26e,12000);
    p.put_half(0x20c,13000);
    p.put_half(0x20e,1200);
    for (unsigned g=0;g<=6;++g) p.put(0x2a8+4*g,F(g?70.f-8.f*float(g):-60.f));
    p.put(0x2d0,F(.3f));
    p.put(0x2d4,F(.31f));
    p.put(0x2d8,F(1/.3f));
    p.put(0x2dc,F(1/.31f));
    p.put(0x1028,F(.01f));
    p.put(0x102c,F(-.02f));
    p.put(0x108c,F(1200.f));
    p.put(0x1090,F(1500.f));
    p.put(0x358,F(40.f));
    p.put(0x3cc,F(50.f));
    p.put(0x324,F(.05f));
    p.put(0x398,F(.06f));

    // A fallen bike with wear, heat, fuel, laps and a driver record.
    auto& s=m.state;
    s.values(0,{3,50,.2f});
    s.values(0x564,{1.5f,-.4f,.3f});
    s.values(0x588,{.1f,-1.4f,.4f});
    s.values(0x59c,{.2f,.3f,-.5f});
    s.put(0x4c4,55.3f);
    s.byte(0x69d,0);
    s.half(0x69e,72);
    s.half(0x4cc,2);
    s.half(0x6a0,100);
    s.put(0x4f0,12.f);
    s.byte(0x486,0);
    s.byte(0x462,1);
    s.byte(0x540,4);
    s.put(0x55c,1.2f);
    s.put(0x4ac,.4f);
    for (unsigned i=0;i<2;++i) {
        const auto w=wheel_offset(i);
        s.put(w+0x50,.93f-.01f*float(i));
        s.put(w+0xa4,.6f);
        s.put(w+0xac,.8f);
        s.put(w+0x20,4.f);
        s.put(w+0x98,1.f);
    }
    for (size_t i=0;i<m.driver.bytes.size();++i) m.driver.bytes[i]=gt3r::u8(i*7+3);
    m.driver.byte(0x1e,0);
    for (size_t i=0;i<m.hull.bytes.size();++i) m.hull.bytes[i]=gt3r::u8(i);
    m.view.put(0x1c,9.f);
    return m;
}

void test_road(const Field& f) {
    gt4r::sim::GroundHit hit;
    const F flat[3]{F(0),F(5),F(-10)},over[3]{F(0),F(5),F(-50)};
    check(f.ground.query(flat,hit) && hit.point.y==0,"Synthetic road faces up");
    check(f.ground.query(over,hit) && hit.point.y==raised,"Synthetic platform");
    bool found=false;
    const F at[3]{F(1),F(.5f),F(-25.f)};
    near(f.ground.course_distance(at,-1,&found),25,1e-3,"Synthetic checkpoints");
    check(found,"Synthetic checkpoint quad");
}

// 437788: two metres above the line, then one metre higher each time.
void test_return_point(const Field& f) {
    ReturnPoint p;
    check(return_point(f.lines,f.ground,6,F(10.f),false,p),"Line present");
    check(p.found && p.tries==1 && p.h==F(),"Road met on the first search");
    near(p.y,10,1e-3,"Station along the line");
    near(p.heading,0,1e-6,"Facing ten metres on");

    check(return_point(f.lines,f.ground,6,F(55.3f),false,p),"Line over the platform");
    check(p.found && p.tries==3,"Third search starts above the platform");
    check(p.h==F(raised),"Height from the road, not the line");

    // Below the lap, a lap is added. A course without a lap first
    // limits the station to the last point less a lap.
    check(return_point(f.lines,f.ground,6,F(-30.f),false,p),"Wrapped station");
    near(p.y,180,1e-3,"Lap added");
    check(return_point(f.lines,f.ground,6,F(-30.f),true,p),"One-way station");
    near(p.y,200,1e-3,"Last point");

    // Requests outside 0..7 try row 6. Row 0 never finds a line.
    check(return_point(f.lines,f.ground,9,F(10.f),false,p),"Row 6 for an unknown line");
    check(!return_point(f.lines,f.ground,0,F(10.f),false,p),"Row 0 fails");
}

void retained(const Machine& before,const Machine& after) {
    check(before.driver.bytes==after.driver.bytes,"Driver record retained");
    check(before.hull.bytes==after.hull.bytes,"Hull left to the collision reset");
    const auto& a=before.state;
    const auto& b=after.state;
    for (unsigned i=0;i<2;++i) {
        const auto w=wheel_offset(i);
        for (gt3r::u32 o:{0x50u,0xa4u,0xacu}) same(a(w+o),b(w+o),"Tire wear and heat retained");
    }
    same(a(0x4f0),b(0x4f0),"Fuel retained");
    check(b.read().half(0x4cc)==2 && b.read().half(0x6a0)==100,"Laps and timers retained");
    check(b.read().half(0x69e)==0,"Recovery timer cleared");
}

void test_relocate_to_line(const Field& f) {
    Machine m=make_bike();
    const Machine before=m;
    ContactPose pose{};
    relocate(m,f.ground,f.lines,0,6,false,&pose);
    const auto& s=m.state;
    ReturnPoint p;
    check(return_point(f.lines,f.ground,6,F(55.3f),false,p),"Reference point");
    same(s(0),p.x,"Line x");
    same(s(4),p.y,"Line y");
    same(s(0x590),p.heading,"Line heading");
    check(s.read().word(0x4c8)==gt3r::u32(p.hint),"Chassis hint from the platform");
    same(s(0x38),F(raised),"Road frame on the platform");
    same(s(0x588),F(),"Level wheelbase");
    same(s(8),s(0x38)+F(.5f)/s(0x2c),"Settled ride height");
    near(s(0x4c4),55.3,.05,"Station recomputed at the return point");

    // 30AE38 converts 30 km/h with an EE multiply.
    const F launch=gt3r::ee::int_to_f(30)*F::raw(0x3e8e38e3);
    same(s(0x55c),launch,"Rolling restart speed");
    for (unsigned i=0;i<2;++i) {
        same(s(wheel_offset(i)+0x20),launch,"Rim speed");
        same(s(0x54c+4*i),m.params.f(0x2d8+4*i)*launch,"Wheel rate");
    }
    same(s(0x568),s(0x10)*launch,"Velocity along the heading");
    check(s.read().byte(0x540)==1 && s.read().byte(0x542)==1,"Launch gear and clutch");
    same(s(0x51c),launch*m.params.f(0x2ac),"Engine speed in first");
    check(s.read().half(0x51a)==gt3r::ee::to_int(s(0x51c)*F(60.f)/F::raw(0x40c90fda)),"Engine rpm");
    check(s.read().byte(0x69d)==0,"Reset flag cleared by the launch");
    same(s(0x4b4),F(1.f),"Throttle opened on a straight");
    same(s(0x4ac),F(),"Brake released");
    same(s(0x6b0),-(F(90.f)*F::raw(0x411ccccc)),"Gravity term");
    for (unsigned i=0;i<2;++i) {
        same(s(wheel_offset(i)+0x98),F(),"Suspension speed reset");
        same(s(wheel_offset(i)+0x4),m.params.f(0x1028+4*i),"Rest camber");
    }

    // Camera, history and display.
    same(m.view(0),s(0x590),"Camera heading");
    same(m.view(0x1c),F(),"Camera kick cleared");
    check(m.feedback.bytes[2]==0x80,"Feedback centred");
    for (gt3r::u32 k=0;k<3;++k) same(s(0x824+4*k),s(0x588+4*k),"History angles");
    check(!m.patch.lost && !m.patch.off,"Both wheels on the road");
    same(F::raw(pose[0]),s(0),"Exported position");
    same(F::raw(pose[4]),s(0x568),"Exported velocity");
    retained(before,m);
}

void test_in_place(const Field& f) {
    Machine m=make_bike();
    m.state.values(0,{3,10,.3f});
    const Machine before=m;
    relocate(m,f.ground,f.lines,2,6);
    const auto& s=m.state;
    same(s(0),F(3.f),"Kept x");
    same(s(4),F(10.f),"Kept y");
    same(s(0x590),F(.4f),"Kept heading");
    same(s(0x38),F(),"Road under the bike");
    same(s(8),F(.5f),"Settled in place");
    same(s(0x4c4),F(),"No station without a return point");
    retained(before,m);

    // The native caller's keep flag takes only the line's heading.
    m=make_bike();
    m.state.values(0,{3,10,.3f});
    relocate(m,f.ground,f.lines,0,6,true);
    same(m.state(0),F(3.f),"Keep x");
    near(m.state(0x590),0,1e-6,"Line heading when kept");
    near(m.state(0x4c4),10,.05,"Station where kept");

    // No line in the request's row.
    m=make_bike();
    m.state.values(0,{3,10,.3f});
    relocate(m,f.ground,f.lines,0,0);
    same(m.state(0x590),F(.4f),"Heading without a line");
    near(m.state(0x4c4),10,.05,"Station without a line");

    m.state.values(0,{1000,1000,1});
    m.state.number(0x4c8,-1);
    m.distance(f.ground);
    same(m.state(0x4c4),F(),"Distance lookup failed, stale station cleared");
}

void test_pit_flag() {
    Fields s(0x90c);
    s.byte(0x4d1,0xdb);
    surface_status(s,1,2,false);
    check(s.bytes[0x4d1]==0xcb && s.bytes[0x648]==1 && s.bytes[0x649]==2,
          "License must retain counts and suppress only the pit signal");
    surface_status(s,0,1,true);
    check(s.bytes[0x4d1]==0xdb && !s.bytes[0x648] && s.bytes[0x649]==1,
          "One wheel suffices to signal pit lane");
    surface_status(s,2,0,true);
    check(s.bytes[0x4d1]==0xcb && s.bytes[0x648]==2 && !s.bytes[0x649],
          "Leaving pit lane clears signal");
}

// 39F048 accepts kinds 1 and 7. The control speed limits the engine
// through the variable ratio, no lower than the gearbox's last ratio.
void test_variable_ratio(const Field& f) {
    for (const float lowest:{.5f,.9f}) {
        Machine m=make_bike();
        m.params.put_byte(0x252,7);
        m.params.put_half(0x270,3000);
        m.params.put(0x280+4*6,F(lowest));
        relocate(m,f.ground,f.lines,0,6);
        const auto& s=m.state;
        const F v=gt3r::ee::int_to_f(30)*F::raw(0x3e8e38e3);
        const F omega=v*m.params.f(0x2ac),limit=gt3r::ee::int_to_f(3000)*F::raw(0x3dd6774e);
        check(s.read().byte(0x540)==1,"Variable ratio starts in first");
        const F ratio=limit/omega<F(lowest)?F(lowest):limit/omega;
        same(s(0x538),ratio,"Variable ratio");
        same(s(0x51c),ratio*omega,"Engine held by the variable ratio");
    }
}

void test_standing(const Field& f) {
    BikeRules rules=default_rules();
    rules.tuning.byte(0x39cb,0);
    Machine m=make_bike();
    m.rules=&rules;
    relocate(m,f.ground,f.lines,0,6);
    const auto& s=m.state;
    check(s.read().byte(0x69d)==1,"Standing reset flag");
    same(s(0x55c),F(),"Standing speed");
    same(s(0x568),F(),"Standing velocity");
    check(s.read().byte(0x540)==1,"Standing in first");
}
} // namespace

int main() {
    const auto road=make_road();
    Field f(road);
    f.course(make_line());
    test_road(f);
    test_pit_flag();
    test_return_point(f);
    test_relocate_to_line(f);
    test_in_place(f);
    test_variable_ratio(f);
    test_standing(f);
    std::cout<<"TT recovery passed\n";
}
