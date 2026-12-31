// Drive 34E970 with real CRSS lists, road geometry and the race's
// original entry chain. Intercept the camera inputs and the final
// sound driver requests. No sound hardware is involved in this test.
#include "tt_course_audio.h"
#include "tt/race_audio.h"
#include "gt4r/audio/course_sound.h"
#include "gt4r/audio/sound_driver.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/sim/ground.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

namespace tt {
int check_course_audio(gt3r::ByteSpan ram,const Race& race,const gt3r::Volume& volume,gt4r::db::SpecDb& db) {
    using namespace gt4r;
    using gt3r::diff::Ee;
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    using Sound=audio::CourseSound;
    Ee ref;
    load_snapshot(ref,ram);
    const u32 manager=ref.r32(race.conductor),r=ref.r32(manager+0x84),camera=ref.r32(r+0xd80);
    const u32 course=ref.r32(ref.r32(manager+0x80)+4),base=r+0xe220;
    if(race.count!=4 || ref.r32(camera)!=0x5c9660 || ref.r32(ref.r32(manager+0x60))!=4)
        throw FormatError("Expected the live four-rider Tsukuba fixture");
    auto method=[&](u32 offset){return ref.r32(ref.r32(camera)+offset+4);};
    unsigned masks=0,courses=0,emitters=0,points=0,gates=0,ticks=0,split=0,probes=0,synthetic=0;
    unsigned errors=0,differing_levels=0,active=0,depth=0;
    std::string label;
    auto match=[&](const char* field,int index,u32 value,u32 original) {
        if(value==original || ++errors>8)return;
        std::cerr<<label<<" tick "<<ticks<<" "<<field<<" "<<index<<" 0x"<<std::hex<<value
                 <<" vs 0x"<<original<<std::dec<<"\n";
    };
    std::vector<Sound::Listener> views;
    std::array<std::array<F,3>,2> before;
    std::array<Sound::Out,10> levels{};
    std::array<Sound::Out,4> tunnel_on{};
    auto view=[&](){return ref.r32(camera+0xa4c);};
    auto component=[](const auto& v,int i){return i==0?v.x:i==1?v.y:v.z;};
    ref.hle(method(0x108),[](Ee& e){e.set_v0(1);},"Active camera");
    ref.hle(method(0x100),[&](Ee& e) {
        const auto at=0x1e10000;
        for(int i=0;i<3;++i)e.wf(at+16*i,component(views.at(view()).right,i));
        e.set_v0(at);
    },"Listener orientation");
    for(unsigned i=0;i<3;++i) {
        ref.hle(method(0x20+8*i),[&,i](Ee& e) {
            e.fpr[0]=F(component(views.at(view()).position,i)).bits;
        },"Listener position");
        ref.hle(method(0xe8+8*i),[&,i](Ee& e){e.fpr[0]=before.at(view())[i].bits;},"Previous eye");
    }
    bool stage_tunnel=false;
    ref.probe(0x34ec30,[&](Ee& e) {
        const auto at=e.g32(29)+0xc0;
        if(stage_tunnel) {
            e.w32(at,views.at(view()).road_flags);
            e.set_v0(1);
            ++synthetic;
        } else {
            match("under the camera",view(),views.at(view()).road_flags&24,e.g32(2)?e.r32(at)&24:0);
            ++probes;
        }
    });
    ref.hle(0x4c7770,[&](Ee& e) {
        depth=e.a(2);
        match("reverb stereo",0,e.a(2),e.a(3));
    },"Send reverb");
    ref.hle(0x346c70,[](Ee& e){e.fpr[0]=F(1.f).bits;},"Unit effects level");
    ref.wf(0x583fc8,1.f);
    unsigned sent=0;
    ref.hle(0x42ddb8,[&](Ee& e) {
        const u32 i=(e.a(0)-base-4)/0x24;
        levels.at(i)={F::raw(e.fpr[12]).host(),F::raw(e.fpr[13]).host(),F::raw(e.fpr[14]).host()};
        ++sent;
    },"Effect sends");
    float worst=0;
    auto level=[&](const char* name,int id,float native,float original) {
        const float delta=std::abs(native-original);
        worst=std::max(worst,delta);
        if(!std::isfinite(delta) || delta>1e-5f) {
            ++differing_levels;
            match(name,id,F(native).bits,F(original).bits);
        }
    };
    for(const auto& track:db.courses()) {
        label=track.label;
        if(!volume.find("crs/"+label))continue;
        const auto data=tt::require(volume,"crs/"+label);
        const auto file=course::CourseFile::parse(data);
        const auto section=file.section(data,course::kSlotSound);
        if(section.empty())continue;
        const auto sources=gt3r::sound::CrssData::parse(section);
        if(std::all_of(sources.channels.begin(),sources.channels.end(),[](const auto& list){return list.empty();}))continue;
        const auto road_data=file.section(data,course::kSlotRunway);
        const auto road=course::Runway::parse(road_data);
        const sim::RoadGround ground(road);
        Sound native;
        native.load(sources,&ground);
        // The heap below the four Tsukuba entry records is unused here.
        // Relocate both sections and resolve both ends of each gate.
        ref.free_all();
        const u32 runway=ref.alloc_bytes(road_data,64),crss=ref.alloc_bytes(section,64);
        if(crss+section.size()>manager)throw FormatError("Course overlaps the reference race");
        ref.call(0x3841e0,{Arg::ptr(runway)},50'000'000);
        ref.call(0x41f680,{Arg::ptr(crss)});
        ref.call(0x41f700,{Arg::ptr(crss),Arg::ptr(runway)},50'000'000);
        ref.w32(course+0x8c,crss);
        ref.w32(course+0xdc,runway);
        // Use the restored conductor->course link. Exercise all 24
        // material bits too, including cuts with the wet flag set.
        auto wheel_mask=[&](u32 surfaces,u32 flags) {
            ref.w32(runway+0x94,surfaces);
            ref.w32(runway+0x98,flags);
            ref.call(0x307150,{Arg::ptr(race.conductor)});
            ref.call(0x347298,{Arg::integer(ref.r32(race.conductor+0x20a40))});
            u32 selected=0;
            for(unsigned i=0;i<11;++i)selected|=ref.r8(0x794e60+i)<<i;
            match("wheel notes",masks++,tt::race::wheel_sounds(surfaces,flags),selected);
        };
        if(!courses)for(unsigned i=0;i<24;++i)
            for(u32 flags:{0u,2u})wheel_mask(1u<<i,flags);
        wheel_mask(gt3r::rd32(road_data,0x94),gt3r::rd32(road_data,0x98));
        ref.wf(base+0x16c,.125f);
        ++courses;
        struct Source {int id; size_t index; u32 ptr;};
        std::vector<Source> placed;
        for(int i=0;i<Sound::kChannels;++i) {
            const auto list=ref.r32(crss+0x14+4*i);
            match("emitter count",i,u32(native.emitters(i)),ref.r32(list));
            for(size_t j=0;j<native.emitters(i);++j) {
                const auto ptr=ref.r32(list+4+u32(4*j));
                const auto [lo,hi]=native.emitter_gates(i,j);
                match("gate A",i,F(lo).bits,ref.r32(ptr+0x1c));
                match("gate B",i,F(hi).bits,ref.r32(ptr+0x2c));
                const auto& src=native.emitter(i,j);
                match("point count",i,u32(src.points.size()),ref.r32(ptr));
                ++emitters;
                points+=unsigned(src.points.size());
                if(lo!=hi)++gates;
                if(!src.points.empty())placed.push_back({i,j,ptr});
            }
        }
        if(placed.empty())throw FormatError("No points on an audible course");
        const bool long_run=label=="tt_tsukuba" || label=="tt_hongkong" || label=="tt_laguna";
        const int count=long_run?420:48;
        for(int t=0;t<count;++t) {
            const auto& pick=placed[long_run?0:t%placed.size()];
            auto [lo,hi]=native.emitter_gates(pick.id,pick.index);
            // Choose stations on both sides of the gate, including
            // wrap-around and a second or third bike with the leader out.
            auto wrap=[&](float x){return std::fmod(x+road.length,road.length);};
            const float inside=wrap((lo+hi+(lo>hi?road.length:0.f))*.5f);
            const float outside=wrap(inside+road.length*.5f);
            std::vector<float> stations;
            for(int k=0;k<4;++k) {
                const bool within=long_run?(t<130?k==1:t<210?k>=2:t<235?k==0:false):((t>>1)&(1<<k));
                float d=within?inside:outside;
                stations.push_back(d);
                const auto slot=(k+t)%4;
                const auto f=race.bike(slot)+0x104;
                ref.w8(f+0x4cf,k+1);
                ref.wf(f+0x4c4,d);
                ref.wf(f+0x470,0);
            }
            const auto& anchors=native.emitter(pick.id,pick.index).points;
            const auto& point=anchors[t%anchors.size()];
            const bool dual=long_run?(t>=121 && t<197):t%3==1;
            split+=dual;
            stage_tunnel=long_run && t<240;
            views.assign(dual?2:1,{});
            for(size_t j=0;j<views.size();++j) {
                auto& v=views[j];
                v.position={point.x+(j?25.f:-12.f),point.y-1,point.z+float(t%95)};
                v.right=j?gt4r::race::Vec3{0,0,-1}:gt4r::race::Vec3{1,0,0};
                const float dv=0.125f*float(t%13-6);
                before[j]={F(v.position.x-dv),F(v.position.y),F(v.position.z+dv)};
                v.velocity={((F(v.position.x)-before[j][0])*F(60.f)).host(),0,
                            ((F(v.position.z)-before[j][2])*F(60.f)).host()};
                if(stage_tunnel)v.road_flags=u8((((t/19)+j)%4)*8);
                else {
                    sim::GroundHit h;
                    if(ground.cast_down(v.position,h))v.road_flags=h.flags;
                }
            }
            native.update(views,stations);
            ref.w32(camera+0xa48,u32(views.size()));
            sent=0;
            depth=0;
            ref.call(0x34e970,{Arg::ptr(base),Arg::ptr(manager)},5'000'000);
            ++ticks;
            match("send count",0,10,sent);
            match("reverb depth",0,u32(gt3r::ee::to_int(F(native.reverb())*F(32767.f))),depth);
            match("reverb",0,F(native.reverb()).bits,ref.r32(base+0x16c));
            for(const auto& e:placed) {
                auto [a,b]=native.emitter_gates(e.id,e.index);
                if(a!=b)match("gain",e.id,F(native.emitter_gain(e.id,e.index)).bits,ref.r32(e.ptr+12));
            }
            for(int i=0;i<Sound::kChannels;++i) {
                const auto& v=native.channel(i);
                level("left",i,v.left,levels[i].left);
                level("right",i,v.right,levels[i].right);
                level("pitch",i,v.pitch,levels[i].pitch);
                active+=levels[i].left>0 || levels[i].right>0;
            }
            const float tunnel[]={native.tunnel1(),native.tunnel2()};
            for(int i=0;i<4;++i) {
                if(tunnel[i/2]>0)tunnel_on[i]=levels[5+i];
                const bool left=i==0 || i==3;
                level("tunnel L",i,left?tunnel[i/2]:0.f,levels[5+i].left);
                level("tunnel R",i,left?0.f:tunnel[i/2],levels[5+i].right);
            }
        }
    }
    // The second pair is sent to the opposite sides. Follow those
    // sends through the original bank and voice panner as well. Start
    // from an untouched driver, with the mutex and hardware poll idle.
    Ee driver;
    load_snapshot(driver,ram);
    for(u32 addr:{0x4a4930,0x4a4970,0x4c9448})
        driver.hle(addr,[](Ee& e){e.set_v0(0);},"Single-thread voice check");
    label="tunnel voices";
    std::array<u16,8> peaks{};
    for(unsigned i=0;i<tunnel_on.size();++i) {
        const auto& p=tunnel_on[i];
        const u32 at=base+0xb8+i*0x24;
        driver.call(0x42ddb8,{Arg::ptr(at),Arg::integer(0x7ffffffe),Arg::integer(0),Arg::integer(0x40),
                              Arg::flt(p.left),Arg::flt(p.right),Arg::flt(p.pitch)});
        const auto note=driver.r32(at+0x18);
        if(!note)throw FormatError("TT did not start the requested tunnel note");
        driver.call(0x4c4818,{Arg::ptr(note)});
        const auto voice=driver.r32(note);
        if(!voice)throw FormatError("TT did not allocate a tunnel voice");
        driver.call(0x4c8428,{Arg::ptr(voice)});
        match("pan",i,(i&1)?127:0,driver.r32(voice+0x70));
        match("left side",i,audio::SoundDriver::note_gain(p.left),driver.r16(voice+0x64));
        match("right side",i,audio::SoundDriver::note_gain(p.right),driver.r16(voice+0x66));
        peaks[2*i]=driver.r16(voice+0x9a);
        peaks[2*i+1]=driver.r16(voice+0x9c);
    }
    // The existing held-note update also handles inverted levels.
    // Exercise all 12-bit input values on each side, including unity.
    const u32 send=base+0xb8,note=driver.r32(send+0x18);
    unsigned held=0;
    for(int i=-4096;i<=4096;++i) {
        const float side=float(i)/4096;
        driver.call(0x42ddb8,{Arg::ptr(send),Arg::integer(0x7ffffffe),Arg::integer(0),Arg::integer(0x40),
                              Arg::flt(side),Arg::flt(-side),Arg::flt(1)});
        match("held L",i,u16(audio::SoundDriver::note_gain(side)),driver.r16(note+0x1c));
        match("held R",i,u16(audio::SoundDriver::note_gain(-side)),driver.r16(note+0x20));
        ++held;
    }
    std::cout<<"held="<<held<<" tunnel-voices=";
    for(size_t i=0;i<peaks.size();++i)std::cout<<(i?",":"")<<peaks[i];
    std::cout<<" ambience="<<courses<<" emitters="<<emitters<<" gated="<<gates<<" points="<<points
             <<" samples="<<ticks<<" split="<<split<<" ground="<<probes<<" staged="<<synthetic
             <<" audible="<<active<<" level_errors="<<differing_levels<<" peak_delta="<<worst
             <<" masks="<<masks<<" differences="<<errors<<"\n";
    return errors || differing_levels || !ticks || !active?1:0;
}
} // namespace tt
