// Two complete race schedulers. Only event choices, the initial random word
// and pad samples cross the boundary in a normal run. An explicit
// --boundary case stages the same specific inputs on both sides.
// Never patch a native result into TT
// or seed a native bike with the captured physical state.
#include "tt_boundary.h"
#include "tt_object_checks.h"
#include "../tests/supersport.h"
#include "tt_demo.h"
#include "tt_float_sites.h"
#include "tt_recording.h"
#include "tt_course_audio.h"
#include "tt_rider.h"
#include "tt_editor.h"
#include "tt/bike_setup.h"
#include "tt/bike_meter.h"
#include "tt/bike_controls.h"
#include "gt4r/race/sections.h"
#include "gt4r/race/race_flow.h"
#include "gt4r/race/race_display.h"
#include "tt/ride_log.h"
#include "tt/ride_options.h"
#include "tt/ghost_lap.h"
#include "tt/race_session.h"
#include "tt/bike_events.h"
#include "tt/race_input.h"
#include "tt/race_device.h"
#include "tt/menu_rotation.h"
#include "tt/menu_graph.h"
#include "gt4r/menu/image_pack.h"
#include "gt4r/menu/game.h"
#include "gt4r/menu/runtime.h"
#include "tt/race_grid.h"
#include "gt4r/sim/ai/entrant.h"
#include "tt/race_result.h"
#include "tt/replay_camera.h"
#include "tt/rider_dimensions.h"
#include "base/log.h"
#include "gt4r/formats/course/course_file.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>

namespace {
using namespace gt4r;
using gt3r::diff::Arg;
using gt3r::diff::Ee;
using gt3r::wr32;
using std::string;

struct Check : ttcheck::Boundary {
    using Boundary::Boundary;
    void bytes(const string& name,u32 slot,u32 address,ByteSpan data,unsigned base=0) {
        const auto* p=ref.host_ptr(address+base,data.size());
        const auto where=std::mismatch(data.begin(),data.end(),p);
        if(where.first!=data.end())
            difference(name,slot,base+u32(where.first-data.begin()),*where.first,*where.second);
    }
    void checkpoints(const tt::race::Session& native) {
        const auto c=race.conductor,m=ref.r32(c),table=ref.r32(ref.r32(m+0x60)+8);
        for(unsigned k=0;k<=native.course.sectors;++k) {
            const auto& split=native.splits[k];
            difference("gate lap",k,0x21248,u16(split.lap),ref.r16(c+0x21248+2*k));
            difference("gate count",k,0x21268,split.count,ref.r8(c+0x21268+k));
            difference("gate fixed",k,0x212a8,split.frozen,ref.r8(c+0x212a8+k));
            for(int j=0;j<split.count;++j) {
                const auto index=6*k+j;
                difference("gate clock",k,0x20c48+4*index,split.time[j],ref.r32(c+0x20c48+4*index));
                // TT does not shift old IDs along with the times. When
                // no ID has ever been written, verify the original
                // byte survived untouched, including in split-close.
                const auto id=split.slot[j]==tt::timing::Split::unused?ram[c+0x212e8+index]:split.slot[j];
                difference("gate rider",k,0x212e8+index,id,ref.r8(c+0x212e8+index));
            }
        }
        auto lap=[&](const char* name,unsigned i,u32 at,const tt::timing::LapTimes& t) {
            for(unsigned k=0;k<native.course.sectors;++k)
                difference(name,i,4*k,t.elapsed[k],ref.r32(at+4*k));
            difference(name,i,64,t.total,ref.r32(at+64));
        };
        if(!native.rules.disqualify)lap("race best",0,m+0x928,native.fastest);
        for(unsigned i=0;i<race.count;++i) {
            const auto& rider=native.entries[i];
            difference("last gate",i,0x21468,rider.split_at,ref.r32(c+0x21468+4*i));
            for(unsigned k=0;k<=native.course.sectors;++k) {
                const auto& s=rider.sectors[k];
                const auto index=16*i+k;
                difference("sector",i,k,s.delta,ref.r32(c+0x21480+4*index));
                difference("sector best",i,k,s.best,ref.r32(c+0x21600+4*index));
                difference("sector lap",i,k,u16(s.best_lap),ref.r16(c+0x21780+2*index));
            }
            const auto entry=ref.r32(table+4*i);
            if(!native.rules.disqualify) {
                lap("rider best",i,entry+0x1220,rider.best_lap);
                lap("rider lap",i,entry+0x1264,rider.current_lap);
            }
        }
    }
    void compare_seat(const tt::race::Session& native,unsigned i,unsigned index_in_bike,unsigned slot) {
        const auto& seat=native.pose(slot);
        const auto& h=seat.riding.history;
        const u32 j=race.bike(i)+0xa10+0x1d80*index_in_bike;
        auto word=[&](const char* name,u32 offset,u32 value) {
            difference(name,slot,offset,value,ref.r32(j+offset));
        };
        word("rider_seed",0x1c,seat.seed);
        word("rider_mode",0x1d68,h.torso.mode);
        word("fall_style",0x1d34,seat.detached.doll.clock.style);
        word("rider_pitch",0x1e8,h.pitch.bits);
        word("rider_limit",0x1ec,h.limit.bits);
        word("rider_torso",0x1f0,h.torso_length.bits);
        if(step && !seat.detached.active) {
            word("rider_hint",0xc4c,h.hint);
            word("rider_velocity",0x6c,seat.motion.velocity.x.bits);
            word("rider_velocity",0x70,seat.motion.velocity.y.bits);
            word("rider_velocity",0x74,seat.motion.velocity.z.bits);
            if(seat.riding.form.type==3) {
                word("dirt_duration",0x2d4,h.dirt.duration.bits);
                for(u32 k=0;k<2;++k)
                    word("dirt_reach",0x2cc+4*k,h.dirt.leg[k].reach.bits);
            }
            for(u32 k=0;k<5;++k)
                word("lever_rate",0x40+4*k,h.controls.velocity[k].bits);
            for(u32 k=0;k<2;++k) {
                word("boot_phase",0x20+4*k,h.feet[k].phase);
                word("boot_timer",0x2b8+4*k,h.feet[k].time.bits);
                word("heel_rate",0x1d4+4*k,h.heel_rate[k].bits);
                word("shank_rate",0x1cc+4*k,h.shank_rate[k].bits);
            }
            for(u32 at=0;at<=0xf4;at+=4)
                word("riding_pose",0x310+at,seat.riding.pose.at(at).bits);
        }
        const auto pair=ref.r32(race.entry(ram,i)+0x4840)+0x620+0x1790*index_in_bike;
        const auto index=ref.r32(pair+0xd40);
        if(index>1)throw FormatError("Invalid TT pose buffer");
        difference("rider_buffer",slot,0xd40,u32(seat.buffer),index);
        const auto active=pair+0x6a0*index;
        for(unsigned k=0;k<tt::CapturedPose::offsets.size();++k) {
            const auto& bone=seat.skeleton()[k];
            const auto& p=bone.pos;
            const auto& q=bone.q;
            const auto base=tt::CapturedPose::offsets[k];
            auto offset=base;
            for(auto f:{p.x,p.y,p.z,q.x,q.y,q.z,q.w}) {
                const auto expected=ref.r32(active+offset);
                if(f.bits!=expected)difference("rider_joint",slot,offset,f.bits,expected);
                offset+=4;
                if(offset==base+12)offset+=4; // vector padding
            }
        }
    }
    void compare(const tt::race::Session& native) {
        checkpoints(native);
        const auto c=race.conductor;
        if(native.rules.pursuit())
            difference("lead",0,0x24116,native.entries[0].lead_ticks,ref.r16(c+0x24116));
        if(native.rules.disqualify)
            difference("pylons",0,0x24114,native.field.penalties.objects,ref.r16(c+0x24114));
        if(native.rules.disqualify && native.done) {
            const auto r=ref.r32(c);
            difference("result code",0,0x88,u32(native.judge_code()),ref.r32(r+0x88));
            difference("result time",0,0x8c,native.judge_time(),ref.r32(r+0x8c));
        }
        difference("seed",0,0,native.field.seed,ref.r32(0x773e60));
        difference("race_clock",0,0,native.clock.race,ref.r32(c+0x23960));
        difference("elapsed",0,0,native.clock.elapsed,ref.r32(c+0x23964));
        difference("approach",0,0,native.clock.await_line,ref.r8(c+0x20a2b));
        for(unsigned i=0;i<race.count;++i) {
            const auto& bike=native.field.bikes[i];
            const u32 b=race.bike(i),p=race.params(i),g=c+0x236a0+0x60*i;
            difference("order",i,0,native.timing_order(i),ref.r32(c+0x2396c+4*i));
            if(!step) {
                difference("weight gate",i,0x20a35,bike.inhibit_weight_shift,ref.r8(c+0x20a35));
                if(i==0 && native.rules.signal)difference("sign byte",i,0x20a36,native.rules.pattern,ref.r8(c+0x20a36));
                bytes("parameters",i,p,bike.params.relocated(p));
                bytes("points",i,ref.r32(g),bike.points);
            }
            difference("start_pace",i,0x20a6a,bike.pace,ref.r8(c+0x20a6a+i));
            difference("start_speed",i,0x20a64,bike.limit,ref.r8(c+0x20a64+i));
            bytes("bike",i,b+0x104,bike.state.bytes);
            const u32 seats=ref.r32(b+0xa10+0x3b00);
            difference("seat_count",i,0x3b00,native.rules.tandem?2:1,seats);
            compare_seat(native,i,0,i);
            if(native.rules.tandem)compare_seat(native,i,1,race.count);
            bytes("driver",i,b+0x14,ByteSpan(bike.driver.bytes).first(0xe4));
            // Compare the defined fields, excluding allocator residue in
            // unused profile ranges, vector padding and host pointers.
            bytes("feedback",i,c+0x208a0+16*i,ByteSpan(bike.feedback.bytes).first(4));
            bytes("camera",i,c+0x20900+48*i,bike.view.bytes);
            const auto d=ref.r32(c+0x240fc+4*i);
            const ByteSpan profile=bike.profile.bytes,hull=bike.hull.bytes;
            bytes("profile",i,d,profile.first(0x79));
            bytes("profile",i,d,profile.subspan(0x7c,8),0x7c);
            bytes("profile",i,d,profile.subspan(0xa8,0x1a),0xa8);
            bytes("hull",i,g,hull.subspan(0x10,12),0x10);
            bytes("hull",i,g,hull.subspan(0x20,36),0x20);
            bytes("hull",i,g,hull.subspan(0x50,12),0x50);
        }
    }
};

// Only the reference game owns two conductor entries in Free Run.
// Run the same independent playback session and post-lap handoff as
// the desktop. No ghost samples come from the reference machine.
struct GhostCheck {
    std::unique_ptr<tt::race::Session> shadow;
    std::optional<tt::race::Session::Snapshot> start;
    std::unique_ptr<tt::game::GhostLap> playback;
    unsigned starts=0,samples=0,ahead=0,changes=0;
    bool previous=false;
    void tick(tt::race::Session& live,tt::game::RideLog& log,const tt::game::RideLog::Step& input) {
        auto& e=live.entries[0];
        const auto running=e.on_clock;
        log.record(live,input);
        const bool crossing=!running && e.on_clock;
        if(e.improved) {
            ++starts;
            playback=std::make_unique<tt::game::GhostLap>(*shadow,log);
            if(!start || !playback->adopt(live,*start))throw FormatError("Missed the live ghost handoff");
        }
        if(playback)playback->step(live,crossing,&log);
        if(crossing || e.scored)start=live.capture();
    }
    void compare(Check& check,const tt::race::Session& live) {
        if(!playback)return;
        const auto b=check.race.bike(1)+0x104;
        auto& ref=check.ref;
        const auto& e=live.entries[0];
        check.difference("ghost active",1,0x487,playback->visible(),!ref.r8(b+0x487));
        if(!playback->visible())return;
        ++samples;
        ahead+=e.place==2;
        changes+=previous!=(e.place==2);
        previous=e.place==2;
        const auto& s=shadow->field.bikes[0].state;
        // 300070 restores the bike, then calls 2E6FE0 for slot one.
        // The view and error history can differ even at equal coordinates.
        check.bytes("ghost camera",1,check.race.conductor+0x20930,shadow->field.bikes[0].view.bytes);
        check.difference("ghost fraction",1,0x470,playback->fraction().bits,ref.r32(b+0x470));
        check.difference("ghost place",1,0x4cf,3-e.place,ref.r8(b+0x4cf));
        check.difference("ghost order",1,4,live.timing_order(1),ref.r32(check.race.conductor+0x23970));
        for(u32 offset:{0,4,8,0x120,0x124,0x214,0x218,0x488,0x4a8,0x4ac,0x4c4,0x55c,0x560,0x564,0x568,0x56c,0x588,0x58c,
                        0x590,0x59c,0x5a0,0x5a4,0x5e0,0x618,0x61c,0x650,0x7f0,0x7f4,0x7f8,0x8e8,0x8ec,0x900,0x904})
            check.difference("ghost motion",1,offset,s.read().word(offset),ref.r32(b+offset));
    }
};

// Test input only. Follow a previously observed lap with three digital
// steering positions and on/off pedals. Both races receive the same
// 16 pad bytes. Neither receives a position, angle, velocity or time.
// This exercises an actual two-lap finish even when an open-loop pad
// recording diverges from a different emulator's float arithmetic.
class TestRider {
    struct Sample { double station,x,y,speed; };
    std::vector<Sample> line;
    double error=0;
    int turn=0,gas=0;
public:
    explicit TestRider(const char* path) {
        if(!path)return;
        std::ifstream file(path);
        if(!file)throw FormatError("Cannot open reference lap");
        Sample p;
        while(file>>std::ws && !file.eof()) {
            if(!(file>>p.station>>p.x>>p.y>>p.speed) || line.size()>=100000 ||
               !std::isfinite(p.station+p.x+p.y+p.speed) || p.station<0 || p.speed<0 ||
               (!line.empty() && p.station<=line.back().station))
                throw FormatError("Invalid lap sample");
            line.push_back(p);
        }
        if(line.size()<2)throw FormatError("Missing lap samples");
    }
    tt::motion::PadFrame poll(const tt::race::Session& race,unsigned step) {
        tt::motion::PadFrame frame;
        frame.count=6;
        if(step<=186)return frame;
        frame.kind=6;
        const auto& b=race.field.bikes[0].state;
        const double velocity=b.get(0x55c),station=b.get(0x4c4),heading=b.get(0x590);
        const double length=race.field.length;
        if(!(length>0 && line.back().station<=length))throw FormatError("Lap exceeds course");
        auto at=[&](double offset)->const Sample& {
            double s=std::fmod(station+offset,length);
            if(s<0)s+=length;
            const auto i=std::lower_bound(line.begin(),line.end(),s,
                [](const Sample& p,double x){return p.station<x;});
            return i==line.end()?line.front():*i;
        };
        const auto& aim=at(std::max(8.,velocity+3));
        const double dx=aim.x-b.get(0),dy=aim.y-b.get(4);
        const double lateral=dx*std::cos(heading)+dy*std::sin(heading);
        const double lean=std::clamp(std::atan(2*lateral*velocity*velocity/
                               (std::max(1.,dx*dx+dy*dy)*9.81)),-1.,1.);
        if((step-186)%3==0) {
            const double demand=lean-error*.09;
            turn=demand>.16?1:demand<-.16?-1:0;
            double cap=28;
            for(int k=0;k<=100;k+=3) {
                const double target=at(k+1).speed*.72;
                cap=std::min(cap,std::sqrt(target*target+8.8*k));
            }
            gas=velocity<cap-.4?1:velocity>cap+1?-1:0;
        }
        error=std::clamp(error*.982-lean-b.get(0x6a4),-18.,18.);
        frame.flags=(turn?1:0)|(gas>0?2:gas<0?4:0);
        frame.steer=gt3r::s16(-turn*4096);
        frame.throttle=gas>0?4096:0;
        frame.brake=gas<0?4096:0;
        return frame;
    }
};

// A Challenge quick-menu scene already has both stock bikes, AI lines,
// models and course loaded. Request the player branch in a disposable
// copy. Do not use its preview input or reuse a physical bike state.
bool start_from_preview(Bytes& ram,const tt::Race& race,u32 manager,bool timer,bool manual) {
    const u32 c=race.conductor,scene=rd32(ram,manager+0x84),port=rd32(ram,race.bike()+12);
    const auto entry=race.entry(ram);
    const bool single=race.table==0x5c92a0;
    if((!single && race.table!=0x5d6aa0) || ram[c+0x20a24]!=4 ||
       scene>ram.size()-0xd90 || rd32(ram,scene+0xd8c)!=4 || rd32(ram,scene+0x70)!=c ||
       port>ram.size()-0x1d0 || rd32(ram,port+0xd0)!=0x5d7378 || rd32(ram,entry+0x5450)!=port)
        throw FormatError("Expected a loaded Challenge, Arcade or career preview");
    const bool career=single && rd32(ram,scene+0x64)==0x5d2098;
    if(career && (timer || manual))throw FormatError("Use an Arcade preview for custom start options");

    Ee setup;
    tt::load_snapshot(setup,ram);
    if(manual) {
        const auto user=setup.r32(0x5857dc);
        if(!user || user>ram.size()-0x1d80)throw FormatError("Missing rider options");
        setup.w32(user+0x1748,single); // Arcade must use the opposite Quick setting
        setup.w32(user+0x175c,single?1:2);
        setup.w32(user+0x177c,0);
        setup.w32(user+0x17b4,2);
        setup.w32(user+0x17bc,1);
    }
    if(career) {
        // Event Race Start (10E698..10E710). Retain the actual grid
        // and garage settings from the quick page, including wear.
        if(setup.r32(scene+0x6c)!=manager || setup.r32(manager+0x70)==0 ||
           setup.r32(setup.r32(c+0x20a20)+4)==0)
            throw FormatError("Expected a loaded career course");
        const auto user=setup.r32(0x5857dc);
        const auto name=setup.call(0x40ee48,{Arg::ptr(setup.r32(manager+0x70))}).v0.lo;
        const auto ratio=setup.call(0x10c250,{Arg::ptr(user+0x2b80+0x7f68)}).f0;
        for(auto fn:{0x10b128,0x10af68,0x10b040})setup.call(fn,{Arg::ptr(manager)});
        constexpr u32 work=0x74000;
        setup.call(0x434f20,{Arg::ptr(work),Arg::ptr(name),Arg::fbits(ratio)});
        setup.call(0x10c2b8,{Arg::ptr(manager),Arg::ptr(work)});
        setup.call(0x10c8f8,{Arg::ptr(manager)});
        setup.w32(manager+0xdc,0);
        setup.w32(scene+0xd8c,0);
        setup.w8(c+0x20a24,0);
        setup.call(0x2f17e8,{Arg::ptr(c),Arg::ptr(manager)});
        setup.read_bytes(0,ram.data(),ram.size());
    } else if(single) {
        // 10D7A0..B8. Keep the preview's Quick settings. Configure
        // the same system options used by the two desktop runs.
        const u32 quick=setup.r32(0x579774),system=setup.r32(0x5857dc);
        if(setup.r32(scene+0x64)!=0x5cb218 || setup.r32(scene+0x6c)!=manager ||
           !quick || quick>ram.size()-0x4fc || !system || system>ram.size()-0x1d80)
            throw FormatError("Missing Arcade settings");
        if(manual)setup.w32(quick+0x3c0,1); // 10E1F8
        setup.w32(system+0x1740,timer?2:1);
        setup.w32(system+0x1744,2);
        setup.w32(system+0x1764,1);
        setup.w16(system+0x1d7c,timer?30:0);
        for(auto fn:{0x10af68,0x10aff0})setup.call(fn,{Arg::ptr(manager)});
        setup.call(0x10e1d0,{Arg::ptr(quick),Arg::ptr(scene)});
        setup.w32(manager+0xdc,0);
        setup.call(0x2f17e8,{Arg::ptr(c),Arg::ptr(manager)});
        setup.read_bytes(0,ram.data(),ram.size());
    } else {
        // 114B70..84 applies the active player's options and riding form.
        for(auto fn:{0x10af68,0x10b070,0x10c8f8})setup.call(fn,{Arg::ptr(manager)});
        std::copy_n(setup.host_ptr(entry+0x1170,0x90),0x90,ram.data()+entry+0x1170);
    }
    // Start live with neutral input. The reference below still has to
    // calculate the grid, source, driver, parameters and physics.
    ram[c+0x20a24]=0;
    wr32(ram,scene+0xd8c,0);
    wr32(ram,manager+0xdc,0);
    wr32(ram,port+0x1c8,0);
    std::fill_n(ram.begin()+port+0x150,32,0);
    ram[port+0x153]=6;
    return career;
}

// 3FB3F8 and 3FBB10. Build a real three-sheet Garage record. A
// stock equipment block alone leaves byte 166 set on ordinary bikes.
void garage_bike(Ee& e,u32 record,u32 id,int paint,int plate) {
    e.call(0x405020,{Arg::ptr(record)});
    if(!e.call(0x408750,{Arg::ptr(record),Arg::integer(id)}).v0.lo)
        throw FormatError("Could not construct Garage record");
    e.call(0x408c18,{Arg::ptr(record),Arg::integer(paint)});
    e.call(0x2e4610,{Arg::ptr(record+0x4e8),Arg::integer(0)});
    e.call(0x408888,{Arg::ptr(record)});
    e.call(0x4060e8,{Arg::ptr(record),Arg::integer(plate)});
}

// Exercise the disc setters on sheet B independently of the port's Tune
// conversion. These part IDs are specific to the US CBR600RR RM.
void supersport_bike(Ee& e,u32 garage) {
    constexpr u32 car=0x81000,self=car+0x100,result=car+0x120;
    e.w32(garage+0x4d8,1);
    for(gt3r::s64 part:{(gt3r::s64(25)<<32)|57029,(gt3r::s64(26)<<32)|57084})
        e.call(0x4082e8,{Arg::ptr(garage),Arg::integer(part),Arg::ptr(car+0x30),Arg::integer(0)});
    auto set=[&](u32 fn,int value){e.call(fn,{Arg::ptr(garage),Arg::integer(value)});};
    set(0x405e28,5);
    set(0x405ea0,7);
    set(0x4058a8,4);
    set(0x405a80,6);
    set(0x405aa8,6);
    set(0x4057e0,2560);
    set(0x405808,28);
    e.w32(self,car);
    e.w32(car+0x14,garage);
    e.hle(0x128470,[](Ee& e){e.w32(e.g32(4),e.r32(e.g32(5)));e.set_v0(e.g32(4));},"Cast MCarGarage");
    e.hle(0x128418,[](Ee& e){e.set_v0(0);},"Script lifetime");
    e.call(0x134408,{Arg::ptr(result),Arg::ptr(self)});
    set(0x4057e0,2680);
    e.call(0x4057b0,{Arg::ptr(garage),Arg::integer(4),Arg::integer(1800)});
}

// Reuse the allocated four-bike US scene. 109F20 -> 109DC0 takes
// all entries from the RACE pool. A scored event replaces the player's
// sheet and condition when Start is pressed on the quick page.
void event_scene(Bytes& ram,tt::Race& race,db::SpecDb& db,gt3r::Volume& volume,
                 const tt::tour::Events& events,const string& key,const tt::race::GridBike* owned,bool qualify,bool tuned) {
    const auto& event=events.event(key);
    const auto& row=event.data;
    const auto data=db.race_file(row.id);
    const u32 c=race.conductor,m=rd32(ram,c);
    if(race.table!=0x5c92a0 || race.count!=4 || row.grid!=4 || event.test() || event.challenge() ||
       row.course!="tt_tsukuba" || rd32(ram,m+0x78)!=rd32(row.bytes,0) || !data || data->size()>0x10000)
        throw FormatError("Event comparison needs a four-bike US Tsukuba race");
    Ee e;
    tt::load_snapshot(e,ram);
    for(auto fn:{0x504a80,0x4fa710})e.hle(fn,[](Ee& e){e.set_v0(0);});
    constexpr u32 info=0x50000,pool=0x60000,settings=0x70000;
    const u32 scene=e.r32(m+0x84);
    e.write_bytes(pool,*data);
    e.write_bytes(settings,row.bytes);
    e.w32(m,row.laps);
    e.w32(m+0x68,row.id);
    e.w32(m+0x70,settings);
    e.w32(m+0xc4,0);
    // 36EAC8 installs RaceGTmode. Keeping the source scene's
    // RaceArcadeSingle table would reapply the Arcade wear option.
    e.w32(scene+0x64,owned?0x5d2098:0x5cbcd0);
    if(!owned) {
        e.w32(scene+0xd8c,4);
        e.w32(scene+0xe30,1);
    }
    // These 16 bytes include manual shift, active steering, riding
    // mode and strict judgment. No 10AF68 in 109DC0. Replace the
    // staged Single player's settings before drawing the CPU grid.
    for(int i=0;i<row.grid;++i)
        e.call(0x369180,{Arg::ptr(race.entry(ram,i)+0x1170)});
    e.call(0x3398d8,{Arg::ptr(info)});
    e.w32(info+0xb0,pool);
    e.w32(0x584580,0x12345678);
    const auto* labels=db.labels("GENERIC_CAR");
    if(!owned)e.call(0x339a00,{Arg::ptr(info),Arg::ptr(m)});
    else {
        const u32 garage=e.r32(0x5857dc)+0x2b80+0x7f68,indices=info+0x300;
        if(!labels)throw FormatError("Missing GENERIC_CAR labels");
        garage_bike(e,garage,labels->id(owned->car).value(),owned->paint,owned->plate);
        if(tuned) {
            if(key!="tt_ss_600_0501" || owned->car!="honda_cbr600rr_rm_05")
                throw FormatError("Tuned comparison needs the Tsukuba Supersport 600 round");
            supersport_bike(e,garage);
        }
        const auto active=e.call(0x408b58,{Arg::ptr(garage)}).v0.lo;
        e.call(0x376ad0,{Arg::ptr(m),Arg::integer(0),Arg::ptr(active)});
        for(int i=1;i<row.grid;++i)e.w32(indices+4*(i-1),i);
        e.call(0x3704e8,{Arg::ptr(info),Arg::ptr(m),Arg::ptr(indices),Arg::integer(row.grid-1),Arg::integer(0)});
        e.call(0x3760d8,{Arg::ptr(m)});
        e.call(0x376120,{Arg::ptr(m),Arg::integer(0),Arg::integer(row.grid-1)});
        e.call(0x10c4e8,{Arg::ptr(m)});
        if(qualify) {
            // 111904. The championship retains its race specification
            // and substitutes RaceFreePractice with its own conductor.
            e.w32(scene+0x64,0x5d15a8);
            race.table=0x5d61b8;
            e.w32(c+tt::Race::table_offset,race.table);
        }
        if(!e.r8(race.entry(ram)+0x1214))throw FormatError("Expected fresh player condition before Start");
        for(auto fn:{0x10b128,0x10af68,0x10b040,0x10c8f8})e.call(fn,{Arg::ptr(m)});
    }
    u32 top=0x190d380;
    for(int i=0;i<row.grid;++i) {
        const u32 entry=race.entry(ram,i),bike=e.r32(entry+0x4840);
        const auto* label=labels?labels->label(e.r32(entry+0xfd8)):nullptr;
        if(!label)throw FormatError("Unknown event motorcycle");
        const auto car=tt::require(volume,"car/open/"+events.bikes.at(*label).model);
        const u32 at=e.r32(bike+0x18);
        if(at<0x1600000 || at>=top || top-at!=0x96000 || e.r32(at)!=0x34524143 ||
           car.size()>0x96000 || rd32(car,0)!=0x34524143)throw FormatError("Unexpected event model slot");
        top=at;
        e.write_bytes(at,car);
        e.call(0x41a4c8,{Arg::ptr(bike+0x18),Arg::ptr(at)},50000000);
    }
    e.call(0x2f17e8,{Arg::ptr(c),Arg::ptr(m)});
    e.read_bytes(0,ram.data(),ram.size());
}

// A staged event, never reported as a live Challenge capture. Reuse
// the loaded Tsukuba surface, AI database and seat objects. Replace
// the menu inputs and models before either scheduler initializes a
// bike. The reference still fits all three entries from the TT pool.
void tz250_grid(Bytes& ram,tt::Race& race,db::SpecDb& db,gt3r::Volume& volume,
                const tt::tour::Events& events) {
    const auto& event=events.event("ttc01_yamaha_tz250_03");
    const auto& row=event.data;
    const auto data=db.race_file(row.id);
    const auto model=events.bikes.at(event.grid.at(0).car).model;
    const auto car=tt::require(volume,"car/open/"+model);
    const u32 c=race.conductor,m=rd32(ram,c);
    if(race.table!=0x5c92a0 || race.count!=4 || row.grid!=3 || row.id!=4415 ||
       rd32(ram,m+0x78)!=rd32(row.bytes,0) || !data || data->size()>0x10000 ||
       car.size()>0x96000 || rd32(car,0)!=0x34524143)
        throw FormatError("TZ250 requires the four-bike US Tsukuba Single state");
    Ee e;
    tt::load_snapshot(e,ram);
    for(auto fn:{0x504a80,0x4fa710})e.hle(fn,[](Ee& e){e.set_v0(0);});
    constexpr u32 info=0x50000,pool=0x60000,settings=0x70000;
    const u32 scene=e.r32(m+0x84),list=e.r32(m+0x60);
    e.write_bytes(pool,*data);
    e.write_bytes(settings,row.bytes);
    e.w32(m,row.laps);
    e.w32(m+0x68,row.id);
    e.w32(m+0x70,settings);
    e.w32(m+0xb0,1);
    e.w32(scene+0x64,0x5ceb10);
    e.w32(list,row.grid);
    e.w32(c+0x23968,row.grid);
    e.w32(c+0x241cc,0x5d6aa0);
    std::fill_n(e.host_ptr(info,0x400),0x400,0);
    e.w32(info+0xb0,pool);
    e.w32(info+0x134,0x5d5818);
    const auto enemy=e.call(0x40efa8,{Arg::ptr(info),Arg::integer(0)}).v0.lo;
    e.call(0x37b028,{Arg::ptr(info+0x138),Arg::integer(enemy),Arg::integer(0),Arg::integer(1)});
    u32 top=0x190d380;
    for(int i=0;i<row.grid;++i) {
        const u32 entry=race.entry(ram,i),bike=e.r32(entry+0x4840);
        e.call(0x388088,{Arg::ptr(info),Arg::ptr(entry)});
        if(!i)e.w8(entry+0x1141,0);
        e.w16(entry+0x117c,i?i-1:row.grid-1);
        // Each original CAR4 slot is 0x96000 bytes in the test scene.
        // Let TT relocate the disc file in that slot (41A4C8 / 41DCD8).
        const u32 at=e.r32(bike+0x18);
        if(at<0x1600000 || at>=top || top-at!=0x96000 || e.r32(at)!=0x34524143)
            throw FormatError("Unexpected Tsukuba model storage");
        top=at;
        e.write_bytes(at,car);
        e.call(0x41a4c8,{Arg::ptr(bike+0x18),Arg::ptr(at)},50000000);
    }
    e.call(0x2f17e8,{Arg::ptr(c),Arg::ptr(m)});
    e.read_bytes(0,ram.data(),ram.size());
    race=tt::find_race(ram,0x5d6aa0);
}

// Synthetic edge cases are separate from the uninterrupted rides.
// Move the last timing sample, not the bike, over the start line.
// 30DC08 and the two 3A3B50 / 3A5358 callbacks must still run.
void challenge_boundary(Check& check,tt::race::Session& session,const string& name) {
    const auto& race=check.race;
    auto& ref=check.ref;
    auto& entry=session.entries.at(0);
    const auto& rules=session.rules;
    if((race.count!=2 && race.count!=3) || !rules.pursuit() || rules.hold_steps<2 || !entry.on_clock ||
       entry.station>=session.field.length*.5f)
        throw FormatError("Expected a two- or three-bike pursuit after the player start");
    if(name=="rival-fall" || name=="rival-last" || name=="rival-late" || name=="rivals") {
        if(race.count!=3)throw FormatError("Expected two computer riders");
        // Same two impact reports as a bike pair. Neither report is
        // delivered to the player. Force one rival's next
        // road probe to see a downed bike, or leave them both upright.
        for(int i:{1,2}) {
            ref.call(0x2f4cf0,{Arg::ptr(race.bike(i)),Arg::integer(1),Arg::integer(3-i),Arg::flt(.1f)});
            session.field.report_contact(i,1,3-i,tt::motion::F(.1f));
            const auto timer=session.field.bikes[i].state.read().half(0x6a0);
            check.difference("liability",i,0x6a0,timer,ref.r16(race.bike(i)+0x104+0x6a0));
            if(timer!=300)throw FormatError("Missing pursuit contact timer");
        }
        if(name!="rivals") {
            const unsigned slot=name=="rival-last"?1:2;
            auto& bike=session.field.bikes[slot].state;
            const u32 f=race.bike(slot)+0x104;
            if(name=="rival-late" || name=="rival-last") {
                // The preparation step decrements the timer before
                // 2E57F0 reads it. Two becomes one and one expires.
                const int left=name=="rival-last"?2:1;
                bike.half(0x6a0,left);
                ref.w16(f+0x6a0,left);
            }
            bike.put(0x58c,1.56f);
            ref.w32(f+0x58c,bike(0x58c).bits);
        }
        return;
    }
    const bool line=name=="line-win" || name=="line-miss" || name=="line-first";
    if(!line && name!="lead-win" && name!="lead-reset")
        throw FormatError("Unknown Challenge boundary");
    const bool ahead=name!="lead-reset" && name!="line-miss";
    const int ticks=line?int(name=="line-win"):rules.hold_steps-1;
    ref.w16(race.conductor+0x24116,u16(ticks));
    entry.lead_ticks=ticks;
    for(unsigned i=0;i<race.count;++i) {
        const unsigned slot=ahead || i>=2?i:1-i;
        ref.w32(race.conductor+0x2396c+4*i,slot);
        ref.w8(race.bike(slot)+0x104+0x4cf,u8(i+1));
        session.rank.order[i]=int(slot);
        session.entries[slot].place=int(i+1);
        session.field.bikes[slot].state.byte(0x4cf,u8(i+1));
    }
    if(line) {
        const auto previous=gt3r::ee::F(session.field.length-.25f);
        auto& data=session.field.bikes.front().state;
        const u32 address=race.bike()+0x104;
        ref.w16(address+0x4cc,u16(rules.laps));
        ref.w32(address+0x4c4,previous.bits);
        data.half(0x4cc,u16(rules.laps));
        data.put(0x4c4,previous);
        entry.laps=rules.laps-1;
    }
}

// Move only the previous sample across the line. The Battle conductor
// computes fractional gate times, runout drivers, ranking and result events.
struct ResultBoundary {
    string name;
    unsigned first=0,second=0;
    gt4r::race::ResultBoard live;
    unsigned stale_rows=0;
    bool single()const {return name=="single-finish" || name=="single-records";}
    void poll(Check& check,tt::race::Session& session,unsigned hold) {
        if(single()) {
            if(check.race.count!=4 || session.rules.laps!=2)throw FormatError("Expected a four-bike race");
            if(!first && std::all_of(session.entries.begin(),session.entries.end(),[](const auto& e) {
                return e.on_clock && e.station>1.f;
            }))first=check.step;
            if(!first)return;
            // Four separate finish events, including a lapped bike,
            // and one well after the input recorder has stopped.
            constexpr unsigned delay[]={0,43,135,565};
            for(unsigned i=0;i<4;++i) {
                if(check.step!=first+delay[i])continue;
                auto& b=session.field.bikes[i].state;
                const auto f=check.race.bike(i)+0x104;
                const auto crossings=u16(i==2?1:2);
                const auto previous=gt3r::ee::F(session.field.length-.25f);
                check.ref.w16(f+0x4cc,crossings);
                check.ref.w32(f+0x4c4,previous.bits);
                b.half(0x4cc,crossings);
                b.put(0x4c4,previous);
                if(name=="single-records") {
                    // One legal lap under a speed cap and a rejection
                    // by each of the three incident bits.
                    const u8 flag=std::array<u8,4>{0,1,2,4}[i];
                    check.ref.w8(f+0x4d3,flag);
                    check.ref.w16(f+0x62a,120);
                    b.byte(0x4d3,flag);
                    b.half(0x62a,120);
                }
                session.entries[i].laps=crossings-1;
                if(i==3)second=check.step;
            }
            return;
        }
        if(check.race.count!=2 || session.rules.laps<2 ||
           (name!="split-stopped" && name!="split-lapped" && name!="split-close"))
            throw FormatError("Expected a two-lap Battle boundary");
        const bool stopped=name=="split-stopped",close=name=="split-close";
        for(unsigned i=0;i<2;++i) {
            tt::motion::PadFrame f{};
            f.count=6;
            if(!hold) {
                f.kind=6;
                if(i && stopped)f.flags=4,f.brake=4096;
                else f.flags=2,f.throttle=4096;
            }
            std::array<u8,32> packet{};
            f.to_bytes(packet.data());
            const auto port=check.ref.r32(check.race.bike(i)+12);
            check.ref.write_bytes(port+0x150,ByteSpan(packet).first(16));
        }
        const auto ready=[&](unsigned i) {
            const auto& e=session.entries[i];
            return e.on_clock && e.station>1 && e.station<session.field.length*.5f;
        };
        if(!first && ready(0) && (stopped || ready(1)))first=check.step;
        if(first && !stopped && check.step==first+(close?0:24))second=check.step;
        for(unsigned i=0;i<2;++i) {
            if(check.step!=(i?second:first))continue;
            auto& b=session.field.bikes[i].state;
            const auto f=check.race.bike(i)+0x104;
            const auto crossings=u16(session.rules.laps-(i && !close));
            const auto previous=gt3r::ee::F(session.field.length-(close && !i?8.f:.25f));
            check.ref.w16(f+0x4cc,crossings);
            check.ref.w32(f+0x4c4,previous.bits);
            b.half(0x4cc,crossings);
            b.put(0x4c4,previous);
            session.entries[i].laps=crossings-1;
        }
    }
    void result(Check& check,const tt::race::Session& session,u32 manager,u32 scene) {
        auto& ref=check.ref;
        const u32 board=single()?ref.r32(scene+0xe4dc):scene+0x32b00;
        if(!first || check.step<first)return;
        if(ref.r32(board+0x18)!=0x5d43f8 || ref.r32(board+0x804)!=manager)
            throw FormatError("Missing Battle result board");
        if(single() || check.step==first || check.step==second) {
            // ResultArcade::vf9 handles event 5. Only the graphics movie's
            // restart is external to the judge and result callbacks here.
            const auto old_laps=ref.r32(board+0x7f8);
            ref.call(single()?0x37ec70:0x37ed78,{Arg::ptr(board),Arg::ptr(manager)});
            ref.call(0x37e190,{Arg::ptr(board),Arg::ptr(manager)});
            if(live.rows().empty())live.begin(check.race.count,0,{"LAP","LAPS","Running..."});
            tt::race::update_results(live,session);
            check.difference("result_player",0,0x7fc,live.player_row(),ref.r32(board+0x7fc));
            for(unsigned i=0;i<check.race.count;++i) {
                const auto& row=live.rows().at(i);
                auto expected=row.time;
                if(i==1 && name=="split-close" && row.car==0 && old_laps>u32(session.rules.laps)+1) {
                    // Event 5 for slot 0 was posted first but placed second.
                    // 37E734 uses the stale +7F8 here. Verify that exact
                    // string and the host's intentional corrected gap.
                    expected="+"+std::to_string(old_laps-session.rules.laps)+"LAPS";
                    const auto gap=session.entries[0].time-session.entries[1].time;
                    if(row.time!=gt4r::race::result_time(gap,true))throw FormatError("Incorrect Battle gap");
                    ++stale_rows;
                }
                check.bytes("result_text",i,board+0x378+i*0xc0,
                            ByteSpan(reinterpret_cast<const u8*>(expected.c_str()),expected.size()+1));
                check.difference("result_slot",i,0x374,row.car,ref.r32(board+0x374+i*0xc0));
                check.difference("result_placed",i,0x20,session.entries[i].finished,ref.r32(board+0x20+i*4));
            }
        }
        check.difference("result_open",0,0,1,ref.r32(board));
        check.difference("result_exit",0,0x808,1,ref.r32(board+0x808));
        check.difference("end_timer",0,0x20a44,0,ref.r16(check.race.conductor+0x20a44));
        check.difference("end",0,0xe40,0,ref.r32(scene+0xe40));
        if(single()) {
            check.difference("record_stop",0,0x10,session.recording_closed(),ref.r32(board+0x10));
            const auto left=std::max(0,479-int(session.field.steps-session.result_step));
            check.difference("record_left",0,0xc,left,ref.r32(board+0xc));
        }
    }
};

// Exercise the intact 32B590 station math and the conductor's two line
// queries. Supply just the random fractions and stop before the eye offset.
int roadside(Check& check,const tt::race::Session& session) {
    using tt::motion::F;
    auto& ref=check.ref;
    const auto c=check.race.conductor,b=check.race.bike(),f=b+0x104;
    const auto length=session.field.length;
    tt::motion::Fields data(0x910);
    auto put=[&](u32 i,float value){data.put(i,value);ref.w32(f+i,data(i).bits);};
    const tt::motion::BikeSample bike{data.read()};
    const u32 camera=Ee::kStackTop-0x3000;
    ref.w32(camera+0x180,0);
    u32 draw=0,found=0;
    ref.hle(0x5357f8,[&](Ee& m){m.fpr[0]=draw;},"fixed camera draw");
    ref.hle(0x32b784,[&](Ee& m){
        m.set_v0(m.g32(19));
        m.set32(31,Ee::kReturnAddr);
    },"after both driving line lookups");
    for(unsigned n=0;n<576;++n) {
        ++check.step;
        const float s=n%12==0?.05f:n%12==1?length-.25f:length*float(n*139%577)/577;
        const float step=float(int(n%19)-3)*.11f;
        put(0x470,float(n%7)/8);
        put(0x4c4,s);
        // 2E5E70 reads the adjusted history, including stations before zero.
        put(0x908,s-step);
        constexpr u32 position[]={0x2e5e40,0x2e5ea0,0x2e5ed0};
        for(u32 j=0;j<3;++j) {
            put(0x7f0+4*j,s-float(j)*800.f);
            put(0x80c+4*j,s-float(j)*800.f-step*(float(j)+.5f));
            for(float t:{0.f,1.f}) {
                const auto expect=ref.call(position[j],{Arg::ptr(b),Arg::flt(t)}).f0;
                check.difference("body_sample",0,j*4,bike.position(j*4,F(t)).bits,expect);
            }
        }
        const float seconds=.25f+float(n%32)*.25f,value=float(n*97%587)/587;
        draw=F(value).bits;
        const bool ok=ref.call(0x32b590,{Arg::ptr(camera),Arg::ptr(b),Arg::ptr(c),Arg::flt(seconds)}).v0.lo!=0;
        gt3r::render::Vec3 at{},before{};
        const bool got=tt::replay::roadside(session.field.lines,bike,seconds,value,at,before);
        check.difference("line",0,0,got,ok);
        if(!got || !ok)continue;
        ++found;
        u32 p=ref.g32(29)+0x50;
        for(const auto& point:{at,before}) {
            for(float v:{point.x,point.y,point.z}) {
                check.difference("roadside",0,p-ref.g32(29),F(v).bits,ref.r32(p));
                p+=4;
            }
            p+=4;
        }
    }
    ref.unhle(0x5357f8);
    ref.unhle(0x32b784);
    std::cout<<"body-samples="<<check.step*6<<" roadside="<<check.step<<" found="<<found
             <<" differences="<<check.failed.size()<<"\n";
    return check.failed.empty() && found?0:1;
}

// Post a sector in two ticks. Keep all four carried slot bytes
// defined, including when a same-tick insertion shifts times only.
// Observe TT's events just before the replay queue packs them.
int split_times(Check& check) {
    using tt::timing::Split;
    auto& ref=check.ref;
    const auto c=check.race.conductor;
    if(check.race.count!=4)throw FormatError("Expected the four-rider Tsukuba field");
    std::array<int,4> places{1,2,3,4},order{0,1,2,3};
    std::vector<Split::Differences::Event> seen;
    ref.hle(0x3587e0,[&](Ee& e) {
        const auto p=e.a(0);
        check.difference("time event",0,4,0x5cfb78,e.r32(p+4));
        seen.push_back({int(e.r32(p)),int(e.r32(p+8))});
    },"Observe the time-difference event");
    unsigned groups=0,messages=0,negative=0;
    do {
        for(int i=0;i<4;++i)ref.w8(check.race.bike(i)+0x104+0x4cf,places[i]);
        do {
            for(int cut=0;cut<=4;++cut)for(const int interval:{0,3}) {
                Split row;
                std::array<tt::timing::SectorTime,4> sectors;
                std::array<u32,4> last{};
                ref.w16(c+0x21248,0xffff);
                ref.w8(c+0x21268,0);
                ref.w8(c+0x212a8,0);
                for(int i=0;i<4;++i) {
                    ref.w8(c+0x212e8+i,row.slot[i]=u8((i+1)%4));
                    ref.w32(c+0x21468+4*i,0);
                }
                ++check.step;
                for(int pass=0;pass<2;++pass) {
                    seen.clear();
                    for(int i=pass?cut:0;i<(pass?4:cut);++i) {
                        const auto id=order[i];
                        const auto ms=5000u+pass*17u+interval*id;
                        ref.call(0x2fb768,{Arg::ptr(c),Arg::integer(id),Arg::integer(0),Arg::integer(0),Arg::integer(ms)});
                        row.record(id,0,ms,last[id],sectors[id]);
                    }
                    ref.call(0x2fd098,{Arg::ptr(c)});
                    const auto sent=row.post(places);
                    ++groups;
                    check.difference("posted",0,pass,sent.count,seen.size());
                    check.difference("frozen",0,pass,row.frozen,ref.r8(c+0x212a8));
                    for(int k=0;k<sent.count && k<int(seen.size());++k) {
                        ++messages;
                        negative+=seen[k].ms<0;
                        check.difference("recipient",k,pass,sent.events[k].rider,seen[k].rider);
                        check.difference("difference",k,pass,sent.events[k].ms,seen[k].ms);
                    }
                }
            }
        } while(std::next_permutation(order.begin(),order.end()));
    } while(std::next_permutation(places.begin(),places.end()));
    std::cout<<"checkpoint-cases="<<check.step<<" groups="<<groups<<" gaps="<<messages
             <<" negative="<<negative<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && negative?0:1;
}

// Compare the actual incident reset in both conductors. A lap
// invalid before the line need not also invalidate the next lap.
int trial_line(Check& check) {
    auto& ref=check.ref;
    const auto bike=check.race.bike(0),b=bike+0x104;
    tt::motion::Fields s(0x90c);
    tt::race::Entry rider;
    unsigned rejected=0;
    for(bool trial:{false,true})for(u32 flags=0;flags<256;++flags)
    for(u32 prior:{0u,1u,8u,255u}) {
        ref.w8(b+0x69d,flags);
        ref.w8(b+0x4d3,prior);
        ref.w8(b+0x4d6,prior);
        s.byte(0x69d,flags);
        s.byte(0x4d3,prior);
        s.byte(0x4d6,prior);
        ref.call(trial?0x3a2b48:0x30aa58,{Arg::ptr(bike)});
        rider.next_lap(s,trial);
        ++check.step;
        rejected+=s.bytes[0x4d3]!=0;
        for(u32 offset:{0x4d3,0x4d6,0x69d})
            check.difference("lap flag",0,offset,s.bytes[offset],ref.r8(b+offset));
    }
    std::cout<<"line-cases="<<check.step<<" rejected="<<rejected
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// 3530A8 enters vf29, then advances the blinker and hold independently
// of the next request. Observe the final texture or localized message.
// A fixed texture handle stands in for the renderer.
struct StatusCheck {
    using Line=tt::timing::StatusLine;
    Check& check;
    Ee& ref;
    const u32 c,m,d,b,l;
    unsigned frames=0,visible=0,signs=0,penalties=0,handover=0;
    explicit StatusCheck(Check& state):check(state),ref(state.ref),c(state.race.conductor),
            m(ref.r32(c)),d(ref.r32(ref.r32(m+0x84)+0xe4e0)),b(state.race.bike()),l(d+0x224c) {
        if(ref.r32(d)!=0x5cf6c8 || ref.r32(d+16)!=c || !ref.r8(d+0x33))
            throw FormatError("Expected US motorcycle race display");
        ref.hle(0x357310,[](Ee& e) {
            if(e.a(0)!=0x5f43e1)throw FormatError("Unexpected status texture");
            e.set_v0(1);
        },"Resolve the no-entry sign");
        // Start the two oscillators together regardless of menu dwell.
        ref.w32(l+0x34,0);
        ref.w32(l+0x38,0);
        ref.w32(l+0x54,0);
        ref.w32(l+0x6c,2);
    }
    void compare(const Line& line,bool allowed) {
        ++frames;
        if(allowed)ref.call(0x3526a8,{Arg::ptr(d),Arg::ptr(b)});
        ref.call(0x359de0,{Arg::ptr(l),Arg::fbits(0x3c888888)});
        check.difference("status phase",0,frames,line.phase.bits,ref.r32(l+0x38));
        check.difference("status blink",0,frames,line.blink.bits,ref.r32(l+0x34));
        check.difference("status cycles",0,frames,u32(line.cycles),ref.r32(l+0x4c));
        check.difference("status hold",0,frames,line.remaining.bits,ref.r32(l+0x68));
        check.difference("status alpha",0,frames,line.visible?0x3f800000:0,ref.r32(l+0x54));
        if(!line.visible)return;
        ++visible;
        check.difference("status icon",0,frames,line.kind==Line::WrongWay,ref.r32(l+0x30));
        check.difference("status color",0,frames,line.kind==Line::WrongWay?0x80ffffff:
                         line.kind==Line::Penalty?0x800000c8:0x80c8c8c8,ref.r32(l+0x20));
        const string text=ref.read_cstr(l+0x90,0xc0);
        string want;
        switch(line.kind) {
        case Line::Penalty:want=std::to_string(line.seconds)+" sec. penalty";++penalties;break;
        case Line::Ready:want="GET READY TO RIDE";++handover;break;
        case Line::Throttle:want="GET ON THE THROTTLE";++handover;break;
        case Line::WrongWay:++signs;break;
        default:throw FormatError("No message on active status line");
        }
        if(want!=text)throw FormatError("Status at "+std::to_string(frames)+" expected ["+text+"] got ["+want+"]");
    }
};

int race_status(Check& check) {
    StatusCheck ref(check);
    auto& e=check.ref;
    tt::motion::Fields bike(0x910);
    tt::timing::StatusLine line;
    auto run=[&](int ticks,int warning,int penalty=0,bool finished=false,bool allowed=true) {
        for(int tick=0;tick<ticks;++tick) {
            const auto left=std::max(0,penalty-tick);
            bike.byte(0x616,warning);
            bike.half(0x62a,left);
            bike.byte(0x4d2,finished);
            e.w8(ref.b+0x104+0x616,warning);
            e.w16(ref.b+0x104+0x62a,left);
            e.w8(ref.b+0x104+0x4d2,finished);
            line.step(bike.read(),allowed,e.r8(ref.c+0x23926)!=0);
            ref.compare(line,allowed);
        }
    };
    for(int n=0;n<60;++n) {
        run(n,0);
        run(7,6);
        run(5,5);
        run(6,0);
        run(35,2);
        run(5,0);
        run(10,3);
        run(7,5,6);
        run(5,6,120,true);
        run(7,0);
        run(20,0,66);
        run(16,2,120,false,false);
        run(18,0);
    }
    // Route vf31 through the License implementation. A cone limit
    // suppresses warnings 2 and 3, with no effect on the throttle cues.
    e.w32(e.r32(ref.d)+0xfc,0x3727f0);
    e.w8(ref.c+0x23926,1);
    for(int code:{2,3,4,5,6}) {
        run(22,code);
        run(20,0);
    }
    std::cout<<"status-frames="<<ref.frames<<" active="<<ref.visible<<" signs="<<ref.signs
             <<" penalties="<<ref.penalties<<" handover="<<ref.handover
             <<" differences="<<check.failed.size()<<'\n';
    return !check.failed.empty();
}

// 355878, 38CEE0, 38CD20 and 365DE0 in display update order.
// The uninterrupted checks observe each original time event before
// serialization. The boundary sweep can supply the same event directly.
struct BoardCheck {
    using Board=tt::timing::ChallengeBoard;
    Check& check;
    Ee& ref;
    const u32 c,m,bike,d,board;
    std::vector<u32> sounds;
    std::optional<int> ms;
    unsigned samples=0,tones=0,changes=0;
    bool show_time=true;
    explicit BoardCheck(Check& state):check(state),ref(state.ref),c(state.race.conductor),
            m(ref.r32(c)),bike(state.race.bike()),d(ref.r32(ref.r32(m+0x84)+0xe4e0)),board(d+0x42a4) {
        if(ref.r32(d)!=0x5d5958 || ref.r32(d+16)!=c || ref.r32(d+0x5530)!=0xffffffff ||
           ref.r8(d+0x2f) || check.race.count<2)throw FormatError("Expected a fresh US Challenge display");
        ref.hle(0x3526a8,[](Ee& e){e.set_v0(0);},"Stop at the separate penalty line");
        ref.hle(0x348510,[this](Ee& e) {
            sounds.push_back(e.a(0));
            if(e.a(1)!=64 || e.fpr[12]!=0x3f800000 || e.fpr[13]!=0x3f800000)
                throw FormatError("Unexpected Challenge sound level");
            e.set_v0(0);
        },"Collect Challenge sound requests");
        ref.add_probe(0x3587e0,[this](Ee& e) {
            const auto p=e.a(0);
            if(e.r32(p+4)==0x5cfb78 && !e.r32(p))ms=int(e.r32(p+8));
        });
        ref.call(0x351bf8,{Arg::ptr(d),Arg::integer(0)});
        show_time=(ref.r32(d+0x5c)&0x10)!=0;
        if(ref.r32(d+0xcc)!=0x3f800000)throw FormatError("Expected visible Challenge board");
    }
    string text(u32 at,u32 limit) const {return ref.read_cstr(at,limit);}
    void compare(const Board& live) {
        constexpr u32 gap=0x80000;
        sounds.clear();
        if(ms) {
            ref.w32(gap+8,*ms);
            ref.call(0x38cee0,{Arg::ptr(d),Arg::ptr(gap),Arg::integer(0)});
        }
        ref.call(0x38cd20,{Arg::ptr(d),Arg::ptr(bike)});
        ref.call(0x365de0,{Arg::ptr(board),Arg::fbits(0x3c888888)});
        ms.reset();
        ++samples;
        check.difference("remaining",0,samples,u32(live.seconds),ref.r32(d+0x5530));
        check.difference("opacity",0,samples,live.fade.level.bits,ref.r32(board+0x40));
        if(live.order!=text(board+0x30,8) || live.value!=text(board+0x38,8))
            throw FormatError("Challenge cards at "+std::to_string(samples)+" expected ["+text(board+0x30,8)+
                              "]["+text(board+0x38,8)+"] got ["+live.order+"]["+live.value+"]");
        check.difference("ink",0,samples,live.urgent?0x8050c864:0x8000b4b4,ref.r32(board+0x24));
        size_t count=0;
        for(auto effect:live.tones(show_time))if(effect!=Board::Silent) {
            check.difference("tone",0,samples,effect,count<sounds.size()?sounds[count]:0);
            if(text(ref.r32(0x585f68+8*effect),32)!=Board::effect(effect))
                throw FormatError("Unexpected effect name for Challenge board");
            ++count;
            ++tones;
        }
        check.difference("tones",0,samples,count,sounds.size());
        changes+=live.count!=Board::Silent;
    }
};

int challenge_board(Check& check) {
    BoardCheck b(check);
    tt::timing::ChallengeBoard live;
    auto step=[&](int laps,int crossing,int place,int limit,int ticks,std::optional<int> ms={}) {
        b.ref.w32(b.m,laps);
        b.ref.w16(b.bike+0x5d0,crossing);
        b.ref.w8(b.bike+0x5d3,place);
        b.ref.w8(b.c+0x23924,limit);
        b.ref.w16(b.c+0x24116,ticks);
        b.ms=ms;
        live.step(laps,crossing,place,limit,ticks,ms);
        b.compare(live);
    };
    for(int ms:{1,-1000,1001,-9000,9999,-99000,99001,-999999,0}) {
        step(3,0,2,10,0,ms);
        for(int i=0;i<324;++i)step(3,1,3,10,0,i==61?std::optional<int>(500):std::nullopt);
    }
    for(int limit:{1,3,4,10,12,100}) {
        step(12,0,1,limit,1,1051);
        step(12,3,2,limit,0);
        for(int i=1;i<=limit*60;++i)step(2,2,1,limit,i);
        for(int i=0;i<202;++i)step(2,3,1,limit,limit*60);
        step(2,3,2,limit,0);
    }
    // 160798 sets the time bit, 351BF8 selects which mask the
    // active display reads. Check a gap and a lead on the same tick.
    for(int mode:{0,1,2,3,4})for(bool times:{false,true}) {
        b.ref.w32(b.d+0x5c,times?0x3fa:0x3ea);
        b.ref.w32(b.d+0x60,times?0x3fa:0x80);
        b.ref.call(0x351bf8,{Arg::ptr(b.d),Arg::integer(mode)});
        b.show_time=times && mode!=4;
        check.difference("display-time",0,mode,b.show_time,!!(b.ref.r32(b.d+0x58)&0x10));
        step(3,1,1,10,1,-1250);
        step(3,1,2,10,0);
    }
    std::cout<<"challenge-board frames="<<b.samples<<" changes="<<b.changes<<" tones="<<b.tones
             <<" differences="<<check.failed.size()<<'\n';
    return !check.failed.empty();
}

// RaceDisplay callbacks for START, lap and section. Leave both
// virtual calls that arm the place/time panels in place. Observe
// the text format selection and pass the cue through 35A188 without
// asking for a font, a glyph atlas, or a graphics context.
int race_panels(Check& check) {
    auto& ref=check.ref;
    const u32 m=ref.r32(check.race.conductor),r=ref.r32(m+0x84),d=ref.r32(r+0xe4e0);
    if(ref.r32(d)!=0x5cf6c8 || ref.r32(d+0x20))throw FormatError("Expected US Single live display");
    using tt::timing::RacePanels;
    using Cue=RacePanels::Cue;
    constexpr u32 place=0x137c,best=0x1490,last=0x1570,message=0x177c,text=message+0x54;
    for(u32 service:{0x3565e0,0x35a108,0x35a078,0x35a5f0,0x38f668})
        ref.hle(service,[](Ee& e){e.set_v0(0);},"Skip text and START graphic");
    u32 format=0,word=0,index=0,limit=0,duration=0,delay=0;
    ref.hle(0x4a6500,[&](Ee& e) {
        format=e.a(1);word=e.a(2);index=e.a(3);limit=e.a(4);
        e.set_v0(0);
    },"Lap or section prefix");
    ref.hle(0x35a458,[&](Ee& e) {
        duration=e.fpr[12];delay=e.fpr[13];
        ref.w32(e.a(0)+0x18,e.fpr[14]);
        ref.w32(e.a(0)+0x1c,e.fpr[15]);
    },"Observe the time message request");
    unsigned calls=0,samples=0,names=0;
    for(unsigned layout:{1u,8u,9u})for(bool simple:{false,true}) {
        ref.w32(d+0x1c,layout);
        ref.w32(d+0x5c,simple?0x45a:0x3fa);
        ref.call(0x351bf8,{Arg::ptr(d),Arg::integer(0)});
        RacePanels panels;
        for(u32 at:{place,best,last,text})ref.w32(d+at,at==text?0:0x3f800000);
        auto cue=[&](Cue what,int number) {
            ++calls;
            format=word=index=limit=duration=delay=0;
            panels.call(what,number);
            if(what==Cue::Start) {
                ref.call(0x356608,{Arg::ptr(d)});
                return;
            }
            const bool lap=what==Cue::Lap;
            ref.call(lap?0x355dc0:0x355f78,{Arg::ptr(d),Arg::integer(number),Arg::integer(98123),Arg::integer(0)});
            if(!lap || layout!=1 || simple) {
                check.difference("prefix",layout,calls,lap?0x5f4530:0x5f4540,format);
                check.difference("word",layout,calls,ref.r32(ref.r32(0x584418)+(lap?0x140:0x144)),word);
                check.difference("index",layout,calls,number,index);
                if(lap)check.difference("total-laps",layout,calls,ref.r32(m),limit);
                ++names;
            } else check.difference("unnamed-lap",layout,calls,0,format);
            ref.call(0x35a188,{Arg::ptr(d+message),Arg::fbits(duration),Arg::fbits(delay)});
        };
        for(int tick=0;tick<1800;++tick) {
            if(!tick)cue(Cue::Start,0);
            if(tick==510 || tick==703 || tick==1233)cue(Cue::Split,1);
            if(tick==684)cue(Cue::Split,2); // before the existing fade is complete
            if(tick==747 || tick==1289)cue(Cue::Lap,1);
            panels.step();
            for(u32 at:{place,best,last,text}) {
                if(at==text && tick<510)continue;
                ref.call(0x35e938,{Arg::ptr(d+at),Arg::fbits(0x3c888888)});
                auto level=at==text?panels.notice.level:at==place?panels.place.level:panels.times.level;
                if(!simple && at!=text)level=gt3r::ee::F(1.f);
                check.difference("display-fade-"+std::to_string(at),layout,tick,level.bits,ref.r32(d+at));
                ++samples;
            }
        }
    }
    std::cout<<"panel-calls="<<calls<<" labels="<<names<<" opacity="<<samples
             <<" differences="<<check.failed.size()<<'\n';
    return !check.failed.empty();
}

// TT and Online read the edge of the menu word even when the
// title's replay has a recorded pad of its own. Exercise the actual
// controller and end-code handlers. Stop at the pause/fade peripherals.
int replay_exit(Check& check) {
    auto& ref=check.ref;
    const auto r=ref.r32(ref.r32(check.race.conductor)+0x84);
    const auto vt=ref.r32(r+0x64);
    if(vt!=0x5cb218)throw FormatError("Use the Tsukuba US Single scene");
    const u32 input=ref.call(ref.r32(vt+70*8+4),{Arg::ptr(r)}).v0.lo;
    unsigned fades=0;
    ref.hle(0x2cf890,[](Ee&){},"Race closing notification");
    ref.hle(0x33dbc8,[](Ee&){},"Open the Select dialog");
    const u32 m=ref.r32(r+0x6c);
    ref.w32(input+0x198,1);
    ref.w32(r+0xd94,0);
    // All combinations of the four directions, both pairs of face
    // buttons, Start and Select. Previous sample released or held.
    auto menu_bits=[](unsigned v) {
        tt::input::PadSample sample;
        sample.buttons=(v&1) | ((v&2)<<2) | ((v&0x3c)<<2) | ((v&0x3c0)<<6);
        return u32(tt::input::calibrate(sample).buttons)&0xffff;
    };
    for(unsigned mode:{2u,3u})for(unsigned attract:{0u,1u}) {
        ref.w32(r+0xd8c,mode);
        ref.w32(r+0xda0,attract);
        for(unsigned previous:{0u,1023u})for(unsigned v=0;v<1024;++v) {
            ++check.step;
            ref.w32(input+0x188,menu_bits(v));
            ref.w32(input+0x1b8,menu_bits(previous));
            ref.w32(r+0xda4,0);
            ref.w32(m+0xd4,0xbf800000);
            ref.w32(m+0xd8,0x3f800000);
            ref.call(ref.r32(vt+156*8+4),{Arg::ptr(r)});
            const bool start=(v&~previous&2)!=0;
            if(ref.r32(m+0xd4)==0x3f000000)++fades;
            check.difference("replay-exit",attract,0xda4,start?2:0,ref.r32(r+0xda4));
            check.difference("start-delay",attract,0xd4,start?0x3f000000:0xbf800000,ref.r32(m+0xd4));
            check.difference("start-duration",attract,0xd8,start?0x3f000000:0x3f800000,ref.r32(m+0xd8));
        }
    }
    // RaceArcadeDemo (event Preview). Its simple dialog has no
    // timeline. Compare the edge reader and both consumers separately.
    using tt::timing::PreviewAction;
    const auto pause=ref.r32(r+0xe4c4);
    const auto prior=ref.r32(r+0xe14);
    const auto mode4=0x5cbcd0;
    ref.w32(r+0x64,mode4);
    ref.w32(r+0xd8c,4);
    ref.w32(r+0xda0,0);
    ref.w32(r+0xe14,0);
    ref.w32(pause+4,0);
    u32 opened=0,stops=0,pauses=0,resumes=0;
    ref.hle(0x33dbc8,[&](Ee& e){opened=e.a(1);},"Observe simple pause");
    for(unsigned previous:{0u,1023u})for(unsigned v=0;v<1024;++v) {
        ref.w32(input+0x188,menu_bits(v));
        ref.w32(input+0x1b8,menu_bits(previous));
        ref.w32(r+0xda4,0);
        ref.w32(m+0xd4,0xbf800000);
        ref.w32(m+0xd8,0x3f800000);
        opened=0;
        ref.call(ref.r32(mode4+156*8+4),{Arg::ptr(r)});
        const unsigned edge=menu_bits(v)&~menu_bits(previous);
        auto command=[edge](bool held){return tt::timing::preview_action(held,edge&0x40,edge&0x80,edge&0x20);};
        const bool stop=command(false)==PreviewAction::Exit;
        check.difference("preview-exit",previous,v,stop?1:0,ref.r32(r+0xda4));
        check.difference("preview-delay",previous,v,stop?0x3f000000:0xbf800000,ref.r32(m+0xd4));
        check.difference("preview-pause",previous,v,command(false)==PreviewAction::Pause?pause:0,opened);
        const auto held=ref.call(0x378000,{Arg::ptr(pause),Arg::ptr(input)}).v0.lo;
        check.difference("preview-resume",previous,v,command(true)==PreviewAction::Resume?3:0,held);
        stops+=ref.r32(r+0xda4)==1; // 33DF28 selects reason 1 in mode 4.
        pauses+=opened==pause;
        resumes+=held==3;
    }
    ref.w32(r+0x64,vt);
    ref.w32(r+0xe14,prior);
    ref.w32(r+0xd8c,3);
    // Run the natural exit decision in RaceBase::vf75. Keep its lookup
    // of the playback cursor and both time arguments, skip unrelated
    // scene, recorder and vehicle updates on this staged Single grid.
    for(u32 service:{0x31c798,0x346de8,0x375cb8,0x2cfaf8,0x346e68,0x34a858,0x34db40,
                     0x2f2140,0x2cf420,0x375de0,0x3eb0f0,0x31b7f0})
        ref.hle(service,[](Ee& e){e.set_v0(0);},"Exit fixture, separate race phases");
    const u32 cursor=ref.call(ref.r32(vt+72*8+4),{Arg::ptr(r),Arg::integer(0x100)}).v0.lo;
    ref.w32(r+0xe0c,0);
    ref.w32(r+0xe18,0);
    ref.w32(r+0xcff8,0x3f800000);
    ref.w32(r+0xd9c,1); // skip the 3D scene, leave the fade pass live
    for(u32 service:{0x36c510,0x477dc0,0x46f0f8,0x2d5e18})
        ref.hle(service,[](Ee&){},"Skip unrelated draws and rectangle submission");
    ref.w32(r+0xdf0,600);
    ref.w32(m+0xe0,0);
    ref.w32(m+0xc0,0);
    int events=0;
    ref.hle(0x36c908,[&](Ee& e){
        if(e.a(1)==1)++events;
        e.set_v0(0);
    },"Race event queue");
    unsigned samples=0;
    for(unsigned mode:{2u,3u})for(int left=-1;left<=61;++left) {
        ref.w32(r+0xd8c,mode);
        ref.w32(m+0xd4,0xbf800000);
        ref.w32(m+0xd8,0x3f800000);
        ref.w32(r+0xda4,0);
        tt::timing::ExitFade fading;
        events=0;
        auto start=[&]{
            ref.call(0x33d1c8,{Arg::ptr(r),Arg::integer(2),Arg::flt(.5f),Arg::flt(.5f)});
            fading.start();
        };
        if(left<0)start();
        else {
            ref.w32(cursor+0x11c,600-left);
            ref.call(0x33c1c8,{Arg::ptr(r)});
            fading.replay(left);
        }
        for(int tick=0;tick<=62;++tick) {
            // Start in the middle of an existing fade changes DA4
            // without restarting or shortening the countdown.
            if(tick==10 && left>=0 && left%2==0 && left>10)start();
            ++samples;
            check.difference("remaining",mode,0xd4,fading.remaining.bits,ref.r32(m+0xd4));
            check.difference("duration",mode,0xd8,fading.duration.bits,ref.r32(m+0xd8));
            check.difference("light",mode,tick,fading.light().bits,ref.call(0x2d2a68,{Arg::ptr(r)}).f0);
            check.difference("close",mode,tick,fading.done(),events);
            ref.w8(0x7000219c,128);
            ref.call(0x2d27b0,{Arg::ptr(r),Arg::ptr(0)});
            check.difference("GS blending",mode,tick,fading.black(),128-ref.r8(0x7000219c));
            ref.call(0x375fb8,{Arg::ptr(m),Arg::fbits(0x3c888888)});
            fading.step();
        }
    }
    // 31B7F0 reads the camera edge flags and resolves a shot. Keep the
    // live port, camera manager and its virtual lookup. Exclude the
    // starting camera, pit cameras, forced switches and split layout.
    const auto cm=ref.r32(r+0xd80);
    ref.w32(cm+0x15c,9);
    ref.w32(cm+0x154,ref.r32(cm+0x170));
    ref.w32(cm+0x1b8,0xffffffff);
    ref.w32(cm+0xf8,input);
    ref.w32(input+0x198,1);
    unsigned shots=0;
    using Style=gt4r::race::ReplayStyle;
    for(bool title:{false,true})for(u32 mode:{2u,3u,4u})for(auto style:{Style::Display,Style::Plain,Style::Dive}) {
        if((title && mode==4) || ((title || mode==4) && style==Style::Display))continue;
        ref.w32(m+0xf0,title);
        for(u32 kind:{1u,2u,8u}) {
            if((kind==8)!=(style==Style::Dive))continue;
            for(u32 previous=0;previous<4;++previous)for(u32 now=0;now<4;++now) {
                auto word=[](unsigned v){return (v&1?0x10u:0)|(v&2?0x2000u:0);};
                ref.w32(input+0x174,word(now));
                ref.w32(input+0x1a4,word(previous));
                ref.w32(input+0x1c4,mode);
                ref.w32(cm+0x150,kind);
                ref.w32(cm+0x160,u32(style));
                ref.call(0x3a5f88,{Arg::ptr(cm+0xf8),Arg::integer(0)});
                auto next=ref.call(0x31cf60,{Arg::ptr(cm),Arg::ptr(m),Arg::integer(0),
                    Arg::integer(mode),Arg::integer(1)}).v0.lo;
                gt4r::race::ReplayView view;
                view.begin(style,kind==2);
                const u32 edges=now&~previous;
                gt4r::race::ReplayPad pad;
                pad.cross=edges&1;
                pad.square=edges&2;
                tt::replay::step_view(view,pad,mode==4 || title);
                check.difference("replay-style",mode,shots,u32(view.style()),ref.r32(cm+0x160));
                // The camera type is requested before updating the
                // style. On a style change, inspect the following tick.
                if(pad.square) {
                    ref.w32(cm+0x150,next);
                    ref.w32(input+0x1a4,word(now));
                    ref.call(0x3a5f88,{Arg::ptr(cm+0xf8),Arg::integer(0)});
                    next=ref.call(0x31cf60,{Arg::ptr(cm),Arg::ptr(m),Arg::integer(0),
                        Arg::integer(mode),Arg::integer(1)}).v0.lo;
                }
                check.difference("replay-shot",mode,shots,view.style()==Style::Dive?8:(view.ride_on()?2:1),next);
                ++shots;
            }
        }
    }
    std::cout<<"replay-exit="<<check.step<<" fades="<<fades<<" differences="<<check.failed.size()
             <<" fade-samples="<<samples<<" preview-stops="<<stops<<" pauses="<<pauses<<" resumes="<<resumes<<" shots="<<shots<<'\n';
    return check.failed.empty()?0:1;
}

// Exercise CameraFinishType1 from the same slot the result board selects.
// Compare the view basis and transformed eye as well as the lens and yaw.
// A renderer matrix uses host floats, including world-space translation.
unsigned test_orbit(Check& check,u32 camera) {
    using tt::motion::F;
    auto& ref=check.ref;
    tt::enable_rider_rotations(ref);
    // The interpreter owns the camera scratchpad exclusively.
    for(auto fn:{0x4fa710,0x4fa840,0x4fa860})ref.hle(fn,[](Ee& e){e.set_v0(0);});
    const u32 target=ref.r32(camera+0x178),body=ref.r32(ref.r32(camera+0x20)+0x18)+0x104;
    if(body!=check.race.bike()+0x104 || !target)throw FormatError("Missing finish camera or target");
    ref.call(0x325e90,{Arg::ptr(target),Arg::ptr(camera+0x10)});
    tt::motion::Fields data(0x910);
    auto put=[&](u32 off,float v){data.put(off,v);ref.w32(body+off,data(off).bits);};
    auto near=[&](const char* name,u32 i,u32 k,float a,float b,float limit) {
        if(!(std::abs(a-b)<=limit))check.difference(name,i,k,F(a).bits,F(b).bits);
    };
    unsigned frames=0;
    for(unsigned i=1;i<=721;++i) {
        // Vary the substep and move the subject away from the origin.
        const float x=i/2.f,y=6.f-i/32.f,z=i-320.f;
        put(0x470,(i%5)*.125f);
        put(0x7f0,x);put(0x7f4,y);put(0x7f8,z);
        put(0x80c,x-.5f);put(0x810,y+.125f);put(0x814,z-1.f);
        ref.call(0x325ee0,{Arg::ptr(target)});
        const auto p=tt::race::TestBoard::camera({data.read()},i);
        check.difference("orbit yaw",i,0x184,F(.5f*float(i%720)).bits,ref.r32(target+0x184));
        near("orbit fov",i,12,p.fov,ref.rf(target+12)*(3.14159265f/180),1.e-6f);
        near("orbit focus",i,8,p.focus,ref.rf(target+8),1.e-6f);
        const u32 view=target+0x100;
        for(unsigned j=0;j<16;++j)
            near("orbit view",i,4*j,p.view.m[j],ref.rf(view+4*j),j<12?2.e-6f:.001f);
        for(unsigned j=0;j<3;++j) {
            auto element=[&](unsigned col){return ref.rf(view+4*j+16*col);};
            const float d=element(0)*p.eye.x+element(1)*p.eye.y+element(2)*p.eye.z+element(3);
            near("orbit eye",i,4*j,d,0,.001f);
        }
        ++frames;
    }
    return frames;
}

// Drive the US school board and the corresponding Challenge subclass.
// Leave vtable dispatch and the message queue in place. Substitute the
// movie, trophy renderer and input record, then call the movie host.
int test_board(Check& check) {
    using gt3r::ee::F;
    using tt::race::TestBoard;
    auto& ref=check.ref;
    const u32 m=ref.r32(check.race.conductor),r=ref.r32(m+0x84);
    const bool challenge=ref.r32(r+0x64)==0x5ceb10;
    const u32 b=challenge?r+0x3d344:ref.r32(r+0xe4dc);
    if(!b || ref.r32(b+24)!=(challenge?0x5d4500:0x5d4678))
        throw FormatError("Expected the FTR preview or a live N-1 license");
    const u32 vt=ref.r32(b+24),camera=ref.r32(r+0xd80);
    const auto method=[&](int i){return ref.r32(vt+i*8+4);};
    constexpr u32 input=0x1e10000,word=input+0x400;
    ref.w32(r+0xd94,0);
    ref.w32(r+0xd8c,0);
    ref.w32(b+0x804,m);
    ref.w32(b+0x870,r);
    ref.w32(b+0x1c,1);
    ref.w32(b+0x368,word+0x200);
    ref.w32(b+0x360,0);
    ref.w32(b+0x884,0);
    ref.w32(b+0x54,1);
    ref.w32(b+0x370,0);
    ref.w32(b+8,0);
    ref.w32(input+0x198,1);
    ref.w32(input+0x188,0);
    ref.w32(input+0x1b8,0);
    ref.hle(0x43be20,[](Ee&){},"Start result movie");
    ref.hle(0x43c0d8,[](Ee&){},"Advance movie");
    ref.hle(0x37e390,[](Ee&){},"Arcade standings");
    ref.hle(0x2e84a0,[](Ee&){},"Recording closed");
    string text;
    int grade=-1;
    ref.hle(0x43d738,[&](Ee& e){text=ref.read_cstr(e.a(1),100);},"Return string");
    ref.hle(0x43d7c8,[&](Ee& e){grade=int(F::raw(e.fpr[12]).host());},"Return grade");
    ref.hle(0x43d3b8,[](Ee&){},"Copy value");
    ref.hle(0x43d510,[](Ee&){},"Release value");
    const auto get=[&](const string& name) {
        text="missing";
        ref.w32(word,word+32);
        ref.w32(word+16,name.size());
        std::memcpy(ref.host_ptr(word+32,name.size()+1),name.c_str(),name.size()+1);
        ref.call(challenge?0x37f038:0x37fd88,{Arg::ptr(word+128),Arg::ptr(b),Arg::ptr(word),
                  Arg::integer(0),Arg::ptr(word+192)});
        return text;
    };
    ref.call(0x3766c8,{Arg::ptr(m),Arg::integer(3)});
    const auto bronze=ref.g32(2);
    const auto tick=[&](){ref.call(method(4),{Arg::ptr(b),Arg::ptr(m),Arg::ptr(input)});};
    // Leave display event handling intact and omit the two calls
    // which build and enqueue glyphs for the temporary caption.
    ref.hle(0x35a108,[](Ee&){});
    ref.hle(0x35a078,[](Ee&){});
    unsigned movies=0,misses=0,callbacks=0,buttons=0,close=0,cues=0;
    for(int riders=1;riders<=(challenge?3:1);++riders)for(int code=-1;code<=5;++code) {
        const u32 ms=code<0 || (!code && riders>1)?359999999:!code?bronze+33:code==1?0:code==5?3600123:28049;
        ref.w32(ref.r32(m+0x60),riders);
        ref.w32(m+0x88,code);
        ref.w32(m+0x8c,ms);
        ref.w32(camera+0x15c,9);
        ref.w32(m+0xd4,0xbf800000);
        ref.w32(m+0xd8,0x3f800000);
        const u32 d=ref.r32(r+0xe4e0);
        const auto messages=[&](bool replay) {
            std::memset(ref.host_ptr(m+0x8fc,0x20),0,0x20);
            ref.w32(m+0xdc,0);
            ref.w32(d+0x20,replay?2:0);
            ref.w8(d+0x35,0);
            ref.w8(d+0x2f,0);
            ref.w8(check.race.bike()+0x104+0x4d2,1);
            ref.w8(check.race.bike()+0x104+0x64e,0);
            ref.w32(check.race.conductor+0x20a30,0);
            // 3A4F18/3A5048 send a miss on channel 10. In playback a
            // positive result sends 5 directly. The Challenge conductor
            // then reports the finished rider once, even after a miss.
            if(code<=0 || replay)
                ref.call(0x3052f0,{Arg::ptr(m),Arg::integer(code>0?5:10),Arg::integer(0),Arg::integer(code>0?2:0)});
            const u32 vf24=ref.r32(ref.r32(check.race.conductor+0x241cc)+24*8+4);
            ref.call(vf24,{Arg::ptr(check.race.conductor)});
            ref.call(vf24,{Arg::ptr(check.race.conductor)});
            // 352FC0 dispatches event 5 to the current rider only.
            // 352FE8 dispatches each event 10 through slot 41.
            ref.call(0x353b70,{Arg::ptr(d)});
            if(ref.r8(m+0x906))
                ref.call(ref.r32(ref.r32(d)+41*8+4),{Arg::ptr(d)});
        };
        const auto cue=[&](bool replay,int expected){
            const unsigned n=ref.r32(m+0x918);
            if(n>256)throw FormatError("Test queue overflow");
            int played=0;
            for(unsigned i=0;i<n;++i)if(ref.r16(m+0xfc+8*i)==24) {
                ++played;
                check.difference(replay?"replay cue":"live cue",riders,code,expected,ref.r32(m+0x100+8*i));
            }
            check.difference(replay?"replay cues":"live cues",riders,code,int(expected!=0),played);
            cues+=played;
        };
        messages(true);
        cue(true,tt::race::test_finish_event(challenge,true,code)?(challenge?11:20):0);
        messages(false);
        ref.call(0x346cc0,{});
        for(int off:{0,12,16,0x808,0x87c,0x880,0x888,0x930,0x934})ref.w32(b+off,0);
        ref.w8(b+0x378,0);
        ref.w8(b+0x850,0);
        ref.w32(input+0x188,0);
        ref.w32(input+0x1b8,0);
        tick();
        auto result=TestBoard::open(challenge,riders,code,ms,bronze,"License N-",1);
        if(challenge) {
            result.step(0);
            check.difference("opening age",riders,0x930,result.age.bits,ref.r32(b+0x930));
        }
        cue(false,challenge?(code>0?37:code<0?24:20):21+result.grade);
        check.difference("opened",riders,0,result.movie,ref.r32(b));
        check.difference("recorder hold",riders,12,tt::race::test_recording_ticks(challenge,riders,code),ref.r32(b+12));
        check.difference("finish camera",riders,0x15c,result.orbit?6:9,ref.r32(camera+0x15c));
        check.difference("verdict",riders,0x87c,u32(code),ref.r32(b+0x87c));
        check.difference("effects fade",riders,0x794e78,0,ref.r32(0x794e78));
        check.difference("initialized",riders,0x880,1,ref.r32(b+0x880));
        const auto compare=[&](string name,const string& value) {
            auto original=get(name);
            if(original!=value && check.failed.emplace(name).second)
                std::cerr<<name<<" riders="<<riders<<" code="<<code<<" native '"<<value<<"' original '"<<original<<"'\n";
            ++callbacks;
        };
        grade=-1;
        get("PRIZELEVEL");
        check.difference("prize level",riders,code,result.grade,grade);
        compare("GETTIME",result.time);
        compare("GETTIMEDIF",result.difference);
        compare("GETTITLE",result.title);
        compare("GETLECTURE","");
        ++callbacks;
        ++check.step;
        if(result.movie) {
            ++movies;
            continue;
        }
        ++misses;
        // Consume the finish message before varying the next frame.
        std::memset(ref.host_ptr(m+0x8fc,0x20),0,0x20);
        auto step=[&](u32 now,u32 old) {
            ref.w32(input+0x188,now);
            ref.w32(input+0x1b8,old);
            ref.w32(m+0xd4,0xbf800000);
            bool exit=result.step(now&~old);
            tick();
            check.difference("challenge hold",riders,0x930,result.age.bits,ref.r32(b+0x930));
            check.difference("challenge quit",riders,0xd4,F(exit?1.f:-1.f).bits,ref.r32(m+0xd4));
            return exit;
        };
        step(0,0);
        for(int now=0;now<256;++now)for(int old:{0,255}) {
            step(now,old);
            ++buttons;
        }
        // Replay the miss without button edges, from the first tick
        // after opening. Check the strict comparison at 20 seconds.
        result.age=F::raw(0x3c888888);
        ref.w32(b+0x930,result.age.bits);
        unsigned frames=0;
        do {
            if(++frames>1300)throw FormatError("Challenge exit did not start");
        } while(!step(0,0));
        close+=frames;
    }
    const auto orbit=test_orbit(check,camera);
    std::cout<<"test-results="<<check.step<<" movies="<<movies<<" misses="<<misses<<" values="<<callbacks
             <<" buttons="<<buttons<<" wait="<<close<<" orbit="<<orbit<<" cues="<<cues<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// Follow the License quick command table through the input and riding
// form transfers. Stage the outfit selection and decoded guide record as
// independent inputs. Stop before the scene transition or stream reader.
int license_entries(Check& check) {
    auto& e=check.ref;
    const u32 manager=e.r32(check.race.conductor),scene=e.r32(manager+0x84);
    const u32 entry=check.race.entry(check.ram),user=e.r32(0x5857dc);
    constexpr u32 work=0x80000,record=0x81000;
    struct Guide {};
    struct End {};
    const auto license=[&](Ee& cpu) {
        cpu.set32(17,scene);
        cpu.set32(18,manager);
        cpu.set32(19,work);
        cpu.set32(29,0x84000);
    };
    e.probe(0x1141b8,license);
    e.probe(0x1141a0,[&](Ee& cpu){license(cpu);cpu.set32(6,4);});
    e.probe(0x114b28,[&](Ee& cpu) {
        cpu.set32(16,scene);
        cpu.set32(17,manager);
        cpu.set32(18,work);
        cpu.set32(23,4);
        cpu.set32(29,0x84000);
    });
    e.probe(0x114b80,[](Ee&){throw End{};});
    for(u32 addr:{0x10a6ac,0x10a6dc})e.probe(addr,[&](Ee& cpu) {
        cpu.set32(16,scene);
        cpu.set32(18,0x84480);
        cpu.set32(29,0x84000);
        cpu.w32(0x84480,4);
    });
    e.probe(0x10a69c,[](Ee& cpu) {
        if(cpu.a(1)==0)throw End{};
        throw FormatError("Battle Retry did not return to live mode");
    });
    e.hle(0x10c6f8,[](Ee&){}, "Use the selected outfit and form");
    e.probe(0x114298,[](Ee&){throw End{};});
    e.probe(0x10b6d0,[](Ee&){throw Guide{};});
    e.probe(0x10b770,[&](Ee& cpu) {
        cpu.set32(20,scene);
        cpu.set32(2,record);
    });
    e.probe(0x10b7f8,[](Ee&){throw End{};});
    unsigned live=0,guides=0,retries=0,battles=0;
    menu::GameState game;
    game.option_defaults("us");
    for(int type=0;type<4;++type)for(int height:{160,175,190})
    for(int mode=0;mode<3;++mode)for(int steering=0;steering<3;++steering)for(int flags=0;flags<8;++flags) {
        const int automatic=flags&1,active=(flags>>1)&1,strict=flags>>2;
        e.w32(user+0x1748,automatic);
        e.w32(user+0x175c,mode);
        e.w32(user+0x177c,strict);
        e.w32(user+0x17b4,steering);
        e.w32(user+0x17bc,active);
        game.options["automatic_gear"]=automatic;
        game.options["professional_control_1p"]=std::string(mode==1?"PRO":mode==2?"SEMIPRO":"NORMAL");
        game.options["steering_assist_1p"]=std::string(steering==1?"PROFESSIONAL":steering==2?"SIMULATION":"NORMAL");
        game.options["active_steering_1p"]=active;
        game.options["strict_judgment"]=strict;
        // Enter after pause has returned code 4. A stale quick command
        // must be ignored. Both Battle exits return to the live call.
        if(type==0 && height==160)for(u32 pc:{0x1141a0,0x114b28,0x10a6ac,0x10a6dc}) {
            using tt::game::Mode;
            tt::game::RidePlan plan;
            plan.mode=pc==0x1141a0?Mode::License:pc==0x114b28?Mode::Challenge:Mode::Battle;
            plan.manual=true;
            plan.control_mode(0,"PRO");
            plan.control_mode(1,"SEMIPRO");
            plan.steering_type={2,1};
            plan.active_steering=2;
            plan.strict_judgment=true;
            e.w32(work,4);
            for(int i=0;i<(plan.split()?2:1);++i) {
                const u32 slot=check.race.entry(check.ram,i);
                e.w8(slot+0x1170,!i);
                e.w8(slot+0x1171,2-i);
                e.w8(slot+0x1174,i);
                e.w8(slot+0x1176,1+i);
                e.w8(slot+0x117e,1);
            }
            try {
                e.call(pc);
                throw FormatError("Retry passed its stop");
            } catch(const End&) {}
            tt::game::attempt_controls(plan,game,false);
            for(int i=0;i<(plan.split()?2:1);++i) {
                const u32 slot=check.race.entry(check.ram,i);
                tt::motion::Start start;
                plan.controls(start,i);
                auto compare=[&](u32 offset,u32 value) {
                    check.difference(plan.split()?"Battle Retry":pc==0x1141a0?"License Retry":"Challenge Retry",
                                     i,offset,value,e.r8(slot+offset));
                };
                compare(0x1170,start.manual);
                compare(0x1171,plan.steering_type[i]);
                compare(0x1174,(plan.active_steering>>i)&1);
                compare(0x1176,start.separate?1:start.auto_tuck?0:2);
                compare(0x117e,plan.strict_judgment);
            }
            if(plan.split())++battles;else ++retries;
        }
        // The local guide was made with the stock form and Normal / AT.
        // Its record is a test input, not a claim about a disc recording.
        e.call(0x369180,{Arg::ptr(record+0xb14)});
        e.w8(record+0xb18,0);
        e.call(0x3826e0,{Arg::ptr(record+0xb44),Arg::integer(1)});
        e.w8(record+0xb64,height);
        tt::game::RidePlan ride;
        ride.mode=tt::game::Mode::License;
        ride.gear.height=height;
        for(int command:{1,4,1}) {
            ++check.step;
            e.w32(work,command);
            if(command==1) {
                e.call(0x3826e0,{Arg::ptr(entry+0x11d0),Arg::integer(type)});
                e.w8(entry+0x11f0,height);
                ride.gear.form=tt::riding::form(tt::riding::preset(type,height));
            }
            bool guide=false;
            try {
                try { e.call(0x1141b8); }
                catch(const Guide&) {guide=true;e.call(0x10b770);}
                throw FormatError("License entry passed its stop");
            } catch(const End&) {}
            if(guide)++guides;else ++live;
            tt::game::attempt_controls(ride,game,command==4);
            tt::motion::Start start;
            ride.controls(start,0);
            check.difference("License command",0,0,command==4,guide);
            const auto compare=[&](u32 offset,u32 value) {
                check.difference("License controls",0,offset,value,e.r8(entry+offset));
            };
            compare(0x1170,start.manual);
            compare(0x1171,ride.steering_type[0]);
            compare(0x1174,ride.active_steering);
            compare(0x1176,start.separate?1:start.auto_tuck?0:2);
            compare(0x117e,ride.strict_judgment);
            compare(0x11f0,ride.gear.height);
            const auto original=tt::riding_form({e.host_ptr(entry,0x1200),0x1200});
            check.difference("License form",0,0x11d0,ride.gear.form==original,1);
        }
    }
    std::cout<<"live="<<live<<" guides="<<guides<<" entries="<<check.step
             <<" retries="<<retries<<" battles="<<battles
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// Exercise TT's actual conductor, course and model-query readers with
// the two disc lists. Only the input words and the scratch course/list
// pointers below are staged. No captured sign or pose is fed to native.
int license_signs(Check& check,gt3r::Volume& volume) {
    using tt::motion::F;
    auto& ref=check.ref;
    const u32 c=check.race.conductor,b=check.race.bike(),f=b+0x104;
    constexpr u32 scene=0x1b00000,world=scene+0x100,road=world+0x100,owner=road+0x200;
    constexpr u32 list=owner+0x200,callback=list+0x100,index=callback+8,stream=index+4;
    // Leave at the join after each straight-line block, before the
    // surrounding race loop consumes the next controller or object.
    struct End {};
    const auto stop=[](Ee&){throw End{};};
    const auto block=[&](u32 pc) {
        try {ref.call(pc,{},10000);}
        catch(End&){return;}
        throw FormatError("Unexpected end of license block");
    };
    tt::motion::Fields state(0x910),pad(32);
    tt::motion::Input input{state.read(),{},{},{},{}};
    ref.probe(0x2ec4ac,stop);
    ref.probe(0x2ec320,[&](Ee& e) {
        e.set32(17,f);
        e.set32(18,b);
        e.w8(e.g32(29)+7,pad.bytes[7]);
    });
    ref.w8(f+0x69c,0);
    ref.w8(f+0x487,0);
    unsigned controls=0;
    for(int driver=0;driver<4;++driver)for(int gate:{0,1})for(int strict:{0,1})
        for(int held:{0,0x18,0xe7,0xff})for(int keys=0;keys<16;++keys) {
            ++check.step;
            ref.w8(c+0x20a35,gate);
            ref.w8(f+0x486,driver);state.byte(0x486,driver);
            ref.w8(f+0x6b9,strict);state.byte(0x6b9,strict);
            ref.w8(f+0x69d,held);state.byte(0x69d,held);
            pad.byte(7,keys);
            block(0x2ec320);
            check.difference("rider flags",driver,0x69d,tt::motion::rider_flags(input,pad.read(),gate),ref.r8(f+0x69d));
            ++controls;
        }
    ref.w32(scene+0x70,c);
    ref.w32(scene+0x6c,world);
    ref.w32(world+0x80,road);
    ref.w32(road+4,owner);
    ref.w32(road+0xb8,~0u);
    ref.w32(owner+0xdc,owner+0x100);
    ref.w16(owner+0x100+0x38,1);
    ref.w32(owner+0x100+0x58,list);
    ref.w32(list+4,list+8);
    ref.w32(callback+4,road);
    ref.probe(0x33d804,stop);
    ref.probe(0x33d808,stop);
    ref.probe(0x33d7a4,[](Ee& e){e.set32(17,scene);e.set_v0(0);});
    ref.probe(0x34a7e4,[](Ee& e){e.set32(16,road);});
    ref.probe(0x34a80c,stop);
    ProgramRandom rng{0x12345678,true};
    ref.call(0x5357e8,{Arg::ptr(stream)});
    tt::game::RidePlan plan;
    unsigned reads=0,displays=0;
    for(const string name:{"tt_grandvalley_signal","tt_grandvalley_signal5"}) {
        auto data=tt::require(volume,"crs/"+name);
        const auto section=course::CourseFile::parse(data).section(data,course::kSlotRunway);
        tt::timing::Course gates{};
        for(float x:race::road_list(section,0)) {
            ref.w32(list+8+4*gates.sectors,F(x).bits);
            gates.sector.at(gates.sectors++)=F(x);
        }
        if(gates.sectors!=(name.ends_with('5')?5:3))throw FormatError("Unexpected signal course");
        ref.w32(list,gates.sectors);
        for(unsigned bits=0;bits<256;++bits) {
            ++check.step;
            // Supply the timer component so the complete low byte is
            // covered on each course, independent of the initial draw.
            const u32 word=ref.call(0x535818,{Arg::ptr(stream)}).v0.lo;
            plan.start_signs(rng,bits-word,nullptr,false);
            check.difference("draw",0,0,rng.s,ref.r32(stream));
            ref.call(0x3a4bd8,{Arg::ptr(c),Arg::integer(1),Arg::integer(0),Arg::integer(-1),Arg::integer(0x100+bits)});
            check.difference("sequence",0,0x20a36,plan.signs,ref.r8(c+0x20a36));
            for(int i=0;i<8;++i) {
                const auto bit=ref.call(0x3a4c20,{Arg::ptr(c),Arg::integer(1),Arg::integer(0),Arg::integer(i)});
                check.difference("choice",i,0x20a36,(plan.signs>>i)&1,bit.v0_s32());
                ++reads;
            }
            const auto recording=plan;
            plan.signs=255-bits;
            const auto before=rng.s;
            plan.start_signs(rng,0,&recording,false);
            check.difference("watch replay",0,0,plan.signs,bits);
            check.difference("watch stream",0,0,rng.s,before);
            block(0x34a7e4);
            tt::race::SignalBoard board;
            auto advance=[&](float x,float t) {
                ++check.step;
                for(const auto& [at,value]:std::array<std::pair<u32,float>,3>{{{0x4c4,x},{0x470,t},{0x908,x-2}}}) {
                    ref.w32(f+at,F(value).bits);
                    state.put(at,value);
                }
                block(0x33d7a4);
                board.update(gates,state.read(),plan.signs);
                for(u32 i=0;i<gates.sectors;++i) {
                    ref.w32(index,i);
                    auto value=ref.call(0x34bec8,{Arg::ptr(callback),Arg::integer(0),Arg::ptr(index)});
                    check.difference("sign",i,0xc0+i,board.ask(0,{&i,1}),value.v0_s32());
                    ++displays;
                }
            };
            for(unsigned g=0;g<gates.sectors;++g) {
                const auto x=gates.sector[g].host();
                advance(x,0);
                advance(x+.5f,.5f);
                advance(x+.5f,0);
                advance(x-1,0);
            }
        }
    }
    std::cout<<"license-signs controls="<<controls<<" reads="<<reads<<" display="<<displays
             <<" differences="<<check.failed.size()<<"\n";
    return check.failed.empty()?0:1;
}

// Start on both sides of the three- and six-second boundaries.
int start_pace(Check& check,tt::race::Session& session) {
    using gt3r::ee::F;
    auto& ref=check.ref;
    const auto c=check.race.conductor;
    if(check.race.table!=0x5c92a0 || check.race.count!=4)throw FormatError("Use the four-bike Single scene");
    const F length(session.field.length);
    check.difference("length",0,0,length.bits,ref.call(0x2f0570,{Arg::ptr(c)}).f0);
    std::array<unsigned,3> counts{};
    for(int speed:{0,1,30,70,110,255})for(bool course:{false,true})
    for(int crossings:{-1,0,1})for(int kind:{0,1,5})
    for(int seconds:{3,6})for(int near:{-1,0,1}) {
        ref.w8(c+0x2394e,course?speed:0);
        for(unsigned i=0;i<4;++i) {
            const auto f=check.race.bike(i)+0x104;
            const int kmh=course && speed?speed:((speed+int(i)*5)&255);
            ref.w8(c+0x2392e + i,course && speed?13:kmh);
            const F boundary=length-gt3r::ee::int_to_f(seconds*kmh)*F::raw(0x3e8e38e3);
            const F station=F::raw(boundary.bits+near);
            ref.w8(f+0x487,kind);
            ref.w16(f+0x4cc,crossings);
            ref.w32(f+0x4c4,station.bits);
            auto& bike=session.field.bikes[i];
            bike.state.byte(0x487,kind);
            bike.state.half(0x4cc,crossings);
            bike.state.put(0x4c4,station);
            bike.start_pace(kmh,length);
        }
        ref.call(0x2ef258,{Arg::ptr(c)});
        for(unsigned i=0;i<4;++i) {
            ++check.step;
            auto& bike=session.field.bikes[i];
            ++counts.at(bike.pace);
            check.difference("pace",i,0x20a6a,bike.pace,ref.r8(c+0x20a6a+i));
            check.difference("cap",i,0x20a64,bike.limit,ref.r8(c+0x20a64+i));
            auto assist=bike.rules->rider(session.field.length);
            assist.limits.pace=bike.pace;
            assist.limits.speed=bike.limit;
            const auto next=tt::motion::speed_cap(bike.input(),assist.limits);
            ref.call(0x2ef3f8,{Arg::ptr(check.race.bike(i))});
            check.difference("next pace",i,0x20a6a,next.pace,ref.r8(c+0x20a6a+i));
            check.difference("next cap",i,0x20a64,next.speed,ref.r8(c+0x20a64+i));
        }
    }
    std::cout<<"start-pace="<<check.step<<" off="<<counts[0]<<" far="<<counts[1]
             <<" near="<<counts[2]<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && counts[1] && counts[2]?0:1;
}

// All 42 route lines in the US license pack, including the two
// secondary paths. Check all distances, frame cursors and interpolated
// endpoints against the same functions used by the original widgets.
int menu_graphs(Check& check,gt3r::Volume& volume) {
    const auto data=tt::require(volume,"projects-tt/ttmode/US/LicenseDetailRoot.gpb");
    const auto pack=gt4r::menu::ImagePack::parse(data);
    auto& ref=check.ref;
    constexpr u32 a=0x81000;
    auto bits=[](float x){return std::bit_cast<u32>(x);};
    unsigned cases=0,segments=0;
    for(const auto& entry:pack.entries())if(entry.name.ends_with(".mpnt")) {
        const auto bytes=pack.read(entry);
        tt::studio::Graph line;
        if(!line.load(bytes))throw FormatError("Invalid route line "+entry.name);
        // 240838 copies the count and point pairs, and resets the cursor.
        ref.write_bytes(a+0x1b8,ByteSpan(bytes).subspan(8,0x804));
        ref.w32(a+0x1a4,bits(1));
        ref.call(0x2403a0,{Arg::ptr(a),Arg::integer(ref.r32(a+0x1b8))});
        for(u32 i=0;i<line.segments.size();++i) {
            check.difference("line length",cases,i,bits(line.segments[i]),ref.r32(a+0x9c0+i*4));
            ++segments;
        }
        line.turn_back=cases%3==2;
        line.repeat=cases%3==1;
        ref.w32(a+0x1ac,line.repeat);
        ref.w32(a+0x1b0,line.turn_back);
        const float speed=cases%2?50:117;
        line.velocity(speed);
        ref.call(0x240958,{Arg::ptr(a),Arg::flt(speed)});
        for(int tick=0;tick<360;++tick) {
            ref.call(0x240400,{Arg::ptr(a)});
            check.difference("line endpoint",cases,tick,bits(line.distance_index()),ref.fpr[0]);
            line.advance();
            ref.call(0x2402e0,{Arg::ptr(a)});
            ++check.step;
            check.difference("line index",cases,tick,bits(line.index),ref.r32(a+0x1a4));
            check.difference("line speed",cases,tick,bits(line.speed),ref.r32(a+0x1a8));
        }
        ++cases;
    }
    std::cout<<"paths="<<cases<<" segments="<<segments<<" ticks="<<check.step<<" differences="<<check.failed.size()<<'\n';
    return cases && check.failed.empty()?0:1;
}

// mRotateActor::vf80 with the TT cursor, award turns and both fallback
// drivers. Compare state and the final transform after every update.
int menu_motion(Check& check) {
    using tt::studio::Rotation;
    auto& ref=check.ref;
    constexpr u32 a=0x81000,w=0x82000;
    auto bits=[](float x){return std::bit_cast<u32>(x);};
    unsigned cases=0;
    for(unsigned axis=0;axis<3;++axis)for(unsigned kind=0;kind<5;++kind)
    for(bool out:{false,true})for(bool repeat:{false,true}) {
        Rotation r;
        r.axis=int(axis);
        r.out=out;
        r.repeat=repeat;
        r.by_velocity=kind==3;
        r.destination=90;
        r.velocity=270;
        if(kind==0) {
            for(int j=0;j<16;++j)r.events.push_back({j&1?.8f:-.8f,.04f});
            r.events.push_back({0,.04f});
        } else if(kind==1)r.events={{0,.05f},{90,.2f},{90,.2f}};
        else if(kind==2)r.events={{90,0},{180,.1f},{-23,.25f},{0,.3f}};
        ++cases;
        ref.w32(a+0x4c,w);
        ref.w32(a+0x50,bits(r.source));
        ref.w32(a+0x54,bits(r.destination));
        ref.w32(a+0x58,0);
        ref.w32(a+0x5c,bits(r.velocity));
        ref.w32(a+0x60,bits(r.ratio));
        ref.w32(a+0x64,axis);
        ref.w32(a+0x68,u32(r.events.size()));
        ref.w32(a+0x6c,0);
        ref.w32(a+0x70,0);
        for(u32 j=0;j<r.events.size();++j) {
            ref.w32(a+0x74+j*8,bits(r.events[j].angle));
            ref.w32(a+0x78+j*8,bits(r.events[j].seconds));
        }
        ref.w32(a+0x874,out);
        ref.w32(a+0x878,1);
        ref.w32(a+0x87c,r.by_velocity);
        ref.w32(a+0x880,repeat);
        ref.w32(a+0x884,1);
        ref.w32(w+0x84,bits(.7f));
        ref.w32(w+0x88,bits(.6f));
        ref.w32(w+0x8c,0);
        for(unsigned frame=0;frame<150;++frame) {
            if(frame==0 || frame==122) {
                ref.call(0x26fe20,{Arg::ptr(a)});
                r.warp();
            }
            if(frame==1 || frame==13 || frame==67) {
                ref.call(0x26fd98,{Arg::ptr(a),Arg::integer(!r.out)});
                r.direction(!r.out);
            }
            if(frame==35 || frame==113) {
                ref.call(0x26fde8,{Arg::ptr(a)});
                r.reverse();
            }
            ++check.step;
            r.advance();
            ref.call(0x2703c0,{Arg::ptr(a)});
            check.difference("angle",cases,0x58,bits(r.angle),ref.r32(a+0x58));
            check.difference("event",cases,0x6c,u32(r.at),ref.r32(a+0x6c));
            check.difference("elapsed",cases,0x70,bits(r.elapsed),ref.r32(a+0x70));
            check.difference("out",cases,0x874,r.out,ref.r32(a+0x874));
            check.difference("clockwise",cases,0x878,r.cw,ref.r32(a+0x878));
            check.difference("scale X",cases,0x84,bits(axis==1?r.scale():.7f),ref.r32(w+0x84));
            check.difference("scale Y",cases,0x88,bits(axis==0?r.scale():.6f),ref.r32(w+0x88));
            check.difference("rotation",cases,0x8c,bits(axis==2?r.angle:0.f),ref.r32(w+0x8c));
        }
    }
    std::cout<<"rotations="<<cases<<" ticks="<<check.step<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// 2F86A8 -> port slot 6 -> config slot 7. Enter at the bike so the
// player's block, output pointer and both virtual dispatches are live.
// The ordinary session comparison checks the producer on every tick.
int port_output(Check& check,tt::race::Session& native) {
    namespace ctl=gt4r::input;
    auto& ref=check.ref;
    const auto& race=check.race;
    if(race.count!=2 || native.rules.players!=2)throw FormatError("Expected a two-player Battle");
    unsigned gates=0;
    for(u32 i=0;i<2;++i) {
        const auto bike=race.bike(i),d=ref.r32(bike+12),cfg=ref.r32(d+0x194);
        if(!cfg || ref.r32(ref.r32(d+0xd0)+0x34)!=0x3eb3c8 || ref.r32(ref.r32(cfg)+0x3c)!=0x402ff8)
            throw FormatError("Expected TT's player and device output handlers");
        auto& machine=native.field.bikes[i];
        const auto pad=race.conductor+0x208a0+16*i;
        ctl::RaceFeedback feedback;
        for(unsigned mask=0;mask<16;++mask) {
            ctl::PortConfig port;
            static constexpr u32 offsets[]={0x45,0x62,0x88,0xb2};
            for(unsigned k=0;k<4;++k) {
                const auto kind=ctl::Device(k);
                const auto on=(mask>>k)&1;
                ctl::set_feedback(port.of(kind),kind,"ON",on);
                ref.w8(cfg+offsets[k],u8(on));
            }
            for(unsigned kind=0;kind<4;++kind) {
                const auto options=ctl::FeedbackOptions::from(port,u8(kind));
                ref.w32(cfg+4,0x50|kind);
                for(unsigned n=0;n<256;++n) {
                    ++check.step;
                    const u8 small=u8(n^0x55),large=u8(n),wheel=u8(255-n);
                    ref.w32(pad,small|(large<<8)|(wheel<<16));
                    ref.w32(d+0xcc,0);
                    ref.call(0x2f86a8,{Arg::ptr(bike)});
                    machine.feedback.bytes[0]=small;
                    machine.feedback.bytes[1]=large;
                    machine.feedback.bytes[2]=wheel;
                    feedback.step(tt::input::bike_feel(native.field,i),1.f/60);
                    const auto motor=options.vibration?feedback.rumble(true,false):gt3r::PadRumble{};
                    const auto force=feedback.force(options);
                    check.difference("output pointer",i,0xcc,cfg+8,ref.r32(d+0xcc));
                    check.difference("packet size",i,8,14,ref.r16(cfg+8));
                    check.difference("small motor",i,10,motor.small,ref.r8(cfg+10)&1?255:0);
                    check.difference("large motor",i,11,motor.large,ref.r8(cfg+11));
                    const auto expected=kind && force.wheel_on?wheel:0;
                    check.difference("wheel switch",i,12,expected,ref.r8(cfg+12));
                    if(kind && force.wheel_on) {
                        const float f=std::clamp((128-int(ref.r8(cfg+12)))/127.f,-1.f,1.f);
                        check.difference("wheel force",i,12,std::bit_cast<u32>(force.steer_force),std::bit_cast<u32>(f));
                    }
                }
            }
        }
        for(unsigned flags=1;flags<8;++flags) {
            ref.w32(d+0x1c8,flags&1);
            ref.w32(d+0x1cc,(flags&2)?0:1);
            ref.w32(d+0x194,(flags&4)?0:cfg);
            ref.w32(d+0xcc,0);
            ref.w32(cfg+8,0xbaadf00d);
            ref.call(0x2f86a8,{Arg::ptr(bike)});
            check.difference("inactive port",i,0xcc,0,ref.r32(d+0xcc));
            check.difference("muted packet",i,8,0xbaadf00d,ref.r32(cfg+8));
            ++gates;
        }
    }
    std::cout<<"ports=2 outputs="<<check.step<<" muted="<<gates<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

void isolate_arcade_clock(Ee& ref,u32 scene) {
    const u32 table=ref.r32(scene+0x64);
    if((table!=0x5cb218 && table!=0x5d1ab0) || ref.r32(0x57972c)!=1 || ref.r32(ref.r32(scene+0x6c)+0xd0))
        throw FormatError("Expected a normal-speed US Arcade scene");
    for(u32 slot:{0x258,0x260})
        ref.hle(ref.r32(table+slot+4),[](Ee& e){e.set_v0(0);});
}

// Rerun the original settings constructor for each combination, then
// feed independent threshold, strictness and road inputs to both sides.
int arcade_options(Check& check,tt::race::Session& session) {
    auto& ref=check.ref;
    const auto c=check.race.conductor,m=ref.r32(c),b=check.race.bike(),f=b+0x104;
    auto& bike=session.field.bikes.front();
    unsigned hits=0,off=0;
    for(int type=0;type<3;++type)for(int damage=0;damage<3;++damage) {
        ++check.step;
        auto rules=session.rules;
        rules.arcade(type,damage);
        // 30FA20 leaves the inactive second curve's slide and cap,
        // plus two padding bytes, untouched. Check those for stability
        // separately from the values that the constructor writes.
        auto expected=rules.wear.bytes;
        for(int pos:{0x40,0x41,0x42,0x43,0x60,0x61,0x62,0x63,0x6a,0x6b})
            expected[pos]=ref.r8(c+4+pos);
        ref.w32(m+4,type);
        ref.w32(m+8,damage);
        ref.call(0x2f0d98,{Arg::ptr(c),Arg::integer(0)},5000000);
        const auto limits=rules.limits;
        check.difference("bike",0,0x48,limits.pair_threshold,ref.r8(c+0x23928));
        check.difference("wall",0,0x49,limits.wall_threshold,ref.r8(c+0x23929));
        check.difference("seconds",0,0x4a,limits.seconds,ref.r8(c+0x2392a));
        check.bytes("tire-damage",0,c+4,expected);
        check.difference("tire_display",0,0x68,rules.show_wear(),ref.call(0x30feb8,{Arg::ptr(c+4)}).v0_s32());
        auto set=[&](u32 pos,u8 value) {
            bike.state.byte(pos,value);
            ref.w8(f+pos,value);
        };
        for(int pos:{0x486,0x487,0x4d2,0x4d3,0x69d})set(pos,0);
        for(int strict:{0,1}) {
            set(0x6b9,strict);
            for(int kind:{0,1})for(int part:{0,5,8})for(float speed:{0.1f,0.4f,0.41f,12.f,20.f,21.f}) {
                using tt::motion::F;
                const auto amount=kind?F(speed):F(speed)*bike.input().params(0x48);
                bike.state.half(0x62a,0);
                ref.w16(f+0x62a,0);
                const auto result=tt::motion::penalty(bike.input(),limits,false,kind,part,amount);
                ref.call(0x306838,{Arg::ptr(c),Arg::ptr(b),Arg::integer(kind),Arg::integer(part),Arg::flt(amount.host())});
                check.difference("contact",0,0x62a,result.ticks,ref.r16(f+0x62a));
                ++hits;
            }
            for(int wheels:{0,1,2})for(int left:{0,25}) {
                set(0x648,wheels);
                set(0x4d6,3);
                bike.state.half(0x62a,left);
                ref.w16(f+0x62a,left);
                tt::race::race_track_limits(bike.state,limits.seconds,false);
                ref.call(0x3064d8,{Arg::ptr(c),Arg::ptr(b),Arg::integer(0),Arg::integer(wheels)});
                check.difference("off",0,0x62a,bike.state.read().half(0x62a),ref.r16(f+0x62a));
                for(int pos:{0x4d3,0x4d6})check.difference("flags",0,pos,bike.state.bytes[pos],ref.r8(f+pos));
                ++off;
            }
        }
    }
    int warning=0,exit=0;
    ref.hle(0x36c908,[&](Ee& e) {
        if(e.g32(5)==9)++warning;
        if(e.g32(5)==7)++exit;
        e.set_v0(0);
    });
    unsigned samples=0;
    const u32 scene=ref.r32(m+0x84);
    isolate_arcade_clock(ref,scene);
    for(int seconds:{0,30,60}) {
        tt::timing::ArcadeClock timer;
        timer.arm(seconds);
        warning=exit=0;
        ref.w32(m+0xc4,seconds);
        ref.w32(m+0xd4,0);
        ref.call(0x375b68,{Arg::ptr(m)});
        // 33BD28..44 calls vf74 with the EE's 1/60 literal. Leave the
        // frame count lookup and multiply inside 33C050. We run the conductor
        // and compare it separately, without drawing or advancing a second time.
        // Held countdown, starting driver, rider, and automatic
        // control on a subsequent lap. Keep running past event 7.
        for(int n=0;n<seconds*60+220;++n) {
            const bool hold=n<10;
            const int driver=(n<20 || n>100)?1:0;
            ref.w32(m+0xbc,hold);
            ref.w16(f+0x4cc,n>100);
            ref.w8(f+0x487,driver);
            bike.state.half(0x4cc,n>100);
            bike.state.byte(0x487,driver);
            if(!hold)timer.step(bike.state.read());
            ref.call(0x33c050,{Arg::ptr(scene),Arg::fbits(0x3c888888)});
            check.difference("clock",0,0xc8,timer.remaining.bits,ref.r32(m+0xc8));
            check.difference("running",0,0xc0,timer.enabled && !timer.expired(),ref.r32(m+0xc0));
            check.difference("warning",0,0xcc,timer.warning(),ref.r32(m+0xcc));
            check.difference("time-limit",0,9,timer.warning(),warning);
            check.difference("timeout",0,7,timer.expired(),exit);
            ++samples;
        }
    }
    // 3536F0 visits the two wheels in pairs. Give the two ends
    // different inputs so a repeated lookup cannot pass the check.
    constexpr u32 rgb=Ee::kStackTop-0x1000;
    unsigned tires=0;
    for(unsigned n=0;n<256;++n) {
        for(unsigned wheel=0;wheel<2;++wheel) {
            const auto value=u8(wheel?255-n:n);
            bike.state.byte(0x111+0xf4*wheel,value);
            ref.w8(b+0x215+0xf4*wheel,value);
        }
        for(unsigned wheel=0;wheel<2;++wheel) {
            const int level=tt::motion::tire_level(bike.state.read(),wheel);
            ref.w32(rgb,0);
            ref.call(0x2e5d80,{Arg::ptr(b),Arg::integer(wheel),Arg::ptr(rgb),Arg::ptr(rgb+1),Arg::ptr(rgb+2)});
            check.difference("tire_color",wheel,n,gt4r::race::tire_color(level),ref.r32(rgb));
            ++tires;
        }
    }
    // Isolate the steering read and movement latch from the rest of
    // RaceDisplay::vf2. Keep 2E5CA0, then run the actual visibility gate.
    const u32 panel=ref.r32(ref.r32(m+0x84)+0xe4e0);
    if(ref.r32(panel)!=0x5cf6c8)throw FormatError("Expected US single race display");
    u32 end=0,steering=0;
    ref.probe(0x35397c,[&](Ee& e){
        end=e.g32(31);
        e.set32(19,panel);
        e.set32(20,b);
    });
    ref.hle(0x3539b4,[&](Ee& e){e.set32(31,end);},"End after steering latch");
    for(unsigned layout:{1u,7u,8u,9u,14u,19u})for(bool enabled:{false,true})
        for(unsigned source=0;source<=6;++source) {
            ref.w32(panel+0x1c,layout);
            ref.w32(panel+0x5c,enabled?0x3fe:0x3fa);
            ref.call(0x351bf8,{Arg::ptr(panel),Arg::integer(0)});
            ref.w8(panel+0x47,0);
            ref.w8(f+0x485,source);
            tt::motion::SteeringDisplay wheel;
            for(float angle:{0.f,-.75f,0.f,.5f,0.f}) {
                ref.w32(f+0x47c,gt3r::ee::F(angle).bits);
                ref.call(0x35397c);
                const bool show=wheel.update(gt3r::ee::F(angle),source,enabled,layout==8 || layout==9);
                check.difference("steering-source",layout,steering,source,ref.r8(panel+0x4a));
                check.difference("steering-latch",layout,steering,wheel.moved,ref.r8(panel+0x47));
                check.difference("steering-visible",layout,steering,show,ref.call(0x3573e0,{Arg::ptr(panel)}).v0.lo);
                ++steering;
            }
        }
    std::cout<<"steering-display="<<steering<<" ";
    std::cout<<"tire-colors="<<tires<<" clock-samples="<<samples<<" ";
    std::cout<<"arcade-options="<<check.step<<" contacts="<<hits<<" road="<<off<<" differences="<<check.failed.size()<<'\n';
    return !check.failed.empty();
}

// 110D50. Free Race draws a two-entry template. The script supplies
// a stock opponent and the player brings one of three garage sheets.
// Exercise the two writers in the same order as the quick loop.
int free_race(Check& check,db::SpecDb& db,const tt::tour::Events& events) {
    auto& ref=check.ref;
    const auto& race=check.race;
    if(race.count!=2 || race.table!=0x5d61b8)throw FormatError("Expected two-bike Practice");
    const u32 manager=ref.r32(race.conductor),game=ref.r32(0x5857dc);
    const u32 record=game+0x2b80+0x7f68;
    const u32 player=race.entry(check.ram,0),rival=race.entry(check.ram,1);
    constexpr u32 work=0x80000,context=work+0x800;
    ref.hle(0x4fa710,[](Ee& e){e.set_v0(0);});
    ref.w32(context+0x6c,manager);
    ref.w32(game+0xd4,1);
    // 40BCF0 leaves unused legacy adjustment bytes as allocated.
    // Begin with a fresh equipment allocation, not the previous race.
    std::memset(ref.host_ptr(rival+0xfd8,0x190),0,0x190);
    const auto bikes=db.cars();
    tt::game::RidePlan plan;
    plan.mode=tt::game::Mode::Practice;
    unsigned paints=0,sheets=0,bytes=0,disabled=0,words=0;
    for(size_t index=0;index<bikes.size();++index) {
        const auto& bike=bikes[index];
        const auto& other=bikes[(index+1)%bikes.size()];
        check.step=index;
        plan.model=bike.model;
        plan.grid={other.model};
        const u32 code=game+0xf0+0xe8;
        if(other.label.size()>=0x40)throw FormatError("Long bike label");
        std::memcpy(ref.host_ptr(code,other.label.size()+1),other.label.c_str(),other.label.size()+1);
        for(int paint=0;paint<events.bikes.at(other.label).paints;++paint) {
            ref.w32(game+0xf0+0x128,paint);
            ref.call(0x10c100,{Arg::ptr(manager)});
            check.difference("opponent",1,0,other.id,ref.r32(rival+0xfd8));
            check.difference("opponent paint",1,0x18,paint,ref.r8(rival+0xfd8+0x18));
            plan.paints[0]=paint;
            ++paints;
        }
        ref.call(0x10c4e8,{Arg::ptr(manager)});
        check.difference("practice wear",1,0x1214,0,ref.r8(rival+0x1214));
        const auto stock=tt::stock_bike(db,bike.label);
        const auto suspension=db::part_row(db,stock.part(sim::Equipment::Suspension));
        plan.plates[0]=std::array{-1,4,102}[index%3];
        garage_bike(ref,record,bike.id,0,plan.plates[0]);
        const auto rules=plan.rules(events);
        disabled+=!(rules.condition_mask&1);
        check.difference("garage plate",0,0x171,u32(plan.plates[0]),
                         ref.call(0x406900,{Arg::ptr(record)}).v0_s32());
        for(int sheet=0;sheet<3;++sheet) {
            const u32 eq=record+8+sheet*0x190;
            ref.w32(record+0x4d8,sheet);
            plan.paint=sheet%events.bikes.at(bike.label).paints;
            ref.call(0x40d3d8,{Arg::ptr(eq),Arg::integer(plan.paint)});
            plan.tune={};
            if(sheet && suspension[0x72]) {
                plan.tune.rear_preload=sheet==1?suspension[0x72]:1;
                ref.call(0x405ea0,{Arg::ptr(record),Arg::integer(plan.tune.rear_preload)});
            }
            ref.call(0x10b128,{Arg::ptr(manager)});
            for(u32 off=0;off<32;off+=4) {
                check.difference("owned condition",sheet,off,off==0x14 && !(rules.condition_mask&1),
                                 ref.r32(player+0x1200+off));
                ++words;
            }
            for(unsigned slot=0;slot<2;++slot) {
                const u32 at=(slot?rival:player)+0xfd8;
                auto native=plan.equipment(db,events,slot?other.label:bike.label,slot);
                const unsigned gears=tt::bike_spec(db,native).gears();
                for(unsigned off=0;off<native.bytes.size();++off) {
                    // Unused gear slots are scratch in 40AC98. See ttsetup.
                    if(off>=sim::Equipment::GearRatios+2*(gears+1) && off<sim::Equipment::FinalDrive)continue;
                    check.difference(slot?"practice rival":"practice player",slot,off,native.b(off),ref.r8(at+off));
                    ++bytes;
                }
            }
            ++sheets;
        }
        ref.call(0x111340,{Arg::ptr(work),Arg::ptr(context)});
        check.difference("practice entries",0,0x47c,2,ref.r32(work+0x47c));
        check.difference("player row",0,0x4a4,plan.grid.size(),ref.r32(work+0x4a4));
        for(unsigned row=0;row<2;++row) {
            const auto slot=plan.quick_slot(row);
            const auto& model=slot?other:bike;
            const auto label=db.short_car_name(model.id,model.name,"american");
            check.bytes("practice grid",slot,work+4+0x80*row,
                        ByteSpan(reinterpret_cast<const u8*>(label.c_str()),label.size()+1));
        }
    }
    std::cout<<"conditions="<<words/8<<" disabled="<<disabled<<" free-race bikes="<<bikes.size()<<" paints="<<paints<<" sheets="<<sheets
             <<" bytes="<<bytes<<" differences="<<check.failed.size()<<'\n';
    return !check.failed.empty();
}

// A disposable four-entry manager supplies storage and the game's
// database. Build each input from the disc, including the raw 16-byte
// pool records. No opponents, paints or numbers are copied from the
// native grid to the reference.
int event_grids(Check& check,db::SpecDb& db,const tt::tour::Events& events) {
    auto& ref=check.ref;
    const auto& race=check.race;
    if(race.count!=4)throw FormatError("Expected four entry allocations for grid comparison");
    const u32 manager=ref.r32(race.conductor),list=ref.r32(manager+0x60);
    constexpr u32 info=0x1b00000,indices=info+0x300,pool=info+0x400,word=0x584580;
    const auto entry=[&](int i){return race.entry(check.ram,i);};
    const auto bikes=db.cars();
    const auto* labels=db.labels("GENERIC_CAR");
    if(!labels)throw FormatError("Missing GENERIC_CAR labels");
    for(const auto& bike:bikes) {
        const auto parts=tt::stock_bike(db,bike.label);
        std::copy(parts.bytes.begin(),parts.bytes.end(),ref.host_ptr(info,parts.bytes.size()));
        check.difference("choice-count",bike.id,0x14,sim::ai::choice_count(db,parts),
                         ref.call(0x40d380,{Arg::ptr(info)}).v0_s32());
    }
    unsigned entries=0,draws=0,training=0,previews=0,preview_bikes=0;
    const auto run=[&](const tt::tour::Event& event,tt::race::GridBike player,u32 seed,bool preview=false) {
        const auto& row=event.data;
        const auto data=db.race_file(row.id);
        if(!data || data->size()>0x4000 || row.grid<1 || row.grid>4 || event.grid.empty())
            throw FormatError("Missing or oversized race pool "+row.label);
        check.step=row.id;
        std::fill_n(ref.host_ptr(info,0x400),0x400,0);
        std::copy(data->begin(),data->end(),ref.host_ptr(pool,data->size()));
        ref.w32(info+0xb0,pool);
        ref.w32(list,row.grid);
        ref.w32(word,seed);
        if(event.challenge() || event.test()) {
            // 114D90, 388088 and 113BF0. Training uses the first
            // ENEMY_CARS ID even for a one-rider time target.
            const auto enemy=ref.call(0x40efa8,{Arg::ptr(info),Arg::integer(0)}).v0.lo;
            if(event.challenge()) {
                ref.w32(info+0x134,0x5d5818);
                ref.call(0x37b028,{Arg::ptr(info+0x138),Arg::integer(enemy),Arg::integer(player.paint),Arg::integer(1)});
                for(int i=0;i<row.grid;++i)
                    ref.call(0x388088,{Arg::ptr(info),Arg::ptr(entry(i))});
                ref.w8(entry(0)+0x1141,0);
            } else {
                const auto code=ref.call(0x40f000,{Arg::ptr(info),Arg::integer(0)}).v0_s32();
                ref.call(0x40be90,{Arg::ptr(entry(0)+0xfd8),Arg::integer(enemy)});
                ref.call(0x40d3d8,{Arg::ptr(entry(0)+0xfd8),Arg::integer(code<0?0:code-1)});
            }
            ++training;
        } else if(preview) {
            ref.w32(info+0x134,0x5cc1d8); // 3398D8, RaceArcadeDemoInformation
            ref.call(0x339a00,{Arg::ptr(info),Arg::ptr(manager)});
            ++previews;
        } else {
            auto equip=tt::stock_bike(db,player.car);
            equip.set_b(0x18,u8(player.paint));
            equip.set_b(0x169,u8(player.plate));
            std::copy(equip.bytes.begin(),equip.bytes.end(),ref.host_ptr(entry(0)+0xfd8,equip.bytes.size()));
            for(int i=1;i<row.grid;++i)ref.w32(indices+4*(i-1),i);
            ref.call(0x3704e8,{Arg::ptr(info),Arg::ptr(manager),Arg::ptr(indices),
                               Arg::integer(row.grid-1),Arg::integer(0)});
            ++draws;
        }
        sim::ai::RaceRandom random(seed,true);
        const auto grid=preview?tt::race::preview_grid(db,event,random)
                               :tt::race::draw_grid(db,event,player,row.grid-1,random);
        check.difference("grid-stream",0,word,random.state(),ref.r32(word));
        for(int i=0;i<row.grid;++i) {
            const auto& slot=grid.at(i);
            const auto address=entry(i)+0xfd8;
            check.difference("grid-bike",i,0,labels->id(slot.car).value_or(u32(-1)),ref.r32(address));
            check.difference("grid-paint",i,0x18,slot.paint,ref.r8(address+0x18));
            check.difference("grid-plate",i,0x169,u8(slot.plate),ref.r8(address+0x169));
            if(preview) {
                check.difference("preview-position",i,0x117c,i?i-1:row.grid-1,ref.r16(entry(i)+0x117c));
                ++preview_bikes;
            } else ++entries;
        }
    };
    for(u32 seed:{0x12345678u,0x88774433u,0x6774231cu,0xe53a4708u,0xfffffffeu,0x20000000u,37u,1u}) {
        for(const auto& bike:bikes)if(auto* arcade=events.arcade(bike.label))
            run(*arcade,{bike.label,0,-1},seed);
        for(const auto& series:events.series)for(const auto& key:series.rounds) {
            const auto& event=events.event(key);
            // Put a pool model in slot zero. Number 80 collides with
            // the first opponent in the initial Tsukuba draw.
            run(event,{event.grid.front().car,0,80},seed);
            run(event,{},seed,true);
        }
        for(const auto& series:events.series)if(!series.championship.empty())
            run(events.event(series.championship),{},seed,true);
    }
    for(const auto& key:events.licenses) {
        const auto& event=events.event(key);
        const auto& first=event.grid.front();
        run(event,{first.car,std::max(0,first.paint)},0x12345678);
    }
    for(const auto& key:events.challenges) {
        const auto& event=events.event(key);
        const auto& first=event.grid.front();
        run(event,{first.car,events.bikes.at(first.car).paints-1},0x12345678);
    }
    std::cout<<"choices="<<bikes.size()<<" draws="<<draws<<" training="<<training
             <<" entries="<<entries<<" differences="<<check.failed.size()
             <<" previews="<<previews<<" preview-bikes="<<preview_bikes<<"\n";
    return check.failed.empty()?0:1;
}

int compare(const char* image,const char* state,unsigned steps,const char* tape,const char* lap,bool preview,
            bool tz250,const char* boundary,const char* view=nullptr,const char* form=nullptr,const char* owned=nullptr,bool qualify=false,bool tuned=false) {
    auto ram=tt::read_snapshot(state);
    auto race=tt::find_race(ram);
    using tt::game::Mode;
    tt::game::RidePlan plan;
    switch(race.table) {
        case 0x5c92a0: break;
        case 0x5d61b8: plan.mode=Mode::Practice;break;
        case tt::Race::free_run:
            // Slot one in this mode is a dormant ghost, outside the live field.
            if(ram[race.conductor+0x20a24]==2)break; // comparison_playback validates and retains the allocation
            if(race.count==2 && ram[race.bike(1)+0x104+0x461]==2)--race.count;
            if(race.count!=1)throw FormatError("Expected a solo Free Run");
            plan.mode=Mode::Free;
            break;
        case 0x5d5ff0: plan.mode=Mode::Battle;plan.standing=true;break;
        case 0x5d6548: plan.mode=Mode::License;break;
        case 0x5d6aa0: plan.mode=Mode::Challenge;break;
        default: throw FormatError("Unsupported race conductor");
    }
    if(race.count>4)throw FormatError("Expected 1 to 4 motorcycles");
    const auto c=race.conductor,manager=rd32(ram,c);
    if(manager>ram.size()-0x100)throw FormatError("Invalid race settings");
    const bool solo_clock=boundary && string(boundary)=="trial-clock";
    const bool timed=solo_clock || (boundary && string(boundary)=="arcade-clock");
    if(solo_clock) {
        if(preview || plan.mode!=Mode::Free)throw FormatError("Expected a US solo session");
        // Stage the time-trial option in a loaded Free Run scene.
        // 10CBB0 reads the clock and 3691FC leaves wear disabled.
        Ee setup;
        tt::load_snapshot(setup,ram);
        setup.w16(setup.r32(0x5857dc)+0x1d7c,30);
        setup.call(0x10aff0,{Arg::ptr(manager)});
        setup.w8(race.entry(ram)+0x1214,1);
        setup.read_bytes(0,ram.data(),ram.size());
        const auto port=rd32(ram,race.bike()+0xc);
        if(port>ram.size()-0x1d0)throw FormatError("Missing player control port");
        std::fill_n(ram.begin()+port+0x150,32,0);
        ram[port+0x153]=6;
    } else if(timed && (!preview || plan.mode!=Mode::Single))throw FormatError("Use an Arcade preview");
    const bool manual_start=boundary && string(boundary)=="manual-start";
    if(manual_start && !preview)throw FormatError("Use a live start from the Challenge or Arcade preview");
    const bool title=boundary && string(boundary)=="title";
    const bool personal_quick=boundary && string(boundary)=="player-quick";
    const bool personal=personal_quick || (boundary && string(boundary)=="player-replay");
    bool career=preview && start_from_preview(ram,race,manager,timed,manual_start);
    std::optional<tt::Form> profile;
    if(form)profile=tt::stage_form(ram,race.entry(ram),form);
    tt::RecordedInput input(ram,race,tape,steps,true);
    TestRider rider(lap);
    const bool scored=boundary && string(boundary)=="demonstration-live";
    const bool school_preview=personal_quick || (boundary && string(boundary)=="demonstration-quick");
    const bool recorded=personal || title || scored || school_preview || (boundary && string(boundary)=="demonstration");
    tt::game::RideLog demonstration;
    if(recorded) {
        if(personal_quick && race.table!=0x5d6548)throw FormatError("Expected a personal School ride");
        if(!personal && title==(race.table==0x5d6548))throw FormatError("Wrong demonstration kind");
        if(tape || form || preview || lap || tz250 || view || owned)
            throw FormatError("Use the demonstration's own settings and controls");
    } else if(input.frame!=rd32(ram,race.bike()+0xc)+0x150)throw FormatError("Use a live race, not playback");
    auto file=gt3r::File::open(image);
    if(!file)throw FormatError("Cannot open TT image");
    auto disc=tt::mount(*file, nullptr, tt::DiscUse::USReference);
    gt3r::Volume volume(disc,0,disc.size(),"TT.VOL");
    auto db=tt::database(volume);
    const auto bikes=db.cars();
    tt::tour::Events events(db,[&](const string& path)->std::optional<Bytes>{
        if(!volume.find(path))return {};
        return tt::require(volume,path);
    });
    std::vector<tt::race::GridBike> drawn;
    if(career) {
        plan.mode=Mode::Championship;
        for(const auto& series:events.series)for(const auto& key:series.rounds) {
            const auto& row=events.event(key).data;
            if(row.id==rd32(ram,manager+0x68) && row.grid==race.count &&
               rd32(row.bytes,0)==rd32(ram,manager+0x78))plan.event=key;
        }
        if(plan.event.empty())throw FormatError("Missing career event");
    } else if(view || owned) {
        plan.mode=Mode::Championship;
        plan.event=view?view:owned;
        const auto& event=events.event(plan.event);
        sim::ai::RaceRandom random(0x12345678,true);
        const tt::race::GridBike player{event.grid.at(0).car,0,4};
        drawn=view?tt::race::preview_grid(db,event,random)
                  :tt::race::draw_grid(db,event,player,event.data.grid-1,random);
        event_scene(ram,race,db,volume,events,plan.event,view?nullptr:&player,qualify,tuned);
        if(tuned)plan.tune=tt::test::supersport();
        if(qualify) {
            plan.mode=Mode::Practice;
            plan.qualifying_pool=plan.event;
            plan.event.clear();
            plan.laps=event.data.laps;
        }
        if(drawn.size()!=race.count || random.state()!=rd32(ram,0x584580))
            throw FormatError("Event field or generator mismatch");
    }
    if(tz250) {
        tz250_grid(ram,race,db,volume,events);
        plan.mode=Mode::Challenge;
    }
    // Install the course-independent 113348 row in a loaded single
    // player scene. Let the original 3058E8, 2F1878 and 2E92B0 choose
    // every start field independently of the native RidePlan.
    const bool photo=boundary && string(boundary)=="photo-ride";
    const int pack=!boundary?0:string(boundary)=="packed-grid"?1:string(boundary)=="tight-grid"?2:0;
    const bool pileup=boundary && string(boundary)=="pileup";
    const bool braking=pileup || (boundary && string(boundary)=="braking-grid");
    const bool minute=boundary && string(boundary)=="timed-race";
    if(braking || minute) {
        if(race.table!=0x5c92a0 || race.count!=4)throw FormatError("Use a four-rider Single scene");
        // Stage the RACE input only. Leave placement and every
        // simulation step to the two independent schedulers.
        const u32 row=rd32(ram,manager+0x70);
        if(row<0x100000 || row>ram.size()-0x9a)throw FormatError("Missing RACE settings");
        Ee original;
        tt::load_snapshot(original,ram);
        if(minute) {
            // End on the leader's first crossing at or after one minute.
            original.w32(manager,0);
            original.w16(row+0x18,1);
        } else {
            const auto distance=pileup?std::array{74,62,66,70}:std::array{46,29,35,41};
            const auto speed=pileup?std::array{244,52,116,180}:std::array{171,12,65,118};
            original.w32(row+0x14,u32(-distance[0]));
            original.w8(row+0x42,u8(speed[0]));
            for(unsigned i=1;i<4;++i) {
                original.w16(row+0x2c+2*i,gt3r::u16(-distance[i]));
                original.w8(row+0x7f+i,u8(speed[i]));
            }
        }
        original.call(0x2f17e8,{Arg::ptr(c),Arg::ptr(manager)});
        original.read_bytes(0,ram.data(),ram.size());
    }
    if(photo) {
        if(race.table!=0x5c92a0 || race.count<1)throw FormatError("Use a US Single scene");
        const auto& row=events.photo_drive;
        if(row.bytes.empty() || row.grid!=1)throw FormatError("Expected photo_drive");
        Ee original;
        tt::load_snapshot(original,ram);
        constexpr u32 settings=0x70000;
        original.write_bytes(settings,row.bytes);
        original.w32(manager,row.laps);
        original.w32(manager+0x68,row.id);
        original.w32(manager+0x70,settings);
        original.w32(original.r32(manager+0x60),row.grid);
        original.w32(c+0x23968,row.grid);
        const auto player=race.entry(ram);
        original.w16(player+0x117c,0);
        // Use the scene's own bike on the selected Garage sheet.
        // 10B128 also replaces the Arcade condition block at +1200.
        const auto garage=original.r32(0x5857dc)+0x2b80+0x7f68;
        const auto active=original.call(0x408b58,{Arg::ptr(garage)}).v0.lo;
        original.write_bytes(active,ByteSpan(ram).subspan(player+0xfd8,0x190));
        original.call(0x10b128,{Arg::ptr(manager)});
        original.call(0x2f17e8,{Arg::ptr(c),Arg::ptr(manager)});
        original.read_bytes(0,ram.data(),ram.size());
        race.count=1;
        plan.mode=Mode::Free;
        plan.photo=true;
    }
    if(boundary && string(boundary)=="form-balance")return tt::check_form_balance(ram);
    if(boundary && string(boundary)=="rider-editor")return tt::check_rider_editor(ram,volume,db);
    if(boundary && string(boundary)=="sound-output")return tt::check_sound_output(ram,race,volume);
    if(boundary && string(boundary)=="sound-pool")return tt::check_sound_pool(ram,race,volume);
    if(boundary && string(boundary)=="sound-scene")return tt::check_sound_scene(ram,race,volume);
    if(boundary && string(boundary)=="ambience")return tt::check_course_audio(ram,race,volume,db);
    if(boundary && (string(boundary)=="license-signs" || string(boundary)=="license-controls" ||
                    string(boundary)=="race-music" || string(boundary)=="race-level" ||
                    string(boundary)=="event-grid" || string(boundary)=="garage-tuning" || string(boundary)=="free-race" ||
                    string(boundary)=="challenge-board" || string(boundary)=="series-grid" || string(boundary)=="series-save" || string(boundary)=="movie-sound" ||
                    string(boundary)=="camera-motion" || string(boundary)=="ghost-display" || string(boundary)=="bike-joints" ||
                    string(boundary)=="bike-detail" || string(boundary)=="bike-wheels" || string(boundary)=="wheel-turn" ||
                    string(boundary)=="replay-effects" ||
                    string(boundary)=="camera-start" || string(boundary)=="fall-camera" || string(boundary)=="title-playback" || string(boundary)=="calendar" || string(boundary)=="menu-garage" ||
                    string(boundary)=="menu-arcade" || string(boundary)=="menu-catalog" || string(boundary)=="menu-draws" || string(boundary)=="menu-units" || string(boundary)=="menu-graphs" || string(boundary)=="menu-motion" || string(boundary)=="test-result" || string(boundary)=="replay-exit" || string(boundary)=="race-status" || string(boundary)=="race-panels" ||
                    string(boundary)=="page-help" || string(boundary)=="instruments" || string(boundary)=="split-times" || string(boundary)=="trial-line")) {
        Ee ref;
        tt::load_snapshot(ref,ram);
        Check check{ref,race,ram};
        if(string(boundary)=="license-controls")return license_entries(check);
        if(string(boundary)=="license-signs")return license_signs(check,volume);
        if(string(boundary)=="race-level")return race_level(check,volume);
        if(string(boundary)=="race-music")return race_music(check,volume);
        if(string(boundary)=="garage-tuning")return garage_tuning(check,db,events);
        if(string(boundary)=="free-race")return free_race(check,db,events);
        if(string(boundary)=="event-grid")return event_grids(check,db,events);
        if(string(boundary)=="challenge-board")return challenge_board(check);
        if(string(boundary)=="series-grid")return series_grid(check,events);
        if(string(boundary)=="series-save")return series_save(check,db,events);
        if(string(boundary)=="movie-sound")return movie_sound(check);
        if(string(boundary)=="camera-motion")return camera_motion(check);
        if(string(boundary)=="ghost-display")return ghost_display(check);
        if(string(boundary)=="bike-joints")return bike_joints(check,volume,db);
        if(string(boundary)=="bike-wheels")return bike_wheels(check,volume,db);
        if(string(boundary)=="wheel-turn")return wheel_turn(check,volume,db);
        if(string(boundary)=="bike-detail")return bike_detail(check,volume,db);
        if(string(boundary)=="replay-effects")return replay_effects(check,volume,db);
        if(string(boundary)=="fall-camera" || string(boundary)=="camera-start")
            return director_checks(check,volume,db,string(boundary)=="camera-start");
        if(string(boundary)=="title-playback")return title_playback(check,volume,events);
        if(string(boundary)=="calendar")return menu_calendar(check,volume);
        if(string(boundary)=="menu-units")return menu_units(check,volume);
        if(string(boundary)=="menu-garage")return menu_garage(check,volume);
        if(string(boundary)=="menu-catalog")return menu_catalog(check,volume);
        if(string(boundary)=="menu-arcade")return menu_arcade(check,volume);
        if(string(boundary)=="menu-draws")return menu_draws(check,volume);
        if(string(boundary)=="menu-graphs")return menu_graphs(check,volume);
        if(string(boundary)=="menu-motion")return menu_motion(check);
        if(string(boundary)=="test-result")return test_board(check);
        if(string(boundary)=="race-status")return race_status(check);
        if(string(boundary)=="trial-line")return trial_line(check);
        if(string(boundary)=="page-help")return page_help(check,volume);
        if(string(boundary)=="instruments")return instrument_checks(check,volume,db);
        if(string(boundary)=="split-times")return split_times(check);
        return string(boundary)=="replay-exit"?replay_exit(check):race_panels(check);
    }
    if(!recorded && ram[c+0x20a24])throw FormatError("Expected a live race");
    const int setup_case=!boundary?-1:string(boundary)=="battle-grid"?0:
        string(boundary)=="battle-ahead"?1:string(boundary)=="battle-behind"?2:-1;
    const bool controls=setup_case>=0;
    const bool tread_run=boundary && string(boundary)=="battle-drive";
    if(tread_run) {
        if(!plan.split() || race.count!=2)throw FormatError("Expected a Battle grid");
        wr32(ram,manager+0x14,1);
    }
    if(recorded) {
        // Native side starts from the portable file. Only the original
        // side below may use the game's in-memory bike and input records.
        demonstration=tt::comparison_playback(ram,race,db,events,
            personal?tt::PlaybackSource::Personal:tt::PlaybackSource::Demonstration);
        if(steps>demonstration.steps.size()+demonstration.countdown.size())
            throw FormatError("Past the final recorded frame");
        race=race.recording_field(ram);
        plan=demonstration.plan;
        career=plan.mode==Mode::Championship;
    } else {
        plan.laps=int(rd32(ram,manager));
        if(plan.split()) {
            plan.handicap=int32_t(rd32(ram,manager+0x18));
            plan.boost=int(rd32(ram,manager+0x1c));
            plan.tire_damage=int(rd32(ram,manager+0x14));
        }
        if(controls)ttcheck::battle_setup(ram,race,plan,setup_case);
        if(plan.mode==Mode::Single) {
            plan.arcade_penalty=int(rd32(ram,manager+4));
            plan.tire_damage=int(rd32(ram,manager+8));
        }
        plan.track.clear();
        for(const auto& course:db.courses())if(course.id==rd32(ram,manager+0x78))plan.track=course.label;
        if(plan.track.empty())throw FormatError("Course missing from COURSE");
        for(unsigned i=0;i<race.count;++i) {
            const auto entry=race.entry(ram,i);
            const u32 id=rd32(ram,entry+0xfd8);
            const auto it=std::find_if(bikes.begin(),bikes.end(),[&](const auto& b){return b.id==id;});
            if(it==bikes.end())throw FormatError("Bike missing from CAR");
            if(career) {
                if(i)plan.paints.at(i-1)=ram[entry+0xff0];
                else plan.paint=ram[entry+0xff0];
                plan.plates.at(i)=int8_t(ram[entry+0x1141]);
                plan.places.push_back(rd16(ram,entry+0x117c));
            } else if(view || owned) {
                const auto& picked=drawn.at(i);
                if(!i)plan.paint=picked.paint;
                else plan.paints.at(i-1)=picked.paint;
                plan.plates.at(i)=picked.plate;
                if(it->label!=picked.car || ram[entry+0xff0]!=picked.paint || ram[entry+0x1141]!=u8(picked.plate) ||
                   rd16(ram,entry+0x117c)!=(i?i-1:race.count-1))throw FormatError("Event grid mismatch");
            }
            if(!i) {
                plan.model=it->model;
                if(plan.mode==Mode::License || plan.mode==Mode::Challenge) {
                    for(const auto& key:plan.mode==Mode::License?events.licenses:events.challenges) {
                        const auto& e=events.event(key);
                        if(e.data.course!=plan.track || e.grid.empty() || e.grid.front().car!=it->label)continue;
                        if(!plan.event.empty())throw FormatError("Ambiguous event for course and bike");
                        plan.event=key;
                    }
                    if(plan.event.empty())throw FormatError("Missing test or challenge event");
                }
            } else {
                plan.grid.push_back(it->model);
                if(plan.split())plan.second=it->model;
            }
            if(plan.mode==Mode::Single)plan.places.push_back(rd16(ram,entry+0x117c));
        }
    }
    const auto data=tt::require(volume,"crs/"+plan.track);
    const auto course_file=course::CourseFile::parse(data);
    const auto section=course_file.section(data,course::kSlotRunway);
    const auto road=course::Runway::parse(section);
    if(plan.mode==Mode::Free && !photo && (solo_clock || rd32(ram,manager+0x68)==events.time_trial.id))
        plan.mode=Mode::TimeTrial;
    const bool wheels=boundary && string(boundary)=="steering-options";
    if(wheels) {
        if(!plan.split() || race.count!=2)throw FormatError("Expected a Battle grid");
        for(unsigned i=0;i<2;++i) {
            const auto entry=race.entry(ram,i);
            ram[entry+0x1171]=u8(i+1);
            ram[entry+0x1174]=u8(!i);
        }
    }
    if(manual_start) {
        menu::GameState user;
        user.options["professional_control_1p"]=plan.mode==Mode::Single?"PRO":"SEMIPRO";
        user.options["steering_assist_1p"]="SIMULATION";
        user.options["active_steering_1p"]=1;
        plan.manual=true;
        tt::game::rider_options(plan,user);
    } else if(!recorded && !view && !controls) {
        for(unsigned i=0;i<(plan.split()?2u:1u);++i) {
            plan.steering_type[i]=ram[race.entry(ram,i)+0x1171];
            if(ram[race.entry(ram,i)+0x1174])plan.active_steering|=1u<<i;
        }
        plan.strict_judgment=ram[race.entry(ram)+0x117e]!=0;
    }
    if(!recorded && plan.mode==Mode::License)plan.signs=ram[race.entry(ram)+0x1178];
    auto rules=plan.rules(events);
    rules.playback=recorded && !scored;
    rules.school_preview=school_preview;
    if(braking || minute)rules.competition(ByteSpan(ram).subspan(rd32(ram,manager+0x70),0x9a));
    const auto objects=gt4r::race::Gadgets::parse(course_file.section(data,47),section,rules.section);
    rules.places=plan.places;
    tt::race::Session native(road,section,tt::require(volume,"crs/"+plan.track+".ad"),rules);
    native.obstacles(objects);
    std::vector<tt::race::RiderSetup> mounts;
    for(unsigned i=0;i<race.count;++i) {
        const auto& model=plan.entry_model(i);
        const auto& bike=*std::find_if(bikes.begin(),bikes.end(),[&](const auto& b){return b.model==model;});
        auto& slot=native.field.bikes.emplace_back();
        const auto car=tt::require(volume,"car/open/"+model);
        const auto eq=plan.equipment(db,events,bike.label,i,view!=nullptr);
        const auto spec=rules.race_spec(tt::bike_spec(db,eq));
        slot.equip(spec,car);
        const auto entry=ByteSpan(ram).subspan(race.entry(ram,i),0x4844);
        if(tuned && !i)for(unsigned off=0;off<eq.bytes.size();++off) {
            // 40AC98 leaves the unused ratios in the twelve-word array as scratch.
            if(off>=sim::Equipment::GearRatios+2*(spec.gears()+1) && off<sim::Equipment::FinalDrive)continue;
            if(eq.b(off)!=entry[0xfd8+off])
                throw FormatError("Supersport sheet byte "+std::to_string(off)+" native "+
                                  std::to_string(eq.b(off))+" original "+std::to_string(entry[0xfd8+off]));
        }
        const auto* gear=recorded?(i?&plan.rider_gear[i-1].value():&plan.gear):nullptr;
        slot.start.form=gear?gear->form:profile && !i?*profile:tt::riding_form(entry);
        const int height=gear?gear->height:std::clamp(int(entry[0x11f0]),160,190); // 36A72C
        mounts.push_back({tt::BikeRig::from_car(car),tt::RiderDimensions(height).skeleton(),height});
        if(controls || (recorded && i<unsigned(rules.players)) || (manual_start && !i))plan.controls(slot.start,i);
        else if(!view && i<unsigned(rules.players)) {
            slot.start.manual=entry[0x1170]!=0;
            slot.start.separate=entry[0x1176]==1;
            slot.start.auto_tuck=entry[0x1176]==0;
        }
    }
    GhostCheck ghost;
    if((lap || demonstration.replay_ghost) && native.field.ghost_slot) {
        ghost.shadow=std::make_unique<tt::race::Session>(road,section,tt::require(volume,"crs/"+plan.track+".ad"),rules);
        ghost.shadow->field.bikes=native.field.bikes;
        ghost.shadow->obstacles(objects);
        ghost.shadow->seats(mounts,tt::fall::recovery_clip(tt::require(volume,"pit/getupTEST")));
        ghost.shadow->begin();
        if(demonstration.replay_ghost) {
            ghost.playback=std::make_unique<tt::game::GhostLap>(*ghost.shadow,demonstration);
            ++ghost.starts;
        }
    }
    native.seats(std::move(mounts),tt::fall::recovery_clip(tt::require(volume,"pit/getupTEST")));
    if(pack) {
        if(race.count!=4 || race.table!=0x5c92a0)throw FormatError("Use a four-rider Single scene");
        // 2F19C8 and apply_drivers_file each read the spacing from
        // byte +25 of the first set. Do not move any live body.
        const auto set=rd32(ram,rd32(ram,c+0x20a20)+0xa8);
        if(set<0x100000 || set+0x25>=ram.size())throw FormatError("Missing course driver set");
        ram[set+0x25]=u8(pack);
        native.rules.interval=float(pack);
    }
    if(recorded && !scored)demonstration.begin_playback(native);
    else native.begin(view!=nullptr);
    if(!recorded)native.field.seed=rd32(ram,0x773e60);
    tt::FloatSites samples;
    Ee ref;
    tt::load_snapshot(ref,ram);
    samples.attach(ref);
    tt::enable_rider_rotations(ref);
    // Timer reads and the database lock's GetThreadId in a single EE.
    for(auto fn:{0x504a80,0x4fa710})ref.hle(fn,[](Ee& e){e.set_v0(0);});
    // 30EEE0 converts the slide and sound tables at race setup. Run it
    // here so the reference does not inherit a previous FPU model.
    ref.call(0x30eee0,{});
    unsigned hold=rd32(ram,manager+0xb8)*60;
    if(hold>600)throw FormatError("Invalid countdown");
    ref.w32(manager+0xb0,0); // already armed by the staged grid
    ref.w32(manager+0xbc,hold);
    const string trial=boundary?boundary:"";
    const bool school=trial=="test-n1";
    const bool penalty=trial=="speed-penalty";
    if(penalty && (!preview || plan.mode!=Mode::Single || plan.arcade_penalty!=1))
        throw FormatError("Expected a speed-limited Arcade preview");
    unsigned penalized=0,released=0;
    const bool runout=school || trial=="test-foul" || trial=="test-line-miss" || trial=="test-lead-win";
    if(school) {
        // Deliberately stage the 372DA4 solo slot, not the demonstration
        // grid index from an arbitrary point in the saved license visit.
        if(plan.mode!=Mode::License || plan.event!="uslt10001" || race.count!=1 || hold!=480)
            throw FormatError("Expected the US N-1 countdown");
        ref.w16(race.entry(ram)+0x117c,0);
    } else if(runout && plan.mode!=Mode::Challenge)throw FormatError("Expected a Challenge");
    else if(plan.mode==Mode::License && race.count==1 && rd16(ram,race.entry(ram)+0x117c)!=0) {
        // 372D68 sets zero. 10B6D0 may subsequently overwrite it from
        // the demonstration settings. 34AE70 trusts this index. Never
        // let an invalid capture address an unrelated grid record.
        throw FormatError("Invalid solo License grid number at entry +117C");
    }
    // 33AD94 dispatches slot 28. License and Challenge run their
    // own setup after the shared 2F1878 reset (result, signs, C+20A35).
    const auto initializer=ref.r32(race.table+28*8+4);
    if(initializer!=0x2f1878 && initializer!=0x3a34d8 && initializer!=0x3a46b8)
        throw FormatError("Unknown race initializer");
    // 114738 runs the same recording behind Quick with M+DC
    // set. A foreground demonstration and a scored ride clear it.
    if(recorded) {
        ref.w32(manager+0xdc,school_preview);
        // A mid-replay draw is not the initial generator state. Use
        // the same deterministic start as a fresh native playback.
        ref.w32(0x773e60,1);
    }
    ref.call(initializer,{Arg::ptr(c),Arg::integer(scored?0:view?4:ram[c+0x20a24])},50000000);
    // RaceInput keeps the held frame at A+18 and the camera request
    // at D+150. Rewind via TT's recorder, then let 3EB278 advance it.
    if(scored) {
        // Let 3EB278 consume the packet from the live port instead
        // of the replay cursor. TT then owns scoring at 3A527C.
        const auto port=ref.r32(race.bike()+0xc);
        ref.w32(port+0x1c8,0);
        input.frame=port+0x150;
    } else if(recorded) {
        for(unsigned slot=0;slot<unsigned(rules.players);++slot)
            ref.call(0x2e7be0,{Arg::ptr(race.controller(ram,true,slot)+0xdc)});
    }
    Check check{ref,race,ram};
    if(trial=="dive-roadside")return roadside(check,native);
    if(trial=="leaves")return leaf_particles(check,volume);
    if(trial=="wheel-effects")return wheel_particles(check,native,course_file.section(data,course::kSlotEnv));
    if(trial=="sparks")return spark_contacts(check,native,volume,plan);
    if(trial=="race-sound")return race_sound(check,native,volume);
    if(trial=="start-pace")return start_pace(check,native);
    if(trial=="port-output")return port_output(check,native);
    if(trial=="battle-wear")return battle_wear(check,native);
    if(trial=="arcade-options") {
        if(plan.mode!=Mode::Single)throw FormatError("Expected Arcade Single");
        return arcade_options(check,native);
    }
    // 2F1118 clears the collision array. 33AB34..B4 binds the already
    // loaded scene model for each entry after the reset. The dormant
    // Free Run ghost is a scene entry too. Without its hull, 42A420
    // skips the angular conversion on the first step of its lap.
    auto scene_entries=race;
    if((race.table==tt::Race::free_run || race.table==0x5d6548) && ref.r32(c+0x23968)==2)
        scene_entries.count=2;
    const bool tandem=ref.call(0x40f430,{Arg::ptr(ref.r32(manager+0x70))}).v0.lo!=0;
    for(unsigned i=0;i<scene_entries.count;++i) {
        const u32 model=ref.r32(scene_entries.entry(ram,i)+0x4840);
        if(!model)throw FormatError("Missing attached bike model");
        // 33AAAC..33AB00 -> 36A428 binds both seats for the second
        // Fuji slalom. Reapply the settings lost on conductor reset.
        const u32 j=race.bike(i)+0xa10,pair=model+0x620;
        ref.w32(j+0x3b00,tandem?2:1);
        ref.w32(model+0x3554,tandem);
        ref.call(0x343d08,{Arg::ptr(model),Arg::integer(0)});
        ref.call(0x343d40,{Arg::ptr(model),Arg::integer(plan.split() || tandem)});
        // Rerun the height fit and forced placement, without importing any
        // previous pose or spring state into the native field.
        const int height=std::clamp(int(ram[scene_entries.entry(ram,i)+0x11f0]),160,190);
        constexpr u32 skin=0x80000;
        ref.w32(skin+0x988,1);
        for(u32 a:{pair,pair+0x6a0u})ref.call(0x3cc950,
            {Arg::ptr(skin),Arg::ptr(a),Arg::integer(0),Arg::integer(height)},5000000);
        ref.w32(pair+0xd40,0);
        if(tandem) {
            const u32 rear=model+0x1db0;
            for(u32 a:{rear,rear+0x6a0u})ref.call(0x3cc950,
                {Arg::ptr(skin),Arg::ptr(a),Arg::integer(0),Arg::integer(175)},5000000);
            ref.w32(rear+0xd40,0);
        }
        ref.call(0x345630,{Arg::ptr(model),Arg::integer(0)},5000000);
        const auto points=ref.call(0x3445d0,{Arg::ptr(model)}).v0.lo;
        ref.w32(c+0x236a0+0x60*i,u32(points));
    }
    // RacePS2Base::vf38 (2CE674 and 2CE6B4..30). Rebuild the
    // object list even for a state taken before the scene binds it.
    // Keep the course, body storage and kinds from this reference.
    const auto scene=ref.r32(manager+0x84),course=ref.r32(manager+0x80);
    const auto object_list=scene+0x3680;
    if(!objects.placements.empty()) {
        if(scene>ram.size()-0x36a0 || course>ram.size()-0xc0 ||
           ref.r32(scene+0x70)!=c || ref.r32(scene+0x6c)!=manager ||
           ref.r32(object_list+4)>1024 || ref.r32(object_list+4)<objects.placements.size())
            throw FormatError("Invalid course object manager");
        const auto file=ref.r32(course+4);
        ref.w32(course+0xc,object_list);
        ref.w32(0x584940,ref.r32(file+0x80));
        ref.w32(0x58493c,ref.r32(file+0x9c));
        ref.w32(0x61b710,course);
        ref.w32(0x61b700,c+0x218d0);
        ref.w32(0x61b704,ref.r32(file+0xbc));
        ref.call(0x2e0928,{Arg::ptr(object_list)});
        ref.call(0x34b7e0,{Arg::ptr(course)},50000000);
        size_t count=0;
        for(auto p=ref.r32(object_list+8);p && count<=objects.placements.size();p=ref.r32(p))++count;
        if(count!=objects.placements.size())throw FormatError("Mismatched course object count");
    }
    if(trial=="course-objects")return ttcheck::object_impacts(check,native,objects,object_list,course);
    unsigned object_hits=0,wall_hits=0,wall_falls=0;
    // This is the return from the seated torso's 2E5740. A successful
    // call writes F+69D/F+69E and J+1D34, all checked every step below.
    ref.add_probe(0x3bbc6c,[&](Ee& e) {
        ++wall_hits;
        if(e.g32(2))++wall_falls;
    });
    std::array<unsigned,4> wearing{};
    unsigned manual_changes=0;
    bool staged=recorded || manual_start || controls || tread_run || wheels || pack || braking || minute || photo || school || timed || trial=="test-foul";
    auto& timer=native.timer;
    unsigned warning=0,timeout=0,closed=0;
    if(timed) {
        timer.arm(30);
        isolate_arcade_clock(ref,scene);
        ref.w32(manager+0xd4,0xbf800000);
        ref.call(0x375b68,{Arg::ptr(manager)});
    }
    const bool battle=boundary && plan.split() && !recorded && !wheels && !tread_run && !controls;
    const bool finish=battle || trial=="single-finish" || trial=="single-records";
    ResultBoundary edge{finish?boundary:""};
    tt::game::RideLog log;
    log.plan=plan;
    if(finish)ref.hle(0x43be20,[](Ee& e){e.set_v0(0);});
    unsigned preview_end=0;
    unsigned player_goals=0,failed_tests=0;
    if(view || runout || timed || recorded)ref.add_probe(0x36c908,[&](Ee& e) {
        if(e.a(0)!=manager+0xf4)return;
        if(view && e.a(1)==1)++preview_end;
        if(timed) {
            if(e.a(1)==9)++warning;
            if(e.a(1)==7)++timeout;
            if(e.a(1)==1)++closed;
        }
        if((runout || recorded) && !e.a(2)) {
            if(e.a(1)==5)++player_goals;
            if(e.a(1)==10)++failed_tests;
        }
    });
    std::optional<ttcheck::ObjectCheck> course_objects;
    if(!objects.placements.empty()) {
        course_objects.emplace(check,object_list);
        course_objects->compare(native.bodies);
    }
    std::optional<BoardCheck> board;
    if(preview && tape && native.rules.challenge && race.count>1)board.emplace(check);
    std::optional<StatusCheck> status;
    if(penalty || (timed && !solo_clock))status.emplace(check);
    check.compare(native);
    if(owned || career || native.rules.trial) {
        const auto& rules=native.rules;
        // 3058E8 copies six class tables. Only the last table can
        // change again in the controller's slot 27 startup callback.
        check.bytes("class percentages",0,c+0x238e4,ByteSpan(rules.driver.bytes).subspan(4,20));
        for(unsigned k=0;k<4;++k)
            check.difference("automatic grip",k,0x238f8+k,u8(rules.grip(k)),ref.r8(c+0x238f8+k));
        const auto mode=ref.call(ref.r32(race.table+41*8+4),{Arg::ptr(c)}).v0.lo;
        check.difference("pace mode",0,0x23902,rules.pace_mode,mode);
        // 30FA20 skips two words in the unused second curve and two
        // padding bytes. Check every written byte of the live curve.
        for(unsigned pos=0;pos<0x6a;++pos)
            if((pos<0x40 || pos>=0x44) && (pos<0x60 || pos>=0x64))
                check.difference("wear curve",0,pos,rules.wear.bytes[pos],ref.r8(c+4+pos));
        const auto limits=native.field.penalties;
        check.difference("bike threshold",0,0x23928,limits.pair_threshold,ref.r8(c+0x23928));
        check.difference("wall threshold",0,0x23929,limits.wall_threshold,ref.r8(c+0x23929));
        check.difference("penalty length",0,0x2392a,limits.seconds,ref.r8(c+0x2392a));
    }
    // 2E9558 -> 2F2070 -> 425DE0. Observe the order of callbacks
    // independently of the post-contact body, rider and judge records.
    unsigned pair_hits=0,participants=0,peak=0,first_hit=0,contact_ticks=0;
    std::vector<std::array<u32,4>> collisions;
    std::vector<ttcheck::ObjectCheck::Report> object_calls;
    unsigned first_object=0;
    ref.add_probe(0x2f4cf0,[&](Ee& e){
        if(e.a(1)==2)object_calls.push_back(ttcheck::ObjectCheck::report(e));
        if(e.a(1)>1 || e.a(0)<race.bike() || e.a(0)>=race.bike(race.count))return;
        collisions.push_back({u32(e.a(0)),u32(e.a(1)),u32(e.a(2)),e.fpr[12]});
    });
    // 10E72C records the finish before 10E758 reads accumulated
    // mileage. Keep the conductor moving through the caller's result
    // interval, even after the replay recorder has stopped.
    const bool career_log=career && tape;
    unsigned at_finish=0;
    while(check.step<steps && !closed && (view?!native.preview_closed():!native.done || finish || runout || career_log || recorded) &&
          !check.failed.count("bike")) {
        ++check.step;
        if(finish)edge.poll(check,native,hold);
        else if(penalty) {
            // Stage a front hit at 2F4CF0 on the first rider tick,
            // then again partway through. The second must not restart it.
            auto& state=native.field.bikes[0].state;
            if((!penalized && !state.bytes[0x487] && native.entries[0].on_clock) ||
               (penalized && check.step==penalized+300)) {
                ref.call(0x2f4cf0,{Arg::ptr(race.bike()),Arg::integer(1),Arg::integer(1),Arg::flt(.6f)});
                native.field.report_contact(0,1,1,tt::motion::F(.6f));
                if(!penalized)penalized=check.step;
                const auto left=u32(state.read().half(0x62a));
                check.difference("speed penalty",0,0x62a,left,ref.r16(race.bike()+0x104+0x62a));
                if(left!=600-(check.step-penalized))throw FormatError("Unexpected penalty duration");
                staged=true;
            }
        } else if(boundary && !staged && native.entries[0].on_clock && native.entries[0].station>1.f) {
            challenge_boundary(check,native,runout?trial.substr(5):trial);
            staged=true;
        }
        const auto gear=native.field.bikes[0].state.bytes[0x540];
        // Write a controller frame as the game's pad buffer, all 32 bytes or the first 16.
        const auto write_pad=[&](const tt::motion::PadFrame& pad,u32 at,size_t size) {
            std::array<u8,32> packet{};
            pad.to_bytes(packet.data());
            ref.write_bytes(at,ByteSpan(packet).first(size));
        };
        if(manual_start) {
            tt::motion::PadFrame pad{};
            pad.flags=7;pad.kind=3;pad.count=6;
            const auto t=check.step;
            if(plan.mode==Mode::Challenge) {
                // The FTR reaches this corner in a high gear. Brake,
                // request a downshift after handover and then pull away.
                if(t<185)pad.brake=3000;
                else if(t<270)pad.throttle=3040;
                if(t==100 || t==148)pad.shift=-1;
                if(t==218 || t==266)pad.shift=1;
            } else {
                if(t<660)pad.throttle=4096;
                else pad.brake=2150;
                if(t==260 || t==360 || t==540)pad.shift=1;
                if(t==705 || t==802)pad.shift=-1;
            }
            write_pad(pad,input.frame,32);
        } else if(controls)ttcheck::battle_pads(check);
        else if(tread_run) {
            // Identical controller requests for the two implementations.
            // Launch on separate lines and brake at different times.
            for(unsigned i=0;i<2;++i) {
                tt::motion::PadFrame pad{};
                pad.flags=7;pad.kind=3;pad.count=6;
                const auto t=(check.step+i*110)%600;
                if(t<442)pad.throttle=i?3100:4096;
                else pad.brake=i?4096:3050;
                pad.steer=t<230?0:t<330?(i?-950:750):(i?400:-570);
                write_pad(pad,ref.r32(race.bike(i)+12)+0x150,32);
            }
        } else if(wheels) {
            for(unsigned i=0;i<2;++i) {
                gt4r::input::GamePort port;
                port.wheel=u8(2+i);
                port.axis[24]=s16(((check.step*47+i*173)&2047)-1024);
                port.axis[25]=s16(check.step<500?170:0);
                port.axis[26]=s16(check.step<500?0:210);
                const auto pad=tt::input::read_pad(port,{},0).frame;
                write_pad(pad,ref.r32(race.bike(i)+12)+0x150,32);
            }
        } else if(penalty) {
            tt::motion::PadFrame pad{};
            pad.flags=7;pad.kind=3;pad.count=6;pad.throttle=4096;
            write_pad(pad,input.frame,16);
        } else if(runout && (school || native.done)) {
            tt::motion::PadFrame pad{};
            if(!native.done) {
                pad.flags=7;pad.kind=3;pad.count=6;
                if(check.step<=1900)pad.throttle=4096;
                else pad.brake=4096;
            }
            write_pad(pad,input.frame,16);
        } else if(lap) {
            write_pad(rider.poll(native,check.step),input.frame,16);
        } else if(!recorded && !battle && !view)input.supply(ref,check.step);
        std::array<tt::motion::PadFrame,2> pads{};
        std::array<std::array<u8,32>,2> recorded_pad{};
        if(recorded) {
            const size_t tick=check.step-1;
            const auto n=demonstration.countdown.size();
            const auto& step=tick<n?demonstration.countdown.at(tick):demonstration.steps.at(tick-n);
            for(unsigned slot=0;slot<unsigned(rules.players);++slot)
                step.ports[slot].to_bytes(recorded_pad[slot].data());
            if(scored)ref.write_bytes(input.frame,recorded_pad[0]);
        } else pads[0]=tt::motion::PadFrame::from_bytes(ref.host_ptr(input.frame,32));
        if(!recorded && plan.split())pads[1]=tt::motion::PadFrame::from_bytes(ref.host_ptr(ref.r32(race.bike(1)+12)+0x150,32));
        // Exercise the caller's decrement. Writing our countdown here
        // masked a one-tick start error in both the port and the check.
        if(hold) {
            ref.call(0x375cb8,{Arg::ptr(manager)});
            --hold;
            check.difference("countdown",0,0xbc,hold,ref.r32(manager+0xbc));
        }
        if(recorded) {
            const bool running=native.entries.front().on_clock;
            if(!(hold?demonstration.play_hold(native):demonstration.play(native)))
                throw FormatError("Demonstration stopped early at "+std::to_string(check.step));
            if(ghost.playback) {
                demonstration.observe_lap(native,running);
                ghost.playback->step(native,!running && native.entries.front().on_clock,&demonstration);
            }
        } else if(hold && runout)log.hold(native,{pads},hold);
        else if(hold)native.hold(pads,hold);
        else if(ghost.shadow)ghost.tick(native,log,{pads});
        else if(finish || runout || career_log)log.record(native,{pads});
        else native.tick(pads);
        collisions.clear();
        const auto before_warning=warning,before_timeout=timeout;
        if(timed)ref.call(0x33c050,{Arg::ptr(scene),Arg::fbits(0x3c888888)});
        ref.call(0x2f2140,{Arg::ptr(c),Arg::integer(0)},50000000);
        if(recorded) {
            check.bytes("held input",0,input.frame,recorded_pad[0]);
            if(plan.split())check.bytes("held input",1,race.controller(ram,true,1)+0xf4,recorded_pad[1]);
        }
        if(timed) {
            check.difference("Arcade clock",0,0xc8,timer.remaining.bits,ref.r32(manager+0xc8));
            check.difference("time limit",0,9,timer.warning(),warning);
            check.difference("time exit",0,7,timer.expired(),timeout);
            check.difference("time close",0,1,timer.fade.done(),closed);
            if(warning!=before_warning)std::cout<<"limit="<<check.step<<" ";
            if(timer.ticks()==179)std::cout<<"driver="<<unsigned(ref.r8(race.bike()+0x104+0x486))
                                         <<" takeover="<<check.step<<" ";
            if(timeout!=before_timeout) {
                std::cout<<"timeout="<<check.step<<" ";
                ref.call(0x33d1c8,{Arg::ptr(scene),Arg::integer(2),Arg::flt(.5f),Arg::flt(.5f)});
            }
            check.difference("time fade",0,0xd4,timer.fade.remaining.bits,ref.r32(manager+0xd4));
            if(closed)std::cout<<"closed="<<check.step<<" ";
        }
        if(penalized && !released && !native.field.bikes.front().state.read().half(0x62a))released=check.step;
        const auto& hits=native.field.hits;
        check.difference("contact count",0,0,u32(hits.size()),u32(collisions.size()));
        unsigned involved=0;
        for(size_t k=0;k<std::min(hits.size(),collisions.size());++k) {
            const auto& hit=hits[k];
            const auto& call=collisions[k];
            check.difference("contact bike",hit.car,k,race.bike(hit.car),call[0]);
            check.difference("contact kind",hit.car,k,hit.kind,call[1]);
            check.difference("contact part",hit.car,k,hit.part,call[2]);
            check.difference("contact strength",hit.car,k,hit.strength.bits,call[3]);
            if(hit.kind==1) {
                ++pair_hits;
                involved|=1u<<hit.car;
            }
        }
        if(involved) {
            if(!first_hit)first_hit=check.step;
            ++contact_ticks;
            participants|=involved;
            peak=std::max(peak,unsigned(std::popcount(involved)));
        }
        // 2CEEA0 follows the conductor and precedes the next judge.
        if(!objects.placements.empty()) {
            object_calls.clear();
            ref.call(0x2e0b98,{Arg::ptr(object_list),Arg::fbits(0x3c888888)},50000000);
            course_objects->compare(native.bodies,object_calls);
            if(!object_calls.empty() && !first_object)first_object=check.step;
            object_hits+=object_calls.size();
        }
        if(view) {
            check.difference("preview-tail",0,0x20a44,native.preview_remaining(),ref.r16(c+0x20a44));
            check.difference("preview-end",0,0xf4,native.preview_closed(),preview_end);
        }
        if(runout || (recorded && plan.mode==Mode::License)) {
            const auto code=native.entries.front().test_code;
            check.difference("test finish message",0,5,!school_preview && native.done &&
                tt::race::test_finish_event(native.rules.challenge,recorded && !scored,code),player_goals);
            check.difference("test miss message",0,10,!school_preview && native.done && code<=0,failed_tests);
        }
        if(finish)edge.result(check,native,manager,scene);
        if(career_log && native.result_step==check.step) {
            at_finish=plan.distance(native).aspec;
            const auto total=ref.call(0x3035f8,{Arg::ptr(race.bike()),Arg::integer(0)}).f0;
            check.difference("finish trip",0,0x5ec,at_finish,u32(gt3r::ee::to_int(gt3r::ee::F::raw(total))));
        }
        if(form) {
            const auto s=native.field.bikes.front().state.read();
            const auto& rider=native.pose(0).riding;
            check.difference("lateral shift",0,0x148,rider.history.shift.lateral.bits,ref.r32(race.bike()+0xa10+0x148));
            // Raw EE words for comparisons across forms on the same tape.
            std::cout<<"form,"<<check.step;
            for(u32 offset:{0x58c,0x60,0x55c,0x59c,0xf4})std::cout<<','<<s.word(offset);
            std::cout<<','<<rider.history.shift.lateral.bits<<','<<rider.pose.at(0x80).bits;
            for(const auto& foot:rider.history.feet)std::cout<<','<<foot.phase;
            std::cout<<'\n';
        }
        if(manual_start)manual_changes+=native.field.bikes[0].state.bytes[0x540]!=gear;
        if(board)board->compare(native.entries.front().board);
        if(status)status->compare(native.entries.front().status,!ref.r32(manager+0xc4) ||
                                  gt3r::ee::to_int(gt3r::ee::F::raw(ref.r32(manager+0xc8)))>=60);
        if(ghost.shadow)ghost.compare(check,native);
        check.compare(native);
        if(tread_run)for(unsigned i=0;i<2;++i)for(unsigned w=0;w<2;++w)
            wearing[i*2+w]+=native.field.bikes[i].state.bytes[0x110+0xf4*w]!=0;
    }
    if(status)std::cout<<"status_steps="<<status->frames<<" penalty_frames="<<status->penalties
                       <<" handover_frames="<<status->handover<<" ";
    if(board)std::cout<<"board_steps="<<board->samples<<" board_tones="<<board->tones<<" ";
    const auto& ghost_log=recorded?demonstration:log;
    if(ghost.shadow)std::cout<<"ghost_starts="<<ghost.starts<<" ghost_steps="<<ghost.samples
        <<" ghost_advances="<<std::count_if(ghost_log.steps.begin(),ghost_log.steps.end(),[](const auto& s){return s.ghost_advance;})
        <<" ghost_ahead="<<ghost.ahead<<" passes="<<ghost.changes<<" best="<<ghost_log.best<<" ";
    if(finish) {
        if(edge.single()) {
            unsigned best=0;
            for(unsigned i=0;i<race.count;++i)if(native.entries[i].best)best|=1u<<i;
            std::cout<<"recorded="<<log.steps.size()<<" best_mask="<<best<<" ";
        }
        if(!edge.first || (edge.name!="split-stopped" && !edge.second))throw FormatError("Battle never reached line");
        std::cout<<"first="<<edge.first<<" second="<<edge.second<<" winner="<<native.winner
                 <<" stale_rows="<<edge.stale_rows<<" time2="<<native.entries[1].time
                 <<" driver1="<<int(native.field.bikes[0].state.bytes[0x487])
                 <<" driver2="<<int(native.field.bikes[1].state.bytes[0x487])<<" ";
    }
    if(runout) {
        if(!native.result_step)throw FormatError("Test ride never finished");
        std::cout<<"verdict_tick="<<native.result_step<<" recorded="<<log.steps.size()
                 <<" lap_end="<<log.last<<" held="<<log.countdown.size()
                 <<" closed="<<int(native.recording_closed())<<" ";
    }
    if(penalty)std::cout<<"penalty_start="<<penalized<<" penalty_last="<<released
                        <<" cap="<<unsigned(ref.r8(c+0x2392b))<<" ";
    if(minute)std::cout<<"minute_winner="<<native.winner<<" finish_ms="
                       <<(native.winner<0?0:native.entries[native.winner].time)<<" ";
    if(form) {
        const auto s=native.field.bikes.front().state.read();
        std::cout<<"form="<<form<<" handover="<<native.entries[0].handover
                 <<" error_gain="<<s.word(0x6c0)<<" rate_gain="<<s.word(0x6c4)<<" ";
    }
    if(manual_start)std::cout<<"changes="<<manual_changes<<" handover="<<native.entries[0].handover<<" ";
    if(controls)std::cout<<"handicap="<<plan.handicap<<" boost="<<plan.boost<<" damage="<<plan.tire_damage
                         <<" laps="<<plan.laps<<" held="<<native.held_ticks<<" ";
    if(tread_run)for(unsigned i=0;i<4;++i)std::cout<<"wear"<<i<<"="<<wearing[i]<<" ";
    if(pack)std::cout<<"spacing="<<pack<<" ";
    std::cout<<"pair_calls="<<pair_hits<<" involved="<<std::popcount(participants)
             <<" peak="<<peak<<" contact_ticks="<<contact_ticks<<" first_hit="<<first_hit<<" ";
    if(photo)std::cout<<"handover="<<native.entries[0].handover
                      <<" ghost="<<native.field.ghost_slot<<" ";
    if(career_log)std::cout<<"finish_step="<<native.result_step<<" finish_aspec="<<at_finish
                           <<" recorded="<<log.steps.size()<<" ";
    if(owned || career) {
        constexpr u32 a=0x80000,b=0x80004;
        const u32 condition=ref.r32(0x5857dc)+0x2b80+0x8450;
        ref.call(0x10b248,{Arg::ptr(manager),Arg::ptr(a),Arg::ptr(b)});
        check.bytes("stored condition",0,condition,ByteSpan(ram).subspan(condition,32));
        const auto trip=plan.distance(native);
        check.difference("A-Spec trip",0,0,trip.aspec,ref.r32(a));
        check.difference("B-Spec trip",0,4,trip.bspec,ref.r32(b));
        std::cout<<"event="<<(qualify?plan.qualifying_pool:plan.event)<<" aspec="<<trip.aspec<<" bspec="<<trip.bspec<<" ";
    }
    if(qualify) {
        // 111960..1119BC reads the best before discarding Practice.
        // 348EB8 ranks the retained entries only after a timed lap.
        const auto laps=tt::game::RidePlan::qualifying_laps(native);
        std::cout<<"qualify_ms="<<laps.at(0)<<" ";
        bool timed_lap=false;
        for(unsigned i=0;i<race.count;++i) {
            const auto bike=ref.r32(race.entry(ram,i)+0x18);
            const u32 best=ref.call(0x305c78,{Arg::ptr(bike)}).v0.lo;
            check.difference("qualification",i,0x738,laps[i]<0?0x157529ff:u32(laps[i]),best);
            if(!i)timed_lap=best!=0x157529ff;
        }
        if(timed_lap) {
            constexpr u32 cup=0x81000;
            u32 scratch=0x82800;
            ref.hle(0x50e130,[&](Ee& e){e.set_v0(scratch);scratch+=0x40;},"Qualifying order");
            ref.hle(0x50e1a8,[](Ee&){},"Release qualifying order");
            ref.call(0x348eb8,{Arg::ptr(cup),Arg::ptr(manager)});
            const auto places=gt4r::race::qualify_places(laps);
            std::cout<<"qualify_grid=";
            for(unsigned i=0;i<race.count;++i) {
                check.difference("starting place",i,0x117c,places[i],ref.r16(race.entry(ram,i)+0x117c));
                std::cout<<places[i]+1;
            }
            std::cout<<" ";
        }
    }
    if(view)std::cout<<"preview_event="<<view<<" stop="<<preview_end<<" finish_tick="<<native.result_step<<" ";
    if(boundary && !finish && !staged)throw FormatError("Challenge did not reach the requested boundary");
    if(tz250) {
        int released=0;
        for(unsigned i=1;i<race.count;++i)
            if(native.field.bikes[i].state.bytes[0x487]==5)++released;
        std::cout<<"released="<<released<<" contact="<<(native.entries[0].fault=="Contact")
                 <<" place="<<native.entries[0].place<<" ";
    }
    unsigned falls=0,resets=0,finished=0;
    for(const auto& e:native.entries) {falls+=e.falls;resets+=e.resets;finished+=e.finished;}
    const auto source=[&] {
        if(personal)return personal_quick?"player-quick":"player-replay";
        if(title)return "title";
        if(school_preview)return "demonstration-quick";
        if(scored)return "demonstration-live";
        if(recorded)return "demonstration";
        if(qualify)return "staged-qualifying";
        if(tuned)return "staged-tuned-event";
        if(career)return "career-preview";
        if(owned)return "staged-owned-event";
        if(controls)return boundary;
        if(tread_run)return "battle-drive";
        if(wheels)return "staged-wheels";
        if(minute)return "staged-timed-race";
        if(solo_clock)return "staged-trial-clock";
        if(pileup)return "staged-pileup";
        if(braking)return "staged-braking";
        if(pack)return "staged-spacing";
        if(photo)return "staged-photo-ride";
        if(school)return "staged-n1";
        if(view)return "staged-event-preview";
        if(tz250)return "staged-tz250";
        if(preview)return race.table==0x5c92a0?"arcade-preview":"challenge-preview";
        return "live";
    };
    std::cout<<"start="<<source()<<" mode="<<race.mode()<<" course="<<plan.track<<" slots="<<race.count
             <<" steps="<<check.step<<" states="<<(check.step+1)*race.count
             <<" rider_states="<<(check.step+1)*(race.count+unsigned(tandem))
             <<" first_object="<<first_object<<" object_states="<<(course_objects?course_objects->states:0)<<" objects="<<objects.placements.size()<<" hits="<<object_hits<<" falls="<<falls<<" resets="<<resets<<" finished="<<finished
             <<" wall_hits="<<wall_hits<<" wall_falls="<<wall_falls
             <<" player_finished="<<native.entries[0].finished<<" ended="<<native.done<<" result_ms="<<native.result_time()
             <<" lead_ticks="<<native.entries[0].lead_ticks<<" judge_ms="<<native.judge_time()
             <<" result_code="<<native.entries[0].test_code<<" differences="<<check.failed.size()<<'\n';
    samples.finish();
    return !check.failed.empty();
}
} // namespace

int main(int argc,char** argv) try {
    if(argc==4 && string(argv[1])=="--sound-stream")
        return tt::check_sound_stream(tt::read_snapshot(argv[2]),argv[3]);
    unsigned steps=0;
    const bool preview=argc>=5 && string(argv[4])=="--from-preview";
    const bool tz250=argc>=5 && string(argv[4])=="--tz250";
    const bool qualify=argc>=6 && string(argv[4])=="--qualify-event";
    const bool tuned=argc>=6 && string(argv[4])=="--tuned-event";
    const bool owned=tuned || qualify || (argc>=6 && string(argv[4])=="--ride-event");
    const int option=owned?6:preview || tz250?5:4;
    const bool follow=!owned && argc==option+2 && string(argv[option])=="--follow";
    const bool profile=argc==8 && option==4 && string(argv[6])=="--form" && string(argv[4])=="--inputs";
    const bool inputs=(argc==option+2 || profile) && string(argv[option])=="--inputs";
    const bool boundary=!owned && argc==option+2 && string(argv[option])=="--boundary";
    const bool view=argc==6 && string(argv[4])=="--view-event";
    if(argc==option || follow || inputs || boundary || view) {
        const auto end=argv[3]+std::char_traits<char>::length(argv[3]);
        const auto value=std::from_chars(argv[3],end,steps);
        if(value.ptr==end && value.ec==std::errc() && steps<=1000000) {
            gt3r::log_set_level(gt3r::LogLevel::Warn);
            return compare(argv[1],argv[2],steps,inputs?argv[option+1]:nullptr,follow?argv[option+1]:nullptr,preview,
                           tz250,boundary?argv[option+1]:nullptr,view?argv[5]:nullptr,profile?argv[7]:nullptr,owned?argv[5]:nullptr,qualify,tuned);
        }
    }
    std::cerr<<"usage: ttsession DISC race.ram STEPS [--from-preview | --tz250 | --view-event RACE | --ride-event RACE | --tuned-event tt_ss_600_0501 | --qualify-event RACE] [--inputs raw.pad [--form NAME] | --follow lap.txt | --boundary CASE]\n"
             <<"       ttsession --sound-stream ee.ram iop.ram\n";
    return 2;
} catch(const std::exception& ex) {
    std::cerr<<"ttsession: "<<ex.what()<<'\n';
    return 1;
}
