// Boundary experiments in a disposable US race image. The cases are
// synthetic, including switches and impulses not seen together in racing.
#include "tt_motion.h"
#include "tt_collision.h"
#include "tt/bike_cues.h"

#include <array>
#include <iostream>

namespace tt {
using namespace gt3r;
using diff::Arg;
using diff::Ee;

// Original multi-bike contact pass with two synthetic, moving
// opponents. Each fresh crossing has one more step to test holds.
int contact_cases(const char* path) {
    const auto ram=read_snapshot(path);
    auto race=find_race(ram);
    if (race.count<2) throw FormatError("Two active bikes required");
    const u32 c=race.conductor,manager=c+0x218d0;
    Ee e;
    load_snapshot(e,ram);
    e.hle(0x504a80,[](Ee& m){m.set_v0(0);},"hardware timer");
    e.w32(c+0x23968,2);
    e.w32(manager+4,2);
    race.count=2;
    e.w32(0x582d1c,0);
    CollisionCheck checks;
    checks.attach(e,race);
    MotionCheck phases;
    phases.attach(e);
    const auto track=e.r32(e.r32(e.r32(c+0x20a20)+4)+0xdc);
    u32 clear=0;
    while (clear<e.r16(track+0x48) && (e.r32(e.r32(track+0x78)+clear*12+8)>>24)) ++clear;
    if (clear>=e.r16(track+0x48)) throw FormatError("No open road triangle for fixture");
    constexpr std::array<float,8> x{0.f,-.05f,-.4f,.4f,.65f,.8f,1.f,1.25f};
    constexpr std::array<float,8> y{-.5f,.1f,1.f,1.9f,2.15f,2.4f,2.65f,3.15f};
    constexpr std::array<float,4> h{0.f,.05f,-.45f,1.570796f};
    for (u32 i=0;i<2048;++i) {
        for (u32 j=0;j<2;++j) {
            const auto b=race.bike(j),f=b+0x104;
            const auto q=manager+12+j*0x4f4;
            e.write_bytes(q,ByteSpan(ram).subspan(q,0x4f4));
            e.write_bytes(b,ByteSpan(ram).subspan(b,0xa10));
            e.w32(q+0x3f0,0);
            for (u32 k=0;k<8;++k) e.w32(q+0x2c+0x44*k,0);
            e.w8(b+0x30,j && i%13==0?4:0);
            e.w8(f+0x461,j && i%23==0);
            e.w16(f+0x69e,j && i%29==0?0xffff:0);
            e.wf(f,j?x[i&7]:0.f);
            e.wf(f+4,j?y[(i>>3)&7]:0.f);
            e.wf(f+8,j && i%17==0?4.1f:0.f);
            e.wf(f+0x564,j?((i&1024)?-35.f:0.f):0.f);
            e.wf(f+0x568,j?((i&256)?-12.f:10.f):((i&512)?72.f:30.f));
            e.wf(f+0x56c,0.f);
            e.wf(f+0x590,j?h[(i>>6)&3]:0.f);
            e.wf(f+0x59c,j && i%5==0?-6.f:0.f);
            e.w32(f+0x4c8,clear);
        }
        for (int step=0;step<2;++step) {
            e.call(0x2f2070,{Arg::ptr(c)});
            phases.finish(e);
        }
    }
    bool ok=checks.report(std::cout);
    ok=phases.report(std::cout) && ok;
    unsigned mismatch=0,timed=0,flagged=0,rejected=0,objects=0,compared=0;
    // Check the race and license callbacks directly, also on rear contact,
    // near each integer threshold and during an existing penalty.
    const auto b=race.bike(),f=b+0x104;
    for (u32 i=0;i<16384;++i) {
        e.w8(f+0x486,i%23==0);
        e.w8(f+0x487,i%19==0);
        e.w8(f+0x4d2,i%29==0);
        e.w8(f+0x69d,i%31==0?4:0);
        e.w8(f+0x6b9,(i&64)!=0);
        e.w8(f+0x4d3,4);
        e.w16(f+0x62a,i%11==0?1:0);
        e.w8(f+0x64a,i%13==0);
        e.w16(c+0x24114,i%4);
        e.w8(c+0x23926,(i&128)?2:0);
        constexpr std::array<u8,4> threshold{0,1,4,255};
        e.w8(c+0x23928,threshold[(i>>8)&3]);
        e.w8(c+0x23929,threshold[(i>>8)&3]);
        e.w8(c+0x2392a,std::array<u8,4>{0,5,10,255}[(i>>10)&3]);
        const int kind=int((i/3)%3),part=int((i>>1)%17);
        const bool instant=i&1;
        const float amount=std::array<float,4>{.99f,1,3.99f,4}[i>>12];
        const float impulse=kind?amount*.01f:amount*e.rf(race.params()+0x48);
        const auto z=score_hit(e,b,instant,kind,part,motion::F(impulse));
        e.call(instant?0x306a10:0x306838,{Arg::ptr(c),Arg::ptr(b),Arg::integer(kind),Arg::integer(part),Arg::flt(impulse)});
        rejected+=(e.r8(f+0x4d3)&1)!=0;
        timed+=e.r16(f+0x62a)>1;
        flagged+=e.r8(f+0x64a) && i%13!=0;
        objects+=e.r16(c+0x24114)>i%4;
        bool wrong=false;
        const auto compare=[&](int native,int reference){wrong|=native!=reference;++compared;};
        compare(e.r8(f+0x4d3),z.invalid);
        compare(e.r16(f+0x62a),z.ticks);
        compare(e.r8(f+0x64a),z.flagged);
        compare(e.r16(c+0x24114),z.objects);
        if (wrong) {
            if (++mismatch<=5) std::cerr<<"TT contact penalty case "<<i<<", kind "<<kind<<", part "<<part<<'\n';
        }
    }
    std::cout<<"penalty.compared="<<compared<<"\npenalty.mismatches="<<mismatch<<"\npenalty.timed="<<timed
             <<"\npenalty.flagged="<<flagged<<"\npenalty.invalid="<<rejected<<"\npenalty.objects="<<objects<<'\n';
    ok=ok && !mismatch;
    return ok && checks.pairs && checks.holds?0:1;
}

// Compare the US in-memory image including the relocated pointers.
// Only the test needs to serialize this native table.
static gt3r::Bytes slide_image(const gt4r::sim::rules::SlideTables& settings,u32 base) {
    gt3r::Bytes curves(0x644);
    const auto store=[&](u32 a,u32 v){gt3r::wr32(curves,a,v);};
    for (u32 i=0;i<3;++i) for (u32 j=0;j<4;++j) {
        const auto& z=settings.set[i][j];
        const u32 a=i*0x210+j*0x84;
        for (u32 k=0;k<4;++k) {
            store(a+4*k,z.a.x[k].bits);
            store(a+0x10+4*k,z.a.y[k].bits);
        }
        store(a+0x20,z.a.n);
        store(a+0x24,base+a);
        store(a+0x28,base+a+0x10);
        for (u32 k=0;k<8;++k) {
            store(a+0x2c+4*k,z.b.x[k].bits);
            store(a+0x4c+4*k,z.b.y[k].bits);
        }
        store(a+0x6c,z.b.n);
        store(a+0x70,base+a+0x2c);
        store(a+0x74,base+a+0x4c);
        store(a+0x78,z.base.bits);
        store(a+0x7c,z.knee.bits);
        store(a+0x80,z.gain.bits);
    }
    store(0x630,settings.loose_scale.bits);
    store(0x634,settings.loose_x0.bits);
    store(0x638,settings.loose_y0.bits);
    store(0x63c,settings.loose_x1.bits);
    store(0x640,settings.loose_y1.bits);
    return curves;
}

int motion_cases(const char* path) {
    const auto ram = read_snapshot(path);
    const auto race = find_race(ram);
    const u32 b=race.bike(), f=b+0x104, p=race.params();
    constexpr u32 pad=Ee::kScratchBase;
    Ee e;
    load_snapshot(e,ram);
    // 30EEE0 converts the slide and sound tables at race setup. Run it
    // here so the reference does not inherit a previous FPU model.
    e.call(0x30eee0,{});
    MotionCheck check;
    check.attach(e);
    auto restore = [&](u32 addr, u32 size) { e.write_bytes(addr, ByteSpan(ram).subspan(addr,size)); };
    auto reset = [&](){
        restore(race.conductor+4,0x6c);
        restore(b,0xa10);
        restore(p,0x1168);
        restore(0x582d00,0xd00);
        restore(0x767210,0xb8); // stop at the rebuilt sound tables
        restore(0x584998,0x1c);
    };
    auto call = [&](u32 pc,u32 second=0) {
        e.call(pc, {Arg::ptr(b),Arg::ptr(second)});
        check.finish(e);
    };

    constexpr std::array<float,9> speeds{-8,0,1,2.7777f,2.7778f,4,10,25,80};
    constexpr std::array<int,5> turns{-4096,-1024,0,1024,4096};
    for (float speed:speeds) for (int request:turns)
        for (int mode=0;mode<64;++mode) {
            reset();
            e.wf(f+0x55c,speed);
            e.w16(pad+4,u16(request));
            e.w8(f+0x69d,(mode&1)?1:((mode&2)?4:0));
            e.w8(f+0x486,(mode>>4)&3);
            e.w8(f+0x487,(mode>>3)&1);
            e.wf(f+0x488,(mode&4)?.12f:-.05f);
            e.wf(f+0x4a0,(mode&8)?1.5f:-1.5f);
            e.wf(f+0x4a4,(mode&8)?2.5f:-2.5f);
            e.wf(f+0x58c,(mode&16)?.7f:-.01f);
            e.wf(f+0x598,0);
            e.wf(f+0x6a8,(mode&16)?.76f:1.0f);
            e.wf(f+0x584,(mode&32)?-3000.f:50.f);
            e.wf(f+0x90,(mode&32)?-2.2f:.24f);
            e.wf(f+0xa8,(mode&8)?0:900);
            e.w8(p+0x252,(mode&16)?7:0);
            e.w32(0x58327c,(mode>>2)%3);
            e.w8(0x583317,mode&4);
            e.w32(0x583260,mode&8);
            if (mode&32) {
                e.wf(0x583290,85);
                e.wf(0x583298,.3f);
                e.wf(0x767220,0);
            }
            if (mode&2) e.wf(0x583340,0);
            call(0x2eafe8,pad);
            call(0x2efb40);
            call(0x2efb40,1);
            call(0x2ee658);
        }

    for (int i=0;i<4096;++i) {
        reset();
        e.w8(f+0x69d,i&7);
        e.w8(f+0x486,(i>>3)&3);
        e.w8(f+0x487,(i>>5)&1);
        e.w8(f+0x648,(i>>6)&1);
        e.w8(f+0x6b8,(i>>7)&1);
        e.w8(f+0x6cb,1);
        e.wf(f+0x6a4,(i&256)?-1:.38f);
        e.wf(f+0x55c,speeds[size_t(i/8)%speeds.size()]);
        e.wf(f+0x560,(i&512)?20:.01f);
        e.wf(f+0x58c,(i&1024)?-.72f:1.14f);
        e.wf(f+0x598,(i&256)?-.2f:.12f);
        e.wf(f+0x5a4,(i&2048)?15:-.43f);
        e.wf(f+0x678,(i&1024)?-.1f:.32f);
        e.wf(f+0x67c,(i&512)?-60:.1f);
        e.w32(0x582d1c,(i>>8)&1);
        e.w8(b+0x32,(i&128)?3:4);
        e.w8(b+0x33,(i>>9)&3);
        e.wf(b+0x3c,(i&2048)?-20:10);
        call(0x2fdf60);
    }
    // Cross the near-stationary threshold on either side. Toggle both
    // maps, the separate and combined caps, the additional rear modifiers
    // and all three ways of applying the steering correction.
    constexpr std::array<float,12> hubs{-52,-12,-3,-.0174f,-.0173f,0,.0173f,.0174f,1,7,15,55};
    constexpr std::array<float,8> lateral{-10,-7.5f,-1,-.1f,0,.1f,7.5f,10};
    for (int mode=0;mode<32;++mode) for (float speed:hubs) for (float rim:hubs) {
        reset();
        e.wf(f+0x55c,speed);
        e.w8(f+0x486,mode&1);
        e.w8(f+0x69d,mode&4);
        e.w8(f+0x6b8,(mode>>2)&1);
        e.w8(f+0x6c9,1);
        e.w8(f+0x6ca,1);
        e.wf(f+0x4a8,1);
        e.wf(f+0x6ac,1);
        e.wf(f+0x4b0,.7f);
        e.w32(0x583274,mode&1);
        e.w32(0x5833b4,(mode>>2)%3);
        e.w32(0x5833b0,mode%3);
        e.w32(0x7672a8,mode%3);
        e.w32(0x583350,mode&2);
        e.w8(0x58391e,mode%3);
        e.w8(0x58391f,(mode/3)%3);
        for (unsigned wheel=0;wheel<2;++wheel) {
            const u32 w=f+0x60+0xf4*wheel;
            e.wf(w,mode&8?.4f:0);
            e.wf(w+0x20,rim);
            e.wf(w+0x28,speed);
            e.wf(w+0x2c,lateral[(mode+3*wheel)%lateral.size()]);
            e.wf(w+0x48,mode&16?0:2050);
            e.wf(w+0x64,mode&8?.5f:0);
            e.w8(w+0x89,mode&16?2:0);
            const auto table=p+0x454+0x1ec*e.r8(p+0xfdc+24*wheel+e.r8(w+0x89));
            e.w8(table+0x1d8,(mode>>4)&1);
            e.w8(table+0x1d9,(mode>>3)&1);
            e.w8(table+0x1da,(mode>>1)&1);
        }
        call(0x2fb458);
        call(0x2f5f98);
        call(0x2f59c0);
        call(0x2f6070);
        call(0x2f62c0);
        call(0x2f6ef0);
    }
    // Contact geometry, transitions, both damper tables and the
    // otherwise dormant optional height adjustment on both wheels.
    constexpr std::array<float,8> gaps{-.25f,-.092f,-.045f,-.001f,0,.001f,.03f,.25f};
    for (int mode=0;mode<512;++mode) for (int j=0;j<8;++j) {
        reset();
        e.w8(f+0x69d,(mode>>1)&0x38);
        e.w8(f+0x460,mode&7);
        e.w8(f+0x6e0,mode%24);
        e.w8(p+0x32,(mode>>4)&1);
        e.w8(p+0x10c2,mode%4);
        e.w16(f+0x4da,mode&1);
        e.wf(f+0x55c,(mode%3)*18.f+4.f);
        e.wf(f+0x6a8,.7f);
        e.wf(f+0x584,(mode&4)?-17.f:14.f);
        e.w32(0x583270,(mode>>3)&1);
        e.w8(0x58397c,(mode>>2)&1);
        e.w8(0x583969,mode&128);
        e.w32(0x583840,mode&256);
        e.wf(f+0x2c,mode&2?.45f:.93f);
        e.wf(f+8,gaps[j]);
        call(0x312918);
        for (unsigned i=0;i<2;++i) {
            const u32 w=f+0x60+0xf4*i;
            const u32 a=p+0x314+0x74*i;
            if (mode&128) {
                for (u32 offset:{0x18u,0x28u}) {
                    e.wf(a+offset,.3f);
                    e.wf(a+offset+4,500);
                    e.wf(a+offset+8,1);
                    e.wf(a+offset+12,800);
                }
            }
            e.wf(w+0x48,(mode&2)?0.f:800.f);
            e.wf(w+0x94,-.04f);
            e.wf(w+0x98,gaps[(j+i+mode)%8]*8);
            e.wf(w+0x9c,(mode&16)?100:-600);
            e.wf(w+0xa0,(mode&32)?-900:2100);
            e.wf(f+0x430+i*4,-.04f+gaps[(j+i)%8]);
        }
        call(0x312c40);
    }
    constexpr std::array<int,12> timers{0,1,44,45,59,60,644,645,660,705,719,720};
    for (int i=0;i<4096;++i) {
        reset();
        const bool front=i&1;
        const bool rear=i&2;
        e.w8(f+0x69d,(i&4)|((i&8)?0x20:0));
        e.w32(0x582d1c,i&16);
        e.w8(0x58397c,(i/32)%3);
        e.wf(0x583234,i&64?.9f:0);
        e.wf(f+0x588,i&128?.82f:(i&1?-.34f:.34f));
        e.wf(f+0x594,0);
        e.wf(f+0x5a0,i&256?-4.f:.8f);
        e.wf(f+0x58c,i&32?-1.3f:.52f);
        e.wf(f+0x5a4,i&64?16.f:-1.2f);
        e.wf(f+0x590,i&512?-2.15f:2.63f);
        e.wf(f+0x38,0);
        e.wf(f+8,gaps[i%8]+.45f);
        e.w16(f+0x4da,(i&1024)?timers[(i/3)%timers.size()]:0);
        e.w8(f+0x4d7,(i/32)%4);
        e.w8(p+0x10c3,(i&2048)?7:0);
        e.wf(p+0x10d0,137);
        e.wf(f+0xa8,front?500:0);
        e.wf(f+0x19c,rear?400:0);
        e.wf(f+0xd0,i&512?7500:800);
        e.wf(f+0x1c4,i&256?-6000:-600);
        call(0x3137c0);
    }
    for (int i=0;i<4096;++i) {
        reset();
        e.w32(0x582d1c,i&1);
        e.w8(f+0x69d,i&32);
        e.wf(f+0x590,gaps[(i>>4)&7]*10);
        e.wf(f+0x58c,gaps[(i>>7)&7]*4);
        e.wf(f+0x598,gaps[i&7]);
        e.wf(f+0xec,gaps[(i>>6)&7]);
        e.wf(f+0x1e0,gaps[(i>>8)&7]);
        e.wf(f+0x73c,i&2?.51f:-.08f);
        e.wf(f+0x778,i&4?-.4f:.33f);
        call(0x302aa0,i&8);
        for (u32 j=0;j<3;++j) e.wf(f+0x564+4*j,i&128?0:speeds[(i/3+2*j)%speeds.size()]);
        e.w8(f+0x486,i&1);
        e.w8(f+0x4d2,i&2);
        e.w32(f+0x5f4,i&4?0x5f5e0fff:2);
        e.wf(f+0x5e8,i&8?0:34);
        e.wf(f+0x5fc,i&16?-.01f:.9f);
        e.w8(f+0x608,i&32);
        e.w8(f+0xa6,i&64);
        e.w8(f+0x19a,(i>>8)&1);
        e.w32(0x583258,i&512);
        e.w32(0x58325c,i&1024);
        e.w32(0x583264,i&2048);
        e.w32(0x58326c,i&2);
        e.w8(p+0x240,i&1?3:0);
        e.w8(p+0x241,(i>>1)&1);
        e.w8(p+0x243,(i>>2)&1);
        e.wf(f+0x4b0,.3f);
        call(0x303668);
    }
    // One- and two-point queries around all three fall thresholds.
    constexpr std::array<float,8> up{-.3f,.0999f,.1001f,.1499f,.1501f,.5f,.5001f,.9f};
    for (int i=0;i<4096;++i) {
        reset();
        e.wf(f+0x24,0);
        e.wf(f+0x28,0);
        e.wf(f+0x2c,up[i&7]);
        e.wf(f+0x5c,i&8?.42f:1.f);
        e.wf(f+0xa8,i&16?0:50);
        e.wf(f+0x19c,i&32?0:1500);
        e.w8(f+0x486,(i>>5)&3);
        e.w8(f+0x69d,((i&128)?4:0)|((i&256)?0x20:0));
        e.w16(f+0x6a0,i&512);
        e.w32(0x582d1c,(i&1024)?0:1);
        e.wf(f+0x17c,(i&2048)?-100.f:.3f);
        call(0x2e57f0);
        call(0x2e79d8);
        e.wf(f+0x588,gaps[i&7]*8.f);
        e.wf(f+0x58c,gaps[(i/5)&7]*16);
        e.wf(f+0x590,gaps[(i/7)&7]*30);
        e.wf(f+0x80,(i&32)?-250:250);
        e.wf(f+0x174,(i&4)?-380:120);
        e.w8(f+0x4dc,(i&8)?1:0);
        call(0x2e51d0);
    }
    constexpr std::array<float,8> life{-3,-.1f,0,.1f,.3f,.55f,.89f,1.1f};
    const u32 rules=race.conductor+4;
    constexpr std::array<float,26> settings{
        -.3f,.08f,.3f,.1f,.7f,.21f,1,.3f,.3f,.95f,.83f,-.1f,
        .1f,.01f,.005f,.01f,.08f,.18f,.05f,.003f,-.5f,.1f,.5f,.05f,1,.5f};
    for (int i=0;i<4096;++i) {
        reset();
        for (u32 k=0;k<settings.size();++k) e.wf(rules+4*k,settings[k]);
        e.w8(rules+0x68,i&1);
        e.w8(rules+0x69,i&2);
        e.w8(f+0x486,(i/4)%4);
        e.w8(f+0x487,i&16);
        e.w8(f+0x4d1,i&32?16:0);
        e.w8(f+0x69d,i&64?2:0);
        e.w8(f+0x5df,i&128?2:0);
        e.w8(f+0x608,(i>>8)&1);
        e.wf(f+0x5f8,life[(i/11)%8]*12000000);
        e.wf(f+0x5fc,life[(i/8)%8]*6000000);
        e.wf(f+0x5bc,(i&512)?.75f:0);
        e.wf(f+0x5c0,life[(i/13)%8]);
        e.wf(f+0x55c,speeds[(i/7)%speeds.size()]);
        e.wf(f+0x56c,life[(i/9)%8]);
        e.wf(f+0x51c,life[(i/5)%8]*1300);
        e.wf(f+0x5b4,.8f);
        e.wf(p+0x1014,i&1024?.98f:1.12f);
        e.wf(p+0x1018,i&2048?.93f:1.04f);
        e.wf(p+0x10b8,.08f);
        e.wf(p+0x10bc,.15f);
        e.w8(p+0x10c3,(i/17)%8);
        e.wf(p+0x10d0,.06f);
        e.w8(0x5839a4,(i>>9)&1);
        for (u32 j=0;j<2;++j) {
            const auto w=f+0x60+0xf4*j;
            e.wf(w+0xac,life[(i/13+3*j)%8]);
            e.wf(w+0xa8,life[(i/7+2*j)%8]);
            e.w8(w+0x89,(i/53+j)%3);
            e.wf(w+0x48,i&1024?0:1700);
            e.wf(w+0xb4,.52f);
            e.wf(f+0x450+j*4,j?-145.f:175.f);
        }
        call(0x2fb528);
        call(0x2f7c20);
    }
    constexpr std::array<float,12> crawl{-1.39f,-1.38f,-.28f,-.27f,0,.27f,.28f,.55f,.56f,1,2,40};
    for (int i=0;i<4096;++i) {
        reset();
        e.w8(f+0x540,i&1);
        e.w8(f+0x69d,(i/2)&5);
        e.w8(f+0x486,(i/53)%4);
        e.w8(f+0x487,(i&128)?(i/17)%9:0);
        e.w8(f+0x4dc,(i%37)==0);
        e.w16(f+0x4da,(i%47)==0);
        e.wf(f+0x55c,crawl[(i/3)%crawl.size()]);
        e.wf(f+0x560,crawl[(i/5)%crawl.size()]);
        e.wf(f+0x4ac,i%3?0:.4f);
        e.wf(f+0x4b0,i%5?0:.1f);
        e.wf(f+0x6ac,i%7?0:.1f);
        e.w32(0x583268,i&64);
        e.w8(0x58397c,i&32);
        e.w32(0x7672a8,i%3);
        for (u32 j=0;j<2;++j) {
            const auto w=f+0x60+0xf4*j;
            e.w8(w+0x46,(i>>4)&3);
            e.w8(w+0xe5,(i>>8)&1);
            e.wf(w+0x60,i&512?0:.6f);
            e.wf(w+0x20,crawl[(i/13+j)%crawl.size()]);
            e.wf(w+0x28,crawl[(i/17+j)%crawl.size()]);
            e.wf(w+0x2c,crawl[(i/19+j)%crawl.size()]);
            e.wf(w+0x68,i&256?100:-280);
            e.wf(w+0x6c,i&32?12:-75);
            e.wf(w+0x70,i&8?0:130);
            e.wf(w+0x74,i&1024?-4800:0);
        }
        call(0x2f6a50);
        call(0x2f7428,i>>11);
        call(0x2f7870,i>>11);
    }
    const auto scooter_gearbox=[&] {
        e.w8(p+0x252,7);
        e.w8(p+0x242,2);
        e.wf(p+0x288,.32f);
        e.wf(p+0x2c4,.12f);
        e.wf(p+0x2c8,8.8f);
        e.wf(p+0x2cc,.0103547f);
    };
    for (int i=0;i<8192;++i) {
        reset();
        const bool scooter=i&4;
        if (scooter) {
            scooter_gearbox();
            e.wf(p+0x29c,2);
            e.wf(p+0x2a0,1);
            e.wf(p+0x2a4,.2f);
        }
        const u32 gear=i&8?0:scooter?1:1+(i/17)%6;
        e.w8(f+0x540,gear);
        e.w8(f+0x542,i&3);
        e.w8(f+0x541,(i>>4)&1);
        e.w16(f+0x51a,(i/33%4)*3400+500);
        e.wf(f+0x51c,(i/29%7)*200.f);
        e.wf(f+0x52c,i&64?800:200);
        e.wf(f+0x530,i&32?900:300);
        e.wf(f+0x534,i&128?1:.3f);
        e.wf(f+0x538,scooter?(i&16?.33f:.99f):1.f);
        e.wf(f+0x550,crawl[(i/11)%crawl.size()]*10);
        e.wf(f+0x55c,crawl[(i/13)%crawl.size()]);
        e.wf(f+0x4b4,i&256?.64f:0);
        e.wf(f+0x4ac,i&512?.8f:0);
        e.wf(f+0x6ac,i&1024?.9f:0);
        e.wf(f+0x4b0,i&2048?.55f:0);
        e.w8(f+0x6b8,(i>>12)&1);
        e.w8(f+0x486,(i/7)%4);
        e.w8(f+0x487,(i/127)%2);
        e.w8(f+0x462,(i/51)%7);
        e.w8(f+0x482,(i%31)==0);
        e.w16(f+0x4da,(i%13)==1);
        e.w8(f+0x4dc,(i%19)==0);
        e.w8(f+0x4dd,(i%5)+1);
        e.wf(f+0x4ec,8);
        e.wf(f+0x4f0,i&8?0:2);
        for (unsigned j=0;j<2;++j) {
            const u32 w=f+0x60+j*0xf4;
            e.wf(w+0x78,i&1024?350:0);
            e.wf(w+0x20,crawl[(i/19+j)%crawl.size()]);
        }
        call(0x315a70);
        call(0x315b38);
        call(0x316058);
        call(0x316e18);
        call(0x2f6458);
        if (scooter) call(0x2f6948);
        call(0x2f56d0);
    }
    // Automatic and manual style dispatch, with both shift lock and
    // traction checks. Use live ratio and shift tables from the snapshot.
    for (int i=0;i<16384;++i) {
        reset();
        e.w8(f+0x462,i%7);
        e.w8(f+0x486,(i/21)%3);
        e.w8(f+0x487,(i/11)%2);
        e.w8(f+0x540,(i/7)%7);
        e.w8(f+0x542,i&1?1:(i/3)%4);
        e.w8(f+0x546,i%4<2?0:i%4-1);
        e.w8(f+0x482,(i%19)==0);
        e.w8(f+0x483,(i/41)%3-1);
        e.w16(f+0x51a,(i/63%7)*2100);
        e.w8(f+0x69d,i%23==0?4:0);
        e.w16(f+0x4da,i%43==0?15:0);
        e.wf(f+0x4a8,i&128?.75f:0);
        e.wf(f+0x4ac,i&256?.85f:0);
        e.wf(f+0x4b4,i&512?.7f:0);
        e.wf(f+0x55c,speeds[(i/17)%speeds.size()]);
        e.wf(f+0x19c,i&1024?0:300);
        e.wf(f+0x18c,i&2048?-.9f:.01f);
        e.w8(b+0x83,i&4096?80:140);
        e.w8(0x5849a8,(i/59)%3);
        e.w8(0x5849aa,(i/61)%9);
        e.w8(0x5849ab,(i/63)%5);
        call(0x2f6860);
    }
    const auto handicap=race.conductor+0x238f8+e.r8(p+0x31);
    // Chained predictions. Nothing from the interpreted pass can be
    // used to seed an intermediate phase in the native one.
    for (int i=0;i<4096;++i) {
        reset();
        const bool scooter=i&16;
        if (scooter) {
            scooter_gearbox();
            e.wf(f+0x538,.41f);
        }
        e.w8(f+0x540,i&32?1:0);
        e.w8(f+0x542,i&3);
        e.wf(f+0x534,i%7?.95f:0);
        e.w8(f+0x462,(i/71)%7);
        e.w8(f+0x486,(i/11)%3);
        e.w8(f+0x487,(i/37)%2);
        e.w16(f+0x51a,500+(i/19)%17*800);
        e.wf(f+0x55c,i&4?crawl[(i/5)%crawl.size()]:speeds[(i/7)%speeds.size()]);
        e.wf(f+0x4b4,i&8?.52f:.14f);
        e.w8(f+0x69d,(i/29)%8);
        e.w8(handicap,(i%3-1)*15);
        for (u32 j=0;j<2;++j) {
            const auto w=f+0x60+j*0xf4;
            e.wf(w+0x20,crawl[(i/23+j)%crawl.size()]);
            e.wf(w+0x48,i&2048?0:1000);
            e.wf(w+0x4c,i&2048?0:j?900:1100);
            e.wf(w+0x64,(i&(64<<j))?.3f:0);
            e.wf(w+0xdc,j?-.08f:.14f);
            e.w8(w+0x89,(i/27+j)%3);
        }
        call(0x2f8158);
    }
    restore(handicap,1);
    // Contact effects, camera followers and pad gates. Include all
    // surface IDs, loaded and unloaded contacts, and each view row.
    for (int i=0;i<4096;++i) {
        reset();
        restore(race.conductor+0x208a0,0x90);
        e.w8(f+0x461,i&1);
        e.w8(f+0x486,i%13==0?2:0);
        e.w8(f+0x487,i%17==0?(i/17)%9:0);
        e.w8(f+0x69d,(i>>5)&4);
        e.w16(f+0x69e,i%37==0?0xffff:i%31==0?5:0);
        e.w8(f+0x4dc,i%23==0);
        e.w8(f+0x608,(i/5)&1);
        e.wf(f+0x55c,speeds[(i/7)%speeds.size()]);
        e.wf(f+0x560,crawl[(i/17)%crawl.size()]);
        e.wf(f+0x564,crawl[(i/11)%crawl.size()]);
        e.wf(f+0x568,crawl[(i/13)%crawl.size()]);
        e.wf(f+0x588,(i%19-9)*.3f);
        e.wf(f+0x590,(i%7-3)*1.1f);
        e.wf(f+0x470,(i%5)*.25f);
        e.wf(f+0x62c,i%41==0?.06f:0);
        e.wf(f+0x510,(i%9)*.15f);
        e.wf(f+0x524,.35f);
        e.w8(f+0x542,(i>>4)&3);
        e.w8(f+0x622,(i>>4)&255);
        e.w8(0x584999,(i/11)%3);
        e.w8(0x582e25,(i>>3)&1);
        e.w8(race.conductor+0x20a25,(i/23)%3);
        e.w8(race.conductor+0x208a0,7);
        e.wf(race.conductor+0x20904,(i/19%3-1)*.33f);
        for (u32 j=0;j<2;++j) {
            const auto w=f+0x60+j*0xf4;
            e.wf(w+0x48,(i&64)?0:500+(i%39)*80);
            e.wf(w+0x20,speeds[(i/29+j)%speeds.size()]);
            e.wf(w+0x28,crawl[(i/17+j)%crawl.size()]);
            e.wf(w+0x2c,crawl[(i/7+j)%crawl.size()]);
            e.wf(w+0x34,(i%9-4)*.05f);
            e.wf(w+0x38,(i%13-6)*.15f);
            e.wf(w+0x40,(i%9)*.125f);
            e.wf(w+0x70,(i%5-2)*500);
            e.wf(w+0x74,i&256?-1500:0);
            e.w8(w+0x89,(i/3+5*j)%24);
            e.wf(w+0xa0,(i%31-15)*80);
            e.w8(w+0xb3,(i/13)%7);
            e.wf(w+0xb4,i&32?0:.23f);
        }
        call(0x315548);
        call(0x30f2c0);
        call(0x2f4808);
        call(0x30e9d8);
        call(0x2e7068);
        call(0x2eca48);
    }
    restore(race.conductor+0x208a0,0x90);
    restore(race.conductor+0x20a25,1);
    for (int i=0;i<2048;++i) {
        reset();
        e.wf(f+8,e.rf(f+8)+((i%17)-9)*.04f);
        e.wf(f+0x56c,(i%23-11)*.9f);
        e.wf(f+0x584,(i%13-6)*1100);
        e.wf(f+0x5a0,(i%7-3)*.9f);
        e.wf(f+0x59c,(i%13-6)*.2f);
        e.w8(f+0x69d,(i/5)&0x3f);
        e.w8(f+0x461,i&1);
        e.w8(f+0x486,i%11==0?1:0);
        e.w8(f+0x487,i%17==0?1:0);
        e.w8(f+0x608,i&1);
        e.w8(f+0x4dc,i%31==0);
        e.w16(f+0x4da,i%13==0?15:0);
        e.w8(0x584999,i%3);
        for (u32 j=0;j<2;++j) {
            const auto w=f+0x60+j*0xf4;
            e.w8(w+0x89,(i/37+j)%24);
            e.wf(w+0x8c,e.rf(w+0x8c)+(j?1:-1)*(i%7-3)*.01f);
            e.wf(w+0x38,(i%11-5)*.15f);
        }
        call(0x2e5b50);
    }
    // Start from the stock settings, then change one source byte per
    // test. No curve or sound result comes from the snapshot.
    for (u32 i=0;i<=0x21e;++i) {
        restore(0x584cf0,0x220);
        if (i) e.w8(0x584cf0+i-1,i*73+7);
        const auto predicted=motion::cue_setup({ByteSpan(e.host_ptr(0x584cf0,0x220),0x220)});
        const auto curves=slide_image(predicted.slides,0x7673f8);
        e.call(0x30eee0,{});
        auto& stat=check.counts["cue_setup"];
        ++stat.calls;
        auto compare=[&](u32 addr,u32 bits){
            ++stat.compared;
            if (e.r32(addr)!=bits && ++stat.mismatches<=3)
                std::cerr<<"TT cue setup "<<i<<" at "<<std::hex<<addr<<", native "<<bits
                         <<", original "<<e.r32(addr)<<std::dec<<'\n';
        };
        for (u32 j=0;j<predicted.sound.size();++j) compare(0x7672c8+4*j,predicted.sound[j].bits);
        for (u32 j=0;j<curves.size();j+=4) compare(0x7673f8+j,rd32(curves,j));
    }
    restore(0x584cf0,0x220);
    e.call(0x30eee0,{});
    for (int i=0;i<4096;++i) {
        reset();
        e.w32(0x7672a8,(i/4)%3);
        e.w32(0x7672ac,i%4);
        e.w8(0x583680,(i/7)&1);
        e.wf(f+0x604,(i%9)*500000);
        e.wf(f+0x488,(i%11-5)*.11f);
        for (u32 j=0;j<2;++j) {
            auto w=f+0x60+j*0xf4;
            e.w8(w+0x89,(i/13+3*j)%24);
            e.wf(w+0x28,crawl[(i/3+j)%crawl.size()]);
            e.wf(w+0x30,(i%17-8)*.39f);
            e.wf(w+0x4c,(i%5)*500);
            e.wf(w+0x60,i&32?.75f:0);
            e.wf(w+0x68,(i%13-6)*2150);
            e.wf(w+0xcc,(i%7-3)*.004f);
            e.wf(w+0xd0,(i%17-8)*.08f);
        }
        call(0x2efbd0);
    }
    for (int i=0;i<8192;++i) {
        reset();
        e.w8(f+0x486,i%4);
        e.w8(f+0x487,(i%11)==0?1:0);
        e.w8(f+0x69d,i%47==0?4:0);
        e.w8(f+0x540,(i/3)%6);
        e.w8(f+0x482,i&128?1:0);
        e.w8(f+0x505,i&16?2:0);
        e.w8(f+0x5df,i%13==0?1:0);
        e.w16(f+0x62a,(i/5)%11==0?25:0);
        e.wf(f+0x4ec,10);
        e.wf(f+0x4f0,i%17?2:0);
        e.wf(f+0x4a8,i&64?.1f:.75f);
        e.wf(f+0x4b4,i&512?0:.9f);
        e.wf(f+0x55c,speeds[(i/7)%speeds.size()]);
        e.wf(f+0x560,crawl[(i/11)%crawl.size()]);
        e.wf(f+0x574,(i/47%11-5)*3.6f);
        e.wf(f+0x488,(i/17%11-5)*.08f);
        e.wf(f+0x59c,(i/19%11-5)*.2f);
        e.wf(f+0x5ac,(i/43%11-5)*.35f);
        e.wf(f+0x5a8,(i/97%11-5)*.3f);
        e.wf(f+0x188,(i/13%11-5)*.18f);
        e.wf(f+0x694,(i/9%11)*.22f);
        e.w8(b+0x55,i&32);
        e.w8(b+0x56,i%23==0?2:0);
        e.w8(0x5839c0,i%5==0);
        for (u32 k=0;k<4;++k) e.w8(0x58399c+k,(i>>(6+k))&1);
        const auto c=race.conductor;
        e.w8(c+0x20a6a,i%7==0);
        e.w8(c+0x20a64,60);
        e.wf(f+0x4c4,i&256?5500:0);
        e.w8(c+0x23922,i&256?0:80);
        e.w8(c+0x23923,i&1024?0:40);
        e.w8(c+0x2392b,60);
        e.w8(c+0x2392c,18);
        call(0x2eea58);
        call(0x2ef5e0);
    }
    restore(race.conductor+0x20a64,12);
    restore(race.conductor+0x23922,12);
    for (int i=0;i<8192;++i) {
        reset();
        const auto aux=p+0x10e4;
        e.w8(f+0x486,(i/5)%4);
        e.w8(f+0x487,i%11==0);
        e.w8(f+0x540,(i/3)%6);
        e.w8(f+0x6b8,(i>>1)&1);
        e.w8(f+0x6ca,(i>>2)&1);
        e.w8(f+0x6c9,(i>>3)&1);
        e.w8(b+0x81,(i/37)%5);
        e.w8(0x58397f,i&1);
        e.w8(0x5839ac,i&16);
        e.wf(f+0x4a8,i&32?1:0);
        e.wf(f+0x6ac,i&64?1:i&128?.45f:0);
        e.wf(f+0x4ac,i&512?.6f:1);
        e.wf(f+0x4b4,i&256?.85f:0);
        e.wf(f+0x55c,(i%19-2)*8);
        e.wf(f+0x58c,(i/23%17-8)*.17f);
        e.wf(f+0x488,(i/41%17-8)*.08f);
        e.wf(f+0x508,i%29==0?0:64);
        e.wf(f+0x50c,12);
        e.wf(f+0x5d8,(i/19%7-3)*150);
        e.wf(aux+0x20,i%13==0?0:2);
        e.wf(aux+0x2c,i&1024?.6f:1);
        for (u32 j=0;j<2;++j) {
            auto w=f+0x60+j*0xf4;
            e.w8(w+0x89,(i/61+j)%24);
            e.wf(w+0x38,(i/7%13-6)*.13f);
            e.wf(w+0x3c,i&2048?.7f:1);
            e.wf(w+0x5c,(i/43%13)*.092f);
            e.wf(w+0x48,i%31==0?0:900);
            e.wf(w+0x4c,i%31==0?0:1300);
            e.wf(w+0x64,i&4096?.3f:1);
        }
        call(0x304bc0,aux);
        e.w8(0x58397d,(i/5)&1);
        e.w8(0x58397e,(i/7)&1);
        e.w8(0x5839c6,i&16);
        e.w8(0x5839a0,i&128);
        e.w8(0x5834c3,i&8);
        e.w8(0x5834c4,i&4);
        e.w8(0x5834c5,i&2);
        e.w8(p+0x32,i&1024?2:0);
        e.wf(f+0x490,(i%7)*.11f);
        e.wf(f+0x498,(i%5)*.09f);
        e.wf(f+0x59c,(i%7-3)*.05f);
        e.wf(f+0x4ac,i&512?0:1);
        e.w8(f+0x614,0);
        for (u32 j=0;j<4;++j) {
            e.w8(aux+0x30+j,(i>>(3+j))&1);
            e.w8(aux+0xc+j,(i>>(1+j))&1);
            e.w8(aux+0x1c+j,(i>>(7+j))&1);
        }
        e.call(0x303ea0,{Arg::ptr(b),Arg::ptr(aux),Arg::ptr(i%3>0)});
        check.finish(e);
    }
    for (int i=0;i<16384;++i) {
        reset();
        e.w8(f+0x486,i/67%4);
        e.w8(f+0x487,i%43==0?8:i%13==0);
        e.w8(f+0x462,i/31%7);
        e.w8(f+0x484,i/47%4);
        e.w16(f+0x474,i);
        e.w16(f+0x476,65535-i);
        e.w16(f+0x4da,i%37==0);
        e.w8(f+0x4dc,i%61==0);
        e.w8(f+0x69d,(i/13%4)|0x40);
        e.w8(f+0x6b8,(i>>8)&1);
        e.w8(f+0x648,(i%37)==0);
        e.w8(f+0x542,(i>>6)&3);
        e.w16(f+0x51a,e.r16(p+0x20e)+i%3-1);
        e.w8(f+0x144,(i>>9)&1);
        e.w8(f+0x238,(i>>10)&1);
        e.wf(f+0x580,(i/13%21-10)*.7f);
        e.wf(f+0x55c,speeds[(i/7)%speeds.size()]);
        e.wf(f+0x4a8,(i%7)/6.f);
        e.wf(f+0x4ac,(i%9)/8.f);
        e.wf(f+0x4b0,(i%11)/10.f);
        e.wf(f+0x6ac,(i%5)/4.f);
        e.w8(0x5849b1,(i/23)&1);
        e.wf(0x582df0,.2f);
        e.wf(0x582df4,.1f);
        e.w8(p+0x252,(i>>7)&1?0:7);
        e.w8(p+0x32,i%19==0?4:0);
        e.w8(pad,i&31);
        e.w8(pad+2,i/11%3-1);
        e.w16(pad+4,u16(turns[(i/7)%5]));
        for (int j=1;j<5;++j) {
            const unsigned n=(i/(1+2*j)+j)%7;
            e.w16(pad+6+j*2,(i&(1<<j))?(n>4?4096:n==0?1:n==1?2048:0):(n>3));
        }
        e.call(0x2ea2d8,{Arg::ptr(f),Arg::ptr(pad)});
        check.finish(e);
        e.call(0x2eb678,{Arg::ptr(b),Arg::ptr(i%3==0),Arg::ptr(i%3==1)});
        check.finish(e);
        call(0x2ec048,pad);
    }
    for (int i=0;i<4096;++i) {
        reset();
        e.w8(f+0x486,i%5);
        e.w8(f+0x487,(i/3)%3);
        e.w16(f+0x4da,(i/5)%7==0);
        e.w8(f+0x69d,i%47==0?4:(i>>5)&3);
        e.w8(f+0x6b8,(i>>9)&1);
        e.w8(f+0x6ca,(i>>3)&1);
        e.w8(f+0x6c9,(i>>4)&1);
        e.w8(f+0x542,(i/23)%4);
        e.w8(f+0x540,(i/51)%6);
        e.wf(f+0x4a8,i&8?1:0);
        e.wf(f+0x4ac,i&128?0:1);
        e.wf(f+0x4b0,i&64?1:0);
        e.wf(f+0x4b4,i&16?.8f:0);
        e.wf(f+0x6ac,i&32?1:0);
        e.wf(f+0x55c,speeds[(i/7)%speeds.size()]);
        e.wf(f+0x58c,(i/23%13-6)*.17f);
        e.wf(f+0x488,(i/47%13-6)*.08f);
        e.wf(f+0x6a4,(i%5-2)*.45f);
        e.wf(f+0xc4,i&128?0:1);
        e.wf(f+0x1b8,i&32?1:0);
        e.wf(f+0x80,(i%23-2)*3.f);
        e.wf(f+0x174,(i%17-4)*5.f);
        e.w8(race.conductor+0x23922,i&512?0:60);
        e.w8(race.conductor+0x23923,i&256?0:40);
        e.wf(p+0x1104,i&16?0:2);
        e.w8(p+0x1114,i&4);
        check.chain(e,b);
        call(0x2efbd0);
        call(0x2f5f98);
        call(0x2ef510);
        call(0x2f8158);
    }
    // Boundary tests for the phases surrounding the force calculation.
    // Hardware clock reads are inputs. Use the same zero as in the lap test.
    e.hle(0x504a80,[](Ee& machine){machine.set_v0(0);},"hardware timer");
    for (unsigned i=0;i<2048;++i) {
        reset();
        e.w32(0x773e60,0xbde79f11u*i);
        e.w16(f+0x69e,u16(std::array<int,8>{-32768,-180,-1,0,2,72,32766,32767}[i&7]));
        e.w8(f+0x69d,u8(i));
        e.w8(f+0x628,i&3);
        e.w32(f+0x624,0x43210000+i);
        e.wf(f+0x468,(i&16)?.25f:.01666666f);
        e.wf(f+0x4ac,(i&32)?.1f:0.f);
        e.wf(f+0x4c4,(i&64)?-10000.f:150000.f);
        e.wf(f+0x4ec,(i&128)?1.f:0.f);
        e.wf(f+0x4e8,(i&4)?510.f:500.f);
        e.wf(f+0x4e4,2.f);
        e.wf(f+0x4f0,1.f);
        e.w8(f+0x486,i&3);
        e.w8(f+0x487,(i>>3)&1);
        e.w8(f+0x5dd,(i>>4)&1);
        e.w8(f+0x4d1,(i&1024)?8:0);
        e.w8(f+0x4d2,0);
        e.w8(race.conductor+0x6c,(i>>5)&1);
        e.wf(race.conductor+0x24,.7f);
        for (unsigned j=0;j<2;++j) {
            const auto w=f+0x60+j*0xf4;
            e.wf(w+0xac,(i&256)?-.1f:.1f);
            e.wf(w+0x50,(i&512)?.2f:.7f);
            e.wf(w+0x20,speeds[(i+j)%speeds.size()]);
            e.wf(w+0x28,speeds[(i+3*j)%speeds.size()]);
            e.wf(w+0xa4,(i&1)?.995f:0.f);
            e.wf(w+0x64,(i&8)?1.f:.001f);
            e.wf(w+0xc0,(i&64)?1.f:-1.f);
            e.wf(w+0xc4,(i&128)?100.f:-80.f);
        }
        for (auto pc:{0x2e5670,0x2e5058,0x3a0958,0x2f4a90,0x3001d0,0x2ffb48}) call(pc);
    }
    // Test both directions, same-side drafting and the wrap at the finish.
    if (race.count<2) throw std::runtime_error("Traffic sweep needs two bikes");
    constexpr std::array<float,16> distances_to_bike{-102,-100,-52,-50,-20,-4,-.5f,0,.5f,3,5,10,20,42,55,101};
    for (unsigned i=0;i<4096;++i) {
        reset();
        const auto dx=distances_to_bike[i%distances_to_bike.size()],dy=distances_to_bike[(i/16)%distances_to_bike.size()]*.05f;
        for (u32 j=0;j<2;++j) {
            const u32 a=race.bike(j),q=a+0x104;
            e.w8(q+0x461,j && i%107==0);
            e.w8(q+0x4d1,j && i%23==0?16:0);
            e.w8(a+0x30,j && i%53==0?4:0);
            e.w16(q+0x69e,j && i%19==0?0xffff:0);
            e.w8(a+0x65,(i&256)?1-j:255);
            e.wf(q,j?dx:0.f);
            e.wf(q+4,j?dy:0.f);
            e.wf(q+8,j && i%13==0?7.f:0.f);
            for (u32 k=0;k<6;++k) e.wf(q+12+4*k,k==0 || k==4?1.f:0.f);
            e.wf(q+0x55c,j?((i&1024)?20.f:44.f):33.f);
            e.wf(q+0x66c,j?44.f:((i&2048)?44.f:55.f));
            e.wf(q+0x4c4,j?dx:((i&512)?4500.f:0.f));
        }
        e.w8(race.conductor+0x238e2,i%11==0?6:0);
        e.call(0x3a17f8,{Arg::ptr(race.conductor)});
        check.finish(e);
        e.w8(p+0x10c3,i%7);
        e.wf(p+0x10c4,7.f);
        e.wf(p+0x10c8,20.f);
        e.wf(p+0x10cc,3.5f);
        e.wf(f+0x55c,dx);
        e.wf(f+0x574,2.f*dy);
        e.wf(f+0x4ac,(i&256)?.5f:(i&512)?.2f:.01f);
        e.w8(f+0x5b2,(i/3)%(i%7==6?3:2));
        e.w8(f+0x5b3,(i/5)%3);
        e.wf(f+0x5b4,(i&64)?.1f:.99f);
        e.wf(f+0x5b8,(i&128)?.3f:-.95f);
        call(0x39f9c0);
    }
    for (unsigned i=0;i<4096;++i) {
        reset();
        const u32 c=race.conductor,a=c+0x21d34;
        e.w32(0x582d1c,i&1);
        e.w8(0x582e2b,i%7!=0);
        e.w32(c+0x20924,i%11==0);
        e.w8(f+0x69d,(i&2)?4:0);
        e.wf(f+0x38,(i&8)?15.f:-10.f);
        e.call(0x2e72f0,{Arg::ptr(c),Arg::integer(int(i%3)-1)});
        check.finish(e);
        e.wf(a+8,(i&4)?4.f:18.f);
        for (u32 k=0;k<3;++k) {
            e.wf(a+0xc+4*k,speeds[(i+k)%speeds.size()]*((i&64)?8.f:1.f));
            e.wf(a+0x24+4*k,distances_to_bike[(i+3*k)%distances_to_bike.size()]);
        }
        e.call(0x2e7418,{Arg::ptr(c)});
        check.finish(e);
        e.w8(c+0x23926,i&1);
        e.wf(f+0x624,(i&2)?.3f:0.f);
        const auto kind=int((i/5)%4)-1;
        const float impulse=distances_to_bike[(i/3)%distances_to_bike.size()]*(kind==0?500.f:kind==1?.01f:1.f);
        e.call(0x2f4ab0,{Arg::ptr(b),Arg::integer(kind),Arg::integer(i&3),Arg::flt(impulse)});
        check.finish(e);
    }
    return check.report(std::cout)?0:1;
}
} // namespace tt
