#pragma once

// Optional operand samples from TT's instructions. This is an observer of
// the reference execution in ttsession. It never writes a register, supplies
// a result, or changes the native physics engine.
#include "tt_ee.h"

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace tt {
class FloatSites {
    using Ee = gt3r::diff::Ee;
    using U = gt3r::u32;
    // Low three bits are the operation in tests/float_probe.py. Bit 3 is
    // VU0. The other fields identify the lane and destination overlap.
    enum : U { Add, Sub, Mul, Div, Sqrt, Rsqrt, Madd, Msub, Vu,
               Left=1<<6, Right=1<<7, Acc=1<<8, Convert=1<<9, Skip=0xffffffffu };

    struct Site {
        U address, kind, left, right, dest, sub;
        U count = 0;

        void sample(std::FILE* file, U lane, U a, U b, U acc) const {
            std::array<U,6> record{address,kind | (lane<<4),count,a,b,acc};
            if(std::fwrite(record.data(),sizeof(U),record.size(),file)!=record.size())
                throw std::runtime_error("Cannot write operand sample");
        }
        void operator()(const Ee& cpu, std::FILE* file) {
            // Keep initialization plus logarithmically spaced visits
            // at each PC. A hot vector loop cannot drown out a rare root.
            if(++count>8 && !std::has_single_bit(count))return;
            if(kind&Convert) {
                // One source. Keep the lane and whether the destination
                // overwrites it. VU0 conversion writes ft, not fd.
                if((kind&15)<2)sample(file,0,cpu.fpr[left],0,0);
                else for(U i=0;i<4;++i)if(dest&(8u>>i))
                    sample(file,i,cpu.vf[left][i],0,0);
                return;
            }
            if(!(kind&Vu)) {
                sample(file,0,cpu.fpr[left],cpu.fpr[right],cpu.facc);
                return;
            }
            const auto& s=cpu.vf[left];
            const auto& t=cpu.vf[right];
            if(sub>=0x38) {
                sample(file,0,s[dest&3],t[dest>>2],0);
                return;
            }
            for(U i=0;i<4;++i) {
                if(sub==0x2e) {
                    if(i<3)sample(file,i,s[(i+1)%3],t[(i+2)%3],cpu.vacc[i]);
                } else if(dest&(8u>>i)) {
                    const U rhs=sub<0x1c?t[sub&3]:
                        sub<0x28?((sub&2)?cpu.vi_reg:cpu.vq):t[i];
                    sample(file,i,s[i],rhs,cpu.vacc[i]);
                }
            }
        }
    };

    static U scalar(U op) {
        if(op<=4)return op;
        if(op==0x16)return Rsqrt;
        if(op>=0x18 && op<=0x1a)return op-0x18;
        if(op>=0x1c && op<=0x1f)return (op&1)?Msub:Madd;
        return Skip;
    }
    static U vector(U op,bool special) {
        if(op<16)return std::array<U,4>{Add,Sub,Madd,Msub}[op>>2];
        if(op>=0x18 && op<0x1c)return Mul;
        if(op==0x1c || op==0x1e || op==0x2a)return Mul;
        if(op>=0x20 && op<=0x2d && op!=0x2b)
            return std::array<U,4>{Add,Madd,Sub,Msub}[(op&1) | ((op&4)>>1)];
        if(op==0x2e)return special?Mul:Msub;
        if(special && op>=0x38 && op<=0x3a)return Div+op-0x38;
        return Skip;
    }

    std::FILE *out=nullptr,*conversions=nullptr;
    static std::FILE* create(const char* name) {
        const char* path=std::getenv(name);
        if(!path || !*path)return nullptr;
        auto* file=std::fopen(path,"wbx");
        if(!file)throw std::runtime_error(std::string("Cannot create new ")+name+" file");
        return file;
    }
public:
    FloatSites()=default;
    FloatSites(const FloatSites&)=delete;
    FloatSites& operator=(const FloatSites&)=delete;
    ~FloatSites(){
        if(out)std::fclose(out);
        if(conversions)std::fclose(conversions);
    }

    void attach(Ee& cpu) {
        static_assert(std::endian::native==std::endian::little);
        out=create("TTR_FLOAT_SITES");
        conversions=create("TTR_CONVERSION_SITES");
        if(!out && !conversions)return;
        for(U pc=programStart;pc<textEnd;pc+=4) {
            const U bits=cpu.r32(pc);
            const bool vu=(bits>>25)==0x25;
            if(!vu && (bits>>21)!=0x230 && (bits>>21)!=0x234)continue;
            const U func=bits&63, fd=(bits>>6)&31, fs=(bits>>11)&31, ft=(bits>>16)&31;
            const bool special=vu && func>=0x3c;
            const U op=special?((fd<<2)|(func&3)):func;
            const U dest=(bits>>21)&15;
            if(conversions) {
                U code=Skip;
                if((bits>>21)==0x230 && func==0x24)code=0; // cvt.w.s
                if((bits>>21)==0x234 && func==0x20)code=1; // cvt.s.w
                if(special && ft && op>=0x10 && op<=0x17)code=2+op-0x10; // vitof, vftoi
                if(code!=Skip) {
                    code|=Convert;
                    if(fs==(vu?ft:fd))code|=Left;
                    cpu.add_probe(pc,[this,site=Site{pc,code,fs,ft,dest,op}](Ee& e) mutable {
                        site(e,conversions);
                    });
                }
            }
            if(!out || (!vu && (bits>>21)!=0x230))continue;
            U kind=vu?vector(op,special):scalar(op);
            if(kind==Skip)continue;
            if(vu)kind|=Vu;
            // MADD.S and MSUB.S read ACC but write fd. The scalar
            // instructions that write ACC have no overlap with fs or ft.
            if((!vu && func>=0x18 && func!=0x1c && func!=0x1d) || (special && op<0x38))kind|=Acc;
            else if(!special) {
                if(fd==fs && kind!=Sqrt)kind|=Left;
                if(fd==ft)kind|=Right;
            }
            cpu.add_probe(pc,[this,site=Site{pc,kind,fs,ft,dest,op}](Ee& e) mutable {
                site(e,out);
            });
        }
    }
    void finish() {
        for(auto** stream:{&out,&conversions})if(*stream) {
            const int status=std::fclose(*stream);
            *stream=nullptr;
            if(status)throw std::runtime_error("Cannot finish operand samples");
        }
    }
};
} // namespace tt

