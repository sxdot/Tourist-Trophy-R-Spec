#include "tt/ride_log.h"
#include "game/data/mod_event_def.h"
#include "tt/ghost_lap.h"
#include "tt/replay_limits.h"
#include "tt/storage.h"
#include "tt/race_session.h"
#include "base/file.h"
#include <algorithm>
#include <filesystem>
#include <chrono>
#include <cstring>

namespace tt::game {
namespace {
using namespace gt3r;
using std::string;
using namespace tour::storage;
constexpr size_t kMaxHold=600; // the longest start jingle
constexpr size_t kLimit=recording::max_ticks;
void check(bool ok){if(!ok)throw FormatError("Invalid TT replay");}
}

// 5FA1D8 stores NORMAL = 0, PRO = 1 and SEMIPRO = 2. The menu
// presents Semi-Pro before Pro. Use its name, never its index.
// 30B66C tests for 1, while 30B7C8 tests for any nonzero value.
void RidePlan::control_mode(int player,std::string_view name) {
    if(name!="NORMAL" && name!="SEMIPRO" && name!="PRO")return;
    (player?separate2:separate)=name=="PRO";
    (player?auto_tuck2:auto_tuck)=name=="NORMAL";
}
void RidePlan::controls(motion::Start& start,int player) const {
    start.manual=player?manual2:manual;
    start.separate=player?separate2:separate;
    start.auto_tuck=player?auto_tuck2:auto_tuck;
}

void RidePlan::start_signs(gt4r::ProgramRandom& random,u32 timer,const RidePlan* recording,bool guide) {
    // RaceBase vf38 (33A424). Only live runs draw from 4B2AC8. The
    // fallback guide has its own repeatable route.
    if(recording)signs=recording->signs;
    else if(guide)signs=0x0a;
    else signs=(random.step()+timer)&0xff;
}

int RidePlan::submode()const {
    return mode==Mode::License?tour::license_number(event):-1;
}

std::string RidePlan::mode_name()const {
    switch(mode) {
    case Mode::TimeTrial:return "ARCADE_TIME_TRIAL";
    case Mode::Battle:return "ARCADE_BATTLE";
    case Mode::License:
        // These are the actual identifiers used by TTRaceModeName and
        // RaceDisplayTT. The North American text supplies N-, J-, E-, S-.
        if(submode()>0){
            static constexpr const char* codes[]={"B","A","IB","IA"};
            return std::string("GTMODE_LICENSE_")+codes[event[4]-'1'];
        }
        return "GTMODE_LICENSE";
    case Mode::Challenge:return "GTMODE_CHALLENGE";
    case Mode::Championship:return championship?"GTMODE_CHAMPIONSHIP":"GTMODE_EVENT_RACE";
    case Mode::Practice:return "GTMODE_FREE_PRACTICE";
    case Mode::Free:return "GTMODE_FREE_RUN";
    default:return "ARCADE_SINGLE_RACE";
    }
}

gt4r::sim::Equipment RidePlan::equipment(gt4r::db::SpecDb& db,const tour::Events& book,
                                      const string& label,size_t slot,bool preview) const {
    // 3704E8 and 388088 supply ENEMY_CARS entries. A scored event
    // reserves the garage bike for slot zero. Preview fills every slot.
    const auto& pool=qualifying_pool.empty()?event:qualifying_pool;
    gt4r::sim::Equipment eq;
    if(event_setup && !pool.empty() && (slot || mode==Mode::License || mode==Mode::Challenge || preview)) {
        const auto& rows=book.event(pool).grid;
        // US pools have one equipment record per motorcycle, even
        // when several places draw the same machine in a one-make cup.
        auto it=std::find_if(rows.begin(),rows.end(),[&](const auto& r){return r.car==label;});
        if(it==rows.end())throw FormatError("Motorcycle is missing from "+pool+": "+label);
        eq=entered_bike(db,*it);
    } else eq=tour::fitted_bike(db,label,tune,arcade,slot==0);
    // 408750 uses the raw category for all three owned sheets.
    if(!slot && !preview && garage_condition && from_garage())
        eq.set_b(0x166,book.bikes.at(label).no_wear);
    // 10C4E8 clears entry+113E on the opponents, after any scripted
    // bike substitution. The event preview skips the condition reset.
    if(slot && !preview && (mode==Mode::Practice || mode==Mode::Championship))eq.set_b(0x166,0);
    eq.set_b(0x18,u8(slot?(split()?second_paint:paints.at(slot-1)):paint));
    eq.set_b(NumberPlate,u8(plate(slot)));
    return eq;
}

tt::race::Rules RidePlan::rules(const tour::Events& events)const {
    unsigned condition=0;
    if(from_garage()) {
        // 10C4E8 clears the opponent guards on entry. Start then
        // replaces the player's temporary record at 10B128. The
        // Honda RC162 keeps its guard even in an owned Garage slot.
        condition=mode==Mode::Free?1u:0xfu;
        const bool disabled=garage_condition?
            std::any_of(events.bikes.begin(),events.bikes.end(),[&](const auto& row) {
                return row.second.model==model && row.second.no_wear;
            }):mode==Mode::Championship;
        if(disabled)condition&=~1u;
    }
    const auto options=[&](tt::race::Rules& r) {
        r.event_setup=event_setup;
        r.use_class_grip=class_grip;
        r.course_start=course_start;
        r.line_start=line_start;
        r.strict_judgment=strict_judgment;
        r.active_steering=active_steering;
        r.steering_type=steering_type;
        r.condition_mask=condition;
    };
    if(!event.empty()) {
        const auto& race=events.event(event);
        if(track!=race.data.course)throw FormatError("Incorrect course for scheduled race");
        auto r=tt::race::Rules::from_event(race,signs);
        r.school_ghost_slot=mode==Mode::License && school_ghost_slot;
        if(!event_rules) {
            r.pace_mode=-1;
            r.wear=motion::Fields(0x6c);
        }
        if(!event_rules || !row_limits)r.limits={};
        options(r);
        r.places=places;
        return r;
    }
    tt::race::Rules r;
    options(r);
    if(r.training(track))throw FormatError("Enter this course through License School");
    r.players=split()?2:1;
    r.trial=timed();
    r.course_experience=!events.no_experience.contains(track);
    r.practice=mode==Mode::Practice;
    r.solo_recording=solo_recording;
    r.practice_entries=int(grid.size()+1);
    r.laps=laps;
    r.standing=standing;
    r.penalty_seconds=penalty;
    // 113348 selects photo_drive even though the course picker sends
    // "freerun". RaceGTmode builds a single-player conductor (36EB14).
    // 305B24, 2F1AEC and 2E92B0 select its row start, ahead of the
    // course defaults, without Free Run's ghost or 180-tick timer.
    if(photo && photo_start) {
        const auto& row=events.photo_drive;
        if(row.bytes.size()<0x9a || row.grid!=1)throw FormatError("Missing Photo Ride settings");
        r.trial=false;
        r.laps=row.laps;
        r.competition(row.bytes);
    }
    // 2F17E8 still reads M+70. Free Race takes the two-bike template.
    // 111904 installs Practice on the championship's existing row.
    if(event_rules && row_limits && r.trial && !photo) {
        const auto& row=r.practice?events.event(qualifying_pool.empty()?"tt_arc_sample_2":qualifying_pool).data:
                        mode==Mode::TimeTrial?events.time_trial:events.free_run;
        r.competition(row.bytes);
        // 2F2BBC calls slot 41. Both timed controllers inherit 30CE98 (FF),
        // while SinglePlayer reads the row's pace mode at 2E9548.
        r.pace_mode=0xff;
    }
    if(event_rules && split())r.battle(handicap,boost,tire_damage);
    if(event_rules && (mode==Mode::Single || mode==Mode::Duel)) {
        for(const auto& [label,bike]:events.bikes)if(bike.model==model) {
            if(const auto* row=events.arcade(label))r.competition(row->data.bytes);
            break;
        }
        if(arcade_penalty>=0)r.arcade(arcade_penalty,tire_damage);
    }
    if(mode==Mode::Single && event.empty() && !photo) {
        r.behavior=behavior;
        r.places=places;
        if(behavior && event_minutes) {
            r.limit_minutes=event_minutes;
            r.laps=0;
        }
        if(behavior && event_catch_up>=0) {
            // Use TT's existing Off / Weak boost profiles without taking
            // Battle's driver, penalty, wear or starting distance settings.
            tt::race::Rules profile;
            profile.battle(0,event_catch_up,0);
            r.pace=profile.pace;
            r.pace_mode=profile.pace_mode;
        }
    }
    return r;
}

std::vector<gt3r::s64> RidePlan::qualifying_laps(const tt::race::Session& session) {
    std::vector<gt3r::s64> laps;
    for(const auto& e:session.entries)laps.push_back(e.best?gt3r::s64(e.best):-1);
    return laps;
}

// 10B248 uses the two unsigned truncations from 3035F8. The
// automatic distance is already included in the total.
tour::Distance RidePlan::distance(const tt::race::Session& session) {
    using gt3r::ee::F;
    auto metres=[](F x) {
        constexpr auto high=F::raw(0x4f000000);
        if(x>=high)return gt3r::u32(gt3r::ee::to_int(x-high))|0x80000000u;
        return gt3r::u32(gt3r::ee::to_int(x));
    };
    auto s=session.field.bikes.front().state.read();
    return {metres(s(0x5ec)-s(0x68c)),metres(s(0x68c))};
}
std::optional<tour::Finish> RidePlan::result(const tt::race::Session& session,const std::string& bike,bool retired)const {
    const auto& player=session.entries.at(0);
    if(event.empty() && !player.best)return {};
    tour::Finish result;
    result.key=event;
    result.bike=bike;
    result.paint=paint;
    for(const auto& entry:session.entries) {
        result.places.push_back(entry.place);
        result.times.push_back(entry.finished && !entry.failed?entry.time:0);
    }
    result.elapsed=retired?0:session.result_time();
    result.best=player.best;
    result.failed=player.failed || retired;
    result.test_code=player.test_code;
    return result;
}

void RideLog::hold(tt::race::Session& session,const Step& step,int remaining) {
    check(countdown.size()<kMaxHold && !step.reset && steps.empty());
    session.hold(std::span(step.ports).first(session.rules.players),remaining);
    countdown.push_back(step);
}

void RideLog::begin_playback(tt::race::Session& session)const {
    check(session.rules.playback);
    session.begin();
    if(lap_records.empty())return;
    // 305C80 blocks 376780/3767E8 on playback. The previous bests at
    // M+928 and entry+1220 survive the restart. Entry+1264 starts empty.
    check(lap_records.size()==session.entries.size()+1);
    session.fastest=lap_records.front();
    for(size_t i=0;i<session.entries.size();++i)session.entries[i].best_lap=lap_records[i+1];
}

bool RideLog::play_hold(tt::race::Session& session) const {
    if(session.held_ticks>=countdown.size())return false;
    const auto& step=countdown[session.held_ticks];
    // Earlier local files held through zero. Keep their original last
    // launch-throttle index. Disc recordings release on that tick.
    const bool legacy=countdown.size()==480 || countdown.size()==600;
    session.hold(std::span(step.ports).first(session.rules.players),int(countdown.size()-session.held_ticks)-int(legacy));
    return true;
}

void RideLog::record(tt::race::Session& session,const Step& step) {
    if(session.done && !session.result_step)return;
    const bool closed=session.recording_closed();
    const bool test_over=session.done && session.rules.disqualify;
    const auto& e=session.entries.at(0);
    const bool running=e.on_clock;
    session.tick(std::span(step.ports).first(session.rules.players));
    if(closed || steps.size()>=kLimit)return;
    steps.push_back(step);
    // Preserve the finish sample and the ghost endpoints when the
    // recorded ride includes the eight-second test result.
    if(test_over)return;
    time=session.recording_time();
    if(!session.rules.playback && !session.rules.disqualify &&
       session.fastest.total!=timing::no_time && session.entries.size()==plan.entries() &&
       std::any_of(session.entries.begin(),session.entries.end(),[](const auto& r){return r.scored;})) {
        lap_records.resize(session.entries.size()+1);
        lap_records.front()=session.fastest;
        for(size_t i=0;i<session.entries.size();++i)lap_records[i+1]=session.entries[i].best_lap;
    }
    observe_lap(session,running);
    if(session.done && plan.mode==Mode::License && !e.failed && session.result_time()) {
        first=0;
        last=steps.size();
        best=session.result_time();
    }
}

void RideLog::observe_lap(const tt::race::Session& session,bool was_running) {
    const auto& e=session.entries.at(0);
    if(e.improved && e.best) {
        best=e.best;
        first=start;
        last=session.field.steps;
    }
    if((!was_running && e.on_clock) || e.scored)start=session.field.steps;
}

bool RideLog::play(tt::race::Session& session,GhostLap* ghost)const {
    if((session.done && !session.result_step) || session.field.steps>=steps.size())return false;
    // A ghost or seek can start directly at the release.
    while(play_hold(session)){}
    const auto& step=steps[session.field.steps];
    for(int i=0;i<session.rules.players;++i)if(step.reset&(1<<i)) {
        session.reset(i);
    }
    const bool running=session.entries.front().on_clock;
    session.tick(std::span(step.ports).first(session.rules.players));
    if(ghost)ghost->step(session,!running && session.entries.front().on_clock);
    else if(step.ghost_advance)session.field.ghost_draws();
    return true;
}

bool RideLog::compatible(const RidePlan& p)const {
    return has_lap() && p.grid.empty() && plan.grid.empty() && !p.split() && !plan.split() && plan.model==p.model && plan.track==p.track &&
           plan.event==p.event && plan.standing==p.standing;
}

// A ghost may be loaded before the live run draws. Compare just the
// visible choices at the start. Zero is a valid all-left sequence.
bool RideLog::same_signs(const RidePlan& p,int count)const {
    return count>=0 && count<=8 && ((plan.signs^p.signs)&((1u<<count)-1))==0;
}

bool RideLog::GhostStart::valid()const {
    using gt3r::ee::F;
    // The impulse includes a timer sample, but the final integration
    // and both saturation branches are independently checkable.
    for(size_t i=0;i<wheels.size();i+=3) {
        const F x=F::raw(wheels[i]),v=F::raw(wheels[i+1]),previous=F::raw(wheels[i+2]);
        if((x.bits&0x7fffffff)>0x3f800000 || (previous.bits&0x7fffffff)>0x3f800000 ||
           (v.bits&0x7f800000)==0x7f800000)return false;
        if(v==F{} && (x==F(1.f) || x==F(-1.f)))continue;
        if(x!=previous+v*F::raw(0x3c888888))return false;
    }
    return true;
}

void RideLog::GhostStart::restore_wheels(Bytes& bike)const {
    for(size_t i=0;i<wheels.size();++i)wr32(bike,offsets[i],wheels[i]);
}

RideLog::File RideLog::file(const tour::Events& events,bool ghost)const {
    check(!steps.empty() && steps.size()<=kLimit && (!ghost || has_lap()));
    File f;
    const auto& p=plan;
    f.game="tt";
    f.race=p.event;
    f.course=p.track;
    f.laps=p.laps;
    f.mode=p.mode_name();
    f.submode=p.submode();
    f.time_ms=ghost?best:time;
    if(!picture.empty())f.picture=picture;
    const auto add=[&](const string& model,int color){
        for(auto& [key,entry]:events.bikes)if(entry.model==model) {
            check(color>=0 && color<entry.paints);
            f.cars.push_back({key,u32(color)});
            return;
        }
        throw FormatError("Unrecognized replay motorcycle");
    };
    add(p.model,p.paint);
    if(p.split())add(p.second,p.second_paint);
    else for(size_t i=0;i<p.grid.size();++i)add(p.grid[i],p.paints.at(i));

    IniDocument d;
    if(events.release.region!="us")d.set("run","region",events.release.region);
    if(p.course_start)d.set("run","start",p.photo && p.photo_start?"photo":"course");
    if(p.line_start)d.set("run","placement","tt");
    if(p.solo_recording)d.set("run","field","solo");
    if(p.school_ghost_slot)d.set("run","field","school-ghost");
    if(p.class_grip)d.set("run","grip","class");
    if(p.behavior) {
        // Earlier readers must reject the ride rather than simulate its inputs with stock rules.
        const bool extended=p.event_minutes || p.event_catch_up>=0 || p.entries()>4;
        d.set("run","equipment",extended?"event-v2":"event-v1");
        if(extended)d.set("run","event_options",pack(p.event_minutes,p.event_catch_up));
        p.behavior->write(d,"preset.");
    } else if(p.event_setup)d.set("run","equipment","entered");
    if(p.from_garage() && p.garage_condition)d.set("run","condition","garage");
    if(!p.qualifying_pool.empty())d.set("run","qualifying_pool",p.qualifying_pool);
    if(p.strict_judgment)d.set("run","judgment","strict");
    if(p.active_steering)d.set("run","active_steering",pack(p.active_steering));
    if(p.steering_type[0] || p.steering_type[1])
        d.set("run","steering_type",pack(p.steering_type[0],p.steering_type[1]));
    if(p.event_rules)d.set("run","competition",p.split()?pack(p.handicap,p.boost,p.tire_damage):
        p.row_limits && (!p.event.empty() || (p.timed() && !p.photo))?"event_limits":"event");
    if(p.arcade_penalty>=0)d.set("run","arcade",pack(p.arcade_penalty,p.tire_damage));
    // Entry order also determines input, rider and collision order.
    // Preserve slots separately so a pole start does not move the ports.
    if(!p.places.empty()) {
        string grid;
        for(int place:p.places)grid+=char('0'+place);
        d.set("run","grid",grid);
    }
    // A recorded custom round plays as a standalone ride. Its grid is
    // captured above and it never opens or advances a career championship.
    d.set("run","rules",pack(int(p.mode),p.level,p.penalty,p.signs,p.standing,p.championship && !p.behavior,p.line,p.photo));
    d.set("run","controls",pack(p.manual,p.manual2,p.separate,p.auto_tuck));
    if(p.split())d.set("run","controls2",pack(p.separate2,p.auto_tuck2));
    d.set("run","lap",pack(steps.size(),time,best,first,last));
    check(countdown.size()<=kMaxHold);
    if(!countdown.empty())d.set("run","hold",pack(countdown.size()));
    if(p.plates!=std::array{-1,-1,-1,-1})
        d.set("run","plates",pack(p.plates[0],p.plates[1],p.plates[2],p.plates[3]));
    d.set("run","tune",setup(p.tune));
    if (const auto& a=p.arcade; a!=tour::ArcadeTune{})
        d.set("run","quick_tune",pack(a.front,a.rear,a.other,a.power,a.weight,a.speed));
    outfit(d,"rider",p.gear);
    for(size_t i=1;i<f.cars.size();++i)if(auto& suit=p.rider_gear[i-1])outfit(d,pack(i),*suit);
    const auto text=d.serialize();
    f.other.emplace_back(kSetup,Bytes(text.begin(),text.end()));
    if(ghost)f.other.emplace_back(kGhost,Bytes{1});
    if(replay_ghost) {
        check(has_lap() && replay_ghost->lap==lap() && first && p.allows_lap_ghost() && !p.solo_recording &&
              (p.mode==Mode::TimeTrial || p.mode==Mode::Free) && replay_ghost->valid());
        const auto& springs=replay_ghost->wheels;
        Bytes start(4*springs.size());
        for(size_t i=0;i<springs.size();++i)wr32(start,4*i,springs[i]);
        f.other.emplace_back(kGhostStart,std::move(start));
    }
    // 32-byte GT4R native port frames preserve the clutch and additional
    // controls. One run length, one rejoin mask, then one or two ports.
    Bytes data;
    const size_t size=p.split()?65:33;
    std::array<u8,65> request{};
    size_t base=0;
    for(const auto* sequence:{&countdown,&steps})for(const auto& step:*sequence) {
        request[0]=step.reset;
        step.ports[0].to_bytes(request.data()+1);
        if(p.split())step.ports[1].to_bytes(request.data()+33);
        if(!data.empty() && data[base]<255 && !std::memcmp(data.data()+base+1,request.data(),size))++data[base];
        else {
            base=data.size();
            data.push_back(1);
            data.insert(data.end(),request.begin(),request.begin()+size);
        }
    }
    f.other.emplace_back(kPads,std::move(data));
    // Seek and replay run the rider without a second programmable
    // ghost. Reproduce 3A2D6C at the same input boundary, even when
    // neighboring pads were compressed into a single run.
    Bytes wheels;
    for(size_t i=0;i<steps.size();++i)if(steps[i].ghost_advance) {
        wheels.resize(wheels.size()+4);
        wr32(wheels,wheels.size()-4,u32(i));
    }
    if(!wheels.empty())f.other.emplace_back(kWheels,std::move(wheels));
    return f;
}

RideLog RideLog::read(const tour::Events& book,const File& f) {
    RideLog log;
    auto& p=log.plan;
    const auto* header=f.section(kSetup);
    const auto* pads=f.section(kPads);
    check(f.game=="tt" && header && pads && !header->empty() && header->size()<65536);
    check(!f.cars.empty() && f.cars.size()<=size_t(tt::race::kMaxField) && f.laps>0 && f.laps<=999);
    const auto d=IniDocument::parse({reinterpret_cast<const char*>(header->data()),header->size()});
    if(d.get("run","region").value_or("us")!=book.release.region)
        throw FormatError("This replay belongs to a different Tourist Trophy release.");
    auto get=[&](const string& key){return d.get("run",key).value_or("");};
    int mode;
    size_t n;
    // Early TTS1 recordings ran up from a fixed 60 m. Preserve their input boundary.
    p.photo_start=get("start")=="photo";
    check(get("start").empty() || get("start")=="course" || p.photo_start);
    p.course_start=p.photo_start || get("start")=="course";
    check(get("placement").empty() || get("placement")=="tt");
    p.line_start=get("placement")=="tt";
    check(get("grip").empty() || get("grip")=="class");
    p.class_grip=get("grip")=="class";
    const bool extended=get("equipment")=="event-v2";
    if(extended) {
        unpack(get("event_options"),p.event_minutes,p.event_catch_up);
        check(p.event_minutes>=0 && p.event_minutes<=gt3r::data::kModEventMaxTimeLimit &&
              p.event_catch_up>=-1 && p.event_catch_up<=1);
    } else check(f.cars.size()<=4 && get("event_options").empty());
    if(extended || get("equipment")=="event-v1") {
        std::string why;
        p.behavior=gt3r::rules::read(d,"preset.",why);
        check(why.empty());
        if(!p.behavior)p.behavior=std::make_shared<const gt3r::rules::Book>();
        check(!p.behavior->stops && !p.behavior->refuel_dl_s);
        for(const auto& entry:p.behavior->cars)check(!entry.change_at);
    } else check(get("equipment").empty() || get("equipment")=="entered");
    p.event_setup=get("equipment")=="entered" || bool(p.behavior);
    p.qualifying_pool=get("qualifying_pool");
    check(get("judgment").empty() || get("judgment")=="strict");
    p.strict_judgment=get("judgment")=="strict";
    if(const auto steering=get("active_steering");!steering.empty()) {
        unpack(steering,p.active_steering);
        check(p.active_steering<=3);
    }
    if(const auto types=get("steering_type");!types.empty()) {
        unpack(types,p.steering_type[0],p.steering_type[1]);
        check(p.steering_type[0]<=2 && p.steering_type[1]<=2);
    }
    unpack(get("rules"),mode,p.level,p.penalty,p.signs,p.standing,p.championship,p.line,p.photo);
    check((!p.photo || mode==int(Mode::Free)) && (!p.photo_start || p.photo));
    unpack(get("controls"),p.manual,p.manual2,p.separate,p.auto_tuck);
    if(auto other=get("controls2");!other.empty())unpack(other,p.separate2,p.auto_tuck2);
    else {
        // Old split-screen runs used player one's brake and tuck settings.
        p.separate2=p.separate;
        p.auto_tuck2=p.auto_tuck;
    }
    if(const auto numbers=get("plates");!numbers.empty()) {
        unpack(numbers,p.plates[0],p.plates[1],p.plates[2],p.plates[3]);
        for(int value:p.plates)check(value>=-1 && value<=104);
    }
    unpack(get("lap"),n,log.time,log.best,log.first,log.last);
    check(mode>=0 && mode<=int(Mode::Free) && p.level>=0 && p.level<=4 && p.penalty>=0 && p.penalty<=3600);
    check(n>0 && n<=kLimit && log.first<=log.last && log.last<=n);
    p.mode=Mode(mode);
    check(!p.behavior || (p.mode==Mode::Single && !p.photo && f.race.empty() && !p.championship));
    const auto field=get("field");
    check(field.empty() || (f.cars.size()==1 && !p.photo &&
          ((field=="solo" && (p.mode==Mode::Free || p.mode==Mode::TimeTrial)) ||
           (field=="school-ghost" && p.mode==Mode::License))));
    p.solo_recording=field=="solo";
    p.school_ghost_slot=field=="school-ghost";
    check(get("condition").empty() || (p.from_garage() && get("condition")=="garage"));
    p.garage_condition=get("condition")=="garage";
    // Older recordings ran stock tires, even if tire_idx had been changed.
    if(auto tune=get("quick_tune");!tune.empty()) {
        auto& a=p.arcade;
        unpack(tune,a.front,a.rear,a.other,a.power,a.weight,a.speed);
        const auto tire=[](int kind){return kind>=0 && kind<=4;};
        check((p.quick_tune() || p.split()) && tire(a.front) && tire(a.rear) && tire(a.other));
        check(a.valid_levels());
        if(p.split())check(a.front==a.rear && !a.power && !a.weight && !a.speed);
    }
    const auto competition=get("competition");
    p.event_rules=!competition.empty();
    if(p.event_rules && p.split()) {
        unpack(competition,p.handicap,p.boost,p.tire_damage);
        check(p.handicap>=-1000 && p.handicap<=1000 && p.boost>=0 && p.boost<=2 &&
              p.tire_damage>=0 && p.tire_damage<=2);
    } else check(!p.event_rules || competition=="event" || competition=="event_limits");
    p.row_limits=competition=="event_limits";
    if(const auto arcade=get("arcade");!arcade.empty()) {
        check(p.event_rules && (p.mode==Mode::Single || p.mode==Mode::Duel));
        unpack(arcade,p.arcade_penalty,p.tire_damage);
        check(p.arcade_penalty>=0 && p.arcade_penalty<=2 && p.tire_damage>=0 && p.tire_damage<=2);
    }
    check(!f.course.empty() && f.course.size()<128 && f.course.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==string::npos);
    p.track=f.course;
    p.laps=f.laps;
    p.event=f.race;
    p.gear=outfit(d,"rider",book);
    p.tune=setup(get("tune"));
    p.opponents=int(f.cars.size())-1;
    if(const string grid=get("grid");!grid.empty()) {
        check(((p.mode==Mode::Championship && p.championship) || p.behavior) && grid.size()==f.cars.size());
        for(char c:grid) {
            const int k=c-'0';
            check(k>=0 && k<int(grid.size()) && std::find(p.places.begin(),p.places.end(),k)==p.places.end());
            p.places.push_back(k);
        }
    }
    check(!p.split() || f.cars.size()==2);
    if(!p.qualifying_pool.empty()) {
        check(p.event_setup && p.mode==Mode::Practice && book.contains(p.qualifying_pool));
        const auto& round=book.event(p.qualifying_pool);
        check(!round.test() && !round.challenge() && round.data.course==p.track &&
              round.data.grid==int(f.cars.size()));
    } else check(!p.timed() || f.cars.size()==1 || (p.mode==Mode::Practice && f.cars.size()==2));
    check((p.mode==Mode::License || p.mode==Mode::Challenge || p.mode==Mode::Championship)==!p.event.empty());
    if(!p.event.empty()) {
        const auto& test=book.event(p.event);
        check(test.test()==(p.mode==Mode::License) && test.challenge()==(p.mode==Mode::Challenge));
        check(test.data.course==p.track && test.data.grid==int(f.cars.size()));
    }
    for(size_t i=0;i<f.cars.size();++i) {
        const auto& c=f.cars[i];
        auto it=book.bikes.find(c.label);
        check(it!=book.bikes.end() && c.paint<u32(it->second.paints));
        const auto& model=it->second.model;
        if(i==0)p.model=model,p.paint=int(c.paint);
        else {
            if(d.get(pack(i),"suit"))p.rider_gear[i-1]=outfit(d,pack(i),book);
            if(p.split())p.second=model,p.second_paint=int(c.paint);
            else p.grid.push_back(model),p.paints[i-1]=int(c.paint);
        }
    }
    size_t hold=0;
    if(!get("hold").empty())unpack(get("hold"),hold);
    check(hold<=kMaxHold && (!hold || p.rules(book).standing || p.event.empty()));
    const size_t size=p.split()?66:34;
    check(pads->size()%size==0 && pads->size()/size<=n+hold && (pads->size()/size)*255>=n+hold);
    log.countdown.reserve(hold);
    log.steps.reserve(n);
    for(size_t i=0;i<pads->size();i+=size){
        const u8* b=pads->data()+i;
        const int count=b[0];
        check(count && log.steps.size()+log.countdown.size()+count<=n+hold && b[1]<(p.split()?4:2));
        Step step;
        step.reset=b[1];
        for(int j=0;j<(p.split()?2:1);++j){
            auto& pad=step.ports[j];
            pad=motion::PadFrame::from_bytes(b+2+j*32);
            check(pad.count<=16 && std::abs(int(pad.steer))<=4096 && pad.throttle<=4096 &&
                pad.brake<=4096 && pad.back<=4096 && pad.third<=4096);
        }
        const size_t prep=std::min<size_t>(hold-log.countdown.size(),count);
        check(!prep || !step.reset);
        log.countdown.insert(log.countdown.end(),prep,step);
        log.steps.insert(log.steps.end(),count-prep,step);
    }
    check(log.steps.size()==n && (!f.section(kGhost) || log.has_lap()));
    if(const auto* start=f.section(kGhostStart)) {
        check(log.has_lap() && log.first && p.allows_lap_ghost() && !p.solo_recording &&
              (p.mode==Mode::TimeTrial || p.mode==Mode::Free));
        GhostStart ghost{log.lap()};
        check(start->size()==4*ghost.wheels.size());
        for(size_t i=0;i<ghost.wheels.size();++i)ghost.wheels[i]=rd32(*start,4*i);
        check(ghost.valid());
        log.replay_ghost=ghost;
    }
    if(const auto* wheels=f.section(kWheels)) {
        check((p.mode==Mode::TimeTrial || p.mode==Mode::Free) && p.grid.empty());
        check(!wheels->empty() && wheels->size()%4==0 && wheels->size()/4<=n);
        size_t minimum=0;
        for(size_t i=0;i<wheels->size();i+=4) {
            const auto at=rd32(*wheels,i);
            check(at>=minimum && at<n);
            log.steps[at].ghost_advance=true;
            minimum=at+1;
        }
    }
    log.picture=f.picture;
    return log;
}

RideLog RideLog::load(const tour::Events& book,const string& path) {
    auto f=gt3r::File::open(path);
    check(f && f->size()>=16 && f->size()<=recording::max_bytes);
    return decode(book,f->read_at(0,f->size()));
}

RideLog RideLog::decode(const tour::Events& book,gt3r::ByteSpan bytes) {
    check(recording::bounded(bytes));
    return read(book,File::decode(bytes));
}

void RideLog::save(File& file,const string& directory,const string& path,const string& title) {
    namespace fs=std::filesystem;
    using namespace std::chrono;
    const auto dir=fs::path(directory)/"replays";
    if(!gt3r::host_make_dir(dir.string()))throw FormatError("Cannot open the replay directory");
    const auto stamp=duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
    auto dest=path.empty()?dir/("tt-"+std::to_string(stamp)+".ttrp"):fs::path(path);
    check(dest.extension()==".ttrp" && dest.parent_path().lexically_normal()==dir.lexically_normal());
    file.title=title;
    save_file(dest.string(),file.encode());
}
} // namespace tt::game
