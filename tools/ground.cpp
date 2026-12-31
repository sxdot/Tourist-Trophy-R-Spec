// Compare GT4's native road lookup with the US TT program on the same RNW4 data.
#include "tt/assets.h"
#include "base/file.h"
#include "base/log.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/sim/ground.h"
#include "gt4r/sim/ai/course_lines.h"
#include "tt_ee.h"
#include "tt/bike_driver.h"
#include "tt/race_session.h"
#include "gt4r/race/sections.h"
#include "base/ee_math.h"
#include "tt/bike_recovery.h"
#include "tt_race.h"
#include "tt_object_checks.h"

#include <algorithm>
#include <bit>

#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace gt4r;
using gt3r::diff::Arg;
using gt3r::diff::Ee;
using gt3r::ee::F;
using course::Vec3;

constexpr u32 relocate = 0x3841e0, query = 0x384380, testCluster = 0x3848f8;

// The public GT4 GroundHit leaves out TT's +0x2c word. Check it independently
// against the last segment passed to the original cluster test. The lookup
// tree can split the ray, so its endpoints need not be the original ones.
using Point = std::array<F, 3>;
struct Segment {
    Point start{}, end{};
    int cluster = -1;
};

F fraction(const course::Runway& road, int triangle, const Segment& line) {
    const auto& indices = road.triangles.at(triangle).v;
    auto vertex = [&](int i) {
        const auto p = road.vertices.at(indices[i]).pos;
        return Point{F(p.x), F(p.y), F(p.z)};
    };
    auto subtract = [](const Point& a, const Point& b) {
        return Point{a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    };
    const auto origin = vertex(0);
    const auto u = subtract(vertex(1), origin), v = subtract(vertex(2), origin);
    const Point n{u[1]*v[2] - u[2]*v[1], u[2]*v[0] - u[0]*v[2], u[0]*v[1] - u[1]*v[0]};
    auto dot = [&](const Point& p) { return n[0]*p[0] + n[1]*p[1] + n[2]*p[2]; };
    const F denominator = dot(subtract(line.end, line.start));
    return denominator == F{} ? F{} : dot(subtract(origin, line.start)) / denominator;
}

struct Counts {
    unsigned calls = 0, hits = 0, different = 0;
};

struct Report {
    unsigned sets = 0, retried = 0;
    unsigned raw_points = 0, points = 0, dropped = 0, pit_surfaces = 0;
    unsigned courses = 0, within = 0, differentTriangle = 0;
    std::map<std::string, Counts> groups;
    std::map<std::string, unsigned> errors;
    std::set<unsigned> materials;
};

struct Result {
    bool found;
    float y;
    int triangle;
};

// Verify the conversion, including empty course slots, both built-in
// defaults and the separate event percentage pass. Use sentinel bytes
// in the gaps to detect unintended writes by either side.
void check_profiles(Ee& e,const course::AiData& input,Report& r,const std::string& path) {
    const u32 c=e.alloc(0x24200),outer=e.alloc(0xc0),b=c+0x6920,p=c+0xa8,h=b+0x14;
    const u32 d=c+0x23bbc,event=c+0x238e0;
    auto read=[&](u32 a,u32 n){return tt::motion::Record{ByteSpan(e.host_ptr(a,n),n)};};
    e.w32(c+0x20a20,outer);
    e.w32(c+0x240fc,d);
    e.w32(b+16,p);e.w32(h+0xe4,c);e.w32(h+0xe8,b);
    e.w8(b+0x564,0);e.w8(p+0x30,1);
    e.w32(p+0x1088,F(3000).bits);
    e.w32(p+0x10b8,F(5).bits);
    e.w32(p+0x10bc,F(11).bits);
    e.w32(p+0x10d0,F(18).bits);
    e.call(0x435d48,{});
    const gt3r::Bytes before(0xe0,0xa5);
    const u32 scratch=e.alloc(128);
    for (unsigned cls=0;cls<4;++cls) {
        e.w8(p+0x31,u8(cls));
        const u32 slot=outer+0xa8+4*cls;
        if (input.sets[cls]) ++r.sets;
        for (unsigned sample=0;sample<20;++sample) {
            const bool cpu=sample&1;
            const bool fallback=(sample<4 && !input.sets[cls]) || sample==4 || sample==5;
            const bool changed=sample>5;
            const unsigned type=sample==4?1:sample==5?3:(sample/2)%4;
            const u32 set=fallback?0x586310+(type>=2?64:0):scratch;
            e.w32(slot,fallback?0:set);
            if (changed) {
                for (unsigned j=0;j<128;++j) e.w8(set+j,u8((j*71+sample*37+r.courses*61+cls*7)%211));
                e.w8(set+6,u8(20+sample));
                e.w8(set+0x1b,32);
                e.w8(set+0x13,u8(17*sample+r.courses));
                if (sample==10) e.w8(set+0x1c,0);
            } else if (!fallback) e.write_bytes(set,*input.sets[cls]);
            e.w8(p+0x10c3,sample==8?7:0);
            e.w8(b+0x58a,cpu?2:0);
            e.w8(event+12+cls,u8(sample*10));
            e.w8(event+16+cls,u8(sample*11));
            e.w8(event+20+cls,u8(sample*9));
            e.write_bytes(d,before);
            const auto z=tt::motion::driver_setup(read(set,64),{before},read(p,0x1168),
                read(0x580000,0x10000),read(event,0x80),cpu);
            e.call(0x4332c0,{Arg::ptr(h),Arg::integer(cls),Arg::integer(type)});
            if (cpu) e.call(0x433898,{Arg::ptr(h),Arg::integer(cls)});
            e.call(0x433b58,{Arg::ptr(h),Arg::ptr(p)});
            auto& stat=r.groups["profile"];
            auto check=[&](u32 a,u32 expected) {
                ++stat.calls;
                if (e.r32(a)==expected) {++stat.hits;return;}
                ++stat.different;
                if (++r.errors["profile"]<=10)
                    std::cerr<<path<<" class "<<cls<<" sample "<<sample<<" address "<<std::hex
                        <<(a>=d?'D':'H')<<'+'<<a-(a>=d?d:h)<<" program "<<e.r32(a)<<" native "<<expected<<std::dec<<'\n';
            };
            for (u32 o=0;o<0xe0;o+=4) check(d+o,rd32(z.profile,o));
            check(h+0xb8,z.corner.bits);check(h+0xbc,z.brake.bits);check(h+0xc0,z.alongside.bits);
        }
    }
}

// Feed the US License and Challenge rows to the original conductor.
// Keep the fractions at the gates, but use its actual signed grid
// distance and hint for the placement calls.
void check_test_starts(Ee& e,const std::string& path,const tt::tour::Events& book,
                       const sim::ai::CourseLines& lines,gt3r::ByteSpan section,u32 k,u32 outer,Report& r) {
    const auto markers=gt4r::race::road_sections(section);
    const u32 c=e.alloc(0x24200),b=c+0x6920,out=e.alloc(32);
    e.w32(c+0x20a20,outer);
    e.w32(b+4,c);
    const F lap(lines.lap());
    u32 stop=0;
    int distance=0,crossings=0;
    // Only the arithmetic between taking the entry and placing it.
    e.probe(0x30b800,[&](Ee& x){
        stop=x.g32(31);
        x.set32(19,b);
        x.set32(20,0);
        x.set32(22,x.a(0));
    });
    e.probe(0x30b888,[&](Ee& x){
        crossings=int(x.g32(20));
        distance=gt3r::s32(x.g32(22));
        x.set32(31,stop);
        x.pc=0x2f05c0; // jr ra, nop
        x.npc=x.pc+4;
    });
    for(const auto* list:{&book.licenses,&book.challenges})for(const auto& key:*list) {
        const auto& event=book.event(key);
        if("crs/"+event.data.course!=path || !event.approach || !event.speed)continue;
        e.w32(c+0x241cc,event.test()?0x5d6548:0x5d6aa0);
        e.w8(c+0x20a2a,u8(event.section));
        e.w32(outer+0xb8,u32(event.section));
        const auto rules=tt::race::Rules::from_event(event);
        const F start=event.section<0?F{}:F(markers.at(event.section).start);
        e.w8(c+0x2392e,u8(event.speed));
        for(int slot=0;slot<event.data.grid;++slot) {
            const int offset=slot?gt3r::read_le<gt3r::s16>(event.data.bytes,0x2c+2*slot)
                                 :gt3r::read_le<gt3r::s16>(event.data.bytes,0x14);
            e.w16(c+0x23934+2*slot,u16(offset));
            if(slot)e.w8(c+0x2392e + slot,event.data.bytes.at(0x7f+slot));
            for(unsigned j=0;j<3;++j)e.w32(out+4*j,0);
            e.call(0x3a3838,{Arg::ptr(c),Arg::integer(slot),Arg::ptr(out),Arg::ptr(out+4),Arg::ptr(out+8)});
            const int raw=gt3r::s32(e.r32(out+4));
            const int speed=slot && event.data.bytes.at(0x7f+slot)?event.data.bytes.at(0x7f+slot):event.speed;
            e.call(0x30b800,{Arg::integer(raw)});
            const auto grid=tt::timing::TestGrid::from(lap,start,slot?int(rules.position[slot]):-rules.approach);
            auto& g=r.groups["test_grid"];
            ++g.calls;
            // Rivals at positive offsets go through 2F1440 (kind 1).
            // A negative approach with a speed uses 2F1538 (kind 2).
            if(e.r32(out)==(offset<0?2u:1u) && e.r32(out+8)==u32(speed) &&
               grid.distance==distance && grid.crossings==crossings)++g.hits;
            else {
                ++g.different;
                if(++r.errors["test_grid"]<=4)
                    std::cerr<<key<<" slot "<<slot<<" TT kind "<<e.r32(out)<<" speed "<<e.r32(out+8)<<" raw "<<raw
                             <<" position "<<distance<<"/"<<crossings<<" native "<<grid.distance<<"/"<<grid.crossings<<'\n';
            }
            const F at=gt3r::ee::int_to_f(distance);
            const auto placed=e.call(0x437788,{Arg::ptr(k),Arg::integer(6),Arg::ptr(out),
                Arg::ptr(out+4),Arg::ptr(out+8),Arg::ptr(out+12),Arg::ptr(out+16),Arg::integer(0),
                Arg::fbits(at.bits)}).v0_s32();
            sim::ai::CourseLines::StartPlace p,shared;
            const auto native=tt::motion::line_start(lines,F(grid.distance),p);
            auto& q=r.groups["test_place"];
            ++q.calls;
            if(placed)++q.hits;
            if(!native || !placed || u32(p.hint)!=e.r32(out) || p.x.bits!=e.r32(out+4) ||
               p.y.bits!=e.r32(out+8) || p.h.bits!=e.r32(out+12) || p.heading.bits!=e.r32(out+16)) {
                ++q.different;
                if(++r.errors["test_place"]<=4)
                    std::cerr<<key<<" slot "<<slot<<" TT hint "<<e.r32(out)<<" xyz "<<e.rf(out+4)<<','<<e.rf(out+8)<<','
                             <<e.rf(out+12)<<" native "<<p.hint<<' '<<p.x.host()<<','<<p.y.host()<<','<<p.h.host()<<'\n';
            }
            if(lines.start_place(6,at,false,shared) && shared.hint==-1 && p.hint!=-1)++r.retried;
        }
    }
    e.clear_probes();
}

// 436EB0 takes a K record with one pointer to a course object. Only
// its ADLN at +A4, the inner handle at +4 and the handle's RNW4
// field at +DC are needed for this test.
void check_lines(Ee& e,const gt3r::Volume& volume,const std::string& path,u32 runway,
                 const sim::RoadGround& ground,const tt::tour::Events& book,gt3r::ByteSpan section,Report& r) {
    const auto source=tt::require(volume,path+".ad");
    const auto input=course::AiData::parse(source);
    if (input.format!=course::AiData::Format::Floats) throw FormatError("Expected TT ADLN");
    check_profiles(e,input,r,path);
    const auto offset=rd32(source,4);
    const auto ad=e.alloc_bytes(source,64)+offset;
    const u32 k=e.alloc(64),outer=e.alloc(0xc0),inner=e.alloc(0xe0),dest=e.alloc(16);
    e.w32(k,outer);
    e.w32(outer+4,inner);
    e.w32(outer+0xa4,ad);
    e.w32(inner+0xdc,runway);
    e.call(0x436eb0,{Arg::ptr(k),Arg::ptr(ad)},500000000);
    const auto dir=e.r32(k+8);
    tt::motion::Field field(ground.road());
    field.course(input);
    const auto& lines=field.lines;
    check_test_starts(e,path,book,lines,section,k,outer,r);
    for (unsigned l=0;l<8;++l) {
        const auto line=e.r32(dir+4*l);
        const auto& v=lines.line(int(l));
        auto check=[&](const char* key,u32 i,u32 program,u32 expected) {
            auto& q=r.groups["line_fields"];
            ++q.calls;
            if (program==expected) {++q.hits;return;}
            ++q.different;
            if (++r.errors[key]==1) std::cerr<<path<<" line "<<l<<" point "<<i<<" "<<key<<std::hex
                    <<" TT="<<program<<" GT4="<<expected<<std::dec<<'\n';
        };
        auto& total=r.groups["lines"];
        ++total.calls;
        if (!input.lines[l].empty()) ++total.hits;
        if (!line && !input.lines[l].empty()) ++r.dropped;
        r.raw_points+=unsigned(input.lines[l].size());
        check("count",0,line?e.r32(line):0,u32(v.size()));
        if (!line || e.r32(line)!=v.size()) continue;
        for (u32 i=0;i<v.size();++i) {
            const auto& a=v[i];
            ++r.points;
            const u32 p=line+64*(i+1);
            auto field=[&](const char* key,u32 at,float f){check(key,i,e.r32(p+at),F(f).bits);};
            check("kind",i,e.r8(p),a.kind);
            check("brake",i,e.r8(p+1),u8(a.brake_adjust));
            check("speed",i,e.r8(p+2),u8(a.speed_adjust));
            field("line_x",4,a.x);field("line_y",8,a.y);field("height",12,a.height);
            // 437788's no-road fallback reads this signed halfword.
            // The US ADLN files have no point-specific segment hints.
            check("segment",i,e.r16(p+0x10),0xffff);
            check("surface",i,e.r8(p+0x12),a.surface);
            // 34B378 clears +32, and 436AE0 returns that byte in
            // t1. The pit bit comes back separately in t2. 43728C
            // stores only t1. Count GT4's pit markers independently.
            r.pit_surfaces+=a.pit;
            check("reserved",i,e.r8(p+0x13),0);
            field("station",0x14,a.dist);field("radius",0x18,a.radius);
            field("slope",0x1c,a.slope);field("bank",0x20,a.bank);
            field("heading",0x24,a.heading);
            check("crest",i,e.r8(p+0x28),a.crest);
            field("length",0x2c,a.length);field("rise",0x30,a.rise);field("pitch",0x34,a.pitch);
            // Each outgoing stretch, halfway along the course distance.
            // Stop lines are open and have a dedicated query routine.
            if (l==4 && i+1==v.size()) continue;
            const F next=i+1<v.size()?F(v[i+1].dist):F(v[0].dist)+F(lines.lap());
            const F station=(F(a.dist)+next)*F(.5f);
            for (int along=0;along<=(l==4?0:1);++along) {
                const u32 fn=l==4?0x438650:along?0x438350:0x438148;
                auto& group=r.groups[along?"along":"places"];
                ++group.calls;
                F x{},y{},h{};
                const bool found=along?lines.place_along(l,i,station,F(28),x,y,h):lines.place(l,i,station,x,y,h);
                const auto result=e.call(fn,{Arg::ptr(k),Arg::integer(l),Arg::integer(i),Arg::ptr(dest),
                    Arg::ptr(dest+4),Arg::ptr(dest+8),Arg::integer(0),Arg::integer(0),
                    Arg::fbits(station.bits),Arg::flt(28)}).v0_s32();
                group.hits+=result>=0;
                if ((result>=0)!=found || (found && (x.bits!=e.r32(dest) || y.bits!=e.r32(dest+4) || h.bits!=e.r32(dest+8)))) {
                    ++group.different;
                    if (++r.errors[along?"along":"place"]<=3)
                        std::cerr<<path<<" line "<<l<<" index "<<i<<" along "<<along<<" station "<<station.host()
                            <<" result "<<result<<" vs "<<found<<" program "<<e.rf(dest)<<','<<e.rf(dest+4)<<','<<e.rf(dest+8)
                            <<" native "<<x.host()<<','<<y.host()<<','<<h.host()<<'\n';
                }
            }
        }
    }
}

void check(Ee& ee, const gt3r::Volume& volume, const std::string& path, bool triangles, const tt::tour::Events* book, Report& report) {
    const auto data = tt::require(volume, path);
    const auto file = course::CourseFile::parse(data);
    const auto section = file.section(data, course::kSlotRunway);
    const auto road = course::Runway::parse(section);
    const sim::RoadGround native(road);

    ee.reset();
    const u32 runway = ee.alloc_bytes(section, 64);
    ee.call(relocate, {Arg::ptr(runway)}, 50'000'000);
    if (book) check_lines(ee,volume,path,runway,native,*book,section,report);
    const u32 answer = ee.alloc(64), point = ee.alloc(16);
    Segment segment;
    ee.probe(testCluster, [&](Ee& cpu) {
        segment.cluster = int(cpu.g32(8));
        for (int i = 0; i < 3; ++i) {
            segment.start[i] = F::raw(cpu.r32(cpu.g32(6) + i * 4));
            segment.end[i] = F::raw(cpu.r32(cpu.g32(7) + i * 4));
        }
    });
    ++report.courses;
    auto sample = [&](const char* group, Vec3 p) {
        Counts& count = report.groups[group];
        ++count.calls;
        const F pos[] = {F(p.x), F(p.y), F(p.z)};
        for (int k = 0; k < 3; ++k) ee.w32(point + 4 * k, pos[k].bits);
        // Poison the output so a missing write cannot inherit the previous answer.
        for (int i = 0; i < 64; i += 4) ee.w32(answer + i, 0xdeadbeef);
        segment.cluster = -1;
        const bool found = ee.call(query, {Arg::ptr(runway), Arg::ptr(answer), Arg::ptr(point)}).v0_s32() != 0;
        sim::GroundHit h;
        const bool expected = native.query(pos, h);
        count.hits += found;
        bool different = false;
        auto compare = [&](const char* name, auto a, auto b) {
            if (a == b) return;
            if (++report.errors[name] == 1)
                std::cerr << path << " " << group << " " << count.calls << " " << name
                          << " TT=" << a << " GT4=" << b << '\n';
            different = true;
        };
        compare("hit", found, expected);
        if (found && expected) {
            auto scalar = [&](const char* name, u32 off, float v) {
                compare(name, ee.r32(answer + off), F(v).bits);
            };
            scalar("x", 0, h.point.x);
            scalar("y", 4, h.point.y);
            scalar("z", 8, h.point.z);
            compare("material", ee.r32(answer + 0xc), u32(h.material));
            compare("flags", ee.r32(answer + 0x10), u32(h.flags));
            scalar("attr_a", 0x14, h.attr_a);
            scalar("attr_b", 0x18, h.attr_b);
            scalar("nx", 0x1c, h.normal.x);
            scalar("ny", 0x20, h.normal.y);
            scalar("nz", 0x24, h.normal.z);
            scalar("plane", 0x28, h.plane_d);
            compare("triangle", int(ee.r16(answer + 0x30)), h.triangle);
            compare("cluster", int(ee.r16(answer + 0x32)), h.cluster);
            compare("segment_cluster", segment.cluster, h.cluster);
            if (segment.cluster == h.cluster)
                compare("fraction", ee.r32(answer + 0x2c), fraction(road, h.triangle, segment).bits);
            report.materials.insert(ee.r32(answer + 0xc));
        }
        count.different += different;
        return found ? Result{true, ee.rf(answer + 4), ee.r16(answer + 0x30)} : Result{false, 0, -1};
    };

    unsigned missed = 0, distant = 0;
    for (const auto& g : road.grid) {
        auto p = g.pos;
        p.y += 2;
        const auto low = sample("grid_lift", p);
        if (!low.found) ++missed;
        else if (std::abs(low.y - g.pos.y) >= 1) ++distant;
        else ++report.within;
        p.y = 1000;
        const auto high = sample("grid_high", p);
        report.differentTriangle += low.found && high.found && low.triangle != high.triangle;
    }
    if (missed || distant) {
        std::cout << path << ".missed=" << missed << '\n' << path << ".distant=" << distant << '\n';
    }
    for (const auto& gate : road.checkpoints) {
        sample("middle", {gate.middle.x, gate.middle.y + 2, gate.middle.z});
        for (auto p : {gate.left, gate.right}) sample("edge", {p.x, p.y + 2, p.z});
    }
    sample("below", {road.min.x, road.min.y - 1, road.min.z});
    if (triangles) {
        for (const auto& tri : road.triangles) {
            const auto a = road.vertices.at(tri.v[0]).pos;
            const auto b = road.vertices.at(tri.v[1]).pos;
            const auto c = road.vertices.at(tri.v[2]).pos;
            sample("centroid", {(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3 + 2, (a.z + b.z + c.z) / 3});
        }
    }
    ee.clear_probes();
}

// 2E5670 normally reaches the long return branch only once per fall.
// Exercise that branch on the loaded race, using its own ADLN and RNW4.
// Rider pose reconstruction (315990) is the next independent phase.
int recoveries(Ee& ee,gt3r::Volume& volume,gt3r::ByteSpan snapshot) {
    const auto race=tt::find_race(snapshot);
    const u32 c=race.conductor,entry=ee.r32(c);
    auto db=tt::database(volume);
    const auto id=ee.r32(entry+0x78);
    if(ee.r32(entry+0x7c)!=0x22)throw std::runtime_error("Expected a COURSE event");
    std::string path;
    for(auto& track:db.courses())if(track.id==id)path="crs/"+track.label;
    if(!path.starts_with("crs/tt_"))throw std::runtime_error("Unknown TT course");
    const auto raw=tt::require(volume,path);
    const auto file=course::CourseFile::parse(raw);
    const auto road=course::Runway::parse(file.section(raw,course::kSlotRunway));
    tt::motion::Field field(road);
    const auto source=tt::require(volume,path+".ad");
    field.course(course::AiData::parse(source));
    // Start both sides with the same on-disc ADLN. The live copy includes
    // arcs computed during boot with the capture machine's floating point.
    const u32 lines=c+0x218ac,ad=ee.r32(ee.r32(lines)+0xa4),offset=rd32(source,4);
    const u32 size=rd32(source,offset+0xc);
    if(ee.r32(ad)!=0x4e4c4441 || ee.r32(ad+4)!=ad || ee.r32(ad+0xc)!=size ||
       ee.r32(ad+0x18)!=ee.r32(lines+8) || size>source.size()-offset ||
       rd32(source,offset)!=0x4e4c4441)
        throw std::runtime_error("Inconsistent live driving lines");
    ee.write_bytes(ad,gt3r::ByteSpan(source).subspan(offset,size));
    ee.call(0x436eb0,{Arg::ptr(lines),Arg::ptr(ad)},500000000);
    auto read=[&](auto& bytes,u32 at){std::copy_n(ee.host_ptr(at,bytes.size()),bytes.size(),bytes.begin());};
    tt::motion::BikeRules settings;
    read(settings.tuning.bytes,0x580000);
    read(settings.direct.bytes,0x767210);
    ee.hle(0x315990,[](Ee&){});
    const auto vf=ee.r32(race.table+0x34);
    const bool exclude=(vf==0x2fc090 || vf==0x3a4838) && race.count>1;
    const int type=ee.r8(c+0x20a26);
    u32 different=0,cases=0;
    std::map<std::string,unsigned> failures;
    for(u32 i=0;i<race.count;++i) {
        const u32 b=race.bike(i),f=b+0x104,v=c+0x20900+0x30*i,pad=c+0x208a0+0x10*i;
        if(ee.r32(b+4)!=c || ee.r32(b+16)!=race.params(i) || ee.r8(f+0x460)!=i)
            throw std::runtime_error("Inconsistent motorcycle slot");
        tt::motion::Machine bike;
        bike.rules=&settings;
        bike.signal_pit=ee.r32(race.table+0x19c)!=0x3a3f18;
        read(bike.params.bytes,race.params(i));
        for(unsigned n=0;n<719;++n) {
            if(n) {
                // Include the seams, turns and both secondary lines, even
                // though normal motorcycles stay on the main one.
                const auto lane=std::array{6,1,2,6,4}[n%5];
                if(field.lines.resolve(lane)<0)ee.w8(b+0x30,6);
                else ee.w8(b+0x30,lane);
                const float at=road.length*float((n*79)%719)/719.f;
                ee.w32(f+0x4c4,std::bit_cast<u32>(at));
            }
            ee.w16(f+0x69e,1);
            ee.w8(f+0x69d,0x24);
            read(bike.state.bytes,f);
            read(bike.driver.bytes,b+0x14);
            read(bike.view.bytes,v);
            read(bike.feedback.bytes,pad);
            const int sector=ee.r8(f+0x4ce);
            int line=ee.r8(b+0x30);
            if(ee.r8(c+0x238e2)==9)
                line=!sector?6:((ee.r8(c+0x20a36+i)>>((sector-1)&31))&1)?1:2;
            bike.state.byte(0x69d,0);
            bike.state.half(0x69e,0);
            tt::motion::ContactPose pose;
            tt::motion::relocate(bike,field.ground,field.lines,type,line,false,&pose);
            bike.state.half(0x69e,exclude?-180:0);
            ee.call(0x2e5670,{Arg::ptr(b)});
            bool mismatch=false;
            auto compare=[&](const char* group,u32 address,u32 offset,u32 word) {
                const auto expected=ee.r32(address+offset);
                if(word==expected)return;
                if(!failures[group]++)std::cerr<<path<<" slot "<<i<<" return "<<n<<" "<<group<<" +"<<std::hex<<offset
                    <<" expected "<<expected<<" got "<<word<<std::dec<<'\n';
                mismatch=true;
            };
            auto block=[&](const char* name,u32 address,const tt::motion::Fields& data) {
                for(u32 j=0;j<data.bytes.size();j+=4)compare(name,address,j,data.read().word(j));
            };
            block("state",f,bike.state);
            block("driver",b+0x14,bike.driver);
            block("camera",v,bike.view);
            block("feedback",pad,bike.feedback);
            for(unsigned j=0;j<pose.size();++j)compare("collision",c+0x21d34+i*0x4f4,4*j,pose[j]);
            different+=mismatch;
            ++cases;
        }
    }
    std::cout<<"recovery.calls="<<cases<<"\nrecovery.different="<<different<<'\n';
    for(const auto& [name,num]:failures)std::cout<<"differences."<<name<<"="<<num<<'\n';
    return different?1:0;
}
} // namespace

int main(int argc, char** argv) {
    const bool objects=argc==4 && std::string_view(argv[3])=="--objects";
    const bool recover=argc==4 && std::string_view(argv[3])=="--recovery";
    const bool lines=argc==4 && std::string_view(argv[3])=="--lines";
    if (argc < 3 || argc > 4 || (argc == 4 && !objects && !lines && !recover && std::string_view(argv[3]) != "--triangles")) {
        std::cerr << "Usage: ttground disc.iso program.img|race.ram [--triangles|--lines|--objects]\n"
                     "       ttground disc.iso race.ram --recovery\n";
        return 2;
    }
    try {
        gt3r::log_set_level(gt3r::LogLevel::Warn);
        Ee ee;
        gt3r::Bytes snapshot;
        if(recover) {
            snapshot=tt::read_snapshot(argv[2]);
            tt::load_snapshot(ee,snapshot);
        }else tt::load_program(ee, argv[2]);
        auto file = gt3r::File::open(argv[1]);
        if (!file) throw std::runtime_error("Cannot open TT image");
        auto image = tt::mount(*file, nullptr, tt::DiscUse::USReference);
        gt3r::Volume volume(image, 0, image.size(), "TT.VOL");
        if(objects)return ttcheck::object_layouts(ee,volume);
        if(recover)return recoveries(ee,volume,snapshot);
        Report report;
        std::optional<tt::tour::Events> book;
        if(lines) {
            auto db=tt::database(volume);
            book.emplace(db,[&](const std::string& path)->std::optional<gt3r::Bytes>{
                if(auto* file=volume.find(path))return volume.read(*file);
                return std::nullopt;
            });
        }
        for (const auto& entry : volume.entries()) {
            if (entry.path.starts_with("crs/tt_") && !entry.path.ends_with(".ad"))
                check(ee, volume, entry.path, argc == 4 && !lines, book?&*book:nullptr, report);
        }
        if (lines) std::cout<<"lines.retried="<<report.retried<<"\nlines.sets="<<report.sets<<"\nlines.raw_points="<<report.raw_points<<"\nlines.retained_points="<<report.points
                            <<"\nlines.pit_surfaces="<<report.pit_surfaces<<"\nlines.dropped="<<report.dropped<<'\n';
        if (!report.courses) throw std::runtime_error("No TT courses found");
        std::cout << "courses=" << report.courses << "\nmaterials=" << report.materials.size()
                  << "\ngrid.within_1m=" << report.within
                  << "\ngrid.different_triangle=" << report.differentTriangle << '\n';
        for (auto& [key, c] : report.groups)
            std::cout << key << ".calls=" << c.calls << '\n' << key << ".hits=" << c.hits
                      << '\n' << key << ".different=" << c.different << '\n';
        for (auto& [key, n] : report.errors) std::cout << "differences." << key << "=" << n << '\n';
        return report.errors.empty() ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "ttground: " << e.what() << '\n';
        return 1;
    }
}
