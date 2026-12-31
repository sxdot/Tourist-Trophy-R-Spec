#include "tt_boundary.h"
#include "tt/race_audio.h"
#include "tt/bike_events.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/audio/sound_library.h"
#include "vfs/vfs.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ttcheck {
using namespace gt4r;
using gt3r::diff::Arg;

// The volume shown by Options goes through both the timer and the
// final gain getter. Keep the original SDVL and option lookups here.
int race_level(Boundary& check,gt3r::Volume& volume) {
    using gt3r::ee::F;
    auto& ref=check.ref;
    const u32 user=ref.r32(0x5857dc),scene=ref.r32(ref.r32(check.race.conductor)+0x84);
    const u32 camera=ref.r32(scene+0xd80);
    ref.call(0x42b9c8,{});
    check.difference("narration available",0,0,0,ref.g32(2));
    gt3r::Vfs vfs(&volume);
    auto lib=std::make_shared<audio::SoundLibrary>(vfs);
    gt3r::VoiceMixer voices;
    audio::SoundDriver driver(voices);
    audio::RaceSound native(vfs,voices,driver,lib,tt::race::sound_tables());
    unsigned dive=0,paused=0,muted=0,live=0;
    for(int output=0;output<3;++output)for(int mode:{0,1,2,3,4})for(int flags=0;flags<4;++flags) {
        const bool replay=mode>=2;
        audio::RaceSoundOptions o;
        o.mode=audio::OutputMode(output);
        o.effects_on=flags&1;
        o.effects=flags==1?115:128;
        o.replay_effects_on=flags&2;
        o.replay_effects=flags==2?67:1;
        native.set_options(o);
        ref.w32(0x59d4a8,output);
        ref.w32(user+0x6f4,o.effects_on);
        ref.w32(user+0x6f8,o.effects);
        ref.w32(user+0x704,o.replay_effects_on);
        ref.w32(user+0x708,o.replay_effects);
        ref.w32(scene+0xd8c,mode);
        ref.wf(0x583fc4,1);
        ref.call(0x346cc0,{});
        ref.call(0x346d30,{Arg::flt(mode==2 || mode==3?3.f:F::raw(0x3e999999).host())});
        ref.call(0x346e68,{Arg::integer(replay)});
        native.begin_run(audio::RaceMusic::Race,0,mode==2 || mode==3,mode==4);
        for(int i=0;i<=300;++i) {
            if(i) {
                // Normal and mounted shots in Dive both keep style 2.
                auto style=i<72?1:i<175?2:i<212 && mode!=4?0:1;
                ref.w32(camera+0x160,style);
                ref.w32(camera+0x150,i%2?1:2);
                ref.w32(camera+0x1b4+0x160,style==2?1:2);
                if(replay) {
                    auto on=ref.call(0x31c798,{Arg::ptr(camera),Arg::integer(0)}).v0.lo;
                    ref.call(0x346de8,{Arg::integer(on)});
                    dive+=on;
                } else if(i==231) {
                    ref.call(0x346d60,{Arg::flt(1)});
                    native.fade(0,1);
                }
                bool hold=i>=88 && i<99;
                if(!hold)ref.call(0x346e68,{Arg::integer(replay)});
                native.set_dive(style==2);
                native.pause(hold);
                native.update(std::span<const audio::CarSoundState>{},{},0);
                paused+=hold;
            }
            ref.call(0x346c70,{});
            check.difference("effects gain",mode,i,F(native.master()).bits,ref.fpr[0]);
            muted+=!native.master();
            live+=!replay;
            ++check.step;
        }
    }
    std::cout<<"master="<<check.step<<" live="<<live<<" dive="<<dive<<" paused="<<paused
             <<" muted="<<muted<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && dive && muted && muted<check.step?0:1;
}

// Use the captured player's real playlist and song IDs. Substitute only
// stream I/O, the post-request audio poll and the result animation.
int race_music(Boundary& check,gt3r::Volume& volume) {
    using audio::RaceMusic;
    auto& ref=check.ref;
    const u32 manager=ref.r32(check.race.conductor),scene=ref.r32(manager+0x84);
    const u32 user=ref.r32(0x5857dc),live=ref.r32(scene+0x74);
    if(ref.r32(live+4)!=0x5c9098 || ref.r32(live+0x9d8)!=21)throw FormatError("Use a US racing playlist");
    // Reserve separate storage for the Challenge/License subclass flag.
    constexpr u32 bgm=0x1b00000,display=bgm+0x2000;
    std::memcpy(ref.host_ptr(bgm,0x11e8),ref.host_ptr(live,0x11e8),0x11e8);
    ref.w32(bgm+0x11e8,0);
    ref.w32(display+4,manager);
    gt3r::Vfs vfs(&volume);
    menu::Runtime::Config config;
    config.product="SCUS-97502";
    config.region="us";
    config.language="US";
    menu::Runtime script([&](string path) {
        if(path.starts_with("projects/"))path.insert(8,"-tt");
        return vfs.read(path);
    },config);
    script.boot();
    auto lib=std::make_shared<audio::SoundLibrary>(vfs);
    gt3r::VoiceMixer voices;
    audio::SoundDriver driver(voices);
    audio::StreamPlayer streams;
    string file;
    float level=0;
    streams.play=[&](const string& path,bool,float gain){file=path;level=gain;return true;};
    streams.stop=[&]{file.clear();level=0;};
    audio::RaceSound native(vfs,voices,driver,lib,tt::race::sound_tables(),streams);
    auto list=tt::race::music_playlist(script.game(),ref.r16(bgm+0x9dc));
    if(!list || list->rows().size()!=21)throw FormatError("Missing scripted race music");
    native.set_playlist(list);
    unsigned verdicts=0,starts=0,muted=0;
    int cue=-1,group=-1,number=-1;
    float original=0;
    ref.hle(0x42d488,[&](Ee& e) {
        group=int(e.a(0))-10; number=int(e.a(1)); original=gt3r::ee::F::raw(e.fpr[12]).host();
    },"Play stream");
    ref.hle(0x42d500,[&](Ee&){group=-1;number=-1;original=0;},"Stop stream");
    ref.hle(0x2cfaf8,[](Ee&){},"Poll streamed samples");
    ref.hle(0x36c908,[&](Ee& e){if(e.a(1)==24)cue=int(e.a(2));},"Display sound message");
    ref.hle(0x35ea58,[](Ee&){},"Result fade");
    ref.hle(0x38d3b8,[](Ee& e){e.set_v0(1);},"Skip drawing prize text");
    const auto compare=[&] {
        ++check.step;
        // 42B448 cycles through a group on -1. Every cue exercised
        // here has exactly one file. Playlist requests carry an index.
        if(group>=0 && number==-1) {
            if(lib->streams().groups.at(group).size()!=1)throw FormatError("Ambiguous result cue");
            number=0;
        }
        const auto expected=group<0?string{}:lib->stream_file(group,number);
        if(file!=expected && check.failed.emplace("music group").second)
            std::cerr<<"music request "<<check.step<<" native="<<file<<" original="<<expected<<'\n';
        if(!(std::abs(original-level)<=.000001f))
            check.difference("stream gain",check.step,0,gt3r::ee::F(level).bits,gt3r::ee::F(original).bits);
        if(group>=0) {
            ref.call(0x2cfe88,{Arg::ptr(bgm)});
            const auto tick_level=gt3r::ee::F::raw(ref.fpr[0]).host();
            if(!(std::abs(tick_level-level)<=.000001f))
                check.difference("sustained gain",check.step,0,gt3r::ee::F(level).bits,ref.fpr[0]);
        }
        if(group==2) {
            ++starts;
            muted+=level==0;
            check.difference("song index",check.step,0,native.now_playing().piece,number);
            check.difference("playlist cursor",check.step,4,list->position(),ref.r16(bgm+0x9dc));
        }
        group=-1;number=-1;original=0;
    };
    auto request=[&](u32 fn,int command) {
        ref.call(fn,{Arg::ptr(bgm),Arg::integer(command),Arg::integer(0)});
        compare();
    };
    for(int output=0;output<3;++output)for(bool replay:{false,true})for(int flags=0;flags<4;++flags) {
        audio::RaceSoundOptions options;
        options.mode=audio::OutputMode(output);
        options.music_on=flags&1;options.replay_music_on=flags&2;
        options.music=flags?115:0;
        options.replay_music=flags==3?128:67;
        native.set_options(options);
        ref.w32(0x59d4a8,output);
        ref.w32(user+0x6ec,options.music_on);
        ref.w32(user+0x6f0,options.music);
        ref.w32(user+0x6fc,options.replay_music_on);
        ref.w32(user+0x700,options.replay_music);
        ref.w32(scene+0xd8c,replay?2:0);
        ref.w32(display+0x20,replay?2:0);
        native.begin_run(RaceMusic::Race,1,replay);
        request(0x2cfee0,10);
        native.start();
        request(0x2cfee0,12);
        native.begin_run(RaceMusic::License,-1,replay);
        request(0x370ee0,12);
        if(replay) {
            cue=-1;
            ref.w8(display+0x2f,0);
            ref.w8(display+0x35,0);
            ref.w32(display,0x5d2cf0); // RaceLicenseDisplay
            ref.call(0x3555b0,{Arg::ptr(display),Arg::integer(0)});
            if(cue<10)throw FormatError("Missing license replay cue");
            native.finish();
            request(0x370ee0,cue);
        } else for(int grade=0;grade<=3;++grade) {
            // 380538/380780. --boundary test-result checks the queue
            // at dispatch, including ties and both failure paths.
            native.license_result(grade);
            request(0x370ee0,21+grade);
        }
        native.begin_run(RaceMusic::Challenge,-1,replay);
        request(0x348b30,12);
        for(int code:{-2,-1,0,2,3,4}) {
            cue=-1;
            ref.w32(manager+0x88,code);
            ref.call(0x38ca20,{Arg::ptr(display)});
            if(cue<10)throw FormatError("Missing Challenge result cue");
            native.finish(code);
            request(0x348b30,cue);
            ++verdicts;
        }
    }
    std::cout<<"music-requests="<<check.step<<" playlist="<<starts<<" muted="<<muted
             <<" challenge-cues="<<verdicts<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && starts && muted?0:1;
}

// Send the same 36AE20 packet through 3476D8, controlling only the
// positions, listener and master. Compare right before 42DDB8. The
// separate pool and output checks cover the driver below that point.
struct BikeMix {
    using F=tt::motion::F;
    Ee backend;
    gt3r::Vfs vfs;
    gt3r::VoiceMixer voices;
    audio::SoundDriver output{voices};
    std::shared_ptr<audio::SoundLibrary> library;
    std::shared_ptr<audio::RaceMix> mix=std::make_shared<audio::RaceMix>();
    std::unique_ptr<audio::CarSound> car;
    Boundary& check;
    u32 bike=0,slot=0,base=0;
    unsigned row=0,sends=0,nonzero=0,shots=0;
    bool events;
    float worst=0;
    static constexpr u32 packet=0x81000;
    BikeMix(Boundary& c,gt3r::Volume& volume,bool one_shots):vfs(&volume),library(std::make_shared<audio::SoundLibrary>(vfs)),check(c),events(one_shots) {
        tt::load_snapshot(backend,c.ram);
        mix->tables=tt::race::sound_tables();
        voices.set_surround_cue(true);
        backend.hle(0x346c70,[](Ee& cpu){cpu.fpr[0]=F(1.f).bits;},"Effects volume");
        mix->wheel_mask=events?0:0x3ff;
        for(unsigned i=0;i<11;++i)backend.w8(0x794e60+i,mix->wheel_mask>>i&1);
        backend.hle(0x42ddb8,[this](Ee& cpu) {
            const auto at=cpu.a(0);
            const bool instant=at<bike || at>=bike+0xb48;
            if(instant && !events)return;
            const auto send=output.race_input(row++);
            const unsigned offset=instant?0x2000+cpu.r32(at+8):at-bike;
            check.difference("one-shot",slot,offset,send.once,instant);
            shots+=instant;
            const unsigned bank=1+(cpu.r32(at)-base)/0x18;
            check.difference("held bank",slot,offset,send.bank==library->effect_bank(bank),1);
            check.difference("held program",slot,offset,send.program,cpu.r32(at+8));
            unsigned k=0;
            for(auto value:{send.params.left,send.params.right,send.params.pitch}) {
                const F ref=F::raw(cpu.fpr[12+k]);
                const float delta=std::abs(value-ref.host());
                worst=std::max(worst,delta);
                if(!(delta<=.00001f*std::max(1.f,std::abs(ref.host()))))
                    check.difference(k==2?"held pitch":k==1?"held R":"held L",slot,offset,F(value).bits,ref.bits);
                ++k;
            }
            ++sends;
            nonzero+=cpu.a(1)>0;
        },"Motorcycle send");
    }
    void start(unsigned rider,u32 entry,u32 course_bank) {
        slot=rider;
        bike=entry+0x48c0;
        base=course_bank;
        car=std::make_unique<audio::CarSound>(vfs,voices,&output,library);
        car->set_mix(mix);
        for(unsigned i:{0x1c,0x2c0,0x3fc,0x4c4,0x664,0x804,0x9a4})
            backend.call(0x346e48,{Arg::ptr(bike+i)});
        for(unsigned i=0;i<5;++i)backend.w32(bike+0x4b0+4*i,0);
        for(unsigned i=0;i<4;++i)for(unsigned j=0;j<11;++j)backend.w32(bike+0x638+0x1a0*i+4*j,0);
    }
    void step(u32 at,audio::CarSoundState state,unsigned tick,unsigned view,bool focus) {
        for(u32 i=0;i<0x2f0;i+=4)backend.w32(packet+i,check.ref.r32(at+i));
        const unsigned mode=tick%3;
        backend.w32(0x59d4a8,mode);
        backend.call(0x3469f8,{}); // select all three microphones for the new output
        mix->mode=audio::OutputMode(mode);
        mix->master=float(1+tick%4)*.25f;
        backend.wf(0x583fc8,mix->master);
        using Kind=audio::SoundListener::Kind;
        audio::SoundListener eye;
        eye.kind=view<2?Kind::InCar:view<4?Kind::Chase:Kind::Other;
        // World coordinates in the listener frame. Camera space in TT
        // has negative z ahead. The port's listener uses forward depth.
        auto place=[&](unsigned i,float x,float z) {
            backend.wf(packet+i,x);
            backend.wf(packet+i+8,-z);
            return race::Vec3{x,0,z};
        };
        state.velocity={};
        // The 47 held sends need all but one record. Isolate one-shots
        // so a simultaneous hit and upshift cannot preempt a send.
        if(!events) {
            state.contact=state.blow_off=state.scrape_hit=0;
            state.shift_change=false;
        }
        for(unsigned i=0;i<3;++i) {
            const float z=view==0?std::array<float,3>{1.25f,.01f,-1.25f}[i]:float(int(tick%29)-14);
            const float x=view==0?0.f:float(int(tick%11)-5);
            state.position=place(0x10+i*16,x,z);
        }
        for(unsigned i=0;i<4;++i)
            state.wheels[i].position=place(0xb0+i*0x80,float(int(tick%7)-3),float(int(tick%17)-8));
        // Reset note allocation only. The effect envelopes and side
        // inversion flags remain live across all 96 updates per rider.
        output.stop_all();
        car->update(state,eye,focus);
        row=0;
        backend.call(0x3476d8,{Arg::ptr(bike),Arg::ptr(packet)});
        if(!events)check.difference("held sends",slot,tick,row,47);
        else if(row<48)check.difference("extra send",slot,tick,output.race_input(row).program,-1);
    }
};

int race_sound(Boundary& check,tt::race::Session& session,gt3r::Volume& volume) {
    BikeMix backend(check,volume,false),effects(check,volume,true);
    using tt::motion::F;
    auto& ref=check.ref;
    const auto c=check.race.conductor,manager=ref.r32(c),scene=ref.r32(manager+0x84);
    const auto camera=ref.r32(scene+0xd80);
    const auto mix=tt::race::sound_tables();
    for(unsigned row=0;row<mix.gain.size();++row)for(unsigned k=0;k<mix.gain[row].size();++k) {
        ref.call(0x3a0ae8,{Arg::integer(row),Arg::integer(k),Arg::integer(1)});
        check.difference("mix gain",row,k,F(mix.gain[row][k]).bits,ref.fpr[0]);
    }
    std::array<std::array<u32,3>,4> wheel{};
    u32 packet=0,location=0,view=0,mode=0;
    // Supply the listener's mode at the return from its virtual getter.
    // Keep TT's target selection, channel remap and all level readers.
    ref.probe(0x36b1d4,[&](Ee& e){e.set_v0(mode);});
    unsigned rows=0;
    ref.probe(0x36b9b0,[&](Ee& e) {
        const u32 i=e.r32(e.g32(29)+0x324);
        for(unsigned j=0;j<3;++j)wheel.at(i)[j]=e.r32(e.a(0)+4*j);
        ++location;
    });
    ref.probe(0x36b428,[](Ee& e){e.fpr[22]=F(1.f).bits;}); // stationary sources
    ref.probe(0x36b420,[&](Ee& e){view=e.a(0);});
    ref.hle(0x3476d8,[&](Ee& e){packet=e.a(1);},"TT sound packet before mixing");
    unsigned audible=0,cleared=0,shifts=0,scrape_gates=0,scrape_reads=0,motion_steps=0;
    ref.probe(0x36b608,[&](Ee& e) {
        ++scrape_gates;
        if(e.fpr[30])++motion_steps;
    });
    ref.probe(0x36b614,[&](Ee&){++scrape_reads;});
    for(unsigned slot=0;slot<check.race.count;++slot) {
        const auto b=check.race.bike(slot),f=b+0x104,entry=check.race.entry(check.ram,slot);
        auto& bike=session.field.bikes[slot];
        auto& s=bike.state;
        tt::race::BikeSound source;
        backend.start(slot,entry,ref.r32(scene+0xe224));
        effects.start(slot,entry,ref.r32(scene+0xe224));
        ref.w32(entry+0x48c0,0);
        ref.w32(entry+0x48c4,1);
        const auto model=ref.r32(entry+0x4840);
        std::array<F,3> depths;
        const auto number=[&](u32 i,float x){s.put(i,x);ref.w32(f+i,s(i).bits);};
        const auto byte=[&](u32 i,int v){s.byte(i,v);ref.w8(f+i,v);};
        for(unsigned tick=0;tick<96;++tick) {
            ++check.step;
            const auto phase=tick%8;
            mode=(tick/3)%4;
            ref.w32(0x59d4a8,tick%3); // mono, stereo, Pro Logic II
            const bool quiet=tick%11==0;
            const bool target=slot<unsigned(session.rules.players) && !quiet;
            const bool pylons=tick%4!=0;
            session.field.penalties.max_objects=pylons;
            ref.w8(c+0x23926,pylons);
            ref.call(0x2f4a90,{Arg::ptr(b)});
            s.number(0x624,tt::motion::last_hit(bike.input()));
            auto hit=[&](unsigned kind,float strength) {
                session.field.report_contact(slot,kind,9,F(strength));
                ref.call(0x2f4ab0,{Arg::ptr(b),Arg::integer(kind),Arg::integer(9),Arg::flt(strength)});
            };
            if(phase==0 || phase==6)hit(2,20);
            if(phase==1 || phase==5)hit(0,3000);
            if(phase==2 || phase==7)hit(1,.26f);
            if(phase==3)hit(0,1499);
            if(phase==5)hit(2,-30);
            if(phase==6)hit(0,9000);
            if(phase==7)hit(0,2100);
            check.difference("impact in",slot,0x624,s(0x624).bits,ref.r32(f+0x624));
            byte(0x540,1+tick/7%5);
            byte(0x620,100);
            byte(0x621,60);
            byte(0x69d,tick%2?2:1);
            const unsigned fallen=tick==44?1:(tick>44 && tick<53?2:0);
            s.half(0x69e,fallen);
            ref.w16(f+0x69e,fallen);
            number(0x470,float(tick%4)*.25f);
            for(u32 i=0;i<3;++i) {
                depths[i]=F((tick%8<6?.002f:.025f)*(i+1));
                ref.wf(model+0x3568+4*i,depths[i].host());
                number(0x80c+4*i,0.f);
                number(0x7f0+4*i,i?0.f:std::array{0.f,.009f,.01f,.0101f,1.f,-2.f}[tick%6]);
            }
            number(0x55c,(tick%2?1.f:-1.f)*(10+2.f*tick));
            number(0x5bc,.125f);
            number(0x5c0,float(tick%5)*.125f);
            for(unsigned i=0;i<2;++i) {
                const auto w=0x60+i*0xf4,point=0x720+0x34*i,before=0x8b8+12*i;
                byte(w+0x89,(tick+3*i)%24);
                byte(w+0xb3,tick<48?6:0);
                number(w+0xb4,i?.625f:.25f);
                number(w+0xb8,i?.375f:.5f);
                number(w+0x20,i?-39.f:24.f);
                number(point,100+12.f*i);number(w+0x8c,3.f+2*i);number(point+8,100.f-4*i);
                for(unsigned k=0;k<3;++k)number(before+4*k,10.f*(i+1)+k);
            }
            packet=location=0;
            ref.call(0x36ae20,{Arg::ptr(entry),Arg::ptr(camera),Arg::integer(quiet)});
            if(!packet || location!=4 || view>=mix.gain.size())throw FormatError("Incomplete TT sound packet");
            const auto a=source.step(bike,session.entries[slot],target,depths);
            const bool focus=slot<unsigned(session.rules.players);
            backend.step(packet,a,tick,view,focus);
            effects.step(packet,a,tick,view,focus);
            auto compare=[&](const char* name,u32 off,float value) {
                const auto actual=F::raw(ref.r32(packet+off)).host();
                if(!(std::abs(actual-value)<=.00001f*std::max(1.f,std::abs(value))))
                    check.difference(name,slot,off,F(value).bits,F(actual).bits);
            };
            const auto& gain=mix.gain.at(view);
            rows|=1u<<view;
            const auto row=mode<2?!focus:mode==2?2+!focus:4;
            check.difference("sound view",slot,mode,row,view);
            compare("surround gain",8,view==1 && tick%3==2?1.3f:1.f);
            check.difference("sound fade",slot,0,source.fade,ref.r32(entry+0x48c0));
            check.difference("sound gear",slot,4,source.gear,ref.r32(entry+0x48c4));
            const auto shift=ref.r32(0x59d4a8)==2?.75f:1.f;
            compare("shift",0x2e4,view==0 && a.shift_change?shift:0.f);
            if(a.wind_pitch>=0)check.difference("wind rpm",slot,0x60,F(a.wind_pitch).bits,ref.r32(packet+0x60));
            compare("engine",0x4c,gain[0]*a.engine_level/64*a.bank_gain);
            compare("exhaust",0x74,gain[1]*a.exhaust_level/64*a.bank_gain);
            for(int k=0;k<3;++k)
                compare("impact out",0x2b4+4*k,k==a.contact_kind?a.contact*mix.params.clash_scale*gain[5]:0.f);
            check.difference("impact consumed",slot,0x624,s(0x624).bits,ref.r32(f+0x624));
            audible+=a.contact>0;
            cleared+=a.contact>0 && a.contact_kind==2;
            shifts+=a.shift_change;
            for(unsigned i=0;i<4;++i) {
                const auto& t=a.wheels[i];
                const auto& p=t.position;
                unsigned k=0;
                for(float v:{p.x,p.y,p.z}) {
                    check.difference("wheel position",slot,i*12+k*4,F(v).bits,wheel[i][k]);
                    ++k;
                }
                const bool paved=t.surface==0 || (t.surface>=7 && t.surface<=9) || t.surface==12;
                const auto surface=t.surface;
                auto slip=[&](const char* name,u32 offset,int column,bool active) {
                    compare(name,offset+0x80*i,active?t.slip*gain[column]:0.f);
                };
                slip("squeal",0xd4,11,paved);
                slip("rain",0xe4,10,surface==6 || surface==20 || surface==22);
                slip("loose",0xec,14,surface==5);
                slip("off skill",0xf4,13,surface>=2 && surface<=4);
                slip("pebble",0xfc,14,surface==13);
                slip("sand",0x104,14,surface==14);
                slip("rumble",0x10c,6,surface==1 || surface==21);
                slip("rumble 2",0x114,6,surface==10);
                slip("rumble 3",0x11c,6,surface==11);
                const auto width=.5f+.5f*std::clamp((t.width-.135f)/.22f,0.f,1.f);
                const float v=t.rim_speed/100;
                compare("road",0xdc+0x80*i,paved && t.rolling?gain[9]*std::min(1.f,width*v*v):0.f);
            }
            const auto& q=mix.params;
            compare("rush",0x80,gain[7]*std::min(q.incar_max,q.incar_gain*a.drag*a.speed*a.speed*
                    (1-q.wind_share*a.cabin_wake)*a.rush_gain));
            compare("wind",0x58,gain[8]*std::min(q.wind_max,q.wind_gain*a.drag*a.speed*a.speed*
                    (1-q.wind_share*a.slipstream)));
        }
    }
    std::cout<<"moving="<<motion_steps<<" scrape-reads="<<scrape_reads<<" scrape-gates="<<scrape_gates<<" oneshots="<<effects.shots<<" peak="<<effects.worst<<" sends="<<backend.sends<<" live="<<backend.nonzero<<" largest="<<backend.worst<<" sound-packets="<<check.step<<" impacts="<<audible<<" pylons="<<cleared
             <<" shifts="<<shifts<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && audible && cleared && (rows&0x15)==0x15 &&
        (check.race.count==unsigned(session.rules.players) || rows==0x1f)?0:1;
}
} // namespace ttcheck
