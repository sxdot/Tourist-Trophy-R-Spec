// Compare a live camera manager, including its handoff to the REP4
// director. Only the subject positions, counters and pad are staged.
// Both camera choices and both random streams run independently.
#include "tt_boundary.h"
#include "tt_rider.h"
#include "tt/course_camera.h"
#include "gt4r/formats/course/course_file.h"

#include "gt4r/race/start_camera.h"

#include <cmath>

namespace ttcheck {
namespace {
using gt3r::diff::Arg;
using tt::motion::Record;
namespace rr=gt4r::race;

// Stage the timer and controller only. The race initializer chooses the
// seed and the first camera. Run the same manager past both handoffs.
int camera_start(Boundary& check,u32 manager,const rr::ReplayScript& script,
                 const std::array<Record,2>& points,float length,ByteSpan data,
                 const gt4r::course::CourseFile& course) {
    auto& e=check.ref;
    const u32 c=check.race.conductor,m=e.r32(c),r=e.r32(m+0x84);
    const u32 screens=e.r32(manager+0xa48);
    const bool split=screens==2;
    const auto record=[&](u32 at,u32 n){return Record{{e.host_ptr(at,n),n}};};
    u32 timer=0;
    e.hle(0x504a80,[&](Ee& cpu){cpu.set_v0(timer);},"Race start timer");
    u32 ticks=0,clips=0,riding=0,shots=0,cases=0;
    for(const bool replay:{false,true})for(const u32 hold:{0u,600u}) {
        if(split && (replay || !hold))continue;
        e.write_bytes(0,check.ram);
        timer=0xe11a739bu*++cases;
        const u32 mode=replay?2:0;
        e.w32(m+0xf0,0);
        e.w32(m+0xbc,hold);
        e.w32(r+0xd8c,mode);
        for(u32 p=0;p<screens;++p) {
            const u32 port=e.r32(manager+0xf8+0x1b4*p);
            e.w32(port+0x198,1);
            e.call(0x3eb120,{Arg::ptr(port),Arg::integer(mode)});
            e.w32(port+0x174,0);
            e.w32(port+0x1a4,0);
        }
        gt4r::ProgramRandom global{e.r32(0x773e60),true};
        tt::view::OnBoard mounted;
        mounted.reset(!script.marks.empty(),tt::view::OnBoard::session_seed(global,timer));
        e.call(split?0x33eec0:0x33af88,{Arg::ptr(r)});
        check.step=ticks;
        check.difference("session seed source",0,0x773e60,global.s,e.r32(0x773e60));
        check.difference("initial camera seed",0,4,mounted.random.s,e.r32(manager+4));

        std::array<tt::view::CourseCamera,2> tv{};
        rr::StartCamera opening;
        rr::CameraMotion motion;
        if(hold) {
            motion=rr::CameraMotion::parse(course.section(data,replay?rr::kSlotReplayStartMotion:rr::kSlotStartMotion));
            opening.begin(&motion,replay,int(hold),{},{});
        }
        for(u32 i=0;i<=hold+120;i++) {
            check.step=ticks++;
            const u32 j=i>hold?i-hold:i;
            const bool zoom=replay && ((j>=5 && j<45) || (j>=67 && j<99));
            e.w32(e.r32(manager+0xf8)+0x174,zoom?0x20:0);
            e.w32(m+0xbc,i<hold?hold-i:0);
            if(!i)e.call(split?0x33efa0:0x33b0f0,{Arg::ptr(r)});
            else e.call(0x31b7f0,{Arg::ptr(manager),Arg::ptr(m),Arg::ptr(c),Arg::integer(1)});
            if(i && opening.active())opening.step();
            const bool path=tt::view::OnBoard::opening(int(hold),replay,i);
            const bool directed=!path && (replay || !i);
            check.difference("opening clock",0,0,path,opening.active());
            if(path || directed)mounted.random.step();
            for(u32 p=0;p<screens;++p) {
                const u32 a=manager+0x1b4*p,cam=e.r32(a+0x154);
                const u32 kind=path?(replay || !i?4:3):directed?1:0;
                check.difference("start dispatch",p,0x150,kind,e.r32(a+0x150));
                const auto state=record(check.race.bike(p)+0x104,0x90c);
                if(path) {
                    ++clips;
                    check.difference("start clip",p,0x194,opening.clip()+1,e.r32(cam+0x194));
                } else if(directed) {
                    ++shots;
                    auto& shot=tv[p];
                    const auto magnification=mounted.magnification(zoom);
                    shot.step(script,state,points[p],state.half(0x4cc),length,mounted.random,magnification.host());
                    check.difference("zoom position",p,0x164,mounted.zoom.position.bits,e.r32(a+0x164));
                    check.difference("zoom rate",p,0x16c,mounted.zoom.rate.bits,e.r32(a+0x16c));
                    check.difference("start pitch",p,0x34,shot.pitch.bits,e.r32(cam+0x34));
                    check.difference("start yaw",p,0x38,shot.yaw.bits,e.r32(cam+0x38));
                    check.difference("start lens",p,12,shot.lens.bits,e.r32(cam+12));
                    check.difference("start focus",p,8,shot.focus.bits,e.r32(cam+8));
                } else {
                    ++riding;
                    mounted.step(p,state,record(c+0x20900+p*0x30,0x30),1,false,false,false,false);
                    check.difference("start mount",p,0x184,1,e.r32(cam+0x184));
                }
            }
            check.difference("start draws",0,4,mounted.random.s,e.r32(manager+4));
        }
    }
    std::cout<<"camera-start="<<ticks<<" cases="<<cases<<" views="<<screens<<" clips="<<clips
             <<" riding="<<riding<<" shots="<<shots<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace

int director_checks(Boundary& check,gt3r::Volume& vol,gt4r::db::SpecDb& db,bool start) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    using gt3r::FormatError;
    using tt::motion::Record;
    namespace crs=gt4r::course;
    auto& e=check.ref;
    const u32 c=check.race.conductor,m=e.r32(c),manager=e.r32(e.r32(m+0x84)+0xd80);
    const u32 screens=e.r32(manager+0xa48),id=e.r32(m+0x78);
    if(!screens || screens>2 || screens>check.race.count)throw FormatError("Missing race screens");
    string label;
    for(const auto& course:db.courses())if(course.id==id)label=course.label;
    const auto data=tt::require(vol,"crs/"+label);
    const auto course=crs::CourseFile::parse(data);
    const auto script=gt4r::race::ReplayScript::parse(course.section(data,crs::kSlotReplay));
    if(script.records.empty())throw FormatError("Course has no director shots");
    const auto track=e.r32(e.r32(m+0x80)+4);
    const auto length=e.rf(e.r32(track+0xdc)+0x14);
    const auto table=e.r32(e.r32(track+0xb0)+0x24);
    const auto screen=e.r32(manager+0xa4c);
    const auto record=[&](u32 at,u32 n){return Record{{e.host_ptr(at,n),n}};};
    const auto camera=[&](u32 p){return e.r32(manager+0x154+p*0x1b4);};
    const auto put=[&](u32 at,float value){e.w32(at,F(value).bits);};
    tt::enable_rider_rotations(e);
    tt::enable_camera_angles(e);
    for(u32 pc:{0x46e150,0x46e1b0})e.hle(pc,[](Ee&){},"Camera lock");
    tt::view::OnBoard mounted;
    mounted.reset(!script.marks.empty());
    e.call(0x5357e8,{Arg::ptr(manager+4)});
    if(!script.marks.empty())e.call(0x5357f8,{Arg::ptr(manager+4)});
    std::array<tt::view::CourseCamera,2> tv{};
    std::array<tt::view::Selection,2> controls{};
    std::array<Record,2> points{};
    std::array<float,2> x{},z{};
    std::array<u32,2> seats{};
    for(u32 p=0;p<screens;++p) {
        const u32 q=seats[p]=camera(p);
        if(!q || e.r32(q)!=0x5c9c00 || e.r32(q+0x184)!=1)throw FormatError("Start in chase view");
        const u32 model=e.r32(e.r32(q+0x190)+0x4840),methods=e.r32(model+8);
        const u32 data=e.call(e.r32(methods+0x64),{Arg::ptr(model+e.r16(methods+0x60))}).v0.lo;
        if(!data || !e.r8(data))throw FormatError("Missing camera focus points");
        points[p]=record(data,4+e.r8(data)*24);
        clear_camera(e,q);
        const auto f=check.race.bike(p)+0x104;
        x[p]=e.rf(f+0x7f0);
        z[p]=e.rf(f+0x7f8);
    }
    if(start)return camera_start(check,manager,script,points,length,data,course);
    tt::motion::Fields q(0x2c4);
    u32 director=0,cuts=0,resets=0,together=0,components=0;
    constexpr u32 ticks=1024;
    for(u32 i=0;i<ticks;++i) {
        check.step=i;
        for(u32 p=0;p<screens;++p) {
            const u32 t=(i+p*49)%192;
            const int counter=i+4<ticks && t>=13 && t<151?int(151-t):t>=151?-120:0;
            const u32 f=check.race.bike(p)+0x104;
            e.w16(f+0x69e,gt3r::u16(counter));
            // Set the independent crash latch out of phase deliberately.
            e.w8(f+0x69d,(i/17&1?4:0)|(t%23<11?2:0));
            const auto& r=script.records[((i+43*p)/12)%script.records.size()];
            const float distance=r.start+(r.end-r.start)*((.5f+float((i+43*p)%12))/12);
            const int lap=std::max(0,int(distance/length));
            e.w16(f+0x4cc,gt3r::u16(lap));
            put(f+0x4c4,distance-lap*length);
            put(f+0x7f0,x[p]+float(i%161)*.14f);
            put(f+0x7f8,z[p]+float(i%161)*.29f);
            const auto state=record(f,0x90c);
            const auto pad=e.r32(manager+0xf8+p*0x1b4);
            const u32 keys=(t==5 || t==57 || t==168?2:0)|(t%31>=21?1:0)|(t%23<6?0x4000:0);
            auto& selection=controls[p];
            e.w32(pad+0x198,1);
            e.w32(pad+0x1a4,selection.previous);
            e.w32(pad+0x174,keys);
            const bool locked=tv[p].record()!=nullptr;
            selection.select(keys,3,locked);
            const bool active=tv[p].recovery(mounted,p,script,state,points[p],lap,length);
            if(!active) {
                resets+=locked;
                mounted.step(p,state,record(c+0x20900+p*0x30,0x30),selection.views[selection.camera],
                             selection.rear,keys&0x4000,false,selection.changed);
            } else {
                ++director;
                cuts+=tv[p].cut();
            }
        }
        together+=tv[0].record() && tv[1].record();
        e.call(0x31b7f0,{Arg::ptr(manager),Arg::ptr(m),Arg::ptr(c),Arg::integer(1)});
        check.difference("manager draws",0,4,mounted.random.s,e.r32(manager+4));
        for(u32 p=0;p<screens;++p) {
            const auto cam=camera(p);
            const auto& shot=tv[p];
            const bool active=shot.record()!=nullptr;
            const u32 expected=active?e.r32(manager+0x174+0x1b4*p):seats[p];
            check.difference("camera dispatch",p,0x154,expected,cam);
            if(expected!=cam)continue;
            if(!active) {
                const auto& s=controls[p];
                check.difference("resume mount",p,0x184,s.views[s.camera],e.r32(cam+0x184));
                mounted.filters[p].configure(q,s.views[s.camera],s.rear);
                camera_fields([&](u32 o){check.difference("mounted filters",p,o,q.read().word(o),e.r32(cam+o));});
                continue;
            }
            const auto idx=u32(shot.record()-script.records.data());
            check.difference("record",p,0x198,table+124*idx,e.r32(cam+0x198));
            auto match=[&](const char* name,u32 o,F f){
                check.difference(name,p,o,f.bits,e.r32(cam+o));
                ++components;
            };
            match("focus",8,shot.focus);
            match("lens",12,shot.lens);
            match("pitch",0x34,shot.pitch);
            match("yaw",0x38,shot.yaw);
            match("roll",0x3c,shot.roll);
            const auto pose=shot.pose();
            tt::view::Camera projection{};
            projection.lens=shot.lens;
            projection.scaled=true;
            check.difference("zoom",p,0x24,projection.zoom().bits,e.r32(cam+0x24));
            const F plane=F::raw(e.r32(manager+0xa80+0x44))*F::raw(e.r32(cam+0x1c));
            check.difference("near",p,0x1c,F(pose.near).bits,plane.bits);
            check_projection(check,"director projection",manager,p,0x8f000,projection.vertical_scale().bits);
            e.w32(manager+0xa4c,screen);
            match("eye x",0x10,F(pose.eye.x));
            match("eye y",0x14,F(pose.eye.y));
            match("eye z",0x18,F(pose.eye.z));
            for(int k=0;k<4;++k)for(int j=0;j<3;++j)
                match("view",0x100+k*16+j*4,F(pose.view.at(j,k)));
        }
    }
    std::cout<<"fall-camera="<<ticks<<" views="<<screens<<" shots="<<director<<" cuts="<<cuts
             <<" resets="<<resets<<" together="<<together<<" components="<<components
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace ttcheck

