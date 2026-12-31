#include "tt/bike_ground.h"
#include "tt/bike_tire.h"
#include "tt/bike_body.h"
#include "gt4r/sim/rules_body.h"

namespace tt::motion {
namespace {
using gt4r::sim::GroundHit;
bool off_course(int m) { return (m>=2 && m<=4) || m==6; }
F bumps(const Triple& point,Record table,int surface,bool loose,bool all_off,F blend) {
    // 311BA4. Zero height skips the wave. Layout 1 gets a fifth of
    // the response, then a loose wheel with a wheel on asphalt halves it.
    const F height=table(0x3574+4*surface);
    if (height==F{}) return {};
    F wave=gt4r::sim::rules::bump_wave(table.byte(0x364c+surface),point[0],point[2],
                                     table(0x35d4+4*surface))*F::raw(0x3e4ccccc);
    if (loose && !all_off) wave*=F(.5f);
    if (table.byte(0x3634+surface)) wave*=blend;
    return wave*height;
}
} // namespace

void surface_status(Fields& state,int off,int pit,bool signal_pit) {
    state.byte(0x648,off);
    state.byte(0x649,pit);
    state.byte(0x4d1,(state.read().byte(0x4d1)&~0x10)|(pit && signal_pit?0x10:0));
}

ContactPatch find_ground(Fields& state, const Input& b, const RoadGround& ground, bool placing,bool signal_pit) {
    if (state.bytes.data()!=b.state.data.data()) throw gt3r::FormatError("Inconsistent road input");
    // 30A6D0 places the tires under the unloaded wheel centres. The
    // spring correction in 2E57F0 applies from the first driving tick.
    RoadProbe z{};
    if (placing) {
        for (unsigned i=0;i<2;++i) {
            const auto& s=b.state;
            const auto h=z.hub[i]=hub_offset(b,i);
            z.point[i]={s(0)+h[0],s(8)+h[2],-(s(4)+h[1])};
        }
    } else z=road_probe(b);
    ContactPatch result{};
    result.notify=z.notify_player;
    state.byte(0x69d,z.flags);
    state.half(0x69e,z.timer);
    const bool single=z.flags&0x20;
    const auto s=state.read();
    for (unsigned i=0;i<(single?1u:2u);++i) {
        const auto a=0x720+0x34*i, w=wheel_offset(i);
        state.put(w+0x40,z.blend[i]);
        for (u32 k=0;k<3;++k) {
            state.put(w+0xc+4*k,z.hub[i][k]);
            state.put(a+4*k,z.point[i][k]);
        }
        auto from=z.point[i];
        from[1]+=F(2);
        GroundHit hit;
        if (!ground.query(from.data(),hit) || hit.material>=24) {
            result.lost=true;
            state.byte(a+0x30,1);
            if (state.get(a+0x20)<.5f) state.values(a+0x1c,{0,1,0});
            continue;
        }
        state.number(a+0xc,(hit.cluster<<16)|(hit.triangle & 0xffff));
        state.put(a+0x10,hit.point.y);
        state.values(a+0x14,{hit.attr_a,hit.attr_b});
        const auto n=hit.normal;
        if (n.y<.5f) state.values(a+0x1c,{0,1,0});
        else state.values(a+0x1c,{n.x,n.y,n.z});
        state.put(a+0x28,hit.plane_d);
        state.byte(a+0x30,0);
        state.byte(a+0x31,hit.material);
        state.byte(a+0x32,0);
        state.byte(a+0x33,hit.flags);
        result.pit+=hit.flags&1;
        result.off+=off_course(hit.material)||hit.material==12;
    }
    // 30A5D0 leaves the chassis query as the first search hint.
    // 311A40 replaces it with the front patch on subsequent ticks.
    if (!placing && (!single || !s.byte(0x750))) state.number(0x4c8,s.word(0x72c));
    if (single) return result;
    for (unsigned i=0;i<2;++i) {
        const auto a=0x720+0x34*i, w=wheel_offset(i);
        if (s.byte(a+0x30)) {
            state.put(w+0x90,F{});
            continue;
        }
        int surface=gt4r::sim::surface_index(s.byte(a+0x31),s.byte(a+0x33));
        state.byte(w+0x89,surface);
        state.byte(w+0x8a,s.byte(a+0x32));
        state.byte(w+0x8b,s.byte(a+0x33));
        state.put(w+0x8c,s(a+0x10));
        state.put(w+0x90,bumps(z.point[i],b.tuning,surface,off_course(s.byte(a+0x31)),result.off==2,z.blend[i]));
    }
    surface_status(state,result.off,result.pit,signal_pit);
    if (!s.byte(0x487)) {
        if (!(s.byte(0x64c)&1) && result.off==2) {
            state.byte(0x64c,s.byte(0x64c)|1);
            if (s.byte(0x64b)<100) state.byte(0x64b,s.byte(0x64b)+1);
        } else if (!result.off) state.byte(0x64c,s.byte(0x64c)&~1);
    }
    return result;
}
} // namespace tt::motion
