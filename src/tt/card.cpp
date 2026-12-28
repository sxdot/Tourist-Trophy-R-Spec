#include "tt/card.h"
#include "tt/tuning.h"
#include "gt4r/menu/game.h"
#include "gt4r/menu/race_natives.h"
#include "gt4r/menu/runtime.h"
#include "base/log.h"
#include <algorithm>
#include <utility>

namespace tt::tour {
using namespace gt4r;
using namespace gt4r::menu;
using namespace gt4r::script;
using std::string;
namespace {
void put(Bytes& b,size_t at,u32 x) {
    for(unsigned j=0;j<4;++j)b.at(at+j)=u8(x>>(8*j));
}
// MCourseRecord uses a 64-bit COURSE code and ten dated 0x30-byte
// entries per unit. Preserve the rows the scripts actually edited.
u64 course_code(u32 id) {return (u64(0x22)<<32)|id;}
void read_courses(Progress& p,GameState& g,const Events& book,db::SpecDb& db) {
    p.course_times.clear();
    auto* bikes=db.labels("GENERIC_CAR");
    for(const auto& [label,id]:book.course_ids) {
        int unit=g.course_unit(course_code(id),false);
        if(unit<0)continue;
        auto& bytes=g.course_record;
        for(int i=0;i<10;++i) {
            size_t at=unit*kCourseUnit+8+i*0x30;
            u32 ms=rd32(bytes,at);
            if(ms==kNoTime)break;
            auto* bike=bikes->label(rd32(bytes,at+8));
            if(!bike || !book.bikes.contains(*bike))throw FormatError("Unknown ranking bike");
            p.course_times[label].push_back({ms,rd32(bytes,at+4),*bike});
        }
    }
}
void load_courses(GameState& g,const Progress& p,const Events& book,db::SpecDb& db) {
    auto* bikes=db.labels("GENERIC_CAR");
    for(const auto& [label,top]:p.course_times) {
        int unit=g.course_unit(course_code(book.course_ids.at(label)),true);
        if(unit<0 || top.size()>10)throw FormatError("Invalid course ranking");
        size_t at=unit*kCourseUnit+8;
        for(auto& row:top) {
            put(g.course_record,at,row.ms);
            put(g.course_record,at+4,row.date);
            put(g.course_record,at+8,bikes->id(row.bike).value());
            put(g.course_record,at+12,0);
            at+=0x30;
        }
    }
}
// 112240 keeps the series label, session and entrants even before
// the first start. EventCourseRoot::open pushed the zero-based index of
// the event. The world map asks loadMenuStack for that same string.
void series_state(GameState& g,const Events& book,const Championship& cup) {
    if(cup.series.empty()){
        g.suspend_series(false);
        return;
    }
    const auto& series=book.cup(cup.series);
    g.series.label=series.championship;
    g.series.races_run=int(cup.round);
    g.series.race_count=int(series.rounds.size());
    g.suspend_series(true);
    const string index=std::to_string(&series-book.series.data());
    g.saved_menu_stack.assign(0x100,0);
    std::copy(index.begin(),index.end(),g.saved_menu_stack.begin());
    g.saved_menu_depth=int(index.size()+1);
}
// 1497C0 exposes the same MRaceRecordUnit accessors as race_record.
// Use the staged GT4R object's setters so the script can clear the
// result in place while keeping the persistent record intact.
std::shared_ptr<Object> last_unit(Vm& vm) {
    auto unit=vm.lookup("game").as<Object>()->get("last_race_record_unit").as<Object>();
    if(!unit)throw FormatError("Missing TT last race unit");
    return unit;
}
void publish_last(Vm& vm,int place) {
    auto unit=last_unit(vm);
    unit->fields.at("type")->set(vm,Value::string(place?"event":"none"));
    unit->fields.at("result")->set(vm,Value::integer(place?place-1:15));
    for(auto name:{"present_result","spot_result"})unit->fields.at(name)->set(vm,Value::integer(15));
}
void records(GameState& g,const Events& book,const Progress& p) {
    series_state(g,book,p.cup);
    for(auto& [key,r]:p.records) {
        const auto& e=book.event(key);
        if(e.mod)g.mod_race_units[key]=r.unit(e);
        if(e.unit>=g.race_units.size())continue;
        g.race_units[e.unit]=r.unit(e);
    }
    for(size_t index=0;index<book.licenses.size();++index) {
        auto& key=book.licenses[index];
        auto write=[&](size_t i,LapTime t){
            size_t at=index*kLicenseUnit+i*0x2c;
            put(g.license_record,at,t.ms);
            put(g.license_record,at+4,t.date);
            g.license_record.at(at+8)=t.medal?12-t.medal:13;
        };
        if(auto it=p.rankings.find(key);it!=p.rankings.end()) {
            for(size_t i=0;i<it->second.size() && i<10;++i)write(i,it->second[i]);
        } else if(auto r=p.result(key);r.best)write(0,{r.best,0,r.medal});
    }
    for(int i:p.displayed)g.presents.at(i/32)|=1u<<(i%32);
    g.rank_counts=p.rank_counts;
    g.diary.clear();
    if(p.days)g.diary.push_back(p.last_day);
    g.total_prize_cars=p.prize_bikes;
    g.today=GameState::kFirstDay+p.days;
}
}

Card::Card(Runtime& runtime,Menu& data,const Events& book,db::SpecDb& db,string dir):
    rt(runtime),data(data),book(book),database(db),saves(std::move(dir),book),
    empty_license(runtime.game().license_record),empty_courses(runtime.game().course_record) {
    profile.region=book.release.region;
    // This field belongs to the active rider. Ignore a stale copy in
    // host Options before a rider is selected, including on first boot.
    rt.game().options["can_watch_ending"]=0;
    auto game=rt.vm().lookup("game").as<Object>();
    game->method("abandonRace",[this](Vm&,const Value&,Args) {
        // MGame.abandonRace (Online 14A6F0, TT 148FA0) clears the
        // suspension in memory. Leave I/O to the menu save request.
        if(!profile.cup.series.empty()) {
            profile.cup={};
            rt.game().suspend_series(false);
            rt.game().need_save=true;
        }
        return Value{};
    });
    game->method("writeRiderFile",[this](Vm&,const Value&,Args) {
        try {store();return Value::integer(1);}
        catch(const std::exception& e){
            LOG_WARN("TT save: %s",e.what());
            return Value::integer(0);
        }
    });
}
Progress Card::snapshot() const {
    auto p=profile;
    auto& g=rt.game();
    if(!g.username.empty())p.name=g.username;
    p.ending=g.option_int("can_watch_ending",0)!=0;
    p.days=g.today>=GameState::kFirstDay?g.today-GameState::kFirstDay:0;
    p.rank_counts=g.rank_counts;
    p.prize_bikes=g.total_prize_cars;
    p.arcade_unlocks.clear();
    for(const auto& key:g.available_cars)
        if(book.bikes.contains(key) && !book.arcade_start.contains(key))p.arcade_unlocks.insert(key);
    p.aspec_distance=g.aspec_distance;
    p.bspec_distance=g.bspec_distance;
    p.last_day=g.diary.empty()?DayEvent{}:g.diary.back();
    data.save(p);
    auto last=last_unit(rt.vm());
    const auto text=last->get("result").to_string();
    p.last_place=last->get("type").to_string()=="event" && text.size()==1 &&
        text[0]>='1' && text[0]<='4'?text[0]-'0':0;
    for(auto& [key,r]:p.records) {
        const auto& e=book.event(key);
        u32 unit=0;
        if(e.mod) {
            const auto kept=g.mod_race_units.find(key);
            if(kept==g.mod_race_units.end())continue;
            unit=kept->second;
        } else {
            if(e.unit>=g.race_units.size())continue;
            unit=g.race_units[e.unit];
        }
        r.present=int(unit>>8&15);
        r.spot=int(unit>>12&15);
    }
    if(!p.challenge.empty() && p.result(p.challenge).present!=0) {
        p.challenge.clear();
        p.challenge_paint=0;
    }
    for(size_t i=0;i<g.garage.size();++i) {
        const auto& b=g.garage[i];
        if(!b.used || !book.bikes.contains(b.car))continue;
        const auto paint=std::clamp(b.paint,0,book.bikes.at(b.car).paints-1);
        auto& entry=p.garage[b.car][paint];
        entry.place=int(i);
        entry.ride_rank=b.ride_rank;
        entry.acquired=b.day;
        if(int(i)==g.riding_car || p.selected.empty()) {
            p.selected=b.car;
            p.selected_paint=paint;
        }
        if(!b.record)continue;
        const auto& garage=*b.record;
        entry.slot=garage.active_sheet();
        const auto number=garage.active()[NumberPlate];
        if(entry.plate!=number && ((number>=1 && number<=4) || (number>=101 && number<=104)))
            p.numbers.insert(number);
        entry.plate=number<=104?int(number):-1;
        const auto stock=stock_bike(database,b.car);
        static_assert(CarRecord::kSheet==sim::Equipment::kSize);
        for(int slot=0;slot<3;++slot) {
            sim::Equipment eq;
            std::copy_n(garage.sheet(slot),eq.bytes.size(),eq.bytes.begin());
            entry.setups[slot]=changes(database,stock,eq);
        }
    }
    if(p.selected.empty())throw FormatError("No bike selected for Tourist Trophy mode");
    p.favorite_bikes=g.favorite_cars;
    p.favorite_courses=g.favorite_courses;
    read_courses(p,g,book,database);
    for(size_t i=0;i<book.prizes.size();++i)
        if(!book.prizes[i].mod && g.presents.at(i/32)&(1u<<(i%32)))p.displayed.insert(int(i));
    return p;
}
void Card::publish(const Progress& p,bool load) {
    auto& g=rt.game();
    g.username=p.name;
    if(load) {
        g.card.has_game_data=true;
        g.valid_game_data=true;
        g.garage.clear();
        // 3F62E8 (setCarAvailable) owns a separate table from 3FBD78
        // (garage addition). Never unlock a starter just by restoring it.
        g.available_cars=book.arcade_start;
        g.available_cars.insert(p.arcade_unlocks.begin(),p.arcade_unlocks.end());
        g.aspec_distance=p.aspec_distance;
        g.bspec_distance=p.bspec_distance;
        g.race_session={};
        g.race_units.fill(0xfff0);
        g.mod_race_units.clear();
        g.presents.fill(0);
        g.license_record=empty_license;
        g.course_record=empty_courses;
        load_courses(g,p,book,database);
        g.riding_car=-1;
        g.riding_fresh=false;
        g.race.manual=p.manual;
        data.load(p);
        g.favorite_cars=p.favorite_bikes;
        g.favorite_courses=p.favorite_courses;
    }
    records(g,book,p);
    publish_last(rt.vm(),p.last_place);
    if(!p.challenge.empty()) {
        g.race.car=book.event(p.challenge).grid.front().car;
        g.race.paint=p.challenge_paint;
    }
    auto& vm=rt.vm();
    // Keep MOption's property setter. Object::set would replace it with
    // a detached variable and lose PresentRoot's write on the next save.
    g.options["can_watch_ending"]=gt3r::s32(p.ending);
    auto garage=vm.attribute(vm.lookup("game"),"garage");
    auto call=[&](const string& op,std::vector<Value> args){
        return vm.call(vm.attribute(garage,op),args);
    };
    // Additions go through MGarage too. It sets up the same catalog
    // record, paint and ride rank as the boot and reward scripts.
    std::vector<GarageEntry> restored;
    for(const auto& [key,colors]:p.garage)for(const auto& [paint,bike]:colors) {
        auto it=std::find_if(g.garage.begin(),g.garage.end(),[&](auto& b){return b.used && b.car==key && b.paint==paint;});
        if(it!=g.garage.end())continue;
        auto place=call("addNewCar",{Value::string(key),Value::integer(paint)});
        if(place.i<0)throw FormatError("Cannot add bike to garage");
        auto& entry=g.garage.at(place.i);
        if(!entry.record)throw FormatError("Cannot restore bike setup");
        auto& garage=*entry.record;
        sim::Equipment stock;
        std::copy_n(garage.sheet(0),stock.bytes.size(),stock.bytes.begin());
        for(int slot=0;slot<3;++slot) {
            auto eq=tour::apply(database,stock,bike.setups[slot]);
            std::copy(eq.bytes.begin(),eq.bytes.end(),garage.sheet(slot));
            garage.sheet(slot)[NumberPlate]=gt3r::u8(bike.plate);
        }
        garage.set_active_sheet(bike.slot);
        if(load && bike.place>=0) {
            // 3FB678 and 3FBC08. Put the entry back without performing
            // a new ride. A switch here would change all earlier ranks.
            if(restored.size()<=size_t(bike.place))restored.resize(bike.place+1);
            entry.day=bike.acquired;
            entry.ride_rank=bike.ride_rank;
            std::swap(restored[bike.place],entry);
        } else if(!load && key==p.selected && paint==p.selected_paint)
            call("changeRidingCar",{place});
    }
    if(load) {
        if(!restored.empty()) {
            restored.swap(g.garage);
            // Fill holes with any new entries lacking a saved position.
            for(auto& entry:restored)if(entry.used && g.add_car(std::move(entry))<0)
                throw FormatError("Cannot restore garage place");
        }
        if(!p.selected.empty()) {
            if(p.riding().place>=0)g.riding_car=p.riding().place;
            else {
                // Legacy rider files keep only the selected bike.
                for(size_t i=0;i<g.garage.size();++i) {
                    const auto& entry=g.garage[i];
                    if(entry.used && entry.car==p.selected && entry.paint==p.selected_paint) {
                        call("changeRidingCar",{Value::integer(int(i))});
                        break;
                    }
                }
            }
        }
    }
    for(auto& item:p.closet)data.grant(item);
}
bool Card::resume() {
    auto slot=saves.current();
    if(slot.empty())return false;
    auto p=saves.load(slot);
    publish(p,true);
    file=slot;
    profile=std::move(p);
    return true;
}
void Card::write(Progress next) {
    if(active())saves.write(file,next);
    else file=saves.add(next);
    profile=std::move(next);
}
// The WorldRoot on TT's disc checks both isNeedSave and auto_save.
// Keep the rider state usable throughout the visit even with automatic
// writes disabled. The memory-card methods still save on request.
void Card::update(Progress next) {
    if(!std::exchange(keep_once,false) && rt.game().option_int("auto_save",1))write(std::move(next));
    else {
        profile=std::move(next);
        rt.game().need_save=true;
    }
}
void Card::store() { write(snapshot()); }
void Card::checkpoint() { if(active())update(snapshot()); }
void Card::collect() { if(active())profile=snapshot(); }
// 11417C. Each quick-license visit starts with no graded run.
// GameState::end_race_sequence handles 10BF78, including an empty day.
void Card::start_license() {
    auto& visit=rt.game().race_session;
    visit={};
    visit.sequence="license";
    visit.license_open=true;
}
void Card::start_event() {
    profile.last_place=0;
    publish_last(rt.vm(),0);
}
// 10EA20 / 111D4C. Qualifying and each race overwrite the same two
// temporary counters. Only the last pair is added on leaving the sequence.
void Card::close_visit(Distance last,bool retire) {
    auto& g=rt.game();
    if(!active())return g.end_race_sequence();
    // end_race_sequence consumes the pending course or license day.
    // Roll back those changes on failure so Retry closes the same visit.
    auto session=g.race_session;
    auto diary=g.diary;
    const auto today=g.today;
    const auto dirty=g.need_save;
    try {
        g.end_race_sequence();
        auto p=snapshot();
        if(retire)p.cup={};
        else if(!p.cup.series.empty()) {
            // Suspending in the current process has the same effect
            // as loading the saved series. Next Race bypasses this.
            p.cup.plates={p.garage.at(p.cup.riders.front()).at(p.cup.paints.front()).plate,-1,-1,-1};
        }
        p.aspec_distance+=last.aspec;
        p.bspec_distance+=last.bspec;
        update(std::move(p));
    } catch(...) {
        g.race_session=std::move(session);
        g.diary=std::move(diary);
        g.today=today;
        g.need_save=dirty;
        throw;
    }
    if(retire)series_state(g,book,profile.cup);
    g.aspec_distance=profile.aspec_distance;
    g.bspec_distance=profile.bspec_distance;
}
void Card::begin(const string& series,const List& riders,std::vector<int> paints,std::array<int,4> plates) {
    auto p=snapshot();
    p.enter(book,series,riders,std::move(paints));
    std::copy(plates.begin()+1,plates.end(),p.cup.plates.begin()+1);
    update(std::move(p));
    start_event();
    series_state(rt.game(),book,profile.cup);
}
// 110C10 / 111100 / 11329C call 3F6CD0 once when leaving the
// sequence, even with no valid lap. CalendarT<1>::vf8 (564708)
// writes one event and advances the date. No garage wear is added.
void Card::close_course(Course kind,const string& course,u32 best,Distance last) {
    if(!active())return;
    auto& g=rt.game();
    // GT4R's race request already arms a course day. Finish that
    // visit once, using TT's visit best, including the no-lap value.
    const auto code=course_code(book.course_ids.at(course));
    if(kind==Course::FreeRun) {
        if(g.course_unit(code,true)<0)throw FormatError("Missing Free Run ranking");
        menu::quick_work(g).set("BestTime",best);
    }
    g.race_session.course_kind=u8(kind);
    g.race_session.course_code=code;
    if(kind==Course::Practice)last.bspec=0;
    close_visit(last);
}
// 10D8A0 and 1102BC. A visit can set a new local best even if it
// misses the top ten. Let GT4R's MCourseRecordUnit handle ties and dates.
void Card::trial(const Finish& finish,const string& course,u32& visit_best,bool free_run) {
    if(!finish.best || finish.best>=visit_best || finish.failed)return;
    if(!book.course_ids.contains(course) || !book.bikes.contains(finish.bike))
        throw FormatError("Unknown course or bike for lap");
    auto& g=rt.game();
    auto before=g.course_record;
    try {
        auto& vm=rt.vm();
        auto records=vm.attribute(vm.lookup("game"),"course_record");
        auto unit=vm.call(vm.attribute(records,"getUnit"),std::vector<Value>{Value::string(course)});
        if(!unit.as<Object>())throw FormatError("Cannot create course ranking");
        vm.call(vm.attribute(unit,"insertEntry"),
                std::vector<Value>{Value::integer(finish.best),Value::string(finish.bike)});
        if(active()) {
            if(free_run)record(finish,false,course);
            else {
                checkpoint();
                g.need_save=true;
            }
        }
        visit_best=finish.best;
    }catch(...) {
        g.course_record=std::move(before);
        throw;
    }
}
Award Card::record(const Finish& finish,bool series,const string& course) {
    auto p=snapshot();
    Award award;
    if(!finish.key.empty())award=p.finish(book,finish,series,Delivery::Menu);
    if(finish.best && !finish.failed && (finish.key.empty() ||
        (!book.event(finish.key).test() && !book.event(finish.key).challenge()))) {
        auto& best=p.records_by_course[course];
        if(!best || best>finish.best)best=finish.best;
    }
    update(std::move(p));
    publish(profile,false);
    auto& visit=rt.game().race_session;
    if(visit.license_open && award.medal && finish.elapsed<visit.license_best &&
       !finish.key.empty() && book.event(finish.key).test()) {
        // 10BD90..10BDAC keeps only the fastest passing attempt.
        const auto code=(u64(0x23)<<32)|book.event(finish.key).data.id;
        visit.license_best=finish.elapsed;
        visit.license_day={4,u8(12-award.medal),14,0,finish.elapsed,code};
    }
    rt.game().need_save=true;
    return award;
}
} // namespace tt::tour
