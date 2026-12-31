#include "tt_object_checks.h"
#include "tt_rider.h"
#include "gt4r/formats/course/course_file.h"
#include <algorithm>
#include <bit>

namespace ttcheck {
namespace {
using gt3r::diff::Arg;
using gt3r::FormatError;
using gt3r::ee::F;
using Objects=tt::race::CourseObjects;
}

ObjectCheck::ObjectCheck(Boundary& state,u32 list):check(state),head(list+8) {
    for(u32 p=check.ref.r32(head);p;p=check.ref.r32(p)) {
        if(entries.size()>=1024)throw FormatError("Invalid TT course object list");
        entries.push_back(p);
    }
    std::reverse(entries.begin(),entries.end());
}

ObjectCheck::Report ObjectCheck::report(Ee& cpu) {
    // 2DF9AC retains the current placement in s0 through the call.
    return {cpu.g32(4),cpu.g32(6),cpu.g32(16),cpu.fpr[12]};
}

void ObjectCheck::compare(const Objects& native,std::span<const Report> calls) {
    const auto& reports=native.hits();
    check.difference("object reports",0,0,reports.size(),calls.size());
    for(size_t k=0;k<std::min(reports.size(),calls.size());++k) {
        const auto& hit=reports[k];
        check.difference("object recipient",hit.slot,k,check.race.bike(hit.slot),calls[k].bike);
        check.difference("object part",hit.slot,k,9,calls[k].part);
        check.difference("object placement",hit.slot,k,entries.at(hit.placement),calls[k].object);
        check.difference("object impulse",hit.slot,k,hit.impulse.bits,calls[k].impulse);
    }
    auto& e=check.ref;
    if(entries.size()!=native.bodies().size())throw FormatError("Different course object counts");
    auto next=e.r32(head);
    for(size_t i=entries.size();i--;) {
        const auto& b=native.bodies()[i];
        if(b.removed)continue;
        const u32 at=entries[i];
        if(at!=next) {
            check.difference("active object",i,0,at,next);
            return;
        }
        next=e.r32(next);
        ++states;
        const auto value=[&](u32 offset,float v) {
            const auto actual=std::bit_cast<u32>(v),expected=e.r32(at+offset);
            if(actual!=expected && (actual<<1 || expected<<1))
                check.difference("course object",i,offset,actual,expected);
        };
        for(unsigned j=0;j<3;++j) {
            value(4+4*j,b.angles[j]);
            value(0x28+4*j,b.omega[j]);
        }
        value(0x10,b.pos.x);value(0x14,b.pos.y);value(0x18,b.pos.z);
        value(0x1c,b.vel.x);value(0x20,b.vel.y);value(0x24,b.vel.z);
        // A failed cast leaves scratch words in the plane. Compare
        // the triangle sentinel and the resulting pose on those misses.
        if(e.r32(at+0x48)!=0xffffffff)
            for(unsigned j=0;j<4;++j)value(0x34+4*j,b.plane[j]);
        if(u32(b.kind)!=e.r8(at+0x44))check.difference("object kind",i,0x44,b.kind,e.r8(at+0x44));
        if(u32(b.spent)!=e.r8(at+0x45))check.difference("object spent",i,0x45,b.spent,e.r8(at+0x45));
        if(u32(native.road_hint(i))!=e.r32(at+0x48))
            check.difference("object road",i,0x48,native.road_hint(i),e.r32(at+0x48));
        value(0x54,b.hits);
        for(unsigned j=0;j<b.contact.size();++j)
            if(b.contact[j]!=e.r8(at+0x58+j))check.difference("object rest",i,0x58+j,b.contact[j],e.r8(at+0x58+j));
    }
    if(next)check.difference("extra active object",0,0,0,next);
}

// 34B7E0 appends section placements to the common ones, then 2E0A88
// prepends each record to the active list. Build that list from the disc
// for each layout, including sections the selected race never loads.
int object_layouts(Ee& e,const gt3r::Volume& volume) {
    using namespace gt4r;
    tt::enable_rider_rotations(e);
    unsigned courses=0,scenes=0,common=0,extra=0,fixed=0,no_road=0,unplaced=0;
    unsigned long long states=0;
    for(const auto& entry:volume.entries()) {
        if(!entry.path.starts_with("crs/tt_") || entry.path.ends_with(".ad"))continue;
        ++courses;
        const auto data=tt::require(volume,entry.path);
        const auto file=course::CourseFile::parse(data);
        const auto section=file.section(data,course::kSlotRunway);
        const auto definitions=file.section(data,course::kSlotGadgets);
        if(definitions.empty())continue;
        const auto road=course::Runway::parse(section);
        const Objects::Ground ground(road);
        const Objects::Walls walls(road,ground);
        e.reset();
        const auto runway=e.alloc_bytes(section,64);
        e.call(0x3841e0,{Arg::ptr(runway)},50'000'000);
        const auto gdgt=e.alloc_bytes(definitions,64);
        const auto course=e.alloc(0xc0),inner=e.alloc(0xe0),list=e.alloc(0x20),bikes=e.alloc(16);
        e.w32(course+4,inner);
        e.w32(course+0xc,list);
        e.w32(inner+0xbc,gdgt);
        e.w32(inner+0xdc,runway);
        e.w32(0x61b710,course);
        e.w32(0x61b700,bikes);
        e.w32(0x61b704,gdgt);
        const int sections=e.r16(runway+0x54);
        for(int selected=-1;selected<sections;++selected) {
            const auto g=Objects::Gadgets::parse(definitions,section,selected);
            const auto first=selected<0?0:g.section_from;
            const auto count=g.placements.size();
            if(first==count)continue;
            (selected<0?common:extra)+=count-first;
            for(size_t i=first;i<count;++i)
                if(g.kinds.at(g.placements[i].kind).flags&2)++fixed;
            ++scenes;
            e.w32(course+0xb8,selected);
            e.w32(list,e.alloc(0x60*count,16));
            e.w32(list+4,count);
            e.call(0x2e0928,{Arg::ptr(list)});
            e.call(0x34b7e0,{Arg::ptr(course)},50'000'000);
            Boundary check(e,{},{});
            ObjectCheck records(check,list);
            Objects native;
            native.reset(g,ground);
            for(size_t i=first;i<count;++i)if(!native.bodies()[i].on_road) {
                ++no_road;
                if(!(g.kinds.at(native.bodies()[i].kind).flags&2))++unplaced;
            }
            records.compare(native);
            for(check.step=1;check.step<=60 && check.failed.empty();++check.step) {
                e.call(0x2e0b98,{Arg::ptr(list),Arg::fbits(0x3c888888)},50'000'000);
                native.step(g,ground,walls,{});
                records.compare(native);
            }
            if(!check.failed.empty())throw FormatError("Course layout mismatch in "+entry.path+
                " section "+std::to_string(selected));
            states+=records.states;
        }
    }
    std::cout<<"courses="<<courses<<" layouts="<<scenes<<" common="<<common<<" section="<<extra
             <<" fixed="<<fixed<<" off_road="<<no_road<<" moving_off_road="<<unplaced
             <<" states="<<states<<" differences=0\n";
    return 0;
}

// Isolate the pass after the race conductor. Move the two collision boxes
// to fixed positions for the approach and a second hit. Both versions
// simulate the objects without a correction between any two steps.
int object_impacts(Boundary& check,tt::race::Session& game,const Objects::Gadgets& g,u32 list,u32 course) {
    auto& e=check.ref;
    auto& field=game.field;
    if(check.race.count<2 || g.placements.empty())throw FormatError("Expected a grid with course objects");
    const auto base=check.race.conductor+0x218d0;
    const auto address=[&](unsigned i){return base+0x464+i*0x4f4;};
    std::array<Objects::Bike,2> bikes{};
    std::array<const Objects::Bike*,2> colliders={&bikes[0],&bikes[1]};
    for(unsigned i=0;i<check.race.count;++i) {
        const auto h=address(i);
        e.wf(h,9000);
        if(i>=bikes.size())continue;
        if(e.call(0x2e4d58,{Arg::ptr(check.race.bike(i))}).v0.lo)
            throw FormatError("Course object fixture needs two active bodies");
        auto& bike=bikes[i];
        bike.front_len=F(e.rf(h+0x38));
        bike.rear_len=F(e.rf(h+0x3c));
        bike.half_width=F(e.rf(h+0x40));
    }
    unsigned runs=0,hits=0,second=0,walls=0,removed=0,planes=0;
    unsigned long long states=0;
    std::array<unsigned,2> contacts{};
    std::array<F,2> peaks{};
    std::vector<ObjectCheck::Report> calls;
    e.add_probe(0x2e0260,[&](Ee&){++walls;});
    e.add_probe(0x2f4cf0,[&](Ee& cpu) {
        if(cpu.g32(5)!=2 || cpu.g32(6)!=9)throw FormatError("Unexpected object report");
        const auto slot=(cpu.g32(4)-check.race.bike())/0x4540;
        ++contacts.at(slot);
        calls.push_back(ObjectCheck::report(cpu));
        peaks.at(slot)=max(peaks[slot],abs(F::raw(cpu.fpr[12])));
    });
    auto& native=game.bodies;
    const auto pass=[&](size_t which,int mode) {
        ++runs;
        e.call(0x2e0928,{Arg::ptr(list)});
        e.call(0x34b7e0,{Arg::ptr(course)},50000000);
        native.reset(g,field.ground);
        ObjectCheck records(check,list);
        records.compare(native);
        const auto& target=native.bodies()[which];
        const auto origin=target.pos;
        const auto set=[&](unsigned slot,float x,float z,float angle,float forward,float side) {
            const auto h=address(slot);
            auto& bike=bikes[slot];
            const auto write=[&](F& dest,u32 at,float v){dest=F(v);e.wf(h+at,v);};
            write(bike.cx,0,origin.x+x);write(bike.cy,4,-origin.z-z);write(bike.cz,8,origin.y+.31f);
            write(bike.cvx,0xc,side);write(bike.cvy,0x10,forward);write(bike.cvz,0x14,.5f);
            write(bike.heading,0x20,angle);write(bike.yaw_rate,0x2c,.42f);
        };
        set(0,mode==1?.055f:0,mode==1?1.085f:.9f,mode==3?.34f:0,mode==1?31:7,.7f);
        set(1,mode==2?0:100,.9f,0,14,-.2f);
        bool struck=false;
        for(int tick=1;tick<=240;++tick) {
            ++check.step;
            if(tick==2)set(0,100,0,0,0,0);
            if(tick==2)set(1,100,0,0,0,0);
            if(mode==2 && tick==5)set(1,.2f,.9f,.12f,19,-1.5f);
            if(tick==6)set(1,100,0,0,0,0);
            peaks={};contacts={};calls.clear();
            e.call(0x2e0b98,{Arg::ptr(list),Arg::fbits(0x3c888888)},50000000);
            native.step(g,field.ground,field.walls,colliders);
            for(unsigned i=0;i<bikes.size();++i) {
                if(tick<=6) {
                    const auto box=Objects::planes(bikes[i]);
                    for(u32 j=0;j<5;++j)for(u32 k=0;k<4;++k) {
                        const u32 offset=16*j+4*k;
                        const auto expected=e.r32(0x582ac8+80*i+offset),actual=box[j][k].bits;
                        if(actual<<1 || expected<<1)check.difference("bike plane",i,offset,actual,expected);
                        ++planes;
                    }
                }
                check.difference("object contacts",i,0,native.contacts()[i],contacts[i]);
                check.difference("object impulse",i,0,F(native.impulses()[i]).bits,peaks[i].bits);
                hits+=contacts[i];
            }
            records.compare(native,calls);
            const auto hit_target=[&](unsigned slot) {
                for(const auto& hit:native.hits())if(hit.placement==which && hit.slot==slot)return true;
                return false;
            };
            if(tick==1)struck=hit_target(0);
            if(tick==5 && struck && hit_target(1))++second;
            if(!check.failed.empty())throw FormatError("Object mismatch on placement "+
                std::to_string(which)+" approach "+std::to_string(mode)+" tick "+std::to_string(tick));
        }
        states+=records.states;
        if(target.removed)++removed;
    };
    for(size_t i=0;i<g.placements.size();++i)
        for(int mode=0;mode<4;++mode)pass(i,mode);
    std::cout<<"placements="<<g.placements.size()<<" runs="<<runs<<" ticks="<<check.step<<" states="<<states
             <<" planes="<<planes<<" hits="<<hits<<" second="<<second<<" walls="<<walls
             <<" removed="<<removed<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace ttcheck

