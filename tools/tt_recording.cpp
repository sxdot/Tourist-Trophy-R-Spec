#include "tt_recording.h"
#include "tt/race_input.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>

namespace tt {
namespace {
using namespace gt3r;
using diff::Ee;
using diff::Arg;
using recording::PadRecord;

bool compare(Ee& e,u32 recorder,u32 frame,const std::vector<PadRecord>& frames,const PadRecord& last,bool exact=true) {
    const auto start=e.r32(recorder+0x48);
    auto size=e.r32(start+4);
    if(e.r32(start)!=frames.size()+1 || size<8 || size>e.r32(recorder+0x4c)) throw FormatError("Bad TT stream length");
    const auto bytes=ByteSpan(e.host_ptr(start,size),size);
    // Without exact mode the caller decoded these frames from the same buffer.
    const auto decoded=exact?recording::play(bytes):frames;
    const auto encoded=gt4r::replay::encode_stream(frames,last);
    const bool same=encoded.size()>=size && std::equal(bytes.begin(),bytes.end(),encoded.begin());
    if(exact && !same) throw FormatError("TT and GT4R stream encoders differ");
    if(decoded.size()!=frames.size()) throw FormatError("Incorrect controller frame count");
    e.call(0x2e7be0,{Arg::ptr(recorder)});
    for(size_t i=0;i<frames.size();++i) {
        e.call(0x2e7d78,{Arg::ptr(recorder),Arg::ptr(frame)});
        if(decoded[i]!=frames[i] || std::memcmp(e.host_ptr(frame,32),decoded[i].bytes.data(),32))
            throw FormatError("Controller replay differed at step "+std::to_string(i+1));
    }
    e.call(0x2e7d78,{Arg::ptr(recorder),Arg::ptr(frame)});
    if(!e.r32(recorder+0x38)) throw FormatError("Recording ended late");
    return same;
}
} // namespace

RecordedInput::RecordedInput(ByteSpan ram,Race race,const char* file,unsigned steps,bool required) {
    if(file || required) {
        const auto d=race.controller(ram,!file);
        frame=d+(rd32(ram,d+0x1c8)?0xdc+0x18:0x150);
    }
    if(!file) return;
    std::ifstream stream(file,std::ios::binary|std::ios::ate);
    if(!stream || stream.tellg()!=std::streamoff(16*steps)) throw FormatError("Expected 16 pad bytes per step");
    tape.resize(16*steps);
    if(!stream.seekg(0).read(reinterpret_cast<char*>(tape.data()),tape.size())) throw FormatError("Failed to read controls");
    for(unsigned n=0;n<steps;++n) if(tape[16*n+3]>16) throw FormatError("Invalid pad count");
}

void RecordedInput::supply(Ee& cpu,unsigned step) const {
    if(!tape.empty()) cpu.write_bytes(frame,ByteSpan(tape).subspan(16*(step-1),16));
}
void RecordedInput::report(Ee& cpu,Race race,unsigned i) const {
    const auto f=race.bike(i)+0x104,c=race.conductor;
    std::cout<<','<<cpu.r32(c+0x23960)<<','<<cpu.r32(c+0x23964)<<','<<cpu.rf(f+0x464)<<','<<cpu.rf(f+0x66c);
    for(unsigned j=0x4ce;j<=0x4d3;++j) std::cout<<','<<unsigned(cpu.r8(f+j));
    std::cout<<','<<cpu.r32(f+0x630)<<','<<cpu.r32(f+0x634)<<','<<cpu.r32(c+0x21468+4*i)<<','<<cpu.r16(f+0x62a);
    for(unsigned j=0;j<4;++j) std::cout<<','<<(i?0:cpu.r32(frame+4*j));
}

PlaybackInput checked_playback(ByteSpan ram,Race race,unsigned slot) {
    const auto buffer=race.playback_buffer(ram,slot);
    const auto r=race.controller(ram,true,slot)+0xdc;
    auto frames=recording::play_buffer(buffer);
    if(frames.empty()) throw FormatError("Expected a playable recording");
    Ee cpu;
    load_snapshot(cpu,ram);
    // There is no guaranteed value for the unplayed closing frame.
    // Report whether simply repeating the last played sample suffices.
    bool same=compare(cpu,r,0x80000,frames,frames.back(),false);
    return {std::move(frames),rd32(buffer,4),same};
}

int check_playback(const char* file) {
    const auto ram=read_snapshot(file);
    const auto race=find_race(ram);
    auto [frames,bytes,same]=checked_playback(ram,race);
    const unsigned ports=race.table==Race::battle?2:1;
    if(ports==2) {
        const auto other=checked_playback(ram,race,1);
        if(other.frames.size()!=frames.size())throw FormatError("Unequal 2P Battle recording lengths");
        bytes+=other.bytes;
        same&=other.repeat_last;
    }
    std::cout<<"playback.frames="<<frames.size()<<"\nplayback.bytes="<<bytes
             <<"\nplayback.ports="<<ports
             <<"\nplayback.repeat_last="<<same<<"\nplayback.checked="<<32*ports*frames.size()
             <<"\nplayback.mismatches=0\n";
    return 0;
}

int port_cases(const char* file) {
    const auto ram=read_snapshot(file);
    const auto race=find_race(ram);
    const auto d=race.controller(ram),g=d+0x14,port=rd32(ram,d+0x194);
    if(port>ram.size()-0x100 || rd32(ram,port)!=0x5d9500 || rd32(ram,d+0x170)!=d+0x150 ||
       rd16(ram,g+4)!=0x3a || rd16(ram,g+6)!=27 || ram[g+0x42]!=64)
        throw FormatError("Expected PS2 game port configuration");
    const auto initial=input::PadSettings::read(ByteSpan(ram).subspan(port+0x28,29));
    Ee e;
    load_snapshot(e,ram);
    constexpr u32 dest=0x80000,source=0x80100;
    const auto base=e.r32(d);
    if(base>ram.size()-12 || e.r32(base)!=0x5db380 || e.r32(base+8)!=0x598640)
        throw FormatError("Expected TT pad calibration");
    e.write_bytes(source,ByteSpan(ram).subspan(g,0x4e));
    e.w16(source,0x4c);
    e.w16(source+2,0x50);
    e.w16(source+0x3e,12);
    e.w8(source+0x42,48);
    e.w8(source+0x45,0);
    e.w16(source+0x46,0);
    e.w16(source+0x48,0);
    e.w16(source+0x4a,2);
    u64 calibration=0,errors=0;
    for(u32 i=0;i<65536;++i) {
        input::PadSample pad;
        pad.buttons=u16(i);
        input::GamePort direct;
        for(u32 k=0;k<16;++k) direct.axis[k]=pad.axes[k]=u8(i*(2*k+1)+17*k+(i>>8));
        direct.make_halves();
        for(u32 k=0;k<27;++k) e.w16(source+8+2*k,direct.axis[k]);
        e.w8(source+0x43,u8(pad.buttons));
        e.w8(source+0x44,u8(pad.buttons>>8));
        e.call(0x4ca720,{Arg::ptr(dest),Arg::ptr(source),Arg::ptr(0x598640)});
        const auto converted=input::calibrate(pad);
        auto check=[&](u32 pos,u32 original,u32 native) {
            ++calibration;
            if(original==native || ++errors>12) return;
            std::cerr<<"raw pad "<<i<<" field "<<pos<<" program "<<original<<" native "<<native<<'\n';
        };
        for(u32 k=0;k<27;++k) check(k,e.r16(dest+8+2*k),u16(converted.axis[k]));
        for(u32 k=0;k<8;++k) check(27+k,e.r8(dest+0x43+k),u8(converted.buttons>>(k*8)));
    }
    std::cout<<"calibration.cases=65536\ncalibration.compared="<<calibration<<"\ncalibration.mismatches="<<errors<<'\n';
    if(errors) return 1;
    u64 compared=0,wheel_compared=0,different=0,shifts=0,axis=0,drive=0,replay=0,tuck=0,back=0;
    u64 wheel_drive=0,wheel_replay=0;
    constexpr u32 total=65536+4096+16384,per_wheel=16384+1024;
    for(u32 i=0;i<total+3*per_wheel;++i) {
        auto keys=initial;
        input::GamePort raw{};
        using Pad=input::GamePort::Pad;
        int mode=0;
        if(i<65536) {
            raw.pad=Pad::DualShock;
            raw.buttons=u64(i)<<16;
        } else if(i<65536+4096) {
            const u32 button=(i-65536)/256,value=i%256;
            raw.pad=Pad::DualShock2;
            if(button<12) {
                raw.axis[4+button]=s16(value);
                raw.set(gt4r::input::button_bit(gt4r::input::Device::DualShock2,button<2?1-button:button));
            } else raw.axis[button-12]=s16(value);
            raw.make_halves();
        } else if(i<total) {
            mode=(i/7)%5;
            raw.pad=i%3!=1?Pad::DualShock2:Pad::DualShock;
            raw.buttons=(i*57985257u)^(i*3277u);
            for(u32 k=0;k<16;++k) {
                raw.axis[k]=s16((i*(2*k+3)+(i/3)+19*k)%256);
                keys.buttons[k]=s8(int((i+11*k+i/11)%21)-1);
                if(k<12) keys.axes[k]=s8(int((i+3*k+i/5)%10)-1);
            }
            raw.make_halves();
        } else {
            // Original presets are left intact. Sweep every steering
            // sample and pedal byte plus simultaneous pad and wheel use.
            const u32 n=(i-total)%per_wheel;
            raw.wheel=u8(1+(i-total)/per_wheel);
            raw.axis[24]=s16(int(n&16383)-8192);
            raw.axis[25]=s16(n&255);
            raw.axis[26]=s16((n*37+5)&255);
            raw.buttons=u64(1)<<(32+n%32);
            if(n>=16384) {
                mode=n%5;
                raw.pad=Pad::DualShock2;
                raw.buttons=(u64(n*2654435761u)<<32)|(n*40503u);
                for(u32 k=0;k<16;++k)raw.axis[k]=s16((n*(2*k+1)+7*k)&255);
                raw.make_halves();
            } else if(n>=8192)mode=2;
        }
        e.w16(g+2,u16((int(raw.pad)<<4)|raw.wheel));
        for(u32 k=0;k<27;++k) e.w16(g+8+2*k,u16(raw.axis[k]));
        for(u32 k=0;k<8;++k) e.w8(g+0x43+k,u8(raw.buttons>>(8*k)));
        for(u32 k=0;k<12;++k) e.w8(port+0x29+k,keys.axes[k]);
        for(u32 k=0;k<16;++k) e.w8(port+0x35+k,keys.buttons[k]);
        const auto z=input::read_pad(raw,keys,mode);
        e.call(0x402d00,{Arg::ptr(port),Arg::ptr(d+0x170),Arg::ptr(g),Arg::integer(mode)});
        auto check=[&](u32 addr,u32 predicted) {
            if(i<total)++compared;
            else ++wheel_compared;
            const u32 got=e.r32(addr);
            if(got==predicted || ++different>14) return;
            std::cerr<<"input "<<i<<" mode "<<mode<<" D+"<<std::hex<<addr-d<<" program "<<got
                     <<" native "<<predicted<<std::dec<<'\n';
        };
        std::array<u8,32> frame{};
        z.frame.to_bytes(frame.data());
        for(u32 k=0;k<32;k+=4) check(d+0x150+k,rd32(frame,k));
        check(d+0x174,z.views);
        for(u32 k=0;k<4;++k) check(d+0x178+4*k,z.sticks[k].bits);
        check(d+0x188,z.menu);check(d+0x18c,z.replay);check(d+0x190,z.special);
        if(i>=total) {
            if(!mode || mode==2)++wheel_drive;else ++wheel_replay;
            continue;
        }
        if(!mode || mode==2)++drive;else ++replay;
        shifts+=z.frame.shift!=0;
        axis+=z.frame.kind==2;
        back+=(z.frame.nitrous&8)!=0;
        tuck+=(z.frame.nitrous&1)!=0;
    }
    std::cout<<"port.cases="<<total<<"\nport.wheels="<<3*per_wheel<<"\nport.drive="<<drive<<"\nport.watch="<<replay<<"\nport.stick="<<axis
             <<"\nport.shift="<<shifts<<"\nport.tuck="<<tuck<<"\nport.look="<<back
             <<"\nport.wheel_drive="<<wheel_drive<<"\nport.wheel_watch="<<wheel_replay
             <<"\nport.compared="<<compared<<"\nport.wheel_compared="<<wheel_compared<<"\nport.mismatches="<<different<<'\n';
    return different?1:0;
}

int replay_cases(const char* image) {
    Ee e;
    load_program(e,image);
    constexpr u32 r=0x910000,frame=0x920000,buffer=0x940000,size=0x40000;
    e.call(0x2e7b48,{Arg::ptr(r),Arg::ptr(buffer),Arg::integer(size)});
    e.call(0x2e7be0,{Arg::ptr(r)});
    std::vector<PadRecord> frames;
    auto push=[&](const PadRecord& p) {
        e.write_bytes(frame,p.bytes);
        e.call(0x2e8140,{Arg::ptr(r),Arg::ptr(frame)});
    };
    u32 seed=187;
    auto random=[&](){seed=seed*1664525+1013904223;return seed>>12;};
    for(unsigned k=0;k<16384;++k) {
        PadRecord p{};
        auto& a=p.bytes;
        auto half=[&](u32 off,s16 value){a[off]=u8(value);a[off+1]=u8(u16(value)>>8);};
        if(k%17<11 && k) p=frames.back();
        else {
            a[0]=u8(random()%32);
            a[1]=u8(random()%7);
            a[2]=u8(random()%3-1);
            a[3]=16;
            for(u32 pos:{4,8,10,12,14}) half(pos,s16(pos==4?int(random()%8193)-4096:int(random()%4097)));
            a[7]=u8(random()%16);
            for(unsigned j=0;j<16;++j) a[16+j]=u8(random());
        }
        if(k%61==0) half(4,s16(int(k%41)-20));
        frames.push_back(p);
        push(p);
    }
    PadRecord last{};
    push(last);
    e.call(0x2e84a0,{Arg::ptr(r)});
    compare(e,r,frame,frames,last);
    std::cout<<"replay.frames="<<frames.size()<<"\nreplay.bytes="<<e.r32(buffer+4)
             <<"\nreplay.fields="<<32*frames.size()<<"\nreplay.mismatches=0\n";
    unsigned tails=0;
    for(unsigned pattern=0;pattern<12;++pattern) for(unsigned count=2;count<=130;++count) {
        frames.assign(count,PadRecord{});
        for(auto& p:frames) {
            auto& a=p.bytes;
            a[0]=pattern%3==1?7:pattern%3==2?20:0;
            if(pattern%4==1) a[7]=1;
            if(pattern%5==2) a[2]=1;
            if(pattern%6==3) {a[3]=6;a[16]=5;}
        }
        if(pattern>=6) frames.back().bytes[7]^=1;
        // Playback in the US program can fetch past its last whole
        // byte. Specify the padding here rather than inherit old data.
        e.write_bytes(buffer,Bytes(256));
        e.call(0x2e7b48,{Arg::ptr(r),Arg::ptr(buffer),Arg::integer(size)});
        e.call(0x2e7be0,{Arg::ptr(r)});
        for(const auto& p:frames) push(p);
        e.call(0x2e84a0,{Arg::ptr(r)});
        last=frames.back();
        frames.pop_back();
        compare(e,r,frame,frames,last);
        ++tails;
    }
    std::cout<<"replay.short="<<tails<<"\n";
    return 0;
}
} // namespace tt
