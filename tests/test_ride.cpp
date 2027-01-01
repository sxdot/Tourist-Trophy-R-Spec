// Headless game tests. No snapshot, EE harness, BIOS or display.
#include "tt/assets.h"
#include "achievements/disc_hash.h"
#include "game/tt_achievements.h"
#include "gt4r/disc/disc.h"
#include "gt4r/menu/game.h"
#include "tt/progress.h"
#include "release_counts.h"
#include "lesson_controls.h"
#include "supersport.h"
#include "tt/rider_state.h"
#include "tt/rider_dimensions.h"
#include "gt4r/race/driver_figure.h"
#include "gt4r/race/animated_models.h"
#include "gt4r/race/race_flow.h"
#include "tt/gt4_disc.h"
#include "tt/mod_bike.h"
#include "tt/mod_course.h"
#include "vfs/vfs.h"
#include "tt/race_session.h"
#include "tt/race_result.h"
#include "tt/tuning.h"
#include "tt/race_judge.h"
#include "tt/race_grid.h"
#include "tt/bike_cues.h"
#include "tt/bike_tire.h"
#include "tt/bike_events.h"
#include "tt/ride_log.h"
#include "tt/ghost_lap.h"
#include "tt/race_input.h"
#include "gt4r/input/player_controls.h"
#include "base/file.h"
#include "gt4r/formats/course/course_file.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <set>

namespace {
using namespace gt4r;
using namespace tt;
using tt::require;
using tt::race::Session;
using tt::race::Rules;
using std::string;
// The engine's car lists ask the mod bikes. Taking the address here puts them in the link before the engine.
[[maybe_unused]] bool (*volatile mod_bikes_linked)(db::SpecDb&,const string&)=&tt::mods::challenge;
void check(bool ok,const string& msg) {if(!ok) throw FormatError(msg);}
struct Circuit {
    Bytes data,ad;
    ByteSpan section;
    course::Runway runway;
    Circuit(Bytes world,Bytes lines):
        data(std::move(world)),ad(std::move(lines)),
        section(course::CourseFile::parse(data).section(data,course::kSlotRunway)),
        runway(course::Runway::parse(section)) {}
    explicit Circuit(const gt3r::Volume& volume,const string& name):
        data(require(volume,"crs/"+name)),ad(require(volume,"crs/"+name+".ad")),
        section(course::CourseFile::parse(data).section(data,course::kSlotRunway)),
        runway(course::Runway::parse(section)) {}
    // Session::obstacles keeps a pointer: the caller owns the result.
    gt4r::race::Gadgets gadgets(int rules) const {
        return gt4r::race::Gadgets::parse(course::CourseFile::parse(data).section(data,47),section,rules);
    }
};
void equip(Session& game,const gt3r::Volume& volume,db::SpecDb& db,const db::CarEntry& bike) {
    auto& b=game.field.bikes.emplace_back();
    b.equip(bike_spec(db,stock_bike(db,bike.label)),require(volume,"car/open/"+bike.model));
}
tt::race::RiderSetup seated(const gt3r::Volume& volume,const string& model,int height=175) {
    auto car=require(volume,"car/open/"+model);
    return {BikeRig::from_car(car),RiderDimensions(height).skeleton(),height};
}
void sane(const Session& game) {
    for(const auto& b:game.field.bikes) {
        const auto& s=b.state;
        for(int o:{0,4,8,0x4c4,0x51c,0x55c,0x58c,0x590,0xa8,0x19c})
            check(std::isfinite(s.get(o)), "Non-finite bike state");
        check(std::abs(s.get(0x55c))<150 && s.bytes[0x540]<10,"Unstable motorcycle");
    }
}
void drive(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes,
           const string& name,int count,int laps) {
    Circuit track(volume,name);
    Rules rules;
    rules.laps=laps;
    if(rules.training(name)) count=laps=1;
    Session game(track.runway,track.section,track.ad,rules);
    auto objects=track.gadgets(rules.section);
    game.obstacles(objects);
    std::vector<tt::race::RiderSetup> riders;
    for(auto id:{"ttsu0020","ttya0030","ttho0035","ttka0017"}) {
        const auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.model==id;});
        check(it!=bikes.end(),id);
        equip(game,volume,db,*it);
        riders.push_back(seated(volume,id));
        if(int(game.field.bikes.size())==count) break;
    }
    game.seats(std::move(riders),fall::recovery_clip(require(volume,"pit/getupTEST")));
    game.begin(true);
    int impacts=0;
    const int lane=game.field.lines.resolve(6);
    const auto max_ticks=int(60*(60+game.field.length*laps/8));
    for(int i=0;i<max_ticks&&!game.done;++i) {
        game.tick({});
        sane(game);
        impacts+=!game.field.hits.empty();
        // 436470 returns before both passing paths and the cooldown
        // decrement on every motorcycle. A lead change alone is no reason
        // for even a one-frame change of line.
        for(size_t j=0;j<game.entries.size();++j)if(!game.entries[j].finished) {
            const auto driver=game.field.bikes[j].driver.read();
            check(driver.byte(0x1c)==lane && driver.byte(0x21)==lane &&
                  !driver.word(0x2c) && !driver.half(0x18),"Unexpected motorcycle passing line on "+name);
        }
    }
    std::cout<<name<<" count="<<count<<" steps="<<game.field.steps<<" hits="<<impacts<<" winner="<<game.winner;
    for(auto& e:game.entries)
        std::cout<<" ["<<e.place<<" "<<e.laps<<" "<<int(e.station)<<" "<<e.falls<<"/"<<e.resets<<" "<<e.time<<"]";
    std::cout<<std::endl;
    check(game.done && game.winner>=0 && game.entries.front().laps==laps,"Did not finish "+name);
    std::set<int> places;
    for(auto& e:game.entries)check(places.insert(e.place).second && !e.failed,"Invalid standings");
}
// The rolling start of each course GT4's disc adds: four bikes as in Arcade, the player's
// under the temporary rider until the line. TTR_LINES names a folder of other .ad files to try.
int gt4_starts(gt3r::Volume& volume,db::SpecDb& own,const std::vector<db::CarEntry>& bikes,const string& iso,const string& only,int laps) {
    tt::gt4::use(iso);
    check(tt::gt4::problem().empty(),tt::gt4::problem());
    const gt3r::Vfs files(&volume);
    std::vector<string> names;
    db::SpecDb menus([&](const string& path){return files.read(path);},[&](const string& dir){return files.list_dir(dir);},
                     db::names_language(tt::release_for_volume(volume).language));
    if(only!="all")names.push_back(only);
    else for(const auto& c:menus.mod_courses())names.push_back(c.label);
    int bad=0;
    for(const auto& name:names)try {
        const auto read=[&](const string& path) {
            const auto bytes=files.read(path);
            check(bytes.has_value(),"No "+path);
            return Bytes(bytes->begin(),bytes->end());
        };
        Bytes lines;
        if(const char* dir=std::getenv("TTR_LINES");dir && std::filesystem::exists(string(dir)+"/"+name+".ad")) {
            lines=gt3r::read_host_file(string(dir)+"/"+name+".ad").value();
        } else {
            const auto theirs=read("crs/"+name+".ad");
            const float length=Circuit(read("crs/"+name),theirs).runway.length;
            lines=tt::mods::rider_lines(menus,name,length,theirs);
        }
        Circuit track(read("crs/"+name),std::move(lines));
        // Gymkhana and the drag strip: nobody to race, a standing start and no line to reach.
        if(tt::mods::solo_course(menus,name)) {
            Rules alone;
            alone.trial=true;
            Session game(track.runway,track.section,track.ad,alone);
            equip(game,volume,own,bikes.front());
            game.seats({seated(volume,bikes.front().model)},fall::recovery_clip(require(volume,"pit/getupTEST")));
            game.begin();
            const float from=game.entries[0].station;
            for(int i=0;i<600;++i)game.tick({}),sane(game);
            const bool ok=game.rules.standing && !game.entries[0].falls && std::abs(game.entries[0].station-from)<2;
            bad+=!ok;
            std::cout<<(ok?"ok   ":"BAD  ")<<name<<" alone from "<<int(from)<<" to "<<int(game.entries[0].station)<<" falls "<<game.entries[0].falls<<std::endl;
            continue;
        }
        Rules rules;
        rules.laps=std::max(1,laps);
        Session game(track.runway,track.section,track.ad,rules);
        auto objects=track.gadgets(rules.section);
        game.obstacles(objects);
        std::vector<tt::race::RiderSetup> riders;
        for(auto id:{"ttsu0020","ttya0030","ttho0035","ttka0017"}) {
            const auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.model==id;});
            check(it!=bikes.end(),id);
            equip(game,volume,own,*it);
            riders.push_back(seated(volume,id));
        }
        game.seats(std::move(riders),fall::recovery_clip(require(volume,"pit/getupTEST")));
        game.begin(laps>0);
        const float from=game.entries[0].progress;
        const bool trace=std::getenv("TTR_TRACE_START")!=nullptr;
        int line=-1;
        const int ticks=laps>0?int(60*(60+game.field.length*laps/8)):60*75;
        string falls;
        std::array<int,4> down{};
        for(int i=0;i<ticks && !game.done && (laps>0 || line<0 || i<line+600);++i) {
            game.tick({});
            sane(game);
            if(line<0 && game.entries[0].on_clock)line=i;
            for(size_t j=0;j<4;++j) {
                const auto& e=game.entries[j];
                if(e.falls>down[j] && (j || line<0 || laps>0))
                    falls+=" "+std::to_string(j)+"@"+std::to_string(int(e.station))+"/"+std::to_string(i/60)+"s";
                down[j]=e.falls;
                if(trace && i%30==0)std::cout<<"  "<<i<<" bike "<<j<<" at "<<int(e.station)<<" progress "<<int(e.progress)
                    <<" line "<<int(game.field.bikes[j].driver.bytes[0x1c])<<" falls "<<e.falls<<"\n";
            }
        }
        const bool ok=laps>0?game.done && falls.empty():line>=0 && falls.empty();
        bad+=!ok;
        std::cout<<(ok?"ok   ":"BAD  ")<<name<<" length "<<int(game.field.length)<<" from "<<int(from)<<" line after "
                 <<(line<0?-1:line/60)<<"s, falls:"<<falls<<(laps>0?game.done?" finished":" unfinished":"")<<" places";
        for(const auto& e:game.entries)std::cout<<" "<<e.place<<":"<<int(e.progress);
        std::cout<<std::endl;
    } catch(const std::exception& e){std::cout<<"BAD  "<<name<<" "<<e.what()<<std::endl;++bad;}
    std::cout<<bad<<" of "<<names.size()<<" with a bad start\n";
    return bad!=0;
}
void sign_models(const Circuit& track,const Rules& rules) {
    // Real scenery scripts, including model selection, texture and
    // mirrored UVs. A HUD-only arrow won't satisfy these checks.
    auto file=course::CourseFile::parse(track.data);
    auto world=file.section(track.data,course::kSlotWorld);
    gt4r::race::AnimatedModels models(world,1.f,{});
    const auto nodes=models.models();
    check(int(nodes.size())==rules.signs,"Missing license signs");
    models.restart();
    models.tick(1.f/60,{});
    int combinations=1;
    for(int i=0;i<rules.signs;++i)combinations*=3;
    for(int pattern=0;pattern<combinations;++pattern) {
        tt::race::SignalBoard board;
        int digits=pattern,seen=0;
        for(int i=0;i<rules.signs;++i,digits/=3)board.lamps[i]=digits%3-1;
        models.pose({},[&](u32 id,std::span<const u32> cells) {
            check(id==0 && !cells.empty() && cells.front()<nodes.size(),"Invalid sign query");
            seen|=1<<cells.front();
            return float(board.ask(id,cells));
        });
        std::vector<gt3r::scene::Mesh> meshes;
        models.build(meshes,{});
        check(seen==(1<<rules.signs)-1 && meshes.size()==nodes.size(),"Incomplete sign model set");
        for(size_t i=0;i<meshes.size();++i) {
            const auto& m=meshes[i];
            check(m.node==int(nodes[i]) && m.primitives.size()==1 && m.vertices.size()==4 &&
                  m.primitives[0].texture==(board.lamps[i]>=0) &&
                  m.vertices[0].uv[0]==(board.lamps[i]==1),"Wrong sign face");
        }
    }
    gt4r::ProgramRandom rng{0x12345678,true};
    tt::game::RideLog saved;
    tt::game::RidePlan attempt;
    attempt.signs=1;
    check(!saved.same_signs(attempt,rules.signs),"All-left ghost accepted a right turn");
    attempt.signs=1<<rules.signs;
    check(saved.same_signs(attempt,rules.signs),"Unused ghost bits affected the route");
    for(u32 timer:{77u,111u}) {
        attempt.start_signs(rng,timer,nullptr,true);
        check(attempt.signs==10 && rng.s==0x12345678,"Guide consumed a live draw");
    }
}
// Drive a real licence test. Only the native state is consumed here, with
// no network connection or user account.
void achievements(gt3r::Reader& file,const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    tt::tour::Events book(db,tt::volume_reader(volume));
    DiscInfo disc;
    disc.serial=book.release.serial;
    const auto init=tt::game::tt_achievements(disc);
    if(book.release.zone=="JP") {
        check(!init,"JP disc must not use the US memory map");
        return;
    }
    const bool pal=book.release.zone=="EU";
    check(init && gt3r::ra::disc_hash(file)==(pal?"d9ff83688aa82e28d318f8ef01c7f7b8":"edd572b763ec46cfbe0f3322ba277c7b"),
          "Unexpected Tourist Trophy disc identification");
    gt3r::ra::Memory m;
    init(m);
    const auto read=[&](u32 addr,u32 size=4){
        u8 b[4]{};
        check(m.read(addr,b,size)==size,"Unmapped address "+std::to_string(addr));
        return rd32(b,0);
    };
    const u32 profile=read(pal?0x5818d4:0x5857dc),quick=read(pal?0x57cde4:0x579774);
    const u32 info=read(pal?0x57fd34:0x5846b4),license=profile+(pal?0xb548:0xb528);
    check(read(pal?0x5846b4:0x57fd34)==0,"Inactive region is not clear");
    menu::GameState save;
    tt::game::RidePlan plan;
    plan.mode=tt::game::Mode::License;
    plan.event=book.test(1,1);
    const auto& test=book.event(plan.event);
    plan.track=test.data.course;
    const auto& label=test.grid.front().car;
    const auto bike=std::find_if(bikes.begin(),bikes.end(),[&](const auto& b){return b.label==label;});
    check(bike!=bikes.end(),label);
    Circuit track(volume,plan.track);
    const auto rules=Rules::from_event(test,10);
    auto objects=track.gadgets(rules.section);
    Session game(track.runway,track.section,track.ad,rules);
    game.obstacles(objects);
    game.field.bikes.emplace_back().equip(rules.race_spec(bike_spec(db,entered_bike(db,test.grid.front()))),
                                         require(volume,"car/open/"+bike->model));
    game.seats({seated(volume,bike->model)},fall::recovery_clip(require(volume,"pit/getupTEST")));
    game.begin();
    tt::game::tt_menu(m,book,save,"ttmode");
    check(read(profile+0x1da8)==1 && read(info+0x84)==0,"TT Mode menu");
    check(read(license,1)==0xf0,"An unearned license must have no medal");
    tt::game::tt_grid(m,book,save,plan,label,rules.laps);
    tt::game::tt_entry(m,0,bike->id,2);
    const u32 row=read(info+0x70),player=read(read(read(info+0x60)+8));
    check(read(row+0xa0)==test.data.id && read(row+0xa8)==book.course_ids.at(plan.track),"Regional lesson IDs");
    check(read(player+0xfd8)==bike->id && read(player+0xff0,1)==2,"Bike identity");
    check(read(profile+0x1da8)==7 && read(info+0x88)==u32(-2) && read(info+0xdc)==1,"Before lesson");
    tt::game::tt_race(m,game,6);
    const u32 display=read(info+0x84),simulation=read(read(display+0xe4e0)+0x10);
    check(read(read(display+0x1d4)+0x184)==6 && read(info+0xdc)==0 && !read(read(display+0xe4dc)),"Riding");
    const auto result=tt::test::LessonRider{}.ride(game,test);
    tt::game::tt_race(m,game,6);
    check(read(read(display+0xe4dc))==1 && read(info+0x8c)==result.time && read(info+0x88)==u32(5-result.medal),
          "Finished lesson");
    check(read(simulation+0x23960)==game.clock.race && read(simulation+0x6a24)==rd32(game.field.bikes[0].state.bytes,0),
          "Rider position and timer");
    const auto& bike_state=game.field.bikes[0].state.bytes;
    check(read(simulation+0x6fac)==rd32(bike_state,0x588) &&
          read(simulation+0x6ef7,1)==bike_state[0x4d3] && read(simulation+0x70c1,1)==bike_state[0x69d],
          "Bike pitch, invalid lap and fall flags");
    tt::tour::Result record;
    record.medal=result.medal;
    save.race_units.at(test.unit)=record.unit(test);
    tt::game::tt_result(m,book,save,{});
    check(read(license,1)==u32((12-result.medal)*16+1),"Saved medal");
    check(read(quick+0x4b0)==u32(-1),"No series result for a lesson");
    tt::tour::Award champion;
    champion.overall=1;
    champion.win=true;
    tt::game::tt_result(m,book,save,champion);
    check(read(info+0x96c,1)==1,"Winner at classification");
    check(read(quick+0x4b0)==0,"Series winner");
    tt::game::tt_menu(m,book,save,"ttmode");
    check(read(quick+0x4b0)==u32(-1) && read(info+0x84)==0 && read(info+0x60)==0,"Stale race data");
    m.word(simulation+0x6fac+0x4540,1);
    plan.mode=tt::game::Mode::TimeTrial;
    plan.event.clear();
    plan.arcade.weight=-5;
    plan.strict_judgment=true;
    tt::game::tt_grid(m,book,save,plan,label,rules.laps);
    check(!read(simulation+0x6fac+0x4540),"Stale opponent data");
    check(read(row+0xa0)==book.time_trial.id && read(profile+0x1da8)==12 &&
          read(profile+0x177c)==1 && read(quick+0x3ac)==u32(-5),"Time trial and setup");

    // The career classifies the result. A retired player can still be
    // first on the HUD.
    tt::game::tt_entry(m,0,bike->id,0);
    tt::game::tt_result(m,book,save,{});
    check(!read(info+0x96c,1) && !read(player+0x2c) && read(player+0x30)==menu::kNoTime,
          "Unclassified result or missing initial lap");
    auto& e=game.entries[0];
    e.laps=1;
    e.last=84'000;
    e.manual_reset=true;
    tt::game::tt_race(m,game,1);
    check(read(player+0x2c)==1 && read(player+0x34)==84'000 && read(simulation+0x6ef7,1),
          "Slow first lap and manual reset");
    e.laps=2;
    e.last=49'999;
    e.manual_reset=false;
    tt::game::tt_race(m,game,6);
    check(read(player+0x2c)==2 && read(player+0x34)==84'000 && read(player+0x38)==49'999 &&
          read(player+0x12a4)==49'999 && read(simulation+0x6ef7,1)==bike_state[0x4d3],
          "Indexed times and next lap validity");
    game.rules.playback=true;
    e.laps=3;
    tt::game::tt_race(m,game,1);
    check(read(player+0x2c)==2,"Playback changed live lap history");
    game.rules.playback=false;
    e.laps=2000;
    tt::game::tt_race(m,game,1);
    check(read(player+0xfd8)==bike->id && 0x30+read(player+0x2c)*4<0xfd8,"Lap table overran the bike");

    tt::game::RidePlan trial;
    trial.mode=tt::game::Mode::TimeTrial;
    const string racing="kawasaki_ninja_zx12r_rm_00";
    const auto stock=trial.equipment(db,book,racing,0);
    tt::game::tt_grid(m,book,save,trial,racing,1,&stock);
    check(!trial.arcade.speed && read(quick+0x3b4,1)==34,"Untouched top-speed slider");
    check(!read(info+0x96c,1) && read(simulation+0x6ef7,1) && !read(read(display+0xe4e0)+0x1624),
          "New grid inherited a win or an active lap");

    const string rc162="honda_rc162_61";
    auto& owned=save.garage.emplace_back();
    owned.used=true;
    owned.car=rc162;
    save.riding_car=int(save.garage.size())-1;
    auto& garage=owned.record.emplace();
    tt::game::RidePlan free;
    free.mode=tt::game::Mode::Free;
    const auto medium=free.equipment(db,book,rc162,0);
    for(int sheet=0;sheet<3;++sheet)std::copy(medium.bytes.begin(),medium.bytes.end(),garage.sheet(sheet));
    free.tune.front_tire=free.tune.rear_tire=3; // Racing Hard
    const auto hard=free.equipment(db,book,rc162,0);
    for(int active=0;active<3;++active) {
        garage.set_active_sheet(active);
        tt::game::tt_grid(m,book,save,free,rc162,1,&hard);
        check(read(profile+0xafc0,1)==u32(active),"Active bike setup");
        for(int sheet=0;sheet<3;++sheet) {
            const auto front=profile+0xab50+0x190*sheet;
            check(read(front)==(sheet==active?57274u:57275u) && read(front+8)==(sheet==active?57266u:57267u),
                  "Fitted and stored Free Run tires");
        }
    }
    save.riding_car=-1;
    tt::game::tt_menu(m,book,save,"ttmode");
    check(read(profile+0xafc0,1)==0 && read(profile+0xab50)==u32(-1) && read(profile+0xae78)==u32(-1),
          "Missing bike retained an old tire");


    // Compare the published identifiers with the disc tables directly.
    // The menu position, result slot and regional RACE row ID can all differ.
    const auto* events=db.labels("RACE");
    const auto* tracks=db.labels("COURSE");
    const auto* rows=db.table("RACE");
    check(events && tracks && rows,"Missing TT event tables");
    using Mode=tt::game::Mode;
    const auto grid=[&](const tt::game::RidePlan& ride,const string& name,u32 sequence,
                        const string& key,u32 track) {
        tt::game::tt_grid(m,book,save,ride,name,ride.laps);
        const u32 current=read(info+0x70);
        check(read(current+0xa0)==events->id(key) && read(current+0xa8)==track,"Event or course ID for "+key);
        check(read(profile+0x1da8)==sequence,"Race mode for "+key);
        check(read(info+0x84)==display && read(info+0x88)==u32(-2) && read(quick+0x4b0)==u32(-1),"Stale grid for "+key);
        check(!read(info+0x96c,1) && !read(read(display+0xe4dc)) && read(simulation+0x6ef7,1)==1,
              "Result or clean lap carried onto the grid for "+key);
    };
    const auto career=[&](const string& key,Mode mode,u32 sequence) {
        const auto id=events->id(key);
        check(id && rows->row(*id).size()>=4,"Missing RACE row "+key);
        tt::game::RidePlan ride;
        ride.event=key;
        ride.mode=mode;
        ride.championship=sequence==3;
        ride.track=book.event(key).data.course;
        grid(ride,label,sequence,key,rd32(rows->row(*id),0));
    };
    for(const auto& key:book.licenses)career(key,Mode::License,7);
    for(const auto& key:book.challenges)career(key,Mode::Challenge,10);
    for(const auto& cup:book.series)for(const auto& key:cup.rounds) {
        career(key,Mode::Championship,2);
        if(!cup.championship.empty()) {
            career(key,Mode::Championship,3);
            tt::game::tt_result(m,book,save,champion); // must disappear at the next grid
        }
    }
    for(const auto& [course,id]:tracks->entries) {
        tt::game::RidePlan ride;
        ride.track=course;
        ride.mode=Mode::TimeTrial;
        grid(ride,label,12,"sample_entry_1",id);
        ride.mode=Mode::Free;
        grid(ride,label,5,"freerun",id);
    }
    for(const auto& b:bikes)if(events->id("tt_a_"+b.label)) {
        tt::game::RidePlan ride;
        ride.track=test.data.course;
        grid(ride,b.label,11,"tt_a_"+b.label,test.data.course_id);
    }
}

void school(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes,
            const string& name,bool keys=false,unsigned pattern=10) {
    tt::tour::Events events(db,tt::volume_reader(volume));
    int count=0,failures=0;
    for(const auto& key:events.licenses) {
        if(name!="school" && key!=name)continue;
        ++count;
        const auto& test=events.event(key);
        Circuit track(volume,test.data.course);
        const auto rules=Rules::from_event(test,pattern);
        auto objects=track.gadgets(rules.section);
        Session game(track.runway,track.section,track.ad,rules);
        game.obstacles(objects);
        auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.label==test.grid.front().car;});
        check(it!=bikes.end(),key);
        const auto base=bike_spec(db,entered_bike(db,test.grid.front()));
        const auto spec=rules.race_spec(base);
        auto& entry=game.field.bikes.emplace_back();
        entry.equip(spec,require(volume,"car/open/"+it->model));
        const bool europe=events.release.zone=="EU";
        check(rules.tandem==(key==events.test(2,5)),key+" passenger selection");
        if(key==events.test(2,4) || key==events.test(2,5)) {
            // Same Honda and course. Only the second lesson adds a
            // passenger. Catch a shared setup error even without a demo.
            const bool loaded=key==events.test(2,5);
            check(!base.b(5) && spec.b(5)==(loaded?85:0) && (!loaded || (spec.sb(6)==20 && spec.sb(9)==35)),
                  key+" tandem spec");
            auto word=[&](unsigned offset){return entry.params.f(offset).bits;};
            if(europe) {
                // The European tandem lesson has a heavier bike.
                check(word(0x48)==(loaded?0x43c28000u:0x43980000u) &&
                      word(0x24)==(loaded?0x3ee4b6f7u:0x3effffffu) &&
                      word(0x118)==(loaded?0x44177130u:0x44160000u) &&
                      word(0x11c)==(loaded?0x4375c4c2u:0x43700000u) &&
                      word(0x120)==(loaded?0x429b46a8u:0x428c0000u) &&
                      word(0x124)==0x3ada740eu &&
                      word(0x10ac)==(loaded?0x3e0356a2u:0x3d0f5c28u),key+" loaded balance or inertia");
            } else check(word(0x48)==(loaded?0x43c18000u:0x43970000u) &&
                  word(0x24)==(loaded?0x3ee48ae5u:0x3effffffu) &&
                  word(0x118)==(loaded?0x44177057u:0x44160000u) &&
                  word(0x11c)==(loaded?0x4375c15fu:0x43700000u) &&
                  word(0x120)==(loaded?0x429b3db2u:0x428c0000u) &&
                  word(0x124)==0x3ada740eu &&
                  word(0x10ac)==(loaded?0x3e03f0e0u:0x3d0f5c28u),key+" loaded balance or inertia");
        }
        game.seats({seated(volume,it->model)},fall::recovery_clip(require(volume,"pit/getupTEST")));
        if(keys) {
            const auto ride=tt::test::LessonRider{}.ride(game,test);
            std::cout<<key<<' '<<ride.time<<' '<<ride.medal<<' '<<ride.handover<<' '
                     <<ride.keys<<std::endl;
            continue;
        }
        game.begin(true);
        if(key==events.test(2,4) || key==events.test(2,5)) {
            const auto initial=game.capture();
            check(initial.riders.size()==(rules.tandem?2u:1u) && initial.bikes.size()==1,
                  key+" riders per motorcycle");
            if(rules.tandem) {
                check(game.pose(0).reduced && !game.pose(0).riding.passenger &&
                      game.pose(1).riding.passenger && game.pose(1).riding.height==175 &&
                      game.pose(1).seed==0x8eea3170,key+" rear placement");
                game.field.bikes.front().state.half(0x69e,-3);
                game.hold({},479);
                const auto& rear=game.pose(1).riding.pose;
                check(game.field.bikes.front().state.read().half(0x69e)==-2 &&
                      rear.at(0x38).bits==0xbd4cccccu && rear.at(0x44).bits==0x3d4cccccu &&
                      rear.at(0x80).bits==0x3eb33333u && rear.at(0x90).bits==0x3f060a90u,
                      key+" rear pose during countdown");
                game.field.bikes.front().state.half(0x69e,125);
                game.hold({},478);
                check(game.pose(0).detached.active && game.pose(1).detached.active,
                      key+" both seats detach");
                check(game.restore(initial) && !game.pose(1).detached.active &&
                      game.pose(1).seed==0x8eea3170 && game.pose(1).placed,
                      key+" restore both seats");
            }
        }
        check(!game.field.bikes.front().signal_pit && game.field.bikes.front().inhibit_weight_shift,
              key+" license conductor flags");
        if(rules.signal)sign_models(track,rules);
        for(int t=0;t<18000 && !game.done;++t) {
            game.tick({});
            sane(game);
        }
        auto& e=game.entries.front();
        const int medal=e.failed?0:test.medal(game.result_time());
        std::cout<<key<<" "<<test.data.course<<" "<<game.result_time()<<" ms, medal "<<medal<<" "<<e.fault<<std::endl;
        if(!game.done || !e.on_clock || game.result_time()==0 || medal==0
           || (rules.signal && e.passed!=rules.signs))++failures;
        if(rules.exercise()) {
            game.begin(true);
            for(int left=tt::race::start_hold_ticks(480);left;--left)game.hold({},left);
            for(int t=0;t<5000 && !game.done;++t)game.tick({});
            check(game.done && !game.entries[0].failed && test.medal(game.result_time())>0,
                  key+" guide from countdown");
            if(rules.signal) {
                for(int bits=0;bits<(1<<rules.signs);++bits) {
                    game.rules.pattern=bits;
                    game.begin(true);
                    const auto before=game.capture();
                    for(int lamp:game.signals.lamps)check(lamp==-1,key+" Retry left a sign lit");
                    for(int left=tt::race::start_hold_ticks(480);left;--left)game.hold({},left);
                    for(int t=0;t<5000 && !game.done;++t)game.tick({});
                    for(int i=0;i<rules.signs;++i)
                        check(game.signals.lamps[i]==((bits>>i)&1),key+" missing track signal");
                    const auto& result=game.entries.front();
                    check(game.done && !result.failed && !result.falls && result.passed==rules.signs &&
                          test.medal(game.result_time())>0,key+" signal pattern "+std::to_string(bits));
                    check(game.restore(before) && game.signals.lamps==before.signals.lamps,
                          key+" replay rewind left signals lit");
                }
                game.rules.pattern=rules.pattern;
            }
        }
        // Take the ordinary player route too. A guide can finish a
        // lap with a delayed crossing or ride past a failed grid query.
        game.begin();
        const auto& player=game.entries.front();
        const auto& bike=game.field.bikes.front();
        check(!game.cpu[0] && !bike.state.bytes[0x750] && !bike.state.bytes[0x784],
              key+" placed outside the road");
        for(int t=0;!player.on_clock && !game.done && t<600;++t)game.tick({});
        check(player.on_clock && !game.done && !player.falls && !bike.state.bytes[0x487],
              key+" no control at the first crossing");
        if(key==events.test(2,1) || key==events.test(3,5)) {
            const bool junior=key==events.test(2,1);
            check(player.handover==(junior?169:europe?403:404),key+" wrong handover");
            if(!junior)check(bike.start.y>31.f && bike.start.y<32.f,key+" missed elevated start");
        }
        if(rules.slalom || rules.signal) {
            game.begin();
            std::array<tt::motion::PadFrame,1> pads{};
            pads[0].flags=7;
            pads[0].kind=3;
            pads[0].throttle=4096;
            for(int t=0;t<900 && !game.done;++t)game.tick(pads);
            check(game.done && game.entries.front().failed && game.winner<0,"Missed obstacle "+key);
        }
    }
    check(count>0 && !failures,"License regressions "+std::to_string(failures));
}
// N-1, brake just short of the box and stay stopped. A near-zero
// chassis roll used to expand the lower spine to 1e25 on these frames.
void parked(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    tt::tour::Events events(db,tt::volume_reader(volume));
    const auto& test=events.event(events.test(1,1));
    Circuit track(volume,test.data.course);
    Session game(track.runway,track.section,track.ad,Rules::from_event(test));
    const auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.label==test.grid.front().car;});
    check(it!=bikes.end(),"Missing Novice 1 bike");
    equip(game,volume,db,*it);
    auto car=require(volume,"car/open/"+it->model);
    const auto rig=BikeRig::from_car(car);
    const auto neutral=gt4r::race::driver_skeleton(require(volume,"rider/lod/kush0005"));
    RiderState pose;
    game.begin();
    check(!game.field.bikes.front().signal_pit,"N-1 license pit flag");
    // The replay gate compares elapsed milliseconds, after dropping
    // the fractional clock. It does not require a medal or a finish.
    const auto initial=game.clock;
    auto background=game.rules;
    background.school_ghost_slot=true;
    check(background.ghost_wheels(),"Full-screen School replay lost its ghost slot");
    background.school_preview=true;
    check(!background.ghost_wheels(),"Quick should only advance the player");
    game.clock.race=6002;
    check(!game.can_replay(),"2.000 s should reload the demonstration");
    ++game.clock.race;
    check(game.can_replay(),"2.001 s should keep the rider recording");
    game.clock=initial;
    const auto& chase=events.event("ttc01_yamaha_tmax_rm_05");
    Circuit tsukuba(volume,chase.data.course);
    Session pursuit(tsukuba.runway,tsukuba.section,tsukuba.ad,Rules::from_event(chase));
    pursuit.clock.race=6002;
    check(!pursuit.can_replay(),"Challenge enabled Replay at 2.000 s");
    ++pursuit.clock.race;
    check(pursuit.can_replay(),"Challenge did not enable Replay at 2.001 s");
    std::array<tt::motion::PadFrame,1> pads{};
    pads[0].flags=7;
    pads[0].kind=3;
    for(int i=0;i<2110;++i) {
        pads[0].throttle=i<1400?4096:0;
        pads[0].brake=i<1400?0:4096;
        game.tick(pads);
        pose.advance(game.field.bikes.front(),rig,neutral,!i,&game.field,nullptr);
        auto bones=pose.skeleton();
        for(auto& bone:bones.bone)bone.pos=bone.pos-pose.motion.origin;
        for(int node=0;node<tt::posture::kNodes;++node) {
            auto transform=gt4r::race::node_matrix(bones[node]);
            for(int r=0;r<3;++r)for(int c=0;c<4;++c)
                check(std::abs(transform.at(r,c))<=(c==3?3.f:1.001f),"Invalid joint transform");
        }
    }
    const float distance=game.entries.front().progress;
    check(!game.done && distance>490 && distance<500 && std::abs(game.field.bikes.front().state.get(0x55c))<.01f,"Parked test");
    std::cout<<"Stationary rider OK at "<<distance<<" m\n";
}

// Fixed Challenge slots use the selected row even where the pool has
// additional entries. Verify real placement and handover, including
// the solo time targets which share this project with pursuits.
void challenge_starts(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    tt::tour::Events book(db,tt::volume_reader(volume));
    std::array<int,3> counts{};
    sim::ai::RaceRandom rng(0x12345678,true);
    for(const auto& key:book.challenges) {
        const auto& event=book.event(key);
        const auto& row=event.data;
        ++counts.at(row.grid-1);
        auto grid=tt::race::draw_grid(db,event,{event.grid.front().car,0},row.grid-1,rng);
        const auto rules=Rules::from_event(event);
        check(rules.challenge && rules.disqualify && !rules.standing && rules.pursuit()==(row.grid>1) &&
              rules.judge.opponents==row.grid-1 && int(grid.size())==row.grid,key+" rules");
        Circuit track(volume,row.course);
        auto objects=track.gadgets(rules.section);
        Session game(track.runway,track.section,track.ad,rules);
        game.obstacles(objects);
        std::vector<tt::race::RiderSetup> seats;
        for(int i=0;i<row.grid;++i) {
            const auto& pick=grid[i];
            const auto& opponent=event.grid.at(std::min(size_t(i),event.grid.size()-1));
            check(pick.car==opponent.car && (!i || pick.paint==std::max(0,opponent.paint)),key+" grid");
            auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.label==pick.car;});
            check(it!=bikes.end(),key+" model");
            game.field.bikes.emplace_back().equip(bike_spec(db,entered_bike(db,opponent)),
                                                   require(volume,"car/open/"+it->model));
            seats.push_back(seated(volume,it->model));
        }
        game.seats(std::move(seats),fall::recovery_clip(require(volume,"pit/getupTEST")));
        game.begin();
        for(int i=0;i<row.grid;++i) {
            const auto& bike=game.field.bikes[i];
            int speed=i?row.bytes.at(0x7f+i):0;
            if(!speed)speed=row.bytes.at(0x42);
            check(!bike.inhibit_weight_shift && bike.signal_pit && game.cpu[i]==(i!=0),key+" control flags");
            // 30BEE0 converts the event speed. 30AE6C then caps
            // it to the fitted bike, including the RG250 at Suzuka West.
            const auto request=gt3r::ee::int_to_f(speed)*motion::F::raw(0x3e8e38e3);
            const auto expected=std::min(request,bike.input().params(0x101c));
            check(motion::F(bike.start.speed)==expected,key+" speed");
            if(rules.approach>0) {
                const float station=i?gt3r::read_le<gt3r::s16>(row.bytes,0x2c+2*i):game.rules.start-rules.approach;
                sim::ai::CourseLines::StartPlace point;
                check(game.field.lines.start_place(6,gt3r::ee::F(station),false,point) &&
                      std::hypot(bike.start.x-point.x.host(),bike.start.z+point.y.host())<.001f,key+" start");
            }
        }
        const auto& player=game.entries[0];
        for(int t=0;!player.on_clock && !game.done && t<1200;++t)game.tick({});
        check(player.on_clock && !player.finished && !game.field.bikes[0].state.bytes[0x487],key+" handover");
        game.tick({});
        sane(game);
        if(row.grid==3)for(int i:{1,2})
            check(game.field.bikes[i].state(0x464).bits==0x3f7ffffe,key+" pursuit pace");
    }
    check(counts==tt::test::counts(book.release).grids,"Incomplete Challenge starts");
    std::cout<<"Challenge starts: solo="<<counts[0]<<" one="<<counts[1]<<" two="<<counts[2]<<"\n";
}

void starts(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    auto bike=[&](const string& id)->const db::CarEntry&{
        const auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.label==id;});
        check(it!=bikes.end(),id);
        return *it;
    };
    unsigned tested=0;
    for(auto& c:db.courses()) {
        if(!c.label.starts_with("tt_") || !volume.find("crs/"+c.label) || Rules{}.training(c.label))continue;
        Circuit track(volume,c.label);
        for(bool standing:{false,true}) {
            Rules r;
            r.behavior=std::make_shared<const gt3r::rules::Book>();
            r.standing=standing;
            r.places={2,0,1,3,5,4};
            Session g(track.runway,track.section,track.ad,r);
            for(size_t i=0;i<r.places.size();++i)equip(g,volume,db,bike("aprilia_rsv1000r_factory_05"));
            g.begin();
            sane(g);
            for(size_t i=0;i<r.places.size();++i)
                check(g.entries[i].place==r.places[i]+1,c.label+(standing?" standing":" rolling")+" custom grid");
            for(int tick=0;tick<30;++tick)g.tick({});
            sane(g);
            ++tested;
        }
        for(int kind=0;kind<4;++kind) {
            Rules r;
            r.trial=kind<2;
            r.practice=kind==1;
            Session g(track.runway,track.section,track.ad,r);
            const int n=kind==0?1:kind==3?4:2;
            equip(g,volume,db,bike("honda_forza_z_05"));
            for(int i=1;i<n;++i)equip(g,volume,db,bike("aprilia_rsv1000r_factory_05"));
            g.begin();
            const auto& e=g.entries[0];
            auto& b=g.field.bikes[0];
            auto& s=b.state;
            sane(g);
            check(e.place==n && !e.on_clock && !g.lap_time(0) && s.bytes[0x487]==1,c.label+" start order");
            if(c.label=="tt_laguna") {
                const float gap=kind==1?100:kind==2?30:150;
                check(std::abs(e.progress+(r.trial?540:100))<2,c.label+" start distance");
                check(std::abs(b.start.speed*3.6f-(r.trial?30:80))<.01f,c.label+" start speed");
                // The AD line and the runway use different interpolation.
                // Test placement against the requested AD station directly.
                for(int i=1;i<n;++i) {
                    sim::ai::CourseLines::StartPlace point;
                    const float station=(r.trial?-540.f:-100.f)+gap*(n-i);
                    const auto& actual=g.field.bikes[i].start;
                    check(g.field.lines.start_place(6,gt3r::ee::F(station),false,point) &&
                          std::hypot(actual.x-point.x.host(),actual.z+point.y.host())<.001f,c.label+" spacing");
                }
            }
            if(r.trial) {
                check(!s.read().half(0x4cc),c.label+" timed start already counted a crossing");
                motion::PadFrame pad;
                pad.flags=7;
                pad.throttle=4096;
                for(int j=1;j<=185;++j) {
                    g.tick(std::span(&pad,1));
                    check(!g.done && !e.on_clock && !g.lap_time(0),c.label+" early time");
                    check(s.read().half(0x5b0)==std::max(0,180-j) && s.bytes[0x487]==int(j<180),c.label+" run-up");
                    check(e.handover==u32(j>=180?180:0) && !e.resets && !e.falls,c.label+" hand-over");
                    // US Free Race. Control is held through step 180.
                    // Samples are from the emulator, including the first
                    // five steps with the accelerator at full travel.
                    if(c.label=="tt_laguna" && kind==1) {
                        auto match=[&](float x,float y,float station,float speed) {
                            check(std::hypot(s.get(0)-x,s.get(4)-y)<.003f &&
                                  std::abs(e.station-station)<.003f &&
                                  std::abs(s.get(0x55c)-speed)<.0005f,"Free Race tick "+std::to_string(j));
                        };
                        if(tt::release_for_database(db).zone=="EU") {
                            if(j==21)match(-263.245544f,147.631363f,3230.300293f,8.246491f);
                            if(j==144)match(-282.426758f,150.830734f,3249.848877f,11.214058f);
                            if(j==185)match(-290.416687f,151.909454f,3258.104248f,12.351249f);
                            continue;
                        }
                        if(j==21)match(-263.245117f,147.631378f,3230.299805f,8.245086f);
                        if(j==144)match(-282.491699f,150.839981f,3249.914795f,11.285429f);
                        if(j==185)match(-290.538208f,151.923950f,3258.230713f,12.444160f);
                    }
                }
                sane(g);
                // These approaches begin before the last split. Cross the
                // start line twice to test the actual clock and lap counter.
                if(kind==0 && (c.label=="tt_motegi_west" || c.label=="tt_route5_club")) {
                    g.begin(true);
                    for(int t=0;t<12000 && !g.entries.front().laps;++t)g.tick({});
                    const auto& timed=g.entries.front();
                    check(timed.on_clock && timed.laps==1 && timed.last && timed.stamp>timed.last,
                          c.label+" first timed lap");
                }
            }
            ++tested;
        }
    }
    check(tested==222,"Race start coverage");
    std::cout<<"Circuit starts "<<tested<<" OK\n";
}

void judgment() {
    using namespace tt::race;
    check(point_row("R2")==1 && point_row("R0")==-1 && point_row("")==-1,"Named championship row");
    check(point_order(std::array{6,10,4,3})==std::vector<size_t>{1,0,2,3} &&
          point_order(std::array{16,16,8,6})==std::vector<size_t>{0,1,2,3},"Tied totals use current finish order");
    motion::Fields s(0x90c);
    const auto v=s.read();
    for(bool challenge:{false,true}) {
        const auto n=challenge?60:30;
        s.byte(0x648,2);
        for(int i=0;i<n-1;++i)track_limits(s,challenge);
        check(v.byte(0x4d6)==n-1 && violation(v)==Fault::None,"Off-track grace");
        s.byte(0x648,1);
        track_limits(s,challenge);
        check(v.byte(0x4d6)==0,"One wheel back on track");
        s.byte(0x648,2);
        for(int i=0;i<n;++i)track_limits(s,challenge);
        check(violation(v)==Fault::OffCourse,"Off-track expiry");
        s.byte(0x4d3,0);
        s.byte(0x648,0);
        s.byte(0x649,2);
        track_limits(s,challenge);
        check(v.byte(0x4d6)==(challenge?0:255) && v.byte(0x4d3)==(challenge?0:2),"Pit rule");
        s.byte(0x4d3,0);
        s.byte(0x649,0);
        s.byte(0x648,2);
        s.byte(0x6b9,1);
        track_limits(s,challenge);
        check(v.byte(0x4d6)==255 && violation(v)==Fault::OffCourse,"Strict judgment");
        s.byte(0x6b9,0);
        s.byte(0x4d6,0);
        s.byte(0x4d3,0);
    }
    s.byte(0x487,1);
    track_limits(s,false);
    check(!v.byte(0x4d6),"No off-track count during rolling control");
    s.byte(0x487,0);
    s.byte(0x648,2);
    race_track_limits(s,10,false);
    check(!v.half(0x62a),"Normal arcade road judgment");
    s.byte(0x6b9,1);
    race_track_limits(s,10,false);
    check(v.half(0x62a)==600,"Strict arcade road judgment");
    s.half(0x62a,1);
    race_track_limits(s,10,false);
    check(v.half(0x62a)==1,"Active penalty cannot restart");
    s.half(0x62a,0);
    race_track_limits(s,0,true);
    check(v.byte(0x4d3)==2 && v.byte(0x4d6)==255,"Strict Free Run invalidation");
    s.byte(0x6b9,0);
    s.byte(0x4d6,0);
    s.half(0x6ba,300);
    s.byte(0x4d3,7);
    check(violation(v)==Fault::WrongWay,"Wrong-way priority");
    s.half(0x6ba,299);
    check(violation(v)==Fault::OffCourse,"Off-course priority");
    s.byte(0x4d3,5);
    check(violation(v)==Fault::PitLane,"Pit-zone priority");
    s.byte(0x4d3,1);
    check(violation(v)==Fault::Contact,"Impact priority");
    s.byte(0x4d3,0);
    s.byte(0x69d,4);
    check(violation(v)==Fault::Contact,"Fall flag");
    s.byte(0x4d2,1);
    check(violation(v)==Fault::None,"Finished result stands");
    s.byte(0x4d2,0);
    s.byte(0x486,2);
    check(violation(v)==Fault::None,"Opponent never fails player through judge");
    mark_contact(s,true,0);
    check(v.half(0x6a0)==0 && v.byte(0x64b)==1,"Wall hit");
    for(int i=0;i<59;++i)contact_countdown(s);
    mark_contact(s,true,1);
    check(v.half(0x6a0)==300 && v.byte(0x64d)==60 && v.byte(0x64b)==1,"Challenge contact window");
    for(int i=0;i<60;++i)contact_countdown(s);
    check(!v.byte(0x64c) && !v.byte(0x64d),"Contact window expired");
    mark_contact(s,true,1);
    check(v.byte(0x64b)==2,"New contact incident");
}

// 2F1878, 30B0F0. Compare at the grid, before 2F2140 can mask a
// difference in static load, suspension, leaning response or spin.
void grid_state(Session& race,bool europe) {
    auto& bike=race.field.bikes.at(0);
    const auto s=bike.state.read();
    for(auto [off,word]:std::initializer_list<std::pair<u32,u32>>{
        {0,0xc3532caf},{4,0x43328283},{8,0x4129cbbc},{0x2c,0x3f7ff62f},
        {0x74,0x3aedffcf},{0x84,0x3f8e733a},{0xa8,0x44777330},{0xf4,0xbcbb2807},
        {0x19c,0x447c5998},{0x1e8,0xbd5eee0d},{0x51c,0x446163ab},{0x55c,0x419b8e38},
        {0x590,0xbfc775e1},{0x7f8,0xc332822a},{0x6bc,0},{0x878,0}})
        check(s.word(off)==word,"Starting bike field "+std::to_string(off));
    {
        // 3035F8 subtracts on the EE before truncating to whole metres.
        const auto before=bike.state;
        bike.state.put(0x5ec,1234.125f);
        bike.state.put(0x68c,14.75f);
        const auto d=tt::game::RidePlan::distance(race);
        check(d.aspec==1219 && d.bspec==14,"A and B distances");
        bike.state=before;
        tt::game::RidePlan plan;
        plan.mode=tt::game::Mode::TimeTrial;
        check(!plan.can_restart(),"Time Trial restart");
        plan.mode=tt::game::Mode::Free;
        check(!plan.can_restart(),"Free Run restart");
        plan.photo=true;
        check(plan.can_restart(),"Photo Drive restart");
    }
    struct Response {float lean,vertical,hang; u32 error,rate;};
    for(auto z:std::initializer_list<Response>{
        {-2,0,.17f,0x3f5da542,0x3fe66665},{9,0,.13f,0x3f7da2a2,0x3ff2f65a},
        {23,0,.14f,0x3f98cdb1,0x3ffaabc1},{9,0,.05f,0x3fab1f97,0x3ffffffe},
        {25,.03f,.14f,0x3fab1f97,0x3ffffffe},{-8,.05f,.05f,0x3fab1f97,0x3ffffffe},
        {11,.04f,.21f,0x3f69c2a1,0x3feb284d}}) {
        auto& form=bike.start.form;
        form.lean=z.lean;
        form.vertical=z.vertical;
        form.hang=z.hang;
        race.begin();
        check(bike.state.read().word(0x6c0)==z.error && bike.state.read().word(0x6c4)==z.rate,
              "Riding form response "+std::to_string(z.lean));
    }
    bike.start.form={};
    race.begin();
    for(int k=0;k<4;++k)check(race.rules.grip(k)==20,"Default grip during rolling start");
    // 309274..3092FC and 3A4C70, for the four Tsukuba grid slots.
    // Check again after a restart to catch compounding a percentage.
    constexpr u32 eu[4][3]={
        {0x3f68f5c1,0x3f666665,0x3ef22913},{0x3f666664,0x3f666664,0x3ef028e5},
        {0x3f68f5c0,0x3f68f5c0,0x3ef15301},{0x3f666664,0x3f68f5c0,0x3eec34d9}};
    constexpr u32 ntsc[4][3]={
        {0x3f7ffffe,0x3f7ffffe,0x3ef53371},{0x3f666664,0x3f666664,0x3ef028e5},
        {0x3f666664,0x3f6b851c,0x3ef15301},{0x3f7ffffd,0x3f7ffffd,0x3eef2c15}};
    const auto& expected=europe?eu:ntsc;
    for(int n=0;n<2;++n) {
        race.begin();
        for(size_t i=0;i<4;++i) {
            const auto& m=race.field.bikes.at(i);
            const auto h=m.driver.read(),p=m.input().params;
            check(p.word(0x1014)==expected[i][0] && p.word(0x1018)==expected[i][1] &&
                  p.word(0x1024)==expected[i][2],"Class axle or pace calculation");
            check(h.byte(0x6d)==2 && h.byte(0x6e)==bool(i) && h.byte(0x6f)==128,"Starting driver command");
            check(h.word(0xb8)==(i?0x3f800000:0x3f666666) && h.word(0xbc)==h.word(0xb8) &&
                  h.word(0xc0)==(i?0x3f800000:0x3fa66666),"Initial player and computer driver scales");
        }
    }
    const auto standard=race.rules;
    Bytes custom(0x94);
    custom[0x4b]=50;
    custom[0x57]=65;
    custom[0x5b]=80;
    custom[0x5f]=45;
    race.rules.competition(custom);
    race.begin();
    const auto& rival=race.field.bikes.at(1);
    const auto percent=[](int x){return gt3r::ee::int_to_f(x)*motion::F::raw(0x3c23d70a);};
    check(rival.driver(0xb8)==motion::F(1)*percent(65) && rival.driver(0xbc)==motion::F(1)*percent(80) &&
          rival.profile(0x6c)==percent(45),"Event driver class columns");
    check(rival.params.f(0x1014)==rival.params.axle_base[0]*percent(50) &&
          rival.params.f(0x1018)==rival.params.axle_base[1]*percent(100) &&
          bike.params.f(0x1014)==bike.params.axle_base[0],"CPU-only axle correction");
    race.rules=standard;
    race.begin();
    check(bike.rules->tuning.read().word(0x3848)==0x3da3d709,"Damper velocity knee");
    Rules settings;
    Bytes event(0x9a);
    event[0x53]=gt3r::u8(-12);
    event[0x56]=6;
    settings.competition(event);
    check(settings.grip(0)==-12 && settings.grip(1)==20 && settings.grip(3)==6,"Signed class grip");
    settings.trial=true;
    check(settings.grip(1)==20,"Free Run grip");
    settings.practice=true;
    check(!settings.grip(1),"Practice has no grip default");
    settings.practice=false;
    settings.disqualify=true;
    check(!settings.grip(1),"License and Challenge have no grip default");
    // SCUS-97502, 2F8110 before the first 2F8158. A zero throttle
    // and a full throttle yield different warnings under the same pilot.
    for(bool full:{false,true}) {
        motion::PadFrame pad{};
        pad.flags=7;
        pad.throttle=full?4096:0;
        race.tick(std::span(&pad,1));
        for(const auto& m:race.field.bikes) {
            for(auto off:{0xb8,0xc0,0x1ac,0x1b4})
                check(m.state.read().word(off)==0x3f999998,"Class grip reaching both tires");
            check(m.state.bytes[0x481]==int(full || &m!=&bike),"Port gauge under the rolling driver");
        }
        check(bike.state.bytes[0x616]==(full?6:5),"Rolling driver warning");
        race.begin();
    }
    auto& a=bike.state;
    a.byte(0x487,0);
    a.byte(0x4d1,16);
    a.half(0x6ba,298);
    a.put(0x55c,0);
    a.put(0x560,2);
    auto backward=tt::timing::direction(a.read(),true,false);
    check(backward.count==299 && backward.flags==17 && backward.warning==2,"Sideways wrong-way warning");
    check(!tt::timing::direction(a.read(),true,true).warning,"Impact inhibits the warning");
    a.half(0x6ba,backward.count);
    a.byte(0x4d1,backward.flags);
    a.byte(0x616,backward.warning);
    auto forward=tt::timing::direction(a.read(),false,false);
    check(!forward.warning && forward.count==299 && forward.flags==16,"Keep previous reverse steps");
    a.put(0x560,0);
    backward=tt::timing::direction(a.read(),true,false);
    check(!backward.warning && backward.count==300,"Slow reverse still counts for judging");
    a.half(0x6ba,3600);
    a.byte(0x617,1);
    check(tt::timing::direction(a.read(),true,false).count==3600 &&
          tt::timing::direction(a.read(),false,false).warning==2,"Timed warnings and reverse limit");
    race.begin();
}

// SCUS-97502, both TMAX RMs at Laguna Seca. The right foot is
// still on the peg at BC=258. Let go of the brake and both riders
// walk backwards down the grade. Check the independent target records
// before the skeleton solve, including the feedback from the last solve.
void standing_pose(Session& race,const gt3r::Volume& volume) {
    auto car=require(volume,"car/open/ttya0024");
    const auto rig=BikeRig::from_car(car);
    const auto neutral=gt4r::race::driver_skeleton(require(volume,"rider/lod/kush0005"));
    std::array<RiderState,2> poses{};
    std::array<motion::PadFrame,2> pads{};
    for(auto& pad:pads)pad.flags=7,pad.kind=3;
    race.begin();
    // Second reference is after 85 active steps. The release itself
    // is the first step of the ride (599 held steps).
    constexpr int release=600,after=release-1+85;
    for(int t=0;t<=after;++t) {
        if(t>=release)race.tick(pads);
        else if(t)race.hold(pads,release-t);
        for(int i=0;i<2;++i) {
            auto& p=poses[i];
            p.advance(race.field.bikes[i],rig,neutral,!t,&race.field,nullptr);
            const auto& local=p.riding.pose;
            if(t!=342 && t!=after)continue;
            // x/y/z of left and right boots, pelvis twist, gaze X,
            // head correction about the neck. SI units, angles in radians.
            constexpr float target[4][9]{
                {-.345380f,-.294530f,-.068792f,.222716f,.031901f,-.593245f,.087257f,-.106961f,.026318f},
                {-.348532f,-.294330f,-.075232f,.222716f,.031901f,-.593245f,.086476f,-.123713f,.030397f},
                {-.345401f,-.294683f,-.418176f,.304909f,-.292593f,.114096f,-.200589f,-5.976368f,-.111055f},
                {-.348305f,-.294769f,-.361981f,.301908f,-.290808f,.055749f,-.185061f,-5.989134f,-.106507f}};
            constexpr int offset[]{0x50,0x54,0x58,0x5c,0x60,0x64,0xb0,0xc0,0xb8};
            for(unsigned k=0;k<std::size(offset);++k) {
                float actual=local.at(offset[k]).host();
                const float error=std::abs(actual-target[(t==342?0:2)+i][k]);
                check(error<(k==8?.02f:k==7?.002f:.0006f),
                    "2P rider "+std::to_string(i)+" tick "+std::to_string(t)+" field "+std::to_string(offset[k])+" was "+std::to_string(actual));
            }
        }
    }
}

// The option is a signed distance from the line, not the distance
// between the bikes. A 150 m handicap leaves a gap of about 140 m.
void battle_settings(Session& race) {
    const auto standard=race.rules;
    auto& rule=race.rules;
    rule.battle(150,1,0);
    race.begin();
    constexpr unsigned offsets[]{0,4,8,0x590,0x4c4,0x4c8};
    constexpr unsigned wanted[][6]{
        {0xc39a4fa2,0xc3208d9b,0xc1a79069,0xc02df1bd,0x456ad640,0x020b3ffc},
        {0xc3b38bb8,0xc1eec458,0xc1be449e,0xc031abb5,0x456216ea,0x01683edd}};
    const auto word=[&](int i,unsigned at){return race.field.bikes[i].state.read().word(at);};
    const auto grid=[&](int first) {
        for(int i=0;i<2;++i)for(size_t k=0;k<std::size(offsets);++k)
            check(word(i,offsets[k])==wanted[i^first][k],"2P handicap grid");
    };
    grid(0);
    race.hold({},599);
    check(word(0,0x464)==0x3f800000 && word(1,0x464)==0x3f814756 && word(1,0x468)==0x3c888887,
          "2P mild boost");
    race.hold({},598);
    check(word(1,0x468)>word(0,0x468) && race.elapsed()==0,"Pace is applied one tick later");
    rule.battle(-150,2,2);
    race.begin();
    grid(1);
    race.hold({},599);
    check(word(1,0x464)==0x3f800000 && race.field.bikes[0].state.get(0x464)>1.06f,"2P strong boost");
    check(rule.wear.bytes[0x68] && rule.wear.get(8)==40000 && rule.wear.get(0x18)==80000,"2P fast wear");
    rule.battle(0,0,1);
    check(rule.wear.get(8)==80000 && rule.wear.get(0x18)==160000,"2P slow wear");
    rule.battle(150,0,0);
    race.begin();
    race.hold({},599);
    check(!rule.wear.bytes[0x68] && word(1,0x464)==0x3f800000,"2P disabled settings");
    rule=standard;
    for(int manual=0;manual<2;++manual) {
        auto& bike=race.field.bikes[manual];
        bike.start.manual=true;
        race.begin();
        check(bike.state.bytes[0x546]==0 && race.field.bikes[1-manual].state.bytes[0x546]==12,
              "Only the automatic rider gets a shift delay on the standing grid");
        bike.start.manual=false;
    }
}

void cone_rewind(Session& race,bool europe) {
    const auto start=race.capture();
    const auto& cones=race.bodies.bodies();
    check(cones.size()==12,"N-1 gate");
    for(const auto& c:cones)
        check(motion::F(c.angles[1]).bits==0xbf490fd9,"Flat-road pylon yaw");
    motion::PadFrame p{};
    p.flags=7;
    p.kind=3;
    p.count=6;
    p.throttle=4096;
    for(unsigned i=0;i<(europe?1584u:1583u);++i)race.tick(std::span(&p,1));
    check(!race.done && race.entries[0].cone_hit && race.bodies.hits().size()==1 &&
          (race.field.bikes[0].state.bytes[0x4d3]&1)!=0 && !race.field.penalties.objects,
          "N-1 cone invalidates the run without a pylon target");
    const auto mid=race.capture();
    auto advance=[&] {
        race.tick(std::span(&p,1));
        // The European scooter still touches the gate on the overrun tick.
        check(race.done && race.entries[0].test_code==-1 && race.bodies.hits().size()==size_t(europe),
              "Overrun transfer");
        for(int i=0;i<60;++i)race.tick({});
    };
    advance();
    const auto end=race.bodies;
    check(race.restore(mid),"Restore mid-impact");
    advance();
    for(size_t i=0;i<cones.size();++i) {
        const auto& a=cones[i];
        const auto& b=end.bodies()[i];
        check(a.pos.x==b.pos.x && a.pos.y==b.pos.y && a.pos.z==b.pos.z && a.omega==b.omega &&
              a.rot==b.rot && a.contact==b.contact && a.removed==b.removed &&
              end.road_hint(i)==race.bodies.road_hint(i),"Cone changed while seeking");
    }
    check(race.restore(start) && race.bodies.hits().empty() && !race.bodies.moved(),"Reset N-1 cones");
}

void replay(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    using namespace tt::game;
    tour::Events events(db,tt::volume_reader(volume));
    for(auto [mode,held]:{std::pair{Mode::License,false},std::pair{Mode::License,true},
                          std::pair{Mode::Battle,false},std::pair{Mode::Battle,true},std::pair{Mode::Single,false},
                          std::pair{Mode::Single,true},std::pair{Mode::TimeTrial,false},std::pair{Mode::Championship,false}}) {
        RideLog log;
        auto& plan=log.plan;
        plan.mode=mode;
        plan.strict_judgment=held;
        plan.active_steering=held?(plan.split()?2u:1u):0u;
        if(held)plan.steering_type={1,plan.split()?2u:0u};
        const bool test=mode==Mode::License;
        if(test) {
            plan.event=events.licenses.at(0);
            const auto& event=events.event(plan.event);
            plan.track=event.data.course;
            plan.model=events.bikes.at(event.grid.at(0).car).model;
            plan.laps=1;
        }else if(mode==Mode::Battle && held) {
            plan.standing=true;
            plan.plates={1,2,-1,-1};
            plan.track="tt_laguna";
            plan.model=plan.second="ttya0024";
            plan.arcade={0,0,1};
        }else if(mode==Mode::Championship) {
            plan.event="tt_tmax_0301";
            const auto& event=events.event(plan.event);
            plan.track=event.data.course;
            plan.laps=event.data.laps;
            plan.model=events.bikes.at(event.grid.at(0).car).model;
            plan.grid.assign(3,plan.model);
            plan.championship=true;
            std::array<gt3r::s64,4> best{119999,120123,-1,120123};
            plan.places=gt4r::race::qualify_places(best);
            check(plan.places==std::vector<int>{0,1,3,2},"Qualifying grid");
        }else if(mode==Mode::TimeTrial) {
            plan.arcade={2,4,3,10,-5,0};
        }else if(mode==Mode::Single) {
            plan.grid={"ttya0030","ttho0035","ttka0017"};
            if(held) {
                // An explicitly chosen rider preset, including a standing grid in
                // which entry order, player position and start order all differ.
                plan.standing=true;
                plan.grid.insert(plan.grid.end(),{"ttya0030","ttho0035"});
                plan.places={2,0,1,3,5,4};
                plan.event_minutes=15;
                plan.event_catch_up=0;
                string why;
                plan.behavior=gt3r::rules::read(gt3r::IniDocument::parse(
                    "[rules]\ncontact_s=2\noff_track_s=3\n[car2]\ndriver=Morgan\nballast_kg=10\npenalty_s=5\n"
                    "[corner1]\ncar=2\nfrom_m=80\nto_m=420\nspeed_pct=95\nbrake_pct=105\n"
                    "edge_cm=25\nkerb_pct=60\ncare_pct=120\n"),"",why);
                check(why.empty() && plan.behavior,"TT sprint rules: "+why);
            }
            plan.arcade_penalty=1;
            plan.tire_damage=2;
        }
        Circuit track(volume,plan.track);
        Session race(track.runway,track.section,track.ad,plan.rules(events));
        auto objects=track.gadgets(race.rules.section);
        race.obstacles(objects);
        auto slot=[&](const string& model) {
            auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.model==model;});
            check(it!=bikes.end(),model);
            const auto eq=plan.equipment(db,events,it->label,race.field.bikes.size());
            const auto tires=tour::fitted_tires(db,eq);
            check(*tires[0] && *tires[1],"TT replay tire names");
            const auto base=bike_spec(db,eq);
            const auto spec=race.rules.race_spec(base,race.field.bikes.size());
            if(plan.behavior && race.field.bikes.size()==1) {
                check(int(spec.b(5))==int(base.b(5))+10,"TT event ballast");
                auto online=race.rules;
                online.online=true;
                check(online.race_spec(base,1).b(5)==base.b(5),"TT preset leaked into an online ride");
            }
            race.field.bikes.emplace_back().equip(spec,require(volume,"car/open/"+model));
        };
        slot(plan.model);
        if(plan.split())slot(plan.second);
        else for(auto& id:plan.grid)slot(id);
        if(plan.split()) {
            plan.gear.form.lean=11;
            plan.gear.form.head_yaw=.38f;
            plan.gear.height=188;
            plan.gear.form.hang=.21f;
            plan.gear.form.vertical=.04f;
            plan.rider_gear[0]=tour::Gear{};
            plan.rider_gear[0]->form.lean=23;
            plan.rider_gear[0]->height=162;
            plan.rider_gear[0]->form.hang=.14f;
            plan.rider_gear[0]->form.type=2;
            if(!held)plan.gear.form=tt::riding::form(tt::riding::preset(3));
        }
        std::vector<tt::race::RiderSetup> riders{seated(volume,plan.model,plan.gear.height)};
        if(plan.split())riders.push_back(seated(volume,plan.second,plan.rider_gear[0]->height));
        else for(auto& id:plan.grid)riders.push_back(seated(volume,id));
        race.seats(std::move(riders),fall::recovery_clip(require(volume,"pit/getupTEST")));
        if(plan.split() && held) {
            battle_settings(race);
            standing_pose(race,volume);
        }
        if(plan.split()) {
            race.field.bikes[0].start.form=plan.gear.form;
            race.field.bikes[1].start.form=plan.rider_gear[0]->form;
            plan.control_mode(0,held?"NORMAL":"SEMIPRO");
            plan.control_mode(1,held?"SEMIPRO":"PRO");
            plan.controls(race.field.bikes[0].start,0);
            plan.controls(race.field.bikes[1].start,1);
        }
        race.begin();
        const bool europe=events.release.zone=="EU";
        if(test && !held)cone_rewind(race,europe);
        if(mode==Mode::Single && !plan.behavior)grid_state(race,europe);
        if(plan.split()) {
            const auto& a=race.field.bikes[0].state;
            const auto& b=race.field.bikes[1].state;
            check(a.bytes[0x69c]==held && !a.bytes[0x6b8] && !b.bytes[0x69c] &&
                  b.bytes[0x6b8]==!held && a.bytes[0x505]==17 && b.bytes[0x505]==(held?25:17),
                  "Independent two-player control modes");
        }
        if(held && plan.split()) {
            // SCUS-97502, Laguna Seca, two TMAX RacingModified bikes.
            // Immediately after 2F1878, before engines turn over.
            constexpr unsigned offsets[]{0,4,8,0x590,0x4c4,0x55c};
            constexpr unsigned wanted[][6]{
                {0xc3987476,0xc3236692,0xc1a738f9,0x406137c0,0x456b1894,0},
                {0xc39bf32a,0xc318e6fe,0xc1aa6011,0x40625c0a,0x456a51b3,0}};
            for(int i=0;i<2;++i)for(size_t k=0;k<std::size(offsets);++k) {
                const auto value=race.field.bikes[i].state.read().word(offsets[k]);
                check(value==wanted[i][k],"2P starting grid "+std::to_string(i)+" field "+
                    std::to_string(offsets[k])+" was "+std::to_string(value));
            }
        }
        for(size_t i=0;i<plan.places.size();++i)
            check(race.entries.at(i).place==plan.places[i]+1,"Physical qualifying grid");
        const unsigned expected_ms=!test?0:europe?(held?28283:28266):(held?28249:28232);
        if(held) {
            RideLog::Step gas;
            gas.ports[0].flags=7;
            gas.ports[0].kind=3;
            gas.ports[0].throttle=4096;
            const int duration=tt::race::start_hold_ticks(plan.split()?600:480);
            for(int i=0;i<duration;++i) {
                log.hold(race,gas,duration-i);
                const auto& s=race.field.bikes.front().state;
                check(race.held_ticks==unsigned(i+1) && !race.field.steps && !race.elapsed() &&
                    std::abs(s.get(0x55c))<(test?.0005f:.02f),"Standing-start hold");
                if(test && i==181)check(s.read().half(0x51a)==3153 && std::abs(s.get(0x650)-3045.32f)<.2f &&
                    std::abs(s.get(0x538)-.726296f)<.0001f,"N-1 launch against console");
            }
        }
        for(int t=0;t<2050 && !race.done;++t) {
            RideLog::Step step;
            auto& p=step.ports[0];
            p.flags=7;
            p.kind=3;
            p.throttle=t<1420?4096:0;
            p.brake=t<1420?0:4096;
            if(plan.split()) {
                auto& other=step.ports[1];
                other.flags=7;
                other.kind=3;
                other.steer=gt3r::s16((t/7)%150-75);
                other.throttle=2048;
                other.nitrous=t%8;
            }
            if(!test && t==950) {
                step.reset=plan.split()?2:1;
                race.reset(plan.split()?1:0);
            }
            log.record(race,step);
        }
        const auto end=race.capture();
        if(test)check(race.done && !race.entries[0].failed && log.has_lap() &&
                      log.first==0 && log.last==log.steps.size() && log.best==expected_ms,"N-1 finish and ghost, lap "+std::to_string(log.best)+
                      " ms, result "+std::to_string(race.result_time())+" ms");
        const auto data=log.file(events,test);
        if(test)check(data.mode=="GTMODE_LICENSE_B" && data.submode==1,"Test name in theater");
        const auto packed=data.encode();
        auto loaded=RideLog::read(events,RideLog::File::decode(packed));
        check(loaded.compatible(plan)==test,"Ghost selection");
        check(loaded.plan.class_grip && loaded.plan.event_setup,"Replay lost grip or entry rule");
        if(mode==Mode::Championship) {
            const auto& entry=events.event(plan.event).grid.front();
            const auto& label=entry.car;
            const auto stock=stock_bike(db,label),pool=entered_bike(db,entry);
            check(stock.part(sim::Equipment::FrontTire)!=pool.part(sim::Equipment::FrontTire),
                  "Expected distinct TMAX Cup tires");
            // 10C564 clears entry+113E for a scored opponent. The
            // Garage player and the preview keep their own sheet bytes.
            // The pool has a random paint marker. Playback takes
            // the resolved colors from the recording in entry order.
            auto rival=pool,preview=pool;
            check(pool.b(0x18)==0xff && !plan.paint && !plan.paints[0],"Expected TMAX paint draw");
            rival.set_b(0x18,plan.paints[0]);
            rival.set_b(0x166,0);
            preview.set_b(0x18,plan.paint);
            auto owned=stock;
            owned.set_b(0x166,0);
            check(loaded.plan.equipment(db,events,label,0).bytes==owned.bytes,"Incorrect Garage equipment");
            check(loaded.plan.equipment(db,events,label,1).bytes==rival.bytes,"Incorrect rival equipment");
            check(loaded.plan.equipment(db,events,label,0,true).bytes==preview.bytes,"Incorrect preview equipment");
            auto legacy=log;
            check(loaded.plan.rules(events).condition_mask==0xf,"Missing Garage condition on Start");
            legacy.plan.line_start=false;
            legacy.plan.event_setup=false;
            legacy.plan.garage_condition=false;
            const auto old=RideLog::read(events,legacy.file(events,false)).plan;
            check(loaded.plan.rules(events).line_start && !old.rules(events).line_start,
                  "Replay lost its grid placement method");
            check(old.rules(events).condition_mask==0xe,"Changed original player wear in an older replay");
            auto old_rival=stock;
            old_rival.set_b(0x166,0);
            check(!old.rules(events).event_setup && old.equipment(db,events,label,1).bytes==old_rival.bytes,
                  "Changed a recording made before event equipment");
        }
        check(loaded.plan.arcade==plan.arcade,"Replay lost Quick Tune");
        if(plan.quick_tune() || plan.split()) {
            for(size_t i=0;i<race.field.bikes.size();++i) {
                const auto& bike=i==0?plan.model:plan.split()?plan.second:plan.grid.at(i-1);
                auto label=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.model==bike;})->label;
                const auto spec=tour::prepared(db,label,{},loaded.plan.arcade,i==0);
                const auto p=bike_parameters(loaded.plan.rules(events).race_spec(spec,i),require(volume,"car/open/"+bike));
                const auto& actual=race.field.bikes[i].params;
                check(p.h(0x1094)==actual.h(0x1094) && p.f(0x48)==actual.f(0x48),"Replay changed weight");
            }
        }
        if(plan.split())check(plan.separate2==loaded.plan.separate2 &&
                              plan.auto_tuck2==loaded.plan.auto_tuck2,"Replay lost P2 controls");
        check(loaded.plan.steering_type==plan.steering_type &&
              loaded.plan.rules(events).steering_type==plan.steering_type,"Replay lost steering preset");
        check(loaded.plan.active_steering==plan.active_steering &&
              loaded.plan.rules(events).active_steering==plan.active_steering,"Replay lost active steering");
        check(loaded.plan.strict_judgment==held && loaded.plan.rules(events).strict_judgment==held,
              "Replay lost strict judgment");
        if(mode==Mode::TimeTrial) {
            auto legacy=log;
            legacy.plan.arcade={};
            const auto old=RideLog::read(events,legacy.file(events,false)).plan;
            check(old.arcade==tour::ArcadeTune{},"Legacy recording must retain stock tires");
        }
        if(mode==Mode::TimeTrial) {
            const auto saved=loaded.plan.rules(events);
            check(saved.pace_mode==0xff && saved.driver.bytes[4]==100 && saved.grip(0)==20,
                  "Lost Time Trial template");
            auto legacy=log;
            legacy.plan.row_limits=false;
            const auto old=RideLog::read(events,legacy.file(events,false)).plan.rules(events);
            check(old.pace_mode<0 && !old.driver.bytes[4] && old.grip(0)==20,"Changed a legacy time trial");
        }
        if(mode==Mode::Single) {
            auto legacy=log;
            legacy.plan.class_grip=false;
            const auto old=RideLog::read(events,legacy.file(events,false)).plan;
            check(!old.class_grip && old.rules(events).grip(0)==0,"Legacy grip behavior");
            check(race.field.bikes[0].state.bytes[0x487]==0,"Completed handover");
        }
        if(mode==Mode::Championship || mode==Mode::Single) {
            const auto saved=loaded.plan.rules(events);
            check(saved.limits.pair_threshold==40 && saved.limits.wall_threshold==20 &&
                  saved.limits.seconds==10 && race.field.penalties.seconds==10,"Timed race limits");
            check(saved.wear.bytes[0x68] && saved.wear.get(8)==40000 && saved.wear.get(0x18)==80000,
                  "Arcade and Tourist Trophy fast wear");
            auto legacy=log;
            legacy.plan.arcade_penalty=-1;
            legacy.plan.row_limits=false;
            const auto old=RideLog::read(events,legacy.file(events,false)).plan;
            check(old.rules(events).limits.seconds==0,"Legacy replay limits");
        }
        check(loaded.plan.standing==plan.standing && loaded.plan.places==plan.places,"Replay grid");
        check(bool(loaded.plan.behavior)==bool(plan.behavior),"Unexpected TT preset");
        if(plan.behavior) {
            const auto saved=loaded.plan.rules(events);
            check(loaded.plan.entries()==6 && loaded.plan.places==plan.places && saved.laps==0 &&
                  saved.limit_minutes==15 && saved.pace_mode==0xff && saved.show_wear(),"Recorded TT event grid, clock and wear");
            check(saved.behavior && saved.behavior->driver(1,0)=="Morgan" &&
                  saved.behavior->profile(1,120,0)==gt3r::rules::Driving{95,105,25,60,120} &&
                  saved.behavior->profile(0,120,0)==gt3r::rules::Driving{} &&
                  saved.behavior->cars[1].penalty_s==5,"Recorded TT event settings");
            race.rules.behavior=saved.behavior;
        }
        check(loaded.plan.plates==plan.plates,"Motorcycle numbers");
        check(loaded.plan.event_rules==plan.event_rules && loaded.plan.handicap==plan.handicap &&
              loaded.plan.tire_damage==plan.tire_damage && loaded.plan.boost==plan.boost,"Recorded race settings");
        if(plan.split() && held) {
            auto custom=log;
            custom.plan.handicap=-90;
            custom.plan.boost=2;
            custom.plan.tire_damage=1;
            const auto saved=RideLog::read(events,custom.file(events,false)).plan;
            check(saved.handicap==-90 && saved.boost==2 && saved.tire_damage==1,"Custom 2P rules");
            custom.plan.event_rules=false;
            const auto old=RideLog::read(events,custom.file(events,false)).plan;
            check(!old.event_rules && old.rules(events).pace_mode<0,"Fixed-rate legacy playback");
        }
        check(loaded.plan.gear.form==plan.gear.form,"Replay riding form");
        if(plan.split()) {
            check(loaded.plan.gear.height==plan.gear.height && loaded.plan.rider_gear[0] &&
                  loaded.plan.rider_gear[0]->height==plan.rider_gear[0]->height && loaded.plan.rider_gear[0]->form==plan.rider_gear[0]->form,
                  "Second player riding form");
            race.field.bikes[0].start.form=loaded.plan.gear.form;
            race.field.bikes[1].start.form=loaded.plan.rider_gear[0]->form;
        }
        check(loaded.file(events,test).encode()==packed,"Round trip changed port data");
        check(loaded.steps.size()==end.steps && loaded.countdown.size()==end.held_ticks,"RLE stream");
        auto same=[&] {
            check(race.field.steps==end.steps && race.field.seed==end.seed &&
                race.clock.elapsed==end.clock.elapsed && race.result_time()==expected_ms && race.held_ticks==end.held_ticks,"Replay timer");
            for(size_t j=0;j<end.bikes.size();++j) {
                const auto& now=race.field.bikes[j];
                const auto& expected=end.bikes[j];
                auto pose_words=[](const RiderState& rider) {
                    std::vector<u32> words{rider.seed};
                    for(auto& b:rider.skeleton().bone)
                        for(auto v:{b.pos.x,b.pos.y,b.pos.z,b.q.x,b.q.y,b.q.z,b.q.w})words.push_back(v.bits);
                    return words;
                };
                check(pose_words(race.pose(j))==pose_words(end.riders.at(j)),"Playback rider pose");
                check(now.state.bytes==expected.state.bytes && now.driver.bytes==expected.driver.bytes &&
                      now.feedback.bytes==expected.feedback.bytes && race.entries[j].place==end.entries[j].place,
                      "Playback diverged for slot "+std::to_string(j));
            }
        };
        race.begin();
        while(race.field.steps<880)check(loaded.play(race),"Early EOF");
        auto half=race.capture();
        while(loaded.play(race)){}
        same();
        check(race.restore(half),"Rewind");
        while(loaded.play(race)){}
        same();
        auto invalid=[&](RideLog::File bad) {
            try{(void)RideLog::read(events,bad);}catch(const FormatError&){return;}
            throw FormatError("Accepted broken replay");
        };
        if(mode==Mode::TimeTrial) {
            // No regional lesson or championship ID to distinguish this ride.
            const auto region=events.release.region;
            events.release.region=region=="us"?"jp":"us";
            invalid(data);
            events.release.region=region;
        }
        if(mode==Mode::Single) {
            // Instant replay starts with the prior bests, including
            // the winning rival's sectors, but a fresh current-lap table.
            auto film=loaded;
            film.lap_records.resize(race.entries.size()+1);
            auto& win=film.lap_records[0];
            win.elapsed[0]=10537;
            win.elapsed[1]=35067;
            win.total=68799;
            film.lap_records[2]=win;
            film.lap_records[1].elapsed[0]=22186;
            film.lap_records[1].total=99498;
            const auto file=film.file(events,false);
            const auto restored=RideLog::decode(events,file.encode());
            check(restored.lap_records.empty() && loaded.file(events,false).encode()==file.encode(),
                  "Instant replay bests escaped to Theater");
            race.rules.playback=true;
            restored.begin_playback(race);
            check(race.fastest.total==timing::no_time,"A saved replay inherited a timing record");
            while(restored.play(race)){}
            const auto baseline=race.capture();
            for(int repeat=0;repeat<2;++repeat) {
                film.begin_playback(race);
                check(race.fastest.total==68799 && race.fastest.elapsed[1]==35067 &&
                      race.entries[1].best_lap.elapsed==win.elapsed &&
                      race.entries[0].best_lap.total==99498 &&
                      race.entries[0].current_lap.total==timing::no_time &&
                      race.entries[0].current_lap.elapsed[0]==timing::no_time &&
                      !race.field.steps && !race.clock.elapsed,"Wrong playback clock");
                while(film.play(race)){}
                check(race.fastest.total==68799 && race.entries[0].best_lap.total==99498 &&
                      race.clock.elapsed==baseline.clock.elapsed && race.field.seed==baseline.seed,
                      "Previous bests changed in a replay");
                for(size_t j=0;j<baseline.bikes.size();++j)
                    check(race.field.bikes[j].state.bytes==baseline.bikes[j].state.bytes,
                          "Previous bests influenced the simulation");
            }
            restored.begin_playback(race);
            check(race.fastest.total==timing::no_time && race.entries[0].best_lap.total==timing::no_time,
                  "Theater retained previous laps after instant replay");
            race.rules.playback=false;
        }
        if(mode==Mode::Championship) {
            auto dup=log;
            dup.plan.places[0]=dup.plan.places[1];
            invalid(dup.file(events,false));
        }
        if(mode==Mode::TimeTrial || plan.split()) {
            auto bad=log;
            bad.plan.arcade={2,9,4};
            invalid(bad.file(events,false));
            bad.plan.arcade={1,1,0,0,-100};
            invalid(bad.file(events,false));
        }
        auto broken=data;
        broken.other.back().second.front()=0;
        invalid(broken);
        broken=data;
        broken.other.back().second.pop_back();
        invalid(broken);
        broken=data;
        broken.cars[0].paint=0xffffffff;
        invalid(broken);
        broken=data;
        broken.course="../invalid";
        invalid(broken);
        if(plan.behavior) {
            gt4r::race::ResultBoard board;
            board.begin(race.entries.size(),0,{"lap","laps","riding"});
            for(size_t i=0;i<race.entries.size();++i)race.rank.order[i]=int(i);
            auto& a=race.entries[0];
            auto& b=race.entries[1];
            a.finished=true;
            a.laps=2;
            a.time=65000;
            tt::race::update_results(board,race);
            check(board.rows()[0].car==0 && board.rows()[0].fixed,"First finisher");
            b.finished=true;
            b.laps=2;
            b.time=62000;
            std::swap(race.rank.order[0],race.rank.order[1]);
            tt::race::update_results(board,race);
            check(board.rows()[0].car==1 && board.rows()[0].time==gt4r::race::result_time(62000,false) &&
                  board.rows()[1].car==0 && board.rows()[1].time==gt4r::race::result_time(3000,true) &&
                  board.rows()[2].time=="riding" && board.player_row()==1,"Updated TT classification and gaps");
        }
        std::cout<<plan.mode_name()<<" "<<end.steps<<" steps, "<<packed.size()<<" bytes, "
                 <<expected_ms<<" ms, playback and rewind exact\n";
    }
}
// Stage the fall request between ticks. The session owns every subsequent
// pose, including the rejoin and the first spring step on the reset bike.
void rider_recovery(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    const auto rest=RiderDimensions(175).skeleton();
    const auto clip=fall::recovery_clip(require(volume,"pit/getupTEST"));
    Circuit c(volume,"tt_tsukuba");
    for(int count:{1,4}) {
        Session g(c.runway,c.section,c.ad,Rules{});
        std::vector<tt::race::RiderSetup> mounts;
        for(int i=0;i<count;++i) {
            const auto& bike=bikes.at(i);
            equip(g,volume,db,bike);
            mounts.push_back({BikeRig::from_car(require(volume,"car/open/"+bike.model)),rest,175});
        }
        g.seats(std::move(mounts),clip);
        g.begin();
        const auto pose=[&] {
            for(const auto& bone:g.pose(0).skeleton().bone) {
                const auto& q=bone.q;
                for(auto v:{bone.pos.x,bone.pos.y,bone.pos.z,q.x,q.y,q.z,q.w})
                    check(std::abs(v.host())<100000,"Unstable world joint");
                const auto norm=(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w).host();
                check(norm>.97f && norm<1.03f,"Invalid world orientation");
            }
        };
        check(g.pose(0).placed && g.pose(0).seed==RiderState::draw(0x6d6),"Placement consumed first tick");
        const auto tick=[&] {
            g.tick({});
            pose();
            check(!g.pose(0).placed,"Missed first tick after placement");
        };
        for(int k=0;k<20;++k)tick();
        auto& s=g.field.bikes.front().state;
        s.byte(0x69d,s.bytes[0x69d]|4);
        s.half(0x69e,72);
        g.entries.front().crashed=true;
        for(int k=0;k<12;++k)tick();
        check(g.pose(0).detached.active && g.pose(0).detached.doll.substeps==(count==1?3:2),
              "Session did not take the detached path");
        const auto point=g.capture();
        auto finish=[&] {
            std::vector<u32> words;
            for(int k=13;k<72;++k) {
                tick();
                const auto& rider=g.pose(0);
                check(rider.detached.active,"Early rider remount");
                words.push_back(rider.seed);
                words.push_back(rider.detached.rising.time.bits);
                for(const auto& bone:rider.skeleton().bone) {
                    const auto& q=bone.q;
                    for(auto v:{bone.pos.x,bone.pos.y,bone.pos.z,q.x,q.y,q.z,q.w})words.push_back(v.bits);
                }
            }
            tick();
            check(!g.pose(0).detached.active && g.entries.front().relocated,"Rider missed rejoin");
            check(g.field.bikes.front().state.read().half(0x69e)==(count==1?0:-180),
                  "Rider changed contact exclusion");
            words.push_back(g.pose(0).seed);
            return words;
        };
        const auto expected=finish();
        check(g.restore(point),"Seek to detached tick");
        check(finish()==expected,"Replay pose diverged after a mid-fall checkpoint");
        g.reset(0);
        check(g.pose(0).placed && g.pose(0).detached.doll.clock.style==0,"Manual rejoin missed placement");
    }
    std::cout<<"One and four bikes, seated launch, 72 ticks, rejoin and pose rewind passed\n";
}
void recovery(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    rider_recovery(volume,db,bikes);
    Circuit c(volume,"tt_tsukuba");
    Rules rules;
    check(rules.rejoin_exclusion(),"Race contact exclusion");
    rules.trial=true;
    check(!rules.rejoin_exclusion(),"Free Run rejoin");
    rules.practice=true;
    check(rules.rejoin_exclusion(),"Practice rejoin");
    rules={};
    rules.disqualify=true;
    check(!rules.rejoin_exclusion(),"License rejoin");
    rules.challenge=true;
    check(rules.rejoin_exclusion(),"Challenge contact exclusion");
    rules={};
    Session g(c.runway,c.section,c.ad,rules);
    for(int i=0;i<2;++i)equip(g,volume,db,bikes.at(i));
    g.begin();
    auto& b=g.field.bikes[0];
    auto& s=b.state;
    s.byte(0x69d,0x24);
    s.half(0x69e,1);
    s.half(0x62a,87);
    s.half(0x6a0,64);
    auto& entry=g.entries.front();
    entry.crashed=true;
    const auto other=g.field.bikes[1].state.bytes;
    const auto driver=b.driver.bytes;
    s.put(0x4f0,12.f);
    for(unsigned i=0;i<2;++i) {
        const auto at=motion::wheel_offset(i);
        s.put(at+0x50,.67f);
        s.put(at+0xa4,.82f);
        s.put(at+0xac,.95f);
    }
    const auto before=g.capture();
    g.reset(0);
    check(entry.manual_reset && entry.relocated && entry.resets==1 && !entry.crashed,"Manual rejoin status");
    check(b.driver.bytes==driver && g.field.bikes[1].state.bytes==other,"Rejoin modified driver or opponent");
    check(s.read().half(0x69e)==-180 && s.read().half(0x6a0)==64 && s.read().half(0x62a)==87,
          "Rejoin timer or penalty");
    check(s.get(0x4f0)==12.f && s.bytes[0x69d]==0,"Rejoin fuel or fall flags");
    for(unsigned i=0;i<2;++i) {
        const auto at=motion::wheel_offset(i);
        check(s.get(at+0x50)==.67f && s.get(at+0xa4)==.82f && s.get(at+0xac)==.95f,"Rejoin renewed the tires");
    }
    check(b.hull.read().word(0x54)==0 && g.field.bodies[0].cx==s(0),"Rejoin collision export");
    check(g.restore(before),"Restore before timed recovery");
    g.tick({});
    const auto& restored=g.entries.front();
    const auto& machine=g.field.bikes.front();
    check(restored.relocated && restored.resets==1 && !restored.manual_reset && !restored.crashed &&
          machine.state.read().half(0x69e)==-180,"Expiration must relocate once");
    g.tick({});
    check(g.entries.front().resets==1 && !g.entries.front().relocated &&
          g.field.bikes.front().state.read().half(0x69e)==-179,"Collision exclusion countdown");
    check(g.restore(before),"Restore before frozen recovery");
    g.field.bikes.front().state.half(0x69e,0x7fff);
    g.tick({});
    check(g.entries.front().resets==0 && g.field.bikes.front().state.read().half(0x69e)==0x7fff,
          "Frozen fall timer must not trigger timed recovery");
    std::cout<<"Manual, timed, frozen and two-bike recovery passed\n";
}
// Generate ordinary player inputs without importing a recorded RAM
// state. Ask the line planner on a copy. Only the stick and two pedal
// pressures can affect the live rider, through GT4R's Modern bindings.
void tz250_ride(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes,
                bool attack,const char* output) {
    tt::tour::Events book(db,tt::volume_reader(volume));
    const auto& event=book.event("ttc01_yamaha_tz250_03");
    Circuit track(volume,event.data.course);
    const auto rules=Rules::from_event(event);
    auto objects=track.gadgets(rules.section);
    Session game(track.runway,track.section,track.ad,rules);
    game.obstacles(objects);
    std::vector<tt::race::RiderSetup> seats;
    for(const auto& entry:event.grid) {
        auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.label==entry.car;});
        check(it!=bikes.end(),"Missing TZ250");
        equip(game,volume,db,*it);
        seats.push_back(seated(volume,it->model));
    }
    game.seats(std::move(seats),fall::recovery_clip(require(volume,"pit/getupTEST")));
    game.begin();
    Bytes inputs;
    // Test input only. Pick the approach and exit of each corner
    // independently on both laps. These choices affect the copy's
    // requests for speed, line and stick, never a bike in the race.
    struct Corner {float current,future,gas,stick,offset,early;};
    constexpr Corner line[]={
        {.88f,1.35f,2.21f,1.41f,-.02f,18}, {.93f,1.46f,1.43f,1.56f,.36f,30},
        {.90f,1.48f,2.19f,1.85f,-1.49f,3}, {.85f,1.45f,2.16f,1.88f,-1.53f,9},
        {.89f,1.40f,2.22f,1.87f,.63f,75},
        {.89f,1.41f,1.89f,1.78f,-.24f,27}, {.90f,1.52f,1.92f,1.86f,.13f,32},
        {.93f,1.23f,2.39f,1.60f,1.19f,14}, {.87f,1.41f,2.17f,1.69f,.04f,10},
        {.85f,1.31f,1.66f,1.34f,.52f,28}
    };
    constexpr int end[]={450,779,1070,1480,2095},exit[]={307,709,962,1258,1996};
    int section=0;
    const auto& world=game.field;
    const auto& e=game.entries[0];
    for(int t=0;!game.done && t<10000;++t) {
        auto rider=world.bikes[0];
        if(e.on_clock && section<9 && (e.laps>section/5 ||
           (e.laps==section/5 && e.station>=end[section%5])))++section;
        const auto& target=line[section];
        if(attack) {
            auto& s=rider.state;
            s.put(0,s.get(0)+target.offset*std::cos(s.get(0x590)));
            s.put(4,s.get(4)+target.offset*std::sin(s.get(0x590)));
            rider.driver.put(0x24,rider.driver.get(0x24)*target.current);
            rider.driver.put(0x28,rider.driver.get(0x28)*target.future);
            rider.driver.byte(0x51,255);
        }
        rider.state.byte(0x486,2);
        rider.state.byte(0x487,0);
        rider.plan({world.lines,world.ground,t*50/3,false,false,{},{}},3);
        float stick=-rider.state.get(0x6a4),gas=rider.driver.get(0x34),brake=rider.driver.get(0x38);
        if(attack) {
            stick=std::clamp(stick*target.stick,-1.f,1.f);
            gas*=target.gas;
            const auto at=exit[section%5];
            if(e.station>at-target.early && e.station<at+70) {
                gas=1;
                brake=0;
            }
        }
        gt3r::PadState pad{};
        pad.set_axis(gt3r::PadAxis::LX,stick);
        auto press=[&](gt3r::PadButton key,float pressure) {
            const auto i=unsigned(key);
            pad.pressure[i]=u8(std::clamp(int(pressure*255+.5f),0,255));
            if(pad.pressure[i])pad.buttons|=1u<<i;
        };
        press(gt3r::PadButton::Cross,gas);
        press(gt3r::PadButton::Square,brake);
        auto frame=gt4r::input::modern_input(pad,pad).frame;
        std::array<u8,32> bytes{};
        frame.to_bytes(bytes.data());
        inputs.insert(inputs.end(),bytes.begin(),bytes.begin()+16);
        game.tick(std::span(&frame,1));
    }
    check(game.done && game.entries.size()==3 && e.laps==2 && !e.failed,"TZ250 two-lap finish");
    if(attack) {
        check(e.place==1 && e.test_code==2 && e.lead_ticks==453 && world.steps==7412 &&
              game.result_time()==121689 && game.judge_time()==121689,"TZ250 win at the line");
    } else {
        const bool europe=tt::release_for_database(db).zone=="EU";
        check(e.place==3 && game.entries[1].finished && game.entries[2].finished && e.test_code==0 &&
              game.result_time()==(europe?134247:133256) && game.judge_time()==359999999 &&
              world.steps==(europe?8166:8107),"TZ250 two-lap classification");
    }
    if(output)check(gt3r::write_host_file(output,inputs),"Writing TZ250 pad frames");
}

// Fixed input from our TMAX test driver. Each letter holds a DualShock
// position for three ticks. The columns mean left, centered and right.
// QWE holds Cross, ASD coasts and ZXC holds Square. No path or state
// feedback during the test, including through the side contact.
void tmax_challenge(const gt3r::Volume& volume,db::SpecDb& db,const char* output) {
    static constexpr std::string_view ride=
        "AAAAAAAAAAAAAAAAAAAAAAAQQQQQQQWEWWEWWEEWWWWWWWWWWQWEEEWWWWWWWWWWWWWQQQSSSSSDSWWW"
        "WWWQQWWWEEEDDDDCXXXXCXSDDSXCCXSDCXCCXCCXDCSDCCXCCCCXCCCCCSDDDDDSDDDDDDDDDDDDDDDD"
        "DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDEEEEEEEEEEEEEEEEEEEEEEEEEEWAASSAWQWWQWWW"
        "EEEEEEEEEEEEEEWEWWQQQQQQQQQQQQQQQWWEEEEEEEEWEWWWWWQQQQQWQWQQWWWWWWWWWQWQWWQQWQQW"
        "WQQWWQQWWWWQWWQWWWWWWWWWWWWWWWWWWEEEEEWWWEWWEEWWWEEWDDDSCCXXXXXSSSDSXXXSSAXXCXXS"
        "XZSSSZZZXZZZASAAAAAZZAAAAASAAAAAQWQQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAASWWWWWWWWWWWWWWWQQQQQQWWQQWQWQWQWWQWWQWWWWWWWWWWWWWWWWWWWWWWWWEEEEWWEWWEWE"
        "WWEWWEWWEWWEWWEEWWEEWEEWEEEWEEEWEEDDDSCCCCCDDSDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDEEE"
        "EEEEEEEEEEEEEEEEEEEEEEWSDSSASAASAAAAASAAAAZXAAAAAASAASASWQQWQQWQQWQQQQWQQQQWQQQQ"
        "QWQQWQQWQWQWQQWWQQWWQWWQWWQWWWQWWWWQWWWWWWWQWWWWWQWWWWWQWWWWQWWWQWWQWWQWSASSASSA"
        "WSSSSSASSAWWQQWWQWQWQWQWQWQWQWQWQWQWQWWQWWSSSXXXXXCXXXSCCXSDCCCXCDCDCXCCDDDDCCXC"
        "DDDDSDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDSDDSEWEWWESSSWEWWWWWEWWEWEEEEWEE"
        "EEWEEEEWEEEWEEWEWEWEWWEEWWWEWWWWWWWWWWQWEEWWWWWWWWWWWWWWWWWWWQQQWWWWWWWWWWWWWWWQ"
        "QWWWWWWWWWWWWWWWWWWWSWWWWWWWWWWWQQWWWWWWWWWSWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"
        "WWWWWWWQQWWWWWWWWWWWWWWWWWWWWWWWWWWWWWQQWWWWWWWWWWWWWEWWWWWWWWWWWWWWWWWWWWWWWWWW"
        "WWWWWEEEEEWWWEWWEWEWEEWDDDSDDDXCCCSDDDXCCDDSCCCDDSDDDCDSDDDSDDDDDDDDDDDSDDDDDDDD"
        "DDDDDDDDDDEEEEEDDDDDDDDEEEEEEDDDDDDDEEEEEEDDDDDDDDEEEEEEEEEEEEEEEEEEEWEEEEEWEEEW"
        "EEWEWEEWEWEEWEEEWEEWEEWEWEEWWEEWWEWWEWWEWWWEWWWWEWWWWWWWWWWWWWWWWWWWWQQQQQWWWWWW"
        "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWEEEEEDSSCCXCCCCCDDDDSDCCCCXCDSDCXC"
        "XDCXCCCXDCCXCCCCSDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDE"
        "EEEEEEEEEEEEEEWWWEWWEWEEWWWWEWWWWWWWWQWWWQQWWWEEEWWEEEEEEEEEWEWWSQQQQQQQQQQQWQWW"
        "WWWWEWEWWWWWQQWQQQQWQQWQWQQQWWQQWWWQWWQWWWQWWWQWWWWWWWWWWWWWWWEEEEWWEWWWEWWEWWEE"
        "WWEESDDCXCXXXSSDSXXXDSSX";
    static_assert(ride.size()*3==5352);
    tt::tour::Events book(db,tt::volume_reader(volume));
    const auto& event=book.event("ttc01_yamaha_tmax_rm_05");
    Circuit track(volume,event.data.course);
    const auto rules=Rules::from_event(event);
    Session game(track.runway,track.section,track.ad,rules);
    const auto scenery=track.gadgets(rules.section);
    game.obstacles(scenery);
    for(const auto& entry:event.grid) {
        const auto model=book.bikes.at(entry.car).model;
        game.field.bikes.emplace_back().equip(rules.race_spec(bike_spec(db,entered_bike(db,entry))),
                                               require(volume,"car/open/"+model));
    }
    game.begin();
    Bytes inputs;
    for(char key:ride) {
        const auto pos=std::string_view("QWEASDZXC").find(key);
        check(pos<9,"Bad TMAX control");
        tt::input::PadSample sample;
        sample.axes[2]=pos%3==0?0:pos%3==2?255:128;
        if(pos<3)sample.buttons=0x4000,sample.axes[10]=255;
        if(pos>=6)sample.buttons=0x8000,sample.axes[11]=255;
        auto pad=tt::input::read_pad(tt::input::calibrate(sample),{},0).frame;
        pad.count=6; // conductor mail for a player
        std::array<u8,32> bytes{};
        pad.to_bytes(bytes.data());
        for(int i=0;i<3;++i) {
            inputs.insert(inputs.end(),bytes.begin(),bytes.begin()+16);
            game.tick(std::span(&pad,1));
        }
    }
    if(output)check(gt3r::write_host_file(output,inputs),"Writing TMAX Challenge controls");
    const auto& e=game.entries.front();
    if(book.release.zone=="EU") {
        // On the PAL bike this fixed US pad sequence falls on the first lap.
        check(game.done && e.failed && e.falls==1 && game.result_step==613 && game.result_time()==10200 &&
              game.judge_time()==359999999 && !e.lead_ticks && e.test_code==-1,"TMAX fall result");
    } else check(game.done && !e.failed && game.result_step==5352 && game.result_time()==87943 &&
                 game.judge_time()==87943 && e.lead_ticks==600 && e.test_code==2,"TMAX pursuit result");
}

// A test rider for Challenge, Duel, Battle and a TMAX championship. Take a
// circuit reference from the second lap of an independent CPU run, then
// drive a fresh field solely through ordinary controls. These driver
// choices never enter the game or the original judge.
void guided_ride(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes,
                 const string& name,const char* output) {
    const bool line_finish=name=="pursuit_line",battle=name=="battle",duel=name=="duel",trial=name=="trial";
    const bool qualifying=name.ends_with("_qualify");
    const bool modified=name=="supersport";
    const bool classic=name.starts_with("classic") || modified;
    const bool street=name=="street";
    const bool cup=classic || name.starts_with("tmax") || street;
    const bool race_guide=battle || duel || trial || cup;
    using namespace tt::game;
    tour::Events events(db,tt::volume_reader(volume));
    RidePlan plan;
    std::vector<string> models(2);
    if(cup) {
        plan.mode=Mode::Championship;
        plan.championship=!street;
        if(modified)plan.tune=tt::test::supersport();
        plan.event=street?"tt_street_1_0001":modified?"tt_ss_600_0501":classic?"tt_classic_0302":
            events.cup("tt_tmax").rounds.at(qualifying?0:name.back()-'1');
        const auto& event=events.event(plan.event);
        plan.laps=event.data.laps;
        plan.track=event.data.course;
        if(street) {
            // The original Grand Valley East career preview. Use only
            // menu choices and generate fresh controls from a native lap.
            models={events.bikes.at("honda_forza_z_05").model,events.bikes.at("yamaha_tzr250spr_95").model};
            plan.model=models.front();
            plan.places={1,0};
            plan.paint=4;
            plan.plates[1]=42;
        } else if(classic) {
            sim::ai::RaceRandom random(0x12345678,true);
            const auto grid=tt::race::draw_grid(db,event,{event.grid.at(0).car,0,4},event.data.grid-1,random);
            models.clear();
            for(const auto& entry:grid)models.push_back(events.bikes.at(entry.car).model);
            plan.model=models.front();
        } else {
            plan.model=events.bikes.at("yamaha_tmax_rm_05").model;
            models.assign(event.data.grid,plan.model);
        }
        plan.grid.assign(models.begin()+1,models.end());
        if(qualifying) {
            plan.mode=Mode::Practice;
            plan.championship=false;
            plan.qualifying_pool=plan.event;
            plan.event.clear();
        }
    } else if(battle) {
        plan.mode=Mode::Battle;
        plan.laps=1;
        plan.boost=1;
        plan.standing=true;
        plan.track="tt_laguna";
        models.assign(2,"ttya0024");
    } else if(trial) {
        plan.mode=Mode::TimeTrial;
        plan.track="tt_laguna";
        plan.model=events.bikes.at("yamaha_tz125_03").model;
        models.assign(1,plan.model);
    } else if(duel) {
        plan.mode=Mode::Duel;
        plan.laps=1;
        plan.track="tt_laguna";
        plan.model=models[0]=events.bikes.at("honda_ftr223_tri_05").model;
        plan.grid={models[1]=events.bikes.at("yamaha_tw225e_05").model};
        plan.arcade_penalty=1;
        plan.tire_damage=2;
    } else {
        const auto& event=events.event("ttc01_honda_ftr223_tri_05");
        plan.event=event.data.label;
        plan.track=event.data.course;
        plan.mode=Mode::Challenge;
        for(int i=0;i<2;++i)models[i]=events.bikes.at(event.grid.at(i).car).model;
    }
    const auto rules=plan.rules(events);
    Circuit course(volume,plan.track);
    auto objects=course.gadgets(rules.section);
    auto guide=rules;
    // The European FTR can win before recording its second lap. Finish
    // the reference lap independently. The actual attempt uses rules above.
    const bool european_ftr=!race_guide && events.release.zone=="EU";
    if(european_ftr)guide.hold_steps=0;
    if(race_guide && !trial)guide.laps=3;
    Session sample(course.runway,course.section,course.ad,guide);
    Session game(course.runway,course.section,course.ad,rules);
    if(trial)check(game.field.ghost_slot,"Free Run ghost needed before the first begin");
    for(auto* run:{&game,&sample}) {
        run->obstacles(objects);
        std::vector<tt::race::RiderSetup> mounts;
        for(int i=0;i<int(models.size());++i) {
            auto it=std::find_if(bikes.begin(),bikes.end(),[&](auto& b){return b.model==models[i];});
            check(it!=bikes.end(),"Missing guide entry");
            const auto eq=plan.equipment(db,events,it->label,i);
            run->field.bikes.emplace_back().equip(run->rules.race_spec(bike_spec(db,eq)),require(volume,"car/open/"+it->model));
            if(battle || ((duel || cup || trial) && !i))plan.controls(run->field.bikes.back().start,i);
            if(run==&game || trial)mounts.push_back(seated(volume,it->model));
        }
        if(!mounts.empty())run->seats(std::move(mounts),fall::recovery_clip(require(volume,"pit/getupTEST")));
        run->begin(run==&sample);
        if(battle)for(int t=tt::race::start_hold_ticks(600);t>0;--t)run->hold({},t);
    }
    struct Point {float station,x,y,speed;};
    std::vector<Point> lap;
    const int guide_slot=race_guide || european_ftr?0:1;
    const auto& guide_entry=sample.entries[guide_slot];
    while(!sample.done && guide_entry.laps<2 && sample.field.steps<26000) {
        if(guide_entry.laps==1) {
            const auto& s=sample.field.bikes[guide_slot].state;
            lap.push_back({s.get(0x4c4),s.get(0),s.get(4),s.get(0x55c)});
        }
        sample.tick({});
    }
    check(lap.size()>100 && guide_entry.laps==2,"Reference rider did not complete a lap");
    std::sort(lap.begin(),lap.end(),[](const auto& a,const auto& b){return a.station<b.station;});
    if(output && string(output)=="--line") {
        // A path for the independent ttsession controller. The session
        // always computes its own physical state from the disc and pad.
        for(const auto& p:lap)
            std::cout<<p.station<<" "<<p.x<<" "<<p.y<<" "<<p.speed<<"\n";
        return;
    }
    const float length=game.field.length;
    auto ahead=[&](float station) -> const Point& {
        const float s=std::fmod(station+length,length);
        auto it=std::lower_bound(lap.begin(),lap.end(),s,[](const auto& p,float v){return p.station<v;});
        return it==lap.end()?lap.front():*it;
    };
    float error=0;
    int turn=0,pedal=0;
    Bytes inputs;
    string keys;
    int last=0;
    const auto& s=game.field.bikes[0].state;
    tt::input::DigitalSteering keyboard;
    const auto look=race_guide?1.f:line_finish?.86f:.97f;
    const auto margin=race_guide?17:line_finish?23:19;
    RideLog log;
    log.plan=plan;
    for(int t=0;!game.entries.front().finished && t<(cup?40000:12500);++t) {
        const float v=s.get(0x55c),station=s.get(0x4c4),h=s.get(0x590);
        const auto& target=ahead(station+std::max(8.f,look*v+2));
        const float x=target.x-s.get(0),y=target.y-s.get(4);
        const float lateral=x*std::cos(h)+y*std::sin(h);
        const float lean=std::clamp(std::atan(2*lateral*v*v/(std::max(1.f,x*x+y*y)*9.81f)),-1.f,1.f);
        if(t%3==0) {
            // Three stick positions and three pedal states. Brake for
            // the tight first turn and aim past the slower rider.
            const auto demand=lean-.09f*error;
            const int axis=demand>.16f?1:demand<-.16f?-1:0;
            float cap=80;
            for(int k=0;k<125;k+=2) {
                const auto& p=ahead(station+k+margin);
                const float u=p.speed*(trial?.82f:duel?.96f:cup?.92f:battle?.93f:
                    european_ftr?(line_finish?(t<7000?.946f:1.055f):1.02f):
                    line_finish?(p.station<230?1.03f:1.06f):(p.station<230?1.01f:1.07f));
                cap=std::min(cap,std::sqrt(u*u+(battle || line_finish?12.f:13.2f)*k));
            }
            const int gas=v<cap-.4f?1:v>cap+1?-1:0;
            if(axis!=turn || gas!=pedal) {
                using std::to_string;
                if(t>last)keys+="wait"+to_string(t-last)+",";
                keys+="steer="+to_string(axis)+",gas="+to_string(gas>0)+",brake="+to_string(gas<0)+",";
                last=t;
                turn=axis;
                pedal=gas;
            }
        }
        error=std::clamp(error*.982f-lean-s.get(0x6a4),-18.f,18.f);
        gt3r::PadState pad{};
        pad.set_axis(gt3r::PadAxis::LX,float(turn));
        if(pedal) {
            const auto button=unsigned(pedal>0?gt3r::PadButton::Cross:gt3r::PadButton::Square);
            pad.buttons|=1u<<button;
            pad.pressure[button]=255;
        }
        auto frame=line_finish?tt::input::read_pad(gt4r::input::pad_port(pad,pad),{},0).frame:
                               gt4r::input::modern_input(pad,pad).frame;
        if(!line_finish)keyboard.apply(frame);
        std::array<u8,32> raw{};
        frame.to_bytes(raw.data());
        inputs.insert(inputs.end(),raw.begin(),raw.begin()+16);
        if(duel || trial || qualifying || modified)log.record(game,{{frame}});
        else game.tick(std::span(&frame,1));
        if(trial && log.has_lap() && log.last+1000==game.field.steps)break;
        if(qualifying && game.entries[0].best && game.entries[0].laps>=2)break;
    }
    const auto& e=game.entries[0];
    if(qualifying) {
        check(!game.done && e.best && e.laps>=2,"Qualification missing timed lap");
        const auto replay=RideLog::read(events,log.file(events,false)).plan;
        const auto timed=replay.rules(events);
        check(replay.qualifying_pool==plan.qualifying_pool && timed.practice && timed.pace_mode==0xff &&
              timed.wear.bytes==rules.wear.bytes && timed.limits.seconds==rules.limits.seconds,
              "Qualification lost round settings");
        log.plan.row_limits=false;
        const auto previous=RideLog::read(events,log.file(events,false)).plan.rules(events);
        check(previous.pace_mode<0 && previous.wear.bytes!=rules.wear.bytes && !previous.limits.seconds,
              "Changed a legacy practice recording");
    } else if(cup) {
        check(game.done && e.finished && game.result_step && e.laps==plan.laps && e.time && e.place>=1 && e.place<=4,
              name+" championship round did not finish");
        if(modified) {
            const auto film=RideLog::read(events,log.file(events,false));
            check(film.plan.tune==plan.tune && film.plan.event==plan.event,"Supersport recording lost its setup");
            const auto label=events.event(plan.event).grid.front().car;
            check(film.plan.equipment(db,events,label,0).bytes==plan.equipment(db,events,label,0).bytes,
                  "Supersport replay did not rebuild the selected sheet");
        }
    } else if(battle) {
        check(!game.done && game.winner==0 && e.finished && !e.falls && !game.entries[1].finished &&
              game.field.steps==7677 && e.time==127947,"Battle victory");
    } else if(trial) {
        check(log.has_lap() && log.best==124817 && !e.falls && log.last+1000==game.field.steps,
              "Time trial best lap "+std::to_string(log.best)+" falls "+std::to_string(e.falls));
        const auto end=game.capture();
        // A ghost saved to the gallery gets no snapshot. Ride through
        // the run-up and check the recovered start and its next samples.
        const auto file=RideLog::read(events,log.file(events,true));
        check(file.compatible(plan) && file.first==log.first && file.last==log.last,"Ghost range");
        game.begin();
        sample.begin();
        GhostLap loaded(sample,file);
        auto previous=s;
        motion::Fields previous_view{0x30};
        for(size_t i=1;i<=file.first+90;++i) {
            check(file.play(game),"Ride up to the line");
            const auto visible=loaded.step(game,i==file.first);
            check(visible==(i>=file.first),"Loaded ghost visibility");
            if(!visible)continue;
            auto expected=s;
            const auto& other=sample.field.bikes.front();
            if(i==file.first) {
                // 300070 retains the previous tick's errors but restarts
                // both camera springs from the bike at this crossing.
                expected.put(0x618,motion::F{});
                expected.put(0x61c,motion::F{});
                check(other.view(0)==s(0x590) && other.view(12)==s(0x588) &&
                      other.view(4)==motion::F{} && other.view(8)==motion::F{} &&
                      other.view(16)==motion::F{},"Ghost view at the line");
            } else {
                const auto v=motion::follow(other.input(),{previous_view.read(),other.feedback.read(),
                                            other.rules->gains.read(),0,true,false});
                expected.put(0x618,v.yaw_error);
                expected.put(0x61c,v.pitch_error);
                expected.put(0x900,previous(0x618));
                expected.put(0x904,previous(0x61c));
                // The live rider consumed the first two draws. Recompute
                // the ghost wheels from the preceding sample and its own
                // two draws, without ignoring the rest of the bike.
                auto before=other;
                for(unsigned w=0;w<2;++w) {
                    const auto offset=motion::wheel_offset(w);
                    expected.put(0x8e8+4*w,previous(offset+0xc0));
                    before.state.put(offset+0xc0,previous(offset+0xc0));
                    before.state.put(offset+0xc4,previous(offset+0xc4));
                }
                const auto noise=motion::flaps(before.input(),game.field.ghost_seed,{});
                for(unsigned w=0;w<2;++w) {
                    const auto offset=motion::wheel_offset(w);
                    expected.put(offset+0xc0,noise.wheels[w].displacement);
                    expected.put(offset+0xc4,noise.wheels[w].velocity);
                }
            }
            check(sample.field.steps==i && expected.bytes==other.state.bytes,
                  "Ghost playback at "+std::to_string(i));
            previous=other.state;
            previous_view=other.view;
        }
        // 3A2CC0 advances the ghost alone if the live crossing is
        // earlier within the tick. A later crossing must undo that step.
        const auto share=game.entries.front().line_fraction;
        check(share>motion::F{} && share<motion::F(1.f),"Fractional crossing");
        RideLog prefix;
        prefix.plan=log.plan;
        prefix.steps.assign(file.steps.begin(),file.steps.begin()+game.field.steps);
        game.entries.front().line_fraction={};
        const auto crossing=game.capture();
        check(loaded.step(game,true,&prefix) && sample.field.steps==file.first+1 &&
              sample.field.bikes.front().state(0x470)==motion::F(1.f)-share,"Earlier ghost crossing");
        const auto wheels=game.field.seed;
        const auto following=sample.field.bikes.front().state.bytes;
        // Load the same file too late for a 40-tick preload to reach
        // the line. TT still consumes the two extra draws on this tick.
        check(game.restore(crossing),"Restore for late load");
        prefix.steps.back().ghost_advance=false;
        sample.begin();
        unsigned saved=0,restored=0;
        GhostLap late(sample,file,[&](GhostLap::Action a) {
            saved+=a==GhostLap::Action::Save;
            restored+=a==GhostLap::Action::Restore;
        });
        check(file.first>80 && !late.prepare(40) && sample.field.steps==40 && !late.visible(),
              "Ghost approach budget");
        check(late.step(game,true,&prefix) && sample.field.steps==file.first+1 &&
              late.fraction()==motion::F(1.f)-share && wheels==game.field.seed &&
              prefix.steps.back().ghost_advance && sample.field.bikes.front().state.bytes==following,
              "Delayed load missed an extra wheel turn at the crossing");
        check(late.restart(file) && !late.visible() && late.prepare(0) && sample.field.steps==file.first &&
              saved==1 && restored==1 && !late.restart(prefix),"Retry must reuse the right crossing");
        game.entries.front().line_fraction=share;
        check(loaded.step(game,true) && sample.field.steps==file.first &&
              loaded.fraction()==motion::F{},"Aligned ghost crossing");
        const auto seed=game.field.seed;
        auto encoded=prefix.file(events,false);
        const auto clip=RideLog::read(events,encoded);
        check(clip.steps.back().ghost_advance,"Extra wheel step missing");
        game.begin();
        while(clip.play(game)){}
        check(game.field.seed==seed,"Replay lost the ghost wheel stream");
        for(auto& [type,bytes]:encoded.other)if(type==RideLog::kWheels) {
            // The last permissible index is one less than the run length.
            gt3r::wr32(bytes,0,u32(prefix.steps.size()));
            try {
                RideLog::read(events,encoded);
                check(false,"Accepted a wheel step beyond the recording");
            } catch(const FormatError& error) {
                check(string(error.what())=="Invalid TT replay","Wheel step validation");
            }
        }
        // A time trial replay can follow its own best. Its wheel
        // springs start at the copied pose even if the local clock has
        // supplied a different stream. Seek through the re-alignment.
        auto attached=file;
        RideLog::GhostStart start{file.lap()};
        const auto& line=sample.field.bikes.front().state;
        for(size_t i=0;i<start.wheels.size();++i)start.wheels[i]=line.read().word(start.offsets[i]);
        check(start.valid(),"Captured wheel springs");
        attached.replay_ghost=start;
        auto stored=attached.file(events,false);
        const auto movie=RideLog::read(events,stored);
        check(movie.replay_ghost && movie.replay_ghost->wheels==start.wheels &&
              movie.ghost_lap()==file.lap(),"Saved best lap attachment");
        for(auto& [type,data]:stored.other)if(type==RideLog::kGhostStart) {
            const auto good=data;
            for(unsigned fault=0;fault<4;++fault) {
                data=good;
                if(!fault)data.pop_back();
                else if(fault==1)gt3r::wr32(data,0,0x40000000); // outside the stops
                else if(fault==2)gt3r::wr32(data,4,0x7fc00000); // invalid velocity
                else {gt3r::wr32(data,0,0);gt3r::wr32(data,4,0);gt3r::wr32(data,8,0x3f800000);}
                try {
                    RideLog::read(events,stored);
                    check(false,"Accepted bad ghost spring");
                } catch(const FormatError& error) {
                    check(string(error.what())=="Invalid TT replay","Ghost spring validation");
                }
            }
        }
        sample.begin();
        game.begin();
        GhostLap attached_lap(sample,movie);
        check(attached_lap.prepare(unsigned(file.first)+1),"Prepare attached best");
        for(size_t i=0;i<file.first+15;++i)check(movie.play(game,&attached_lap),"Attached playback");
        const auto saved_lap=attached_lap.capture();
        const auto saved_game=game.capture();
        for(int i=0;i<55;++i)check(movie.play(game,&attached_lap),"Play to seek target");
        const auto after=sample.capture();
        const auto bike=game.field.bikes.front().state.bytes;
        check(game.restore(saved_game) && attached_lap.restore(saved_lap),"Rewind attached ghost");
        for(int i=0;i<55;++i)check(movie.play(game,&attached_lap),"Replay to seek target");
        const auto& replayed=sample.field.bikes.front();
        check(after.steps==sample.field.steps && after.seed==sample.field.seed &&
              after.bikes.front().state.bytes==replayed.state.bytes &&
              after.bikes.front().view.bytes==replayed.view.bytes &&
              bike==game.field.bikes.front().state.bytes,"Ghost or rider changed after seek");
        // 2F225C is a strict comparison, and the live mode skips
        // this schedule. Check the real negative-fraction crossing
        // and values on both sides of the half-tick threshold.
        const auto phase=[&](bool playing,u32 start,u32 next) {
            sample.rules.playback=playing;
            sample.begin();
            auto& bike=sample.field.bikes.front().state;
            bike.put(0x470,motion::F::raw(start));
            sample.tick({});
            check(bike(0x470).bits==next,"Wrong initial replay phase");
            sample.tick({});
            check(bike(0x470).bits==(playing?0u:start),"Wrong second replay phase");
        };
        phase(true,0x3f306fd3,0xbe9f205a);
        phase(true,0x3f000000,0xbf000000);
        phase(true,0x3efffffc,0);
        phase(false,0x3f306fd3,0x3f306fd3);
        check(game.restore(end),"Trial restore");
    } else if(duel) {
        check(game.done && e.finished && !e.falls && game.result_step,"Duel result "+std::to_string(e.falls)+
              " falls after "+std::to_string(game.field.steps)+" ticks");
        const auto finish=game.result_step;
        for(int n=0;n<479;++n)log.record(game,{});
        const auto at_stop=game.capture();
        for(int n=0;n<30;++n)log.record(game,{});
        check(log.steps.size()==finish+479 && game.field.steps==finish+509,"Post-finish recorder cutoff");
        const auto film=RideLog::read(events,log.file(events,false));
        game.begin();
        while(film.play(game)){}
        check(game.result_step==finish && game.recording_closed() && game.field.steps==log.steps.size() &&
              game.field.bikes[0].state.bytes==at_stop.bikes[0].state.bytes &&
              game.field.bikes[1].state.bytes==at_stop.bikes[1].state.bytes,"Duel finish playback");
    } else {
        const auto result=plan.result(game,events.event(plan.event).grid.front().car);
        check(game.done && result && result->test_code==2 && game.winner==0 && !e.falls &&
              e.place==(line_finish?1:2) && e.lead_ticks==(line_finish?(european_ftr?202:201):600),"Pursuit victory");
        const auto expected=european_ftr?(line_finish?159532u:70048u):(line_finish?149132u:105166u);
        check(game.result_time()==expected,"Pursuit time "+std::to_string(game.result_time()));
    }
    const auto steps=duel?game.result_step:game.field.steps;
    if(output && string(output)=="--keys") {
        check(!line_finish,"The line finish uses the classic layout");
        std::cout<<keys<<"wait"<<steps-last<<",release\n";
    } else {
        if(output)check(gt3r::write_host_file(output,inputs),"Writing guide input");
        const auto& rider=game.entries[0];
        std::cout<<(cup?name:trial?"Trial":duel?"Duel":battle?"Battle":"FTR")<<" ticks="<<steps<<" place="<<rider.place
                 <<" lead="<<rider.lead_ticks<<" ms="<<game.result_time();
        if(cup || trial) {
            std::cout<<" best="<<rider.best<<" falls="<<rider.falls<<" places=";
            for(const auto& entry:game.entries)std::cout<<entry.place;
            if(qualifying) {
                std::cout<<" grid=";
                for(int p:gt4r::race::qualify_places(RidePlan::qualifying_laps(game)))std::cout<<p+1;
            }
        }
        std::cout<<"\n";
    }
}

void launch(const gt3r::Volume& volume,db::SpecDb& db,const std::vector<db::CarEntry>& bikes) {
    Circuit circuit(volume,"tt_tsukuba");
    Rules rules;
    rules.standing=true;
    Session game(circuit.runway,circuit.section,circuit.ad,rules);
    for(auto& bike:bikes) {
        game.field.bikes.clear();
        equip(game,volume,db,bike);
        game.begin();
        std::array<tt::motion::PadFrame,1> pads{};
        pads[0].flags=7;
        pads[0].kind=3;
        pads[0].throttle=4096;
        for(int t=0;t<180;++t) game.tick(pads);
        sane(game);
        const auto& b=game.field.bikes[0];
        const auto speed=b.state.get(0x55c);
        check(speed>2,"No acceleration on "+bike.model);
        const auto state=b.state.bytes;
        game.begin();
        for(int t=0;t<180;++t) game.tick(pads);
        check(state==b.state.bytes,"Restart mismatch on "+bike.model);
        pads[0].throttle=0;
        pads[0].brake=4096;
        for(int t=0;t<180;++t)game.tick(pads);
        sane(game);
        check(b.state.get(0x55c)<speed,"No brakes on "+bike.model);
        game.reset(0);
        check(game.entries[0].manual_reset && game.entries[0].resets==1,"Reset");
    }
    std::cout<<"standstill, acceleration, restart and braking: "<<bikes.size()<<" bikes\n";
}
} // namespace

int main(int argc,char** argv)try{
    if(argc<2 || argc>6) throw gt4r::FormatError("usage: tt_ride_test DISC [tt_course|all|achievements|bikes|parked|starts|challenges|replay|recovery|school|REGIONltNNNNN] [1..4] [laps], or DISC gt4 GT4_DISC [course|all] [laps], or DISC school|REGIONltNNNNN --keys [signals], or DISC tz250|tz250_win [OUTPUT.pad], or DISC pursuit|pursuit_line|battle|duel|trial|street|classic|supersport|classic_qualify|tmax_qualify|tmax1|tmax2|tmax3 [OUTPUT.pad|--keys|--line]");
    auto file=gt3r::File::open(argv[1]);
    auto image=tt::mount(*file);
    gt3r::Volume volume(image,0,image.size(),"TT.VOL");
    auto db=tt::database(volume);
    auto bikes=db.cars();
    std::erase_if(bikes,[&](auto& b){return !volume.find("car/open/"+b.model);});
    const std::string name=argc>2?argv[2]:"tt_tsukuba";
    if(name=="gt4" && argc>3)return gt4_starts(volume,db,bikes,argv[3],argc>4?argv[4]:"all",argc>5?std::stoi(argv[5]):0);
    if(name=="achievements") {
        achievements(*file,volume,db,bikes);
        return 0;
    }
    if(name=="tmax_challenge") {
        tmax_challenge(volume,db,argc>3?argv[3]:nullptr);
        return 0;
    }
    if(name=="tz250" || name=="tz250_win") {
        tz250_ride(volume,db,bikes,name=="tz250_win",argc>3?argv[3]:nullptr);
        return 0;
    }
    if(name=="pursuit" || name=="pursuit_line" || name=="battle" || name=="duel" || name=="trial" || name=="street" || name=="classic" || name=="supersport" || name=="classic_qualify" || name=="tmax_qualify" || name=="tmax1" || name=="tmax2" || name=="tmax3") {
        guided_ride(volume,db,bikes,name,argc>3?argv[3]:nullptr);
        return 0;
    }
    if((name=="school" || tt::tour::license_number(name)>0) && argc>3 && std::string_view(argv[3])=="--keys") {
        school(volume,db,bikes,name,true,argc>4?std::stoul(argv[4]):10);
        return 0;
    }
    const int count=argc>3?std::clamp(std::stoi(argv[3]),1,4):4;
    int laps=argc>4?std::clamp(std::stoi(argv[4]),1,100):1;
    judgment();
    if(name=="recovery")recovery(volume,db,bikes);
    else if(name=="starts")starts(volume,db,bikes);
    else if(name=="challenges")challenge_starts(volume,db,bikes);
    else if(name=="replay")replay(volume,db,bikes);
    else if(name=="parked")parked(volume,db,bikes);
    else if(name=="bikes") {
        // Every motorcycle on the disc, none lost to the model filter above.
        check(bikes.size()==tt::test::counts(tt::release_for_database(db)).bikes,"Incomplete bike set");
        launch(volume,db,bikes);
    }
    else if(name=="school" || tt::tour::license_number(name)>0)school(volume,db,bikes,name);
    else if(name=="all") {
        int errors=0;
        for(const auto& c:db.courses())if(c.label.starts_with("tt_")&&volume.find("crs/"+c.label)) {
            if(Rules{}.training(c.label))continue;
            try { drive(volume,db,bikes,c.label,count,laps); }
            catch(const std::exception& e){std::cerr<<c.label<<" "<<e.what()<<"\n";++errors;}
        }
        return errors!=0;
    } else drive(volume,db,bikes,name,count,laps);
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
