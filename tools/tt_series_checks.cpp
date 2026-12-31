// Run TT's championship dispatch, retained grid, qualification, points
// and two distinct ranking routines with a four-rider field.
#include "tt_boundary.h"
#include "tt/progress.h"
#include "tt/rider_card.h"
#include "tt/bike_setup.h"
#include "gt4r/menu/game.h"
#include "gt4r/race/race_flow.h"

#include <algorithm>
#include <array>
#include <bit>

namespace ttcheck {
namespace {
using namespace gt4r;
using gt3r::diff::Arg;
using std::vector;

constexpr u32 cup=0x81000,field=0x82000,table=0x82400,list=0x82500,entries=0x82600;
constexpr u32 object=0x82700,figures=0x83000;
constexpr u32 entry(int i) {return 0x86000+0x3000*i;}
constexpr u32 history(int i) {return cup+0x188+0x1a0*i;}
constexpr u32 rider(int i) {return entry(i)+0x1400;}

struct Series {
    Boundary& check;
    Ee& cpu;
    u32 scratch=0;
    int draws=0;
    vector<s32> kg{180,180,180,180},ps{120,120,120,120};
    explicit Series(Boundary& c):check(c),cpu(c.ref) {
        cpu.w32(field+0x60,list);
        cpu.w32(list,4);
        cpu.w32(list+8,entries);
        cpu.w32(cup+0x134,table);
        cpu.w32(table+0x80,0);
        cpu.w32(table+0x84,object);
        cpu.w32(cup+0x178,0);
        cpu.w32(cup+0x180,0);
        for(int i=0;i<4;++i) {
            cpu.w32(entries+i*4,entry(i));
            cpu.w32(entry(i)+0x14,i);
            cpu.w32(entry(i)+0x18,rider(i));
        }
        // The draw itself is covered by event-grids. Supply four distinct
        // entries and let the original copy and restore their equipment.
        cpu.hle(object,[this](Ee& e) {
            ++draws;
            for(int i=0;i<4;++i)e.w32(entry(i)+0xfd8,0x12340000+i);
        },"Draw championship opponents");
        cpu.hle(0x50e130,[this](Ee& e){e.set_v0(scratch);scratch+=0x40;},"Grid scratch");
        for(u32 pc:{0x50e1a8,0x30bfe0,0x30bff8,0x2e45f8})
            cpu.hle(pc,[](Ee&){},"Temporary grid and garage objects");
        // Supply just the garage calculation's kg and PS. TT reads both
        // through 30C960 and 30C7F0, truncates PS and divides as integers.
        cpu.hle(0x30c0c0,[this](Ee& e){
            const unsigned i=(u32(e.a(1))-entry(0)-0xfd8)/0x3000;
            e.w32(e.a(0),figures);
            e.w32(figures+0x1694,kg.at(i));
            e.w32(figures+0x1768,std::bit_cast<u32>(float(ps.at(i))+.875f));
            e.w32(figures+0x1770,8000);
        },"Garage inputs");
    }
    void execute(u32 pc) {
        scratch=0x82800;
        cpu.call(pc,{Arg::ptr(cup),Arg::ptr(field)});
    }
    void places(const char* label,const vector<int>& native) {
        for(int i=0;i<4;++i)check.difference(label,i,0x117c,native.at(i),cpu.r16(entry(i)+0x117c));
        ++check.step;
    }
    void run_grids() {
        execute(0x348e18);
        places("draw",race::grid_places(4,0));
        for(int i=1;i<4;++i)check.difference("saved bike",i,0x188,0x12340000+i,cpu.r32(history(i)));
        for(unsigned pattern=0;pattern<216;++pattern) {
            auto code=pattern;
            constexpr int weights[]{170,183,200,175,201,199};
            constexpr int powers[]{185,93,99,58,100,100};
            for(int i=1;i<4;++i) {
                kg[i]=weights[code%6];
                ps[i]=powers[code%6];
                code/=6;
                cpu.w32(entry(i)+0xfd8,0);
            }
            execute(0x348e18);
            places("retained",menu::championship_grid_places(kg,ps));
            for(int i=1;i<4;++i)check.difference("restored bike",i,0xfd8,0x12340000+i,cpu.r32(entry(i)+0xfd8));
        }
        check.difference("new draws",0,0,1,draws);
        // 1119AC leaves the order alone when the player has no lap.
        // For timed sessions 348EB8 also ranks the untimed opponents.
        for(unsigned pattern=0;pattern<4*5*5*5;++pattern) {
            auto code=pattern;
            constexpr s64 values[]{59000,59001,60250,72001,-1};
            vector<s64> laps;
            for(int i=0;i<4;++i) {
                const int base=i?5:4;
                const auto t=values[code%base];
                code/=base;
                laps.push_back(t);
                cpu.w32(rider(i)+0x738,t<0?0x157529ff:u32(t));
            }
            const auto order=race::qualify_places(laps);
            execute(0x348eb8);
            places("qualified",order);
            cpu.w32(cup+0x178,1);
            execute(0x348e18);
            places("reloaded positions",order);
        }
    }
    void run_scores(const tt::tour::Events& book) {
        using namespace tt::tour;
        const auto& series=book.cup("tt_world");
        const auto& bikes=book.event(series.rounds.front()).grid;
        auto seed=Progress::fresh(book.release);
        seed.selected=bikes.at(0).car;
        seed.garage[seed.selected][0]={};
        seed.enter(book,series.id,{seed.selected,bikes[1].car,bikes[2].car,bikes[3].car});
        seed.cup.round=series.rounds.size()-1;
        vector<int> places{1,2,3,4};
        do {
            for(bool retired:{false,true})for(unsigned prior=0;prior<81;++prior) {
                auto p=seed;
                auto code=prior;
                constexpr int totals[]{0,6,10};
                for(int i=0;i<6;++i) {
                    int points=0;
                    if(i<4) {
                        points=totals[code%3];
                        code/=3;
                        p.cup.points[i]=points;
                        cpu.w8(rider(i)+0x5d3,places[i]);
                    }
                    cpu.w32(history(i)+0x190,points);
                }
                Finish f{series.rounds.back(),p.selected,0,places};
                f.failed=retired;
                const auto award=p.finish(book,f,true,Delivery::Menu);
                execute(retired?0x3498f0:0x3496e0);
                for(int i=0;i<4;++i)check.difference("series points",i,0x318,award.points[i],cpu.r32(history(i)+0x190));
                const auto rank=[&](u32 pc){return u32(cpu.call(pc,{Arg::ptr(cup)}).v0.lo);};
                check.difference("won outright",0,0,award.overall==1,rank(0x3499a0));
                check.difference("overall place",0,0,award.overall,1+rank(0x3499e0));
                check.difference("plate place",0,0,p.last_place,cpu.r32(cup+0x318)?1+rank(0x349a18):0);
                ++check.step;
            }
        }while(std::next_permutation(places.begin(),places.end()));
    }
};
} // namespace

int series_grid(Boundary& check,const tt::tour::Events& book) {
    Series s(check);
    s.run_grids();
    const auto grids=check.step;
    s.run_scores(book);
    std::cout<<"series-grids="<<grids<<" series-scores="<<check.step-grids<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
// Supply machines, paints and standings on a copy of the loaded US
// profile. TT initializes the series, writes its own save, resumes
// it into an empty championship and clears it again on retirement.
int series_save(Boundary& check,gt4r::db::SpecDb& db,const tt::tour::Events& book) {
    using namespace tt::tour;
    auto& cpu=check.ref;
    cpu.hle(0x4fa710,[](Ee& e){e.set_v0(0);},"GetThreadId");
    constexpr u32 profile=0x82a030,label=0x80000;
    Series grid(check);
    unsigned series_count=0,visits=0,fields=0,grids=0;
    // Rebuild fresh race entries both ways. 3495C8 takes the next
    // round from live history. 3494A8 uses history rebuilt by 112130
    // when opening a suspended championship. Neither should draw.
    const auto retained=[&](bool resumed) {
        for(int i=1;i<4;++i)cpu.w8(entry(i)+0xfd8+tt::NumberPlate,99);
        const auto rng=cpu.r32(0x584580);
        grid.execute(resumed?0x3494a8:0x3495c8);
        for(int i=1;i<4;++i) {
            const auto at=entry(i)+0xfd8;
            check.difference("grid machine",i,0,cpu.r32(history(i)),cpu.r32(at));
            check.difference("grid paint",i,0x18,cpu.r8(history(i)+0x18),cpu.r8(at+0x18));
            check.difference(resumed?"resumed plate":"continuous plate",i,tt::NumberPlate,
                             resumed?255:70+i,cpu.r8(at+tt::NumberPlate));
        }
        check.difference("grid RNG",0,0,rng,cpu.r32(0x584580));
        ++grids;
    };
    const auto riding=cpu.r32(profile+0x8470);
    if(riding>=1000)throw gt3r::FormatError("Expected a loaded TT rider");
    for(const auto& s:book.series) {
        if(s.championship.empty())continue;
        const auto& first=book.event(s.rounds.front());
        const auto player=std::find_if(first.grid.begin(),first.grid.end(),[&](const auto& candidate) {
            return first.accepts(book.bikes.at(candidate.car));
        });
        if(player==first.grid.end())throw gt3r::FormatError("No championship bike for "+s.id);
        auto equipment=tt::stock_bike(db,player->car);
        const int color=book.bikes.at(player->car).paints-1;
        equipment.set_b(0x18,color);
        equipment.set_b(tt::NumberPlate,21);
        cpu.w32(profile+0x268+riding*32,player->car_id);
        cpu.w32(profile+0x270+riding*32,(color<<2)|3);
        for(unsigned j=0;j<3;++j)cpu.write_bytes(profile+0x7f70+j*0x190,equipment.bytes);
        // Compare only TT's suspended-series record. No loaded rider,
        // external garage or other save data is needed for this check.
        const auto read=[&] {
            Progress rider;
            rider.selected=player->car;
            rider.selected_paint=color;
            rider.garage[player->car][color].plate=equipment.bytes[tt::NumberPlate];
            std::array<gt3r::u8,0x90> record;
            cpu.read_bytes(profile+0x1dc50,record.data(),record.size());
            ps2::restore_championship(record,rider,book,db);
            return rider.cup;
        };
        const auto& name=s.championship;
        cpu.write_bytes(label,{reinterpret_cast<const gt3r::u8*>(name.c_str()),name.size()+1});
        for(unsigned round=0;round<s.rounds.size();++round) {
            for(unsigned i=0;i<0xc00;i+=4)cpu.w32(cup+i,0);
            cpu.call(0x3497e8,{Arg::ptr(cup),Arg::ptr(label),Arg::integer(0)});
            for(unsigned i=0;i<round;++i)cpu.call(0x349788,{Arg::ptr(cup)});
            cpu.call(0x111e50,{Arg::ptr(cup)});
            for(int i=0;i<6;++i) {
                if(i) {
                    const auto& rival=first.grid[(series_count+round+i-1)%first.grid.size()];
                    const auto code=(gt3r::u64(38)<<32)|rival.enemy_id;
                    cpu.call(0x40be90,{Arg::ptr(history(i)),Arg::integer(code)});
                    cpu.call(0x40d3d8,{Arg::ptr(history(i)),Arg::integer(i%book.bikes.at(rival.car).paints)});
                    cpu.w8(history(i)+tt::NumberPlate,70+i);
                }
                cpu.w32(history(i)+0x190,round*Championship::points_for(i+1));
            }
            retained(false);
            cpu.call(0x112240,{Arg::ptr(cup),Arg::integer(1)});
            const auto saved=read();
            if(saved.series!=s.id)throw gt3r::FormatError("Different saved championship "+s.id);
            check.difference("resume round",0,0x178,saved.round,round);
            for(unsigned i=0;i<0xc00;i+=4)cpu.w32(cup+i,0);
            cpu.call(0x112130,{Arg::ptr(cup)},10000000);
            cpu.call(0x111e50,{Arg::ptr(cup)});
            check.difference("restored round",0,0x178,saved.round,cpu.r32(cup+0x178));
            check.difference("final round",0,0x17c,s.rounds.size()-1,cpu.r32(cup+0x17c));
            const auto& key=s.rounds.at(saved.round);
            const string actual=cpu.read_cstr(cup+0x158,32);
            if(key!=actual)throw gt3r::FormatError("Different resumed round "+key);
            for(size_t i=0;i<saved.riders.size();++i) {
                const auto at=history(i);
                const auto id=gt3r::rd32(tt::stock_bike(db,saved.riders[i]).bytes,0);
                check.difference("restored machine",i,0,id,cpu.r32(at));
                check.difference("restored paint",i,0x18,saved.paints[i],cpu.r8(at+0x18));
                check.difference("restored points",i,0x190,saved.points[i],cpu.r32(at+0x190));
                check.difference("restored plate",i,tt::NumberPlate,gt3r::u8(saved.plates[i]),cpu.r8(at+tt::NumberPlate));
                ++fields;
            }
            retained(true);
            cpu.call(0x112240,{Arg::ptr(cup),Arg::integer(0)});
            if(!read().series.empty())throw gt3r::FormatError("Series did not retire");
            ++visits;
            ++check.step;
        }
        ++series_count;
    }
    std::cout<<"championships="<<series_count<<" visits="<<visits<<" riders="<<fields<<" grids="<<grids
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace ttcheck
