// Compare the CameraOnBoard update and placement together. The camera,
// its virtual dispatch and its model mounts are from the loaded US scene.
#include "tt_boundary.h"
#include "tt_collision.h"
#include "tt_rider.h"
#include "tt/bike_view.h"
#include "tt/bike_cues.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/race/replay_effects.h"
#include "race/sun_glare.h"

namespace ttcheck {
void clear_camera(Ee& e,u32 camera) {
    camera_fields([&](u32 off){e.w32(camera+off,0);});
    e.w32(camera+0x290,0);
    e.w32(camera+0x294,0x10000);
    e.w32(camera+0x2a8,0);
}

void check_projection(Boundary& check,const string& name,u32 manager,u32 p,u32 destination,u32 expected) {
    using gt3r::diff::Arg;
    auto& e=check.ref;
    e.w32(manager+0xa4c,p);
    e.call(0x473178,{Arg::integer(1)});
    e.call(0x4751fc,{});
    e.call(0x31be88,{Arg::ptr(manager),Arg::flt(0.f)});
    e.call(0x4752f8,{Arg::ptr(destination)});
    check.difference(name,p,0x14,expected,e.r32(destination+0x14));
    e.call(0x473178,{Arg::integer(0)});
}

int camera_motion(Boundary& check) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    using gt3r::FormatError;
    auto& cpu=check.ref;
    const u32 b=check.race.bike(),f=b+0x104,v=check.race.conductor+0x20900;
    const u32 m=cpu.r32(check.race.conductor),manager=cpu.r32(cpu.r32(m+0x84)+0xd80);
    const u32 count=cpu.r32(manager+0xa48);
    if(!count || count>2 || count>check.race.count)throw FormatError("Missing race screens");
    const auto view=[&](u32 p){return cpu.r32(manager+0x154+0x1b4*p);};
    for(u32 p=0;p<count;++p) {
        const u32 cam=view(p);
        if(!cam || cpu.r32(cam)!=0x5c9c00 || !cpu.r32(cam+0x190) ||
           cpu.r32(cpu.r32(cam+0x190)+0x18)!=check.race.bike(p) || cpu.r32(cam+0x1c8)!=manager+4)
            throw FormatError("Capture an active on-board view for each player");
    }
    const u32 camera=view(0);
    tt::enable_rider_rotations(cpu);
    // VU scratchpad acquire/release. Keep the original matrix stack.
    for(u32 pc:{0x46e150,0x46e1b0})cpu.hle(pc,[](Ee&){},"Camera lock");
    const auto mounts=[&](u32 cam) {
        const u32 model=cpu.r32(cpu.r32(cam+0x190)+0x4840),table=cpu.r32(model+8);
        const u32 info=cpu.call(cpu.r32(table+0x5c),{Arg::ptr(model+cpu.r16(table+0x58))}).v0.lo;
        const u32 data=cpu.r32(info+0x44),n=cpu.r32(info+0x40);
        if(n<21 || !data)throw FormatError("Missing on-board mounts");
        return tt::motion::Record{{cpu.host_ptr(data,n*32),n*32}};
    };
    const std::array anchors{mounts(camera),mounts(view(count-1))};
    u32 ptr=0;
    const auto road=tt::read_road(cpu,check.race.conductor,ptr);
    const gt4r::sim::RoadGround ground(road);
    const auto record=[&](u32 p,u32 len){return tt::motion::Record{{cpu.host_ptr(p,len),len}};};
    const auto put=[&](u32 p,float value){cpu.w32(p,F(value).bits);};
    constexpr u32 control=0x8e000,subject=0x8f000;
    for(u32 i=0;i<0x100;i+=4) {
        cpu.w32(control+i,0);
        cpu.w32(subject+i,0);
    }
    // Exercise the manager above the camera, with the recorded bike states.
    // Both views must use the same draw stream in slot order.
    const u32 seed=manager+4;
    const u32 track=cpu.r32(cpu.r32(m+0x80)+4);
    const bool marks=cpu.r32(cpu.r32(track+0xb0)+0x34)!=0;
    tt::view::OnBoard live;
    live.reset(marks);
    cpu.call(0x5357e8,{Arg::ptr(seed)});
    if(marks)cpu.call(0x5357f8,{Arg::ptr(seed)});
    for(u32 p=0;p<count;++p)clear_camera(cpu,view(p));
    tt::motion::Fields q(0x2c4);
    std::array<tt::view::Selection,2> controls{};
    const auto screen=cpu.r32(manager+0xa4c);
    for(u32 p=0;p<count;++p) {
        if(cpu.r32(view(p)+0x184)!=1)throw FormatError("Start camera controls in chase");
    }
    u32 samples=0,switches=0,projections=0;
    for(u32 i=0;i<180;++i) {
        check.step=i;
        for(u32 p=0;p<count;++p) {
            const u32 state=check.race.bike(p)+0x104;
            auto& c=controls[p];
            // Holding PlayView across two ticks must only switch once.
            const auto pad=cpu.r32(manager+0xf8+p*0x1b4);
            const auto t=i+7*p;
            const u32 keys=(t%24<2?2:0) | (t%31>=21?1:0) | (t%23<6?0x4000:0) | (t%27>19?0x8000:0);
            cpu.w32(pad+0x198,1);
            cpu.w32(pad+0x1a4,c.previous);
            cpu.w32(pad+0x174,keys);
            const auto last=c.camera;
            c.select(keys,3);
            switches+=last!=c.camera;
            cpu.w8(state+0x69d,(i+9*p)%24<11?2:0);
            live.step(p,record(state,0x90c),record(v+p*0x30,0x30),c.views[c.camera],c.rear,
                      keys&0x4000,keys&0x8000,c.changed);
        }
        cpu.call(0x31b7f0,{Arg::ptr(manager),Arg::ptr(m),Arg::ptr(check.race.conductor),Arg::integer(1)});
        for(u32 p=0;p<count;++p) {
            const auto& c=controls[p];
            const auto cam=view(p);
            live.filters[p].configure(q,c.views[c.camera],c.rear);
            const auto eye=tt::view::place(record(check.race.bike(p),0xa10),record(v+p*0x30,0x30),
                                           q.read(),anchors[p],ground,0);
            check.difference("mount",p,0x184,c.views[c.camera],cpu.r32(cam+0x184));
            check.difference("rear",p,0x297,c.rear,cpu.r8(cam+0x297));
            check.difference("lens",p,0xc,eye.lens.bits,cpu.r32(cam+0xc));
            check.difference("scale flag",p,0x292,eye.scaled,cpu.r8(cam+0x292));
            check.difference("zoom",p,0x24,eye.zoom().bits,cpu.r32(cam+0x24));
            const auto pose=eye.pose(true);
            const F plane=F::raw(cpu.r32(manager+0xa80+0x44))*F::raw(cpu.r32(cam+0x1c));
            check.difference("near",p,0x1c,F(pose.near).bits,plane.bits);
            check.difference("eye x",p,0x10,F(pose.eye.x).bits,cpu.r32(cam+0x10));
            check.difference("eye y",p,0x14,F(pose.eye.y).bits,cpu.r32(cam+0x14));
            check.difference("eye z",p,0x18,F(pose.eye.z).bits,cpu.r32(cam+0x18));
            check_projection(check,"vertical projection",manager,p,subject,eye.vertical_scale().bits);
            ++projections;
            camera_fields([&](u32 off) {
                check.difference("view "+std::to_string(off),p,off,q.read().word(off),cpu.r32(view(p)+off));
                ++samples;
            });
        }
        check.difference("manager draw",0,0,live.random.s,cpu.r32(seed));
    }
    cpu.w32(manager+0xa4c,screen);
    for(u32 i=0;i<0x100;i+=4)cpu.w32(subject+i,0);
    clear_camera(cpu,camera);
    gt4r::ProgramRandom random{cpu.r32(seed),true};
    tt::view::Filters filters{};
    constexpr int sequence[]{0,6,1,6,0,25,20,2,3,4,5,7,14,18,1,0};
    constexpr u32 steps=std::size(sequence)*60;
    u32 words=0,matrices=0,hits=0;
    for(u32 i=0;i<steps;++i) {
        check.step=i;
        const int id=sequence[i/60];
        const bool back=i%41>=29,left=i%37<9,right=i%23>=17;
        cpu.w32(camera+0x184,id);
        cpu.w8(control+0x18,back);
        cpu.w8(control+0x1a,left);
        cpu.w8(control+0x1b,right);
        cpu.w8(f+0x69d,i%61>=20?2:0);
        cpu.w32(v+0x24,i%13==5);
        put(v+0x1c,i%3?(int(i%17)-8)*.03125f:0.f);
        put(v+0x20,i%3?(int(i%11)-5)*.0625f:0.f);
        put(f+0x574,(int(i%47)-23)*.25f);
        put(f+0x578,(int(i%31)-15)*.5f);
        put(f+0x580,(int(i%83)-41)*1.25f);
        for(u32 w=0;w<4;++w) {
            put(b+0x164+w*0xf4+0x34,(int((i+w)%11)-5)*.125f);
            put(b+0x164+w*0xf4+0x38,(int((i+w)%7)-3)*.25f);
        }
        const tt::view::Vec3 d{F(float(i%43)/52),F(float(i%13)/220),F(float(i%5)/57)};
        cpu.w32(subject+0x14,d.x.bits);
        cpu.w32(subject+0x18,d.y.bits);
        cpu.w32(subject+0x1c,d.z.bits);
        filters.advance(record(f,0x90c),record(v,0x30),d,id,back,left,right,random);
        filters.configure(q,id,back);
        const auto native=tt::view::place(record(b,0xa10),record(v,0x30),q.read(),anchors[0],ground);
        cpu.call(0x323068,{Arg::ptr(camera),Arg::ptr(control),Arg::ptr(control),Arg::ptr(subject)});
        check.difference("mount lens",id,0xc,native.lens.bits,cpu.r32(camera+0xc));
        check.difference("mount scale flag",id,0x292,native.scaled,cpu.r8(camera+0x292));
        auto compare=[&](u32 offset) {
            check.difference("camera "+std::to_string(offset),id,offset,q.read().word(offset),cpu.r32(camera+offset));
            ++words;
        };
        camera_fields(compare);
        check.difference("camera draw",id,0,random.s,cpu.r32(seed));
        if(cpu.r32(camera+0x29c))++hits;
        for(int k=0;k<4;++k) {
            const auto col=native.matrix.c[k];
            u32 offset=0x100+16*k;
            for(auto component:{col.x,col.y,col.z}) {
                check.difference("eye",id,offset,component.bits,cpu.r32(camera+offset));
                offset+=4;
                ++matrices;
            }
        }
    }
    std::cout<<"camera="<<steps<<" filters="<<words<<" components="<<matrices<<" hits="<<hits
             <<" views="<<count<<" manager="<<samples
             <<" switches="<<switches<<" projections="<<projections<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// 2CEE58 advances the field of lenses. 2D2000 applies its camera
// and play-mode tests separately from the course environment flags.
int replay_effects(Boundary& check,gt3r::Volume& volume,gt4r::db::SpecDb& db) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    namespace scene=gt4r::course;
    auto& cpu=check.ref;
    const auto race=cpu.r32(cpu.r32(check.race.conductor)+0x84);
    const auto env=cpu.r32(cpu.r32(cpu.r32(cpu.r32(race+0x6c)+0x80)+4)+0x80);
    constexpr u32 manager=0x80000,buffer=0x80100;
    cpu.w32(race+0xe54,manager);
    cpu.w32(race+0xe58,buffer);
    struct End {};
    auto run=[&](u32 pc) {
        try {cpu.call(pc);throw gt3r::FormatError("Post effect passed its stop");}
        catch(const End&) {}
    };
    // Use the caller's seed and both fills, including the one before
    // the circuit's parameters replace the default rates.
    cpu.probe(0x2ce738,[&](Ee& e){e.set32(19,race);});
    cpu.probe(0x2ce770,[](Ee&){throw End{};});
    bool haze=false,vignette=false;
    u32 flags=0;
    cpu.probe(0x2d22a0,[&](Ee& e){e.set32(18,env);e.set32(2,flags);});
    cpu.probe(0x2d22b8,[&](Ee&){haze=true;throw End{};});
    cpu.probe(0x2d22d4,[&](Ee&){haze=false;throw End{};});
    cpu.probe(0x2d24a4,[&](Ee& e){e.set32(17,race);e.set32(18,env);});
    cpu.probe(0x2d24e0,[&](Ee&){vignette=true;throw End{};});
    cpu.probe(0x2d253c,[&](Ee&){vignette=false;throw End{};});
    unsigned tracks=0,fields=0,words=0,lenses=0,rings=0,focus=0;
    for(const auto& track:db.courses()) {
        const auto bytes=tt::require(volume,"crs/"+track.label);
        auto file=scene::CourseFile::parse(bytes);
        const auto raw=file.section(bytes,scene::kSlotEnv);
        if(raw.size()<0x978 || gt3r::rd32(raw,0xb0)>800)throw gt3r::FormatError("Short or invalid environment");
        std::copy_n(raw.data(),0x978,cpu.host_ptr(env,0x978));
        auto light=gt3r::race::SunParams::from_env0(raw);
        run(0x2ce738);
        // The EE prepares even disabled fields. Test their initialized
        // values here and check the actual enable bit at draw time below.
        auto enabled=light;
        enabled.haze=true;
        gt3r::race::HeatHaze drift;
        drift.setup(enabled);
        check.difference("lens count",tracks,0x30,drift.particles().size(),cpu.r32(manager+0x30));
        fields+=light.haze;
        for(int frame=0;frame<8;++frame) {
            for(size_t i=0;i<drift.particles().size();++i) {
                const auto& p=drift.particles()[i];
                u32 node=buffer+32*i;
                for(int k=0;k<3;++k) {
                    const float xyz[]={p.x,p.y,p.z},rate[]={p.vx,p.vy,p.vz};
                    check.difference("haze center",i,4*k,F(xyz[k]).bits,cpu.r32(node+4*k));
                    check.difference("haze drift",i,16+4*k,F(rate[k]).bits,cpu.r32(node+16+4*k));
                    words+=2;
                }
            }
            cpu.call(0x4645d8,{Arg::ptr(manager)});
            drift.step();
        }
        gt4r::race::ReplayEffects effects;
        effects.setup(light);
        for(int bits=0;bits<32;++bits) {
            ++check.step;
            const bool replay=bits&1,halves=bits&2;
            flags=bits&4?0x2000:0;
            cpu.w32(race+0xd8c,replay);
            run(0x2d22a0);
            run(0x2d24a4);
            gt4r::race::ViewPose pose;
            pose.haze=flags!=0;
            pose.depth_of_field=true;
            pose.focus=.5f;
            pose.f_number=2.f;
            gt4r::race::ReplayEffectSettings options;
            options.haze=bits&8;
            options.vignette=bits&16;
            gt3r::render::DrawOptions draw;
            effects.apply(draw,pose,gt3r::render::Mat4::identity(),{replay,halves},options,1000.f);
            check.difference("haze switch",tracks,0x10,bool(draw.haze),haze && !halves && options.haze);
            check.difference("vignette switch",tracks,0x10,bool(draw.vignette),vignette && !halves && options.vignette);
            check.difference("depth",tracks,0x938,draw.dof.on,replay && !halves);
            if(draw.dof.on)check.difference("nearest focus",tracks,0x938,F(draw.dof.focus).bits,cpu.r32(env+0x938));
            lenses+=draw.haze!=nullptr;
            rings+=draw.vignette!=nullptr;
            focus+=draw.dof.on;
        }
        ++tracks;
    }
    std::cout<<"courses="<<tracks<<" haze="<<fields<<" words="<<words<<" settings="<<check.step
             <<" lenses="<<lenses<<" vignettes="<<rings<<" focus="<<focus
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// Use the live camera and sponsor objects. Stop at the GS mask setter
// or the skip-entrant branch, before the model submits any packets.
int ghost_display(Boundary& check) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    using gt3r::FormatError;
    using tt::view::Vec3;
    auto& e=check.ref;
    const auto c=check.race.conductor,m=e.r32(c),scene=e.r32(m+0x84);
    const auto camera=e.r32(e.r32(scene+0xd80)+0x154),table=e.r32(e.r32(m+0x60)+8);
    if(check.race.count<2 || e.r32(camera)!=0x5c9c00)throw FormatError("Use a race with an on-board camera and two or more bikes");
    const auto entry=e.r32(table+4),b=e.r32(entry+0x18),s=b+0x104;
    const auto first=e.r32(table),live=e.r32(first+0x18)+0x104;
    if(e.r32(camera+0x190)!=first || !e.r32(entry+0x4848))throw FormatError("Need a visible second entrant and player-one view");
    const auto record=[&](u32 a,u32 n){return tt::motion::Record{{e.host_ptr(a,n),n}};};
    const tt::motion::Input bike{record(s,0xa00),record(e.r32(b+0x10),0x100),{},{},{}};
    const auto player=record(live,0xa00);
    const auto put=[&](u32 a,float v){e.w32(a,F(v).bits);};
    constexpr u32 stack=0x84000,frame=0x579534;
    tt::enable_rider_rotations(e);
    for(u32 pc:{0x46e150,0x46e1b0})e.hle(pc,[](Ee&){},"Camera lock");
    e.w32(stack+0x4a0,e.r32(first+0x4840));
    e.w32(stack+0x130,entry+0x4840);
    e.w32(frame+0x78,0);
    e.w32(scene+0xe410,0);
    e.w32(scene+0xf1d4,0);
    e.w8(s+0x461,1);
    struct Stop {};
    int mask=0;
    e.probe(0x2d3d6c,[&](Ee& cpu){
        cpu.set32(18,scene);
        cpu.set32(20,stack+0x130);
        cpu.set32(21,b);
        cpu.set32(29,stack);
    });
    e.probe(0x473df0,[&](Ee& cpu){mask=int(cpu.g32(4));throw Stop{};});
    e.probe(0x2d482c,[](Ee&){throw Stop{};});
    u32 samples=0,seen=0,clipped=0,matched=0,remounted=0;
    const auto test=[&](Vec3 eye,bool display=true,bool quiet=false) {
        ++check.step;
        e.w32(m+0xe0,display);
        e.w8(c+0x20a2d,quiet);
        e.w32(camera+0x10,eye.x.bits);
        e.w32(camera+0x14,eye.y.bits);
        e.w32(camera+0x18,eye.z.bits);
        const int mode=tt::motion::draw_mode(bike.state,true,display,quiet);
        const int ref=int(e.call(0x30e928,{Arg::ptr(b)}).v0.lo);
        check.difference("display mode",1,0x461,mode,ref);
        const bool pass=ref>=2 && e.call(0x324dc8,{Arg::ptr(camera),Arg::ptr(0),Arg::ptr(entry)}).v0.lo;
        if(ref==2 && !pass)++clipped;
        const bool field=check.step&1,odd=check.step&2;
        e.w32(frame+0x28,field);
        e.w32(scene+0xe3dc,odd);
        mask=-1;
        if(ref>=2) {
            try {e.call(0x2d3d6c);}
            catch(Stop&) {}
        }
        if(ref==2 && mask<0)++matched;
        if(ref==3 && mask>0)++remounted;
        for(bool mounted:{false,true}) {
            const bool show=tt::view::ghost_visible(mode,bike,player,mounted?&eye:nullptr);
            // The independent solo session keeps F+470 in GhostLap.
            // Its explicit offset must give the same mask as the EE slot.
            const auto fraction=bike.state(0x470);
            put(s+0x470,0.f);
            const bool separate=tt::view::ghost_visible(mode,bike,player,mounted?&eye:nullptr,fraction);
            e.w32(s+0x470,fraction.bits);
            check.difference("solo display fraction",1,0x470,separate,show);
            check.difference(mounted?"mounted mask":"race mask",1,0x69e,
                             show?(field?1:odd?3:4):0,mask>0 && (!mounted || pass)?mask:0);
            ++samples;
            if(show)++seen;
        }
    };
    for(unsigned i:{0x4dc,0x486,0x487})e.w8(s+i,0);
    e.w16(s+0x69e,0);
    for(u32 o:{0x470,0x7f0,0x7f4,0x7f8,0x80c,0x810,0x814,0x588,0x58c,0x590,0x824,0x828,0x82c}) {
        put(s+o,0);
        put(live+o,0);
    }
    const Vec3 away{F(6.f),F(.5f),F{}};
    for(float t:{0.f,.25f,.5f,1.f}) {
        put(s+0x470,t);
        for(u32 o:{0x7f0,0x7f4,0x7f8,0x80c,0x810,0x814}) {
            for(float v:{0.f,-0.f,.000001f,-.01f,.4f}) {
                put(s+o,v);
                test(away);
            }
            put(s+o,0);
        }
    }
    put(live+0x7f4,1);
    for(int timer:{-180,-1,0,1,180}) {
        e.w16(s+0x69e,gt3r::u16(timer));
        for(int state:{0,1,2,3})for(int kind=0;kind<=9;++kind)for(int flag=0;flag<8;++flag) {
            e.w8(s+0x486,state);
            e.w8(s+0x487,kind);
            e.w8(s+0x4dc,flag&4);
            test(away,flag&1,flag&2);
        }
    }
    for(unsigned i:{0x4dc,0x486,0x487})e.w8(s+i,0);
    e.w16(s+0x69e,0);
    put(s+0x470,0.f);
    const auto p=bike.params;
    const F w=p(8)*F(.5f)+F::raw(0x3d23d70a),h=p(12)+F::raw(0x3d23d70a);
    const F front=-(p(0)+p(0x50)+F::raw(0x3d4ccccc)),back=p(4)-p(0x50)+F::raw(0x3d4ccccc);
    for(int delta=-2;delta<=2;++delta) {
        for(F a:{w,-w})test({F::raw(a.bits+delta),F(.3f),{}});
        for(F a:{front,back})test({{},F(.3f),F::raw(a.bits+delta)});
        test({{},F::raw(h.bits+delta),{}});
    }
    for(int i=0;i<12;++i) {
        const float x=i?132.25f:0.f,y=i?-13.75f:0.f,z=i?61.f:0.f;
        put(s+0x470,(i%4)*.25f);
        put(s+0x7f0,x);put(s+0x7f4,y);put(s+0x7f8,z);
        put(s+0x80c,x+i*.04f);put(s+0x810,y);put(s+0x814,z+i*.015f);
        put(s+0x588,i*.016f);put(s+0x58c,i*-.107f);put(s+0x590,i*.57f);
        put(s+0x824,i*.019f);put(s+0x828,i*-.099f);put(s+0x82c,i*.6f);
        for(int j=-4;j<=4;++j)for(int k=-1;k<=5;++k)for(int l=-5;l<=5;++l)
            test({F(x+j*.28f),F(y+k*.23f),F(z+l*.25f)});
    }
    std::cout<<"ghost-display="<<samples<<" visible="<<seen<<" eye="<<clipped<<" equal="<<matched
             <<" recovery="<<remounted<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace ttcheck

