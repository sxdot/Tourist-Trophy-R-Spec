#include "tt_boundary.h"
#include "tt/bike_sparks.h"
#include "tt/bike_particles.h"
#include "tt/bike_tire.h"
#include "gt4r/formats/course/course_file.h"
#include "race/sparks.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ttcheck {
using namespace gt4r;
using gt3r::diff::Arg;

// Restore an identical VU0 random register for each case. Substitute
// only the pool's free-slot operation and keep the actual TT burst
// and update routines, including their random draws.
void spark_motion(Boundary& check) {
    using namespace gt3r::sim::exact;
    using F=gt3r::ee::F;
    auto& ref=check.ref;
    constexpr u32 pos=0x81000,vel=pos+16,plane=vel+16,base=0x81200;
    const auto address=[](int k){return base+0x60*k;};
    unsigned next=0,total=0,checks=0,spent=0;
    ref.hle(0x393570,[&](Ee& e){e.set_v0(address(next++));},"Particle slots");
    gt3r::Vu0Random rng;
    for(unsigned i=0;i<64;++i) {
        next=0;
        Sparks native;
        native.set_rules(tt::motion::spark_rules());
        rng.init(.1f+.013f*i);
        ref.vr=rng.r;
        const int count=2+int(i%9);
        const Vec3 p{F(-1.f),F(.051f),F(.5f)};
        const Vec3 speed{F(10.f+i),F(1.f-int(i%4)),F(-3.f-i*.5f)};
        const Vec3 n{F{},F(1.f),F{}};
        auto put=[&](u32 at,Vec3 v){ref.w32(at,v.x.bits);ref.w32(at+4,v.y.bits);ref.w32(at+8,v.z.bits);};
        put(pos,p);
        put(vel,speed);
        put(plane,n);
        ref.w32(plane+12,0);
        native.burst(p,speed,n,F{},count,rng);
        ref.call(0x393350,{Arg::ptr(0x81700),Arg::ptr(pos),Arg::ptr(vel),Arg::ptr(plane),Arg::integer(count)});
        total+=count;
        check.difference("allocated",i,0,next,count);
        unsigned live=(1u<<count)-1;
        for(unsigned tick=0;tick<15;++tick) {
            if(tick) {
                const F dt=F::raw(0x3c888888);
                native.update(dt,rng);
                for(int k=count-1;k>=0;--k)if(live>>k&1) {
                    ref.call(0x3922d8,{Arg::ptr(address(k)),Arg::integer(0),Arg::flt(dt.host())});
                    if(!ref.g32(2)) {
                        live&=~(1u<<k);
                        ++spent;
                    }
                }
            }
            check.difference("VU0 R",i,tick,rng.r,ref.vr);
            unsigned mask=0;
            for(int k=native.first();k>=0;k=native.pool()[k].next) {
                const auto& q=native.pool()[k];
                ++checks;
                mask|=1u<<k;
                const auto a=address(k);
                check.difference("speed",i,tick,u16(q.speed0),ref.r16(a+10));
                unsigned off=12;
                for(F value:{q.pos.x,q.pos.y,q.pos.z,F(1.f),q.vel.x,q.vel.y,q.vel.z,q.inv_mass,q.size,
                        q.normal.x,q.normal.y,q.normal.z,q.plane_d,q.life,q.total}) {
                    check.difference("spark "+std::to_string(off),i,tick,value.bits,ref.r32(a+off));
                    off+=4;
                }
            }
            check.difference("active",i,tick,mask,live);
        }
    }
    std::cout<<"emitted="<<total<<" live-steps="<<checks<<" expired="<<spent<<" ";
}

// Exercise the model contact path independently of playback timing.
// Intercept only the particle generator, after all road and model work.
int spark_contacts(Boundary& check,tt::race::Session& session,gt3r::Volume& volume,const tt::game::RidePlan& plan) {
    using namespace tt::motion;
    auto& ref=check.ref;
    spark_motion(check);
    unsigned markers=0,immersed=0,emitted=0,particles=0,too_slow=0;
    for(unsigned k=0;k<=4096;++k) {
        const float life=float(k)/4096;
        constexpr u32 scratch=0x81000;
        ref.wf(scratch+0x40,life);
        ref.call(0x392898,{Arg::ptr(scratch)});
        check.difference("spark colour",0,k,gt3r::race::spark_colour(life),ref.g32(2));
    }
    std::vector<SparkBurst> actual,expected;
    ref.hle(0x393350,[&](Ee& cpu) {
        auto xyz=[&](u32 p) {return gt3r::sim::exact::Vec3{
            F::raw(cpu.r32(p)),F::raw(cpu.r32(p+4)),F::raw(cpu.r32(p+8))};};
        expected.push_back({xyz(cpu.a(1)),xyz(cpu.a(2)),xyz(cpu.a(3)),F::raw(cpu.r32(cpu.a(3)+12)),int(cpu.g32(8))});
    },"Spark burst");
    for(unsigned slot=0;slot<check.race.count;++slot) {
        const u32 b=check.race.bike(slot),f=b+0x104;
        const u32 model=ref.r32(check.race.entry(check.ram,slot)+0x4840);
        const u32 info=ref.r32(ref.r32(model+0x18)+0x10),list=ref.r32(info+0x34);
        const auto file=tt::require(volume,"car/open/"+(slot?plan.grid[slot-1]:plan.model));
        const auto points=spark_points(file);
        check.difference("spark points",slot,0,points.size(),ref.r32(info+0x30));
        for(unsigned i=0;i<points.size();++i) {
            const auto& p=points[i];
            unsigned off=i*16;
            for(u32 word:{p.local.x.bits,p.local.y.bits,p.local.z.bits,u32(p.kind)}) {
                check.difference("spark file",slot,off,word,ref.r32(list+off));
                off+=4;
            }
            ++markers;
        }
        auto& bike=session.field.bikes.at(slot);
        auto& s=bike.state;
        std::copy_n(ref.host_ptr(f,s.bytes.size()),s.bytes.size(),s.bytes.data());
        const float anchor=s.get(0x7f4);
        const auto number=[&](u32 key,float x){s.put(key,x);ref.wf(f+key,x);};
        ContactDepths depths{};
        for(unsigned i=0;i<3;++i)ref.w32(model+0x3568+4*i,0);
        for(unsigned tick=0;tick<80;++tick) {
            ++check.step;
            s.byte(0x461,0);
            ref.w8(f+0x461,0);
            number(0x470,float(tick%5)*.125f);
            number(0x7f4,anchor-float(tick%4)*.16f);
            number(0x80c+4,s.get(0x7f4)+.1f);
            number(0x58c,float(int(tick%13)-6)*.265f);
            number(0x588,float(int(tick%9)-4)*.074f);
            number(0x594,float(int(tick%7)-3)*.051f);
            number(0x598,float(int(tick%5)-2)*.105f);
            number(0x564,4.f);
            number(0x568,tick%3==0?20.f:45.f);
            number(0x56c,-2.f);
            expected.clear();
            actual.clear();
            const auto scene=ref.r32(ref.r32(check.race.conductor)+0x84);
            ref.call(0x344f90,{Arg::ptr(model),Arg::ptr(scene+0x32d0),Arg::flt(0)});
            depths=scrape(bike.input(),points,session.field.ground,depths,actual);
            bool below=false;
            for(unsigned i=0;i<3;++i) {
                check.difference("depth",slot,i,depths[i].bits,ref.r32(model+0x3568+4*i));
                if(depths[i]>F{})below=true;
            }
            immersed+=below;
            too_slow+=below && tick%3==0;
            check.difference("bursts",slot,tick,actual.size(),expected.size());
            for(unsigned i=0;i<std::min(actual.size(),expected.size());++i) {
                const auto& a=actual[i];const auto& b=expected[i];
                auto vector=[&](const char* what,auto x,auto y){
                    check.difference(what,slot,i*12,x.x.bits,y.x.bits);
                    check.difference(what,slot,i*12+4,x.y.bits,y.y.bits);
                    check.difference(what,slot,i*12+8,x.z.bits,y.z.bits);
                };
                vector("spark centre",a.position,b.position);
                vector("spark velocity",a.velocity,b.velocity);
                vector("spark normal",a.normal,b.normal);
                check.difference("spark plane",slot,i,a.plane.bits,b.plane.bits);
                check.difference("spark count",slot,i,a.count,b.count);
                ++emitted;
                particles+=a.count;
            }
        }
    }
    std::cout<<"colours=4097 points="<<markers<<" steps="<<check.step<<" below="<<immersed<<" slow="<<too_slow
             <<" bursts="<<emitted<<" particles="<<particles<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && immersed && too_slow && emitted?0:1;
}

// Call 30EBB8 on the staged bike. Observe the request leaving each
// wheel and also run TT's allocator, six random choices and 2E19A8.
int wheel_particles(Boundary& check,tt::race::Session& session,ByteSpan env) {
    using namespace tt::motion;
    auto& e=check.ref;
    const u32 scene=e.r32(e.r32(check.race.conductor)+0x84),manager=scene+0x3290;
    const auto original=e.r32(manager);
    const auto rules=SmokeRules::read(env);
    const bool split=session.rules.players==2;
    check.difference("color scale",0,0x18,(split?rules.split_scale.bits:0x3f800000),e.r32(manager+0x18));
    e.call(0x2e1428,{Arg::ptr(manager)});
    gt3r::Vu0Random rng;
    rng.init(particle_seed.host());
    check.difference("seed",0,0,rng.r,e.vr);
    Smoke pool;
    unsigned requests=0,replaced=0,emitted=0,removed=0,states=0,leaf_calls=0,eligible=0;
    WheelEffects pending{};
    u32 slot=0;
    e.probe(0x2e14b0,[&](Ee& cpu) {
        const auto src=cpu.a(1);
        const auto& q=pending.wheels.at(requests%2);
        unsigned off=0;
        for(u32 v:{u32(q.wheel),u32(q.surface),q.x.bits,q.h.bits,q.z.bits,q.yaw.bits,q.attr_a.bits,
                   q.normal.x.bits,q.normal.y.bits,q.normal.z.bits,q.plane_d.bits,q.smoke_emit.bits,
                   q.slip_ratio.bits,q.hub_vx.bits,q.rim_speed.bits}) {
            check.difference("request",slot,off,v,cpu.r32(src+off));
            off+=4;
        }
        check.difference("entry",slot,0,slot,cpu.g32(8));
        // The leaf gate reads each wheel's own ground flag (staged at g+33).
        check.difference("ground flag",slot,q.wheel,q.ground_flags,cpu.r8(check.race.bike(slot)+0x104+0x720+0x34*q.wheel+0x33));
        ++requests;
    });
    // Isolate the leaf generator's draws from the smoke chain. Still
    // require the exact ground flag and velocity at its call boundary.
    e.hle(0x34b958,[&](Ee& cpu) {
        ++leaf_calls;
        const auto& v=pending.velocity;
        unsigned off=0;
        for(auto f:{v.x,v.y,v.z}) {
            check.difference("leaf velocity",slot,off,f.bits,cpu.r32(cpu.a(2)+off));
            off+=4;
        }
    },"Leaf request");
    const auto compare=[&]() {
        const auto index=[&](unsigned off){return int(gt3r::s16(e.r16(manager+off)));};
        check.difference("head",0,8,pool.head,index(8));
        check.difference("free",0,10,pool.free,index(10));
        check.difference("random",0,0,rng.r,e.vr);
        for(unsigned i=0;i<pool.pool.size();++i) {
            const auto& p=pool.pool[i];
            const auto addr=original+64*i;
            check.difference("link",i,0,u32(p.next)&0x1fff,e.r32(addr)&0x1fff);
        }
        for(int i=pool.head;i>=0;i=pool.pool[i].next) {
            const auto& p=pool.pool[i];
            const auto addr=original+64*i;
            unsigned off=0;
            const u32 tag=(u32(p.next)&0x1fff)|(u32(p.rider)<<13)|(u32(p.shape)<<16)|(u32(p.kind)<<24);
            const u32 rate=u32(p.decay)|(u32(p.growth)<<16)|(u32(p.phase)<<24);
            for(u32 v:{tag,p.color,p.size.bits,p.strength.bits,p.weight.bits,p.angle.bits,p.vy.bits,rate,
                       p.position.x.bits,p.position.y.bits,p.position.z.bits,p.ground.bits,
                       p.normal.x.bits,p.normal.y.bits,p.normal.z.bits,p.plane.bits}) {
                check.difference("puff "+std::to_string(off),i,off,v,e.r32(addr+off));
                off+=4;
            }
            ++states;
        }
        ++check.step;
    };
    const F dt=F::raw(0x3c888888);
    for(unsigned t=0;t<560;++t) {
        if(t<320) {
            slot=t%check.race.count;
            const auto bike=check.race.bike(slot),f=bike+0x104;
            auto& s=session.field.bikes.at(slot).state;
            std::copy_n(e.host_ptr(f,s.bytes.size()),s.bytes.size(),s.bytes.begin());
            const auto put=[&](u32 off,float val){s.put(off,F(val));e.wf(f+off,val);};
            const auto byte=[&](u32 off,u8 val){s.byte(off,val);e.w8(f+off,val);};
            put(0,t*.2f);put(4,-float(t)*.1f);
            put(0x564,t*.5f);put(0x568,-21.f);put(0x56c,-.7f);
            for(unsigned axle=0;axle<2;++axle) {
                const unsigned w=wheel_offset(axle),g=0x720+0x34*axle;
                byte(w+0x89,u8((t+3*axle)%24));
                byte(g+0x33,u8((t+axle)&1?0x21:0));
                put(g+0x14,.06f+float(t%47)*.02f);
                put(g+0x1c,.04f);put(g+0x20,.98f);put(g+0x24,.16f);
                // Both hubs lie close to this sloping plane. Include
                // some below-road puffs and others that live to fade.
                const float dx=axle?-.7f:.7f;
                put(w+0xc,dx);put(w+0x10,0.f);
                put(g+0x28,-float(t)*.122f);
                put(w+0x8c,t*.1f-dx*.04f+(t%11==0?-.35f:.08f));
                put(w+0xbc,t%17==0?0.f:.17f+.03f*(t%28));
            }
            pending=wheel_effects(s.read());
            for(const auto& q:pending.wheels) {
                eligible+=bool(q.ground_flags&32);
                const bool full=pool.free<0;
                if(pool.emit(rules,q,u8(slot),split,rng))++emitted,replaced+=full;
            }
            e.call(0x30ebb8,{Arg::ptr(bike)});
            compare();
        }
        // Fill the pool before allowing anything to retire.
        if(t>=220) {
            const int before=pool.count;
            pool.update(rules,dt);
            removed+=before-pool.count;
            e.call(0x2e19a8,{Arg::ptr(manager),Arg::flt(dt.host())});
            compare();
        }
    }
    check.difference("leaf calls",0,0,eligible,leaf_calls);
    std::cout<<"wheel-requests="<<requests<<" leaf-calls="<<leaf_calls<<" emitted="<<emitted
             <<" recycled="<<replaced<<" expired="<<removed<<" live="<<pool.count<<" puff-checks="<<states
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && requests==640 && replaced && removed && leaf_calls?0:1;
}

// 34B958 reaches the same manager as 344F90. Only the allocation
// is replaced here. Use TT's live shape table and run the real motion.
int leaf_particles(Boundary& check,gt3r::Volume& volume) {
    using namespace gt3r::sim::exact;
    using F=tt::motion::F;
    const auto raw=tt::require(volume,"crs/tt_mini");
    const auto section=course::CourseFile::parse(raw).section(raw,course::kSlotRunway);
    const auto road=course::Runway::parse(section);
    const gt4r::sim::RoadGround ground(road);
    auto& e=check.ref;
    const u32 scene=e.r32(e.r32(check.race.conductor)+0x84),manager=scene+0x32d0;
    constexpr u32 request=0x81000,vel=request+64,record=vel+16;
    unsigned flagged=0,emitted=0,expired=0,samples=0,eligible=0,shapes=0;
    e.hle(0x3935b8,[&](Ee& cpu){++emitted;cpu.set_v0(record);},"Leaf slot");
    gt3r::Vu0Random rng;
    rng.init(tt::motion::particle_seed.host());
    e.vr=rng.r;
    for(const auto& tri:road.triangles) {
        if(!(tri.kind&32))continue;
        ++flagged;
        const auto a=road.vertices.at(tri.v[0]).pos,b=road.vertices.at(tri.v[1]).pos,c=road.vertices.at(tri.v[2]).pos;
        gt4r::sim::GroundHit hit;
        if(!ground.under({(a.x+b.x+c.x)/3,(a.y+b.y+c.y)/3,(a.z+b.z+c.z)/3},hit) || !(hit.flags&32))continue;
        ++eligible;
        TyreEffect q{};
        q.x=F(hit.point.x);q.h=F(hit.point.y);q.z=F(hit.point.z);
        q.normal={F(hit.normal.x),F(hit.normal.y),F(hit.normal.z)};
        q.plane_d=F(hit.plane_d)-q.normal.y*F::raw(0x3d4ccccc);
        q.attr_a=F(hit.attr_a);
        q.yaw=F(float(int(flagged%103)-51)*.06f);
        q.hub_vx=F(4.f+(flagged%16));
        q.rim_speed=q.hub_vx+F(float(int(flagged%31)-15));
        const Vec3 v{F(7.f),F(-.5f),F(float(int(flagged%37)-18))};
        unsigned off=0;
        for(auto value:{F{},F{},q.x,q.h,q.z,q.yaw,q.attr_a,q.normal.x,q.normal.y,q.normal.z,
                        q.plane_d,F{},F{},q.hub_vx,q.rim_speed}) {
            e.w32(request+off,value.bits);
            off+=4;
        }
        e.w32(vel,v.x.bits);e.w32(vel+4,v.y.bits);e.w32(vel+8,v.z.bits);
        Sparks native;
        native.set_leaves(gt3r::sim::release_behaviour(gt3r::sim::Program::ConceptGenevaAsia));
        if(eligible==1) {
            u32 offset=0;
            for(const auto& s:native.leaf_rules().shapes) {
                // Run the original constructor here. A previously
                // initialized shape also includes the host emulator's
                // divide and square-root rounding.
                const u32 side=offset==0?0x3df5c28f:offset==1?0x3e051eb8:offset==2?0x3e0f5c28:0x3dcccccc;
                const auto width=Arg::flt(F::raw(side).host());
                e.call(0x3cd5d8,{Arg::ptr(manager+12+offset*0x74),Arg::integer(offset+1),
                                 Arg::flt(F::raw(0x3a83126e).host()),width,width});
                u32 at=4;
                for(F field:{s.mass,s.w,s.h,s.inv_mass,s.diag,s.ix,s.iy,s.iz,s.lift,s.drag,s.damp_x,s.damp_z}) {
                    check.difference("leaf shape "+std::to_string(at),offset,at,field.bits,
                                     e.r32(manager+12+offset*0x74+at));
                    at+=4;
                }
                ++offset;
            }
        }
        const auto before=emitted;
        e.call(0x393008,{Arg::ptr(manager),Arg::ptr(request),Arg::ptr(vel)});
        native.leaf(q,v,rng);
        ++check.step;
        check.difference("leaf random",flagged,0,rng.r,e.vr);
        check.difference("allocation",flagged,0,native.active(),emitted-before);
        if(before==emitted || native.first()<0)continue;
        const F dt=F::raw(0x3c888888);
        for(unsigned tick=0;tick<450;++tick) {
            const auto& p=native.leaves()[native.first()];
            unsigned n=8;
            auto compare=[&](F f) {
                check.difference("leaf "+std::to_string(n),flagged,tick,f.bits,e.r32(record+n));
                n+=4;
            };
            for(const auto& x:{p.angle,p.pos,p.vel,p.spin,p.normal}) {
                compare(x.x);compare(x.y);compare(x.z);
            }
            compare(p.plane_d);compare(p.shade);
            check.difference("leaf shape",flagged,0x4c,manager+12+u32(p.shape)*0x74,e.r32(record+0x4c));
            shapes|=1u<<p.shape;
            ++samples;
            e.call(0x3cd9f0,{Arg::ptr(record),Arg::integer(0),Arg::flt(dt.host())});
            native.update(dt,rng);
            const bool running=e.g32(2)!=0;
            check.difference("leaf expiry",flagged,tick,native.active(),running);
            expired+=!running;
            if(!running || native.first()<0)break;
        }
    }
    std::cout<<"leaf-triangles="<<flagged<<" eligible="<<eligible<<" shapes="<<shapes
             <<" emitted="<<emitted<<" expired="<<expired<<" leaf-checks="<<samples
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty() && emitted && shapes==255 && expired?0:1;
}
} // namespace ttcheck
