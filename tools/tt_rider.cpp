#include "tt_rider.h"
#include "tt/rider_grips.h"

#include <zlib.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace tt {
namespace {
using namespace gt3r;
using diff::Ee;

// The four short vector programs share a subroutine. In this part of
// the micro store the two lanes never write the same operand in a cycle.
// The angle program also uses DIV and WAITQ. The upper operations use
// the interpreter's COP2 macro equivalents. I takes effect next pair.
constexpr u32 micro = 0x618580, length = 0x138;
template<u32 start,u32 end> void run_micro(Ee& ee) {
    u32 pc = (ee.r32(ee.pc) >> 6) & 0x3ff;
    u32 next = pc + 1;
    bool stop = false;
    for (int count = 0; count < 32 && pc >= start/8 && pc < end/8; ++count) {
        const u32 lower = ee.r32(micro + pc*8), upper = ee.r32(micro + pc*8 + 4);
        pc = next++;
        ee.exec_cop2(0x4a000000 | (upper & 0x1ffffff));
        if (upper >> 31) {
            ee.vi_reg = lower;
        } else if ((lower >> 25) == 0x21) {
            ee.vi[(lower >> 16) & 15] = u16(next);
            next = pc + (s32(lower << 21) >> 21);
        } else if ((lower >> 25) == 0x24) {
            next = ee.vi[(lower >> 11) & 15];
        } else if ((lower & 0xfe0007ff) == 0x8000033c || lower == 0x800533bc || lower == 0x800003bf) {
            ee.exec_cop2(0x4a000000 | (lower & 0x1ffffff));
        } else if (lower != 0x80000035) {
            throw std::runtime_error("Unsupported TT vector instruction");
        }
        if (stop) {
            // This probe replaces VCALLMS alone. Leave the caller's return
            // instruction and its stack adjustment to the EE.
            ee.pc = ee.npc;
            ee.npc += 4;
            return;
        }
        stop = (upper & 0x40000000) != 0;
    }
    throw std::runtime_error("TT vector call exceeded its microprogram");
}

template<size_t N>
double length_squared(const std::array<float, N>& vector) {
    double d = 0;
    for (float v : vector) d += double(v) * v;
    return d;
}

// A captured bone's words: the position, then the rotation at +0x10.
template<class Bone, class Visit>
void bone_words(const Bone& bone, Visit visit) {
    visit(0, bone.pos.x);
    visit(4, bone.pos.y);
    visit(8, bone.pos.z);
    visit(0x10, bone.q.x);
    visit(0x14, bone.q.y);
    visit(0x18, bone.q.z);
    visit(0x1c, bone.q.w);
}
} // namespace

void enable_rider_rotations(Ee& ee) {
    if (crc32(0, ee.host_ptr(micro, length), length) != 0x42f7c677)
        throw std::runtime_error("Missing TT US rotation programs");
    for (u32 pc : {0x4751ec, 0x47574c, 0x475774, 0x47579c}) ee.add_probe(pc, run_micro<0,length>);
}

void enable_camera_angles(Ee& ee) {
    constexpr u32 at=0x490, size=0xc8;
    if (crc32(0,ee.host_ptr(micro+at,size),size) != 0xda090f85)
        throw std::runtime_error("Missing TT US camera angle program");
    ee.add_probe(0x479e20,run_micro<at,at+size>);
}

CapturedPose CapturedPose::read(ByteSpan ram, const Race& race, u32 slot) {
    const u32 model = rd32(ram, race.entry(ram, slot) + 0x4840);
    if (model > ram.size() || 0x2af4 > ram.size()-model || rd32(ram, model+8) != 0x5ce738)
        throw std::runtime_error("Expected a live RaceCarModel");
    const u32 aux = race.bike(slot) + 0xa10;
    const u32 pair = model + (rd32(ram, aux + 0x1d60) ? 0x1db0 : 0x620);
    CapturedPose pose;
    pose.buffer = rd32(ram, pair + 0xd40);
    pose.mode = rd32(ram, aux + 0x1d68);
    if (pose.buffer > 1) throw std::runtime_error("Invalid TT rider buffer");
    const u32 skeleton = pair + 0x6a0*pose.buffer;
    for (size_t i = 0; i < offsets.size(); ++i) {
        const u32 at = skeleton + offsets[i];
        const u32 type = rd32(ram, at+0x20);
        if (type != ((i == 0 || i == 9) ? 0x5d71e8 : 0x5d7238))
            throw std::runtime_error("Invalid TT rider bone type");
        auto& bone = pose.bones[i];
        for (u32 j = 0; j < 3; ++j) bone.position[j] = read_le<float>(ram, at + 4*j);
        for (u32 j = 0; j < 4; ++j) bone.rotation[j] = read_le<float>(ram, at + 16 + 4*j);
        const double norm = length_squared(bone.rotation);
        if (!std::isfinite(length_squared(bone.position)) || !(norm > 0.95 && norm < 1.05))
            throw std::runtime_error("Invalid TT rider transform");
    }
    return pose;
}

CapturedPose::Error CapturedPose::compare(const CapturedPose& observed) const {
    if (buffer != observed.buffer || mode != observed.mode)
        throw std::runtime_error("Mismatched TT rider buffer or mode");
    Error out;
    for (size_t i = 0; i < offsets.size(); ++i) {
        const auto& a = bones[i];
        const auto& b = observed.bones[i];
        const auto same = [](float x, float y) { return std::bit_cast<u32>(x) == std::bit_cast<u32>(y); };
        double d2 = 0, dot = 0;
        for (int k = 0; k < 3; ++k) {
            const double delta = double(a.position[k]) - b.position[k];
            d2 += delta*delta;
            out.exact += same(a.position[k], b.position[k]);
        }
        for (int k = 0; k < 4; ++k) {
            dot += double(a.rotation[k]) * b.rotation[k];
            out.exact += same(a.rotation[k], b.rotation[k]);
        }
        const double norm = std::sqrt(length_squared(a.rotation) * length_squared(b.rotation));
        out.position = std::max(out.position, std::sqrt(d2));
        out.angle = std::max(out.angle, 2 * std::acos(std::min(1.0, std::abs(dot)/norm)));
    }
    return out;
}

void RiderCheck::attach(Ee& ee, const Race& race) {
    attach_doll(ee,race);
    attach_seat(ee,race);
    const auto index = [race](u32 bike) {
        for (u32 i = 0; i < race.count; ++i) if (race.bike(i) == bike) return i;
        throw std::runtime_error("Unknown TT rider slot");
    };
    // 3B2988 -> 3B0CB0. Check the unfiltered targets on every call,
    // including frames that will reuse the previous skeleton.
    ee.add_probe(0x3b2990,[this,index](Ee& e){
        const auto sp=e.g32(29),bike=e.r32(sp+0x994);
        const auto i=index(bike);
        auto& result=results[i];
        const auto d=e.r32(e.r32(sp+0x144)+0x60);
        const auto rig=grips::Geometry::parse(ByteSpan(e.host_ptr(d,0xcc),0xcc));
        const auto angle=posture::F::raw(e.r32(bike+0x784));
        const auto out=grips::targets(rig,angle,e.r32(sp+0x9b8)!=0);
        auto compare=[&](u32 address,posture::V3 v) {
            for(auto word:{v.x,v.y,v.z}) {
                ++result.grip_words;
                if(word.bits!=e.r32(address) && ++result.grip_mismatches<=3)
                    std::cerr<<"TT grip "<<i<<" sp+0x"<<std::hex<<address-sp
                             <<" native=0x"<<word.bits<<" TT=0x"<<e.r32(address)<<std::dec<<'\n';
                address+=4;
            }
        };
        for(unsigned side=0;side<2;++side) {
            compare(sp+0x4a0+16*side,out.grip[side]);
            compare(sp+0x4c0+16*side,out.axis[side]);
        }
    });
    ee.add_probe(0x381670, [this, index](Ee& e) {
        reduced_slot=index(e.a(1));
        const auto seat=e.r32(e.a(0)+0xd44),buffer=e.r32(e.a(0)+0xd40);
        if (seat>1 || buffer>1 || e.g32(31)!=0x3458c0) throw std::runtime_error("Unexpected reduced rider");
        const u32 j=e.a(1)+0xa10+seat*0x1d80;
        const auto word=[&](u32 a){return posture::F::raw(e.r32(a));};
        const auto vec=[&](u32 a){return posture::V3{word(a),word(a+4),word(a+8)};};
        reduced_body=e.a(0)+buffer*0x6a0;
        for (u32 i=0;i<CapturedPose::offsets.size();++i) {
            const u32 p=reduced_body+CapturedPose::offsets[i];
            transported[i].pos=vec(p);
            transported[i].q={word(p+0x10),word(p+0x14),word(p+0x18),word(p+0x1c)};
        }
        carry_rider(transported,{vec(j+0x190),vec(j+0x19c)},{vec(j+0x324),vec(j+0x330)});
    });
    ee.add_probe(0x3458c0, [this](Ee& e) {
        if (!reduced_body) return;
        auto& r=results[reduced_slot];
        for (u32 i=0;i<CapturedPose::offsets.size();++i) {
            const auto& bone=transported[i];
            const u32 at=reduced_body+CapturedPose::offsets[i];
            const auto check=[&](u32 off,posture::F value){
                ++r.reduced_words;
                if (value.bits!=e.r32(at+off) && ++r.reduced_mismatches<=3)
                    std::cerr<<"TT reduced rider "<<reduced_slot<<", bone "<<i<<" +"<<std::hex<<off
                        <<", native "<<value.bits<<", original "<<e.r32(at+off)<<std::dec<<'\n';
            };
            bone_words(bone,check);
        }
        reduced_body=0;
    });
    ee.add_probe(0x3bbdc8, [this, index](Ee& e) { ++results[index(e.a(1))].falling; });
    ee.add_probe(0x380be0, [this, index](Ee& e) {
        slot = index(e.a(2));
        const u32 seat = e.r32(e.a(0) + 0xd44);
        if (seat > 1 || e.fpr[12]) throw std::runtime_error("Expected a TT race pose at t=0");
        record = e.a(2) + 0xa10 + seat*0x1d80 + 0x310;
    });
    ee.add_probe(0x3d8400, [this](Ee& e) {
        if (!record || e.g32(31) != 0x381428) throw std::runtime_error("Unexpected TT rider solver caller");
        body = e.a(1);
        // Only read fixed dimensions. Ignore the previous solved transforms.
        const auto word = [&](u32 at) { return posture::F::raw(e.r32(at)); };
        const auto vec = [&](u32 at) { return posture::V3{word(at), word(at+4), word(at+8)}; };
        skeleton = {};
        for (u32 i = 0; i < CapturedPose::offsets.size(); ++i) {
            const u32 at = body + CapturedPose::offsets[i];
            auto& bone = skeleton[i];
            bone.vec = vec(at+0x30);
            bone.len = word(at+0x40);
            bone.inv = word(at+0x44);
            if (i == posture::kPelvis || i == posture::kScapula) {
                bone.left = vec(at+0x50);
                bone.right = vec(at+0x60);
            }
        }
        const auto input = RidingRecord::read(ByteSpan(e.host_ptr(record, 0x140), 0x140));
        predicted = rider_targets(input, skeleton);
        solve_rider(skeleton, *predicted);
        pitch = e.a(2);
        record = 0;
    });
    ee.add_probe(0x3d9e98, [this](Ee& e) {
        if (!predicted) throw std::runtime_error("Missing native posture prediction");
        auto& result = results[slot];
        ++result.solved;
        const auto scalar = [&](u32 at, posture::F expected) {
            ++result.compared;
            result.mismatches += e.r32(at) != expected.bits;
        };
        const auto vector = [&](u32 at, posture::V3 v) {
            scalar(at, v.x);
            scalar(at+4, v.y);
            scalar(at+8, v.z);
        };
        const u32 control = e.a(0), target = e.a(2);
        const auto& t = predicted->target;
        const auto& c = predicted->controls;
        scalar(pitch, predicted->minimum_pitch);
        scalar(pitch+4, predicted->maximum_pitch);
        scalar(target, t.turn.x);
        scalar(target+4, t.turn.y);
        scalar(target+8, t.turn.z);
        scalar(target+12, t.turn.w);
        vector(target+0x10, t.pelvis);
        vector(target+0x40, t.chest);
        vector(target+0xb0, t.chest_forward);
        vector(e.a(3), predicted->look);
        for (u32 i = 0; i < 2; ++i) {
            vector(target+0x20+16*i, t.foot[i]);
            vector(target+0x50+16*i, t.hand[i]);
            vector(target+0x70+16*i, t.palm[i]);
            const u32 base = control+4*i;
            scalar(base, c.elbow[i]);
            scalar(base+8, c.knee[i]);
            scalar(base+0x10, c.shank_in[i]);
            scalar(base+0x18, c.hand_turn[i]);
            scalar(base+0x20, c.grip_side[i]);
            scalar(base+0x38, c.heel_tilt[i]);
        }
        scalar(control+0x50, c.twist);
        scalar(control+0x54, c.pelvis_roll);
        scalar(control+0x58, c.pelvis_twist);
        scalar(control+0x5c, c.lean);
        scalar(control+0x64, c.head_pitch);
        vector(control+0x90, c.head_up);
        predicted.reset();
    });
    ee.add_probe(0x381428, [this](Ee& e) {
        auto& result = results[slot];
        const auto scalar = [&](u32 off, posture::F v) {
            ++result.bone_words;
            if (e.r32(body + off) != v.bits) {
                if (!result.bone_mismatches) result.first_mismatch = off;
                if (++result.bone_mismatches<=12)
                    std::cerr<<"TT rider "<<slot<<" solve "<<result.solved<<" bone +"<<std::hex<<off
                        <<", native "<<v.bits<<", original "<<e.r32(body+off)<<std::dec<<'\n';
            }
        };
        for (u32 i = 0; i < CapturedPose::offsets.size(); ++i) {
            const auto& bone = skeleton[i];
            const u32 at = CapturedPose::offsets[i];
            bone_words(bone, [&](u32 off, posture::F v) { scalar(at + off, v); });
        }
    });
}
} // namespace tt
