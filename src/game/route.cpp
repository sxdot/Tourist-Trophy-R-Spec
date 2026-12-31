#include "game/route.h"
#include "tt/bike_engine.h"
#include "tt/race_grid.h"
#include "tt/tuning.h"
#include "game/photo.h"
#include "gt4r/menu/race_natives.h"
#include "gt4r/sim/quick_tune.h"
#include "tt/ride_options.h"
#include "base/log.h"
#include <algorithm>
#include <cmath>

namespace tt::game {
RaceProjects::RaceProjects(App& app):ProjectScreen(app),stages(app),card(runtime,data,db->events,*app.db(),app.games_dir()) {}

Ride RaceProjects::build_ride(const menu::RaceRequest& q) {
    Ride out=make_grid(q);
    const auto entry=[&](size_t slot,const std::string& model) {
        const auto& label=db->bikes.at(db->bike(model)).label;
        return data.race_gear(slot,label,[this]{return random();});
    };
    out.gear=entry(0,out.model);
    if(out.mode==Mode::Battle)out.rider_gear[0]=entry(1,out.second);
    else for(size_t i=0;i<out.grid.size();++i)out.rider_gear.at(i)=entry(i+1,out.grid[i]);
    return out;
}

Ride RaceProjects::make_grid(const menu::RaceRequest& q) {
    if(q.sequence!="time_trial" && q.sequence!="single_race" && q.sequence!="split_battle")return career_ride(q);
    Ride out;
    out.track=q.course;
    const auto& bike=db->bikes.at(db->bike(q.car));
    out.model=bike.model;
    out.paint=std::max(0,q.paint);
    out.manual=q.manual!=0;
    // 10CE70 / 10D108 / 10DF48. tire_idx applies to the initial
    // Arcade field. Battle uses tire_idx_2p for the other player.
    out.arcade.front=out.arcade.rear=q.tire;
    out.arcade.other=q.sequence=="split_battle"?q.tire_2p:q.tire;
    out.laps=std::clamp(q.laps,1,99);
    out.opponents=0;
    if(q.sequence=="time_trial")out.mode=Mode::TimeTrial;
    else if(q.sequence=="split_battle") {
        battle_options(out,runtime.game(),q.manual!=0,q.manual_2p!=0);
        if(trace_ui())LOG_INFO("TT battle laps=%d handicap=%d boost=%d wear=%d",
            out.laps,out.handicap,out.boost,out.tire_damage);
        out.second=db->bikes.at(db->bike(q.car_2p)).model;
        out.second_paint=std::max(0,q.paint_2p);
    } else if(q.sequence=="single_race") {
        // The disc's SettingPopup hides GT4's difficulty control. A
        // scripted override can still supply explicit entries and colors.
        const auto* race=q.race.starts_with("tt_a_") && db->events.contains(q.race)
            ?&db->events.event(q.race):db->events.arcade(bike.label);
        const int count=q.overwrite_enemy_num>0?q.overwrite_enemy_num:
            race?race->data.grid-1:bike.racing?3:1;
        out.opponents=std::clamp(count,1,3);
        out.mode=out.opponents==1?Mode::Duel:Mode::Single;
        const auto grid=race && !race->grid.empty()?
            tt::race::draw_grid(*host.db(),*race,{bike.label,out.paint},out.opponents,tt::race::grid_random()):
            std::vector<tt::race::GridBike>{};
        const auto fallback=grid.empty()?db->opponents(db->bike(q.car),out.opponents):std::vector<size_t>{};
        for(int i=0;i<out.opponents;++i) {
            const auto slot=size_t(i+1);
            // 10CB30 -> 10C100 replaces scripted entries after the ordinary
            // draw, including their paint and the stock number field.
            const bool custom=i<q.overwrite_enemy_num && slot<q.entries.size() && !q.entries[slot].empty();
            const size_t choice=custom?db->bike(q.entries[slot]):grid.empty()?fallback.at(i):db->bike(grid.at(slot).car);
            const auto& rival=db->bikes.at(choice);
            if(custom || grid.empty()) {
                const int paint=custom && slot<q.entry_paints.size()?q.entry_paints[slot]:0;
                out.paints[i]=std::clamp(paint,0,std::max(0,int(rival.paints)-1));
            } else {
                out.paints[i]=grid[slot].paint;
                out.plates[slot]=grid[slot].plate;
            }
            out.grid.push_back(rival.model);
        }
    } else throw FormatError("Unrecognized TT race "+q.sequence);
    return out;
}

void RaceProjects::refresh_best() {
    auto& w=menu::quick_work(runtime.game());
    if(request.sequence=="time_trial" || request.sequence=="freerun")w.set("BestTime",visit_best);
    else if(!offer.event.empty())w.set("BestTime",card.profile.result(offer.event).best);
    else {
        const auto& records=card.profile.records_by_course;
        const auto it=records.find(offer.track);
        w.set("BestTime",it!=records.end() && it->second?int(it->second):menu::QuickWork::kNoTime);
    }
}

void RaceProjects::grid() {
    auto& g=runtime.game();
    auto& w=menu::quick_work(g);
    w.rows.clear();
    for(size_t index=0;index<=offer.grid.size();++index) {
        const auto slot=offer.quick_slot(index);
        const auto& model=slot?offer.grid.at(slot-1):offer.model;
        const auto& b=db->bikes.at(db->bike(model));
        auto& row=w.rows.emplace_back();
        row.car=b.label;
        row.paint=slot?offer.paints.at(slot-1):offer.paint;
        auto& parts=*host.db();
        auto s=offer.quick_tune()?tt::stock_bike(parts,b.label):offer.equipment(parts,db->events,b.label,slot,offer.demo);
        const auto spec=tt::bike_spec(parts,s);
        auto tire=gt4r::db::part_row(parts,s.part(gt4r::sim::Equipment::FrontTire));
        row.tire=offer.quick_tune()?request.tire:tire.size()>0x3a?tire[0x3a]:request.tire;
        row.power=offer.quick_tune()?tt::arcade_power(parts,s,spec):gt3r::ee::to_int(tt::bike_figures(spec).ps);
        row.weight=spec.weight_kg();
    }
    w.set("playerGridNumber",int(offer.grid.size()));
    w.set("numberOfEntries",int(w.rows.size()));
    w.set("Laps",offer.laps);
    w.set("IsBSpec",0);
    w.set("IsASpec",1);
    replay_flags();
    w.course_label=offer.track;
    w.race_label=offer.mode==Mode::License?request.race:offer.event.empty()?request.race:offer.event;
    w.set("QuickTuneTransmission",offer.manual);
    if(offer.quick_tune()) {
        // TT 10D29C..10D35C. The popup edits a working copy. Cancel
        // leaves these fields alone and OK publishes them for the next run.
        auto& parts=*host.db();
        const auto gears=gt4r::sim::quick_tune_gears(parts,tt::stock_bike(parts,w.rows.back().car));
        w.set("IsQuickTuned",0);
        w.set("IsDryCourse",1);
        w.set("QuickTuneWeightLevel",0);
        w.set("QuickTunePowerLevel",0);
        w.set("QuickTuneFrontTireType",offer.arcade.front);
        w.set("QuickTuneRearTireType",offer.arcade.rear);
        w.set("QuickTuneGearMaxSpeed",gears.value);
        w.set("QuickTuneGearMaxSpeedMin",gears.min);
        w.set("QuickTuneGearMaxSpeedMax",gears.max);
        w.set("QuickTuneRidingFormType",offer.gear.form.type);
    }
    refresh_best();
    menu::fill_player_car(runtime,w,w.rows.back().car);
    w.set("carCategory",db->bikes.at(db->bike(offer.model)).racing);
    if(!offer.event.empty()) {
        const auto& e=db->events.event(offer.event);
        if(offer.mode==Mode::Championship)w.set("IsASpec",e.level<=card.profile.license());
        constexpr const char* keys[]{"goldTime","silverTime","bronzeTime"};
        for(int i=0;i<3;++i)w.set(keys[i],e.data.target_ms[i]?int(e.data.target_ms[i]):menu::QuickWork::kNoTime);
    }
    if(offer.championship) {
        const auto& cup=card.profile.cup;
        const auto& series=db->events.cup(cup.series);
        w.set("SessionNumber",int(cup.round));
        w.set("IsFinalSession",cup.round+1==series.rounds.size());
        // A returning series (1115BC, 111B10) sorts by whole kg / whole
        // PS. Keep a fresh draw and any timed qualifying order. 111F60
        // writes the point totals into getPower after placing the entries.
        auto entries=w.rows;
        std::rotate(entries.begin(),entries.end()-1,entries.end());
        if(offer.places.empty()) {
            std::vector<gt3r::s32> kg,ps;
            for(auto& entry:entries){kg.push_back(entry.weight);ps.push_back(entry.power);}
            offer.places=menu::championship_grid_places(kg,ps);
        }
        for(size_t i=0;i<entries.size();++i) {
            entries[i].power=cup.points.at(i);
            const auto place=offer.places.at(i);
            w.rows.at(place)=entries[i];
            if(trace_ui())LOG_INFO("TT championship row=%d slot=%d bike=%s points=%d paint=%d plate=%d",
                                    place+1,int(i),w.rows.at(place).car.c_str(),entries[i].power,
                                    cup.paints.at(i),int(offer.plates.at(i)));
        }
        w.set("playerGridNumber",offer.places.at(0));
        if(trace_ui())LOG_INFO("TT series %s round=%d grid=%d total=%d final=%d",cup.series.c_str(),
                int(cup.round)+1,offer.places.at(0)+1,cup.points.at(0),int(w.get("IsFinalSession")));
    }
}

std::optional<Ride> RaceProjects::lesson_movie(bool background) {
    if(offer.mode!=Mode::License)return {};
    // 114378..1143A4 keeps the live recording for the next Quick
    // background. A separate best run can still be saved as a ghost.
    auto log=background && latest?latest:demo_recording(offer.event,true);
    if(background && latest && trace_ui())
        LOG_INFO("TT School preview last ride %s frames=%zu",offer.event.c_str(),
                 latest->countdown.size()+latest->steps.size());
    if(!log)return {};
    Ride movie;
    static_cast<RidePlan&>(movie)=log->plan;
    movie.replay=std::move(log);
    movie.demo=true;
    movie.school_preview=background;
    // 376390 reserves the second entry until this School visit ends.
    movie.school_ghost_slot=bool(best || offer.ghost);
    preferences(movie);
    return movie;
}

void RaceProjects::present() {
    // 114738 starts recorder mode 2 before running quick-license.
    if(!track) {
        if(auto movie=lesson_movie(true))track=ride(host,std::move(*movie),parts);
        else track=ride(host,offer,parts);
    }
    runtime.game().next_sequence.clear();
    start(quick_page);
}

void RaceProjects::return_to_parent(bool retire) {
    auto& g=runtime.game();
    // The finished project is still the owner of this command until
    // the rider update succeeds, including a requested series retirement.
    if(card.active() && (request.sequence=="freerun" || request.sequence=="practice" || request.sequence=="photo_drive")) {
        using Course=tour::Card::Course;
        const auto kind=request.sequence=="practice"?Course::Practice:offer.photo?Course::Photo:Course::FreeRun;
        card.close_course(kind,offer.track,visit_best,last_distance);
    } else {
        const bool event=offer.mode==Mode::Championship && request.sequence!="race_view";
        card.close_visit(event?last_distance:tour::Distance{},retire);
    }
    if(g.quick_work)g.quick_work->take_command();
    playing=false;
    track.reset();
    *parts={};
    quick_page.clear();
    g.during_quick_menu=false;
    g.last_sequence=request.sequence;
    g.next_sequence.clear();
    g.next_menu_project=parent_project;
    g.next_menu_arg.clear();
    start(parent_project);
}

void RaceProjects::command() {
    auto& g=runtime.game();
    auto& w=menu::quick_work(g);
    if(playing) {
        replay_flags();
        refresh_best();
        if(quick_page.empty())return return_to_parent();
        playing=false;
        return present();
    }
    if(setting) {
        card.checkpoint();
        setting=false;
        const auto& bike=db->bikes.at(db->bike(offer.model));
        offer.tune=card.profile.garage.at(bike.label).at(offer.paint).active();
        g.next_menu_arg.clear();
        grid();
        return present();
    }
    if(options) {
        options=false;
        g.pending_replay.reset();
        if(loading_ghost && !g.replay_file.empty())load_recording(g.replay_file);
        loading_ghost=false;
        g.card_action=0;
        g.replay_file.clear();
        g.next_menu_arg.clear();
        preferences(offer);
        replay_flags();
        return present();
    }
    const auto action=w.command;
    if(trace_ui())LOG_INFO("TT command %s",action.c_str());
    if(action=="COMMAND_NEXT_RACE")return next_event();
    if(action=="COMMAND_EXIT" || action=="COMMAND_RETIRE_CHAMPIONSHIP")
        return return_to_parent(offer.championship && action=="COMMAND_RETIRE_CHAMPIONSHIP");
    w.take_command();
    const bool qualifying=action=="COMMAND_FREE_QUALIFY" && offer.championship;
    if(action=="COMMAND_DEMONSTRATION" && offer.mode==Mode::License) {
        // 1143DC reloads the guide, 114410 clears canReplay.
        latest.reset();
        // 1143D8 plays with the recording's controls and form. Leave
        // this visit's scored plan intact when the guide returns.
        if(auto movie=lesson_movie(false)) {
            track->prepare_run(*movie);
            playing=true;
            return push(std::move(track));
        }
        Ride guide=offer;
        guide.demo=true;
        preferences(guide);
        track->prepare_run(guide);
        playing=true;
        return push(std::move(track));
    }
    if(qualifying || action=="COMMAND_START" || action=="COMMAND_DEMONSTRATION") {
        if(offer.mode==Mode::License || offer.mode==Mode::Challenge)latest.reset();
        offer.demo=action=="COMMAND_DEMONSTRATION" || request.sequence=="race_view";
        if(offer.quick_tune()) {
            // 10D398 / 10E1D0 always transfer transmission and the
            // 175 cm preset, and consume a confirmed tune once.
            offer.manual=w.get("QuickTuneTransmission")!=0;
            offer.gear.form=riding::form(riding::preset(w.get("QuickTuneRidingFormType")));
            offer.gear.height=175;
            if(w.get("IsQuickTuned")) {
                auto& a=offer.arcade;
                a.front=w.get("QuickTuneFrontTireType");
                a.rear=w.get("QuickTuneRearTireType");
                a.power=w.get("QuickTunePowerLevel");
                a.weight=w.get("QuickTuneWeightLevel");
                a.speed=w.get("QuickTuneGearMaxSpeed");
                w.set("IsQuickTuned",0);
            }
        } else {
            // 1116C4 and 111928 both call 10C8F8. The quick page can
            // select a different form after the grid has been built.
            offer.gear.form=data.gear().form;
        }
        preferences(offer);
        if(qualifying)return qualify();
        if(offer.mode==Mode::License)offer.school_ghost_slot=bool(best || offer.ghost);
        if(!offer.demo && !offer.photo && best && offer.settings->ghost && (!offer.ghost || best->best<offer.ghost->best))offer.ghost=best;
        track->prepare_run(offer);
        playing=true;
        return push(std::move(track));
    }
    if((action=="COMMAND_REPLAY" || action=="COMMAND_BEST_SHOT") && latest) {
        Ride movie;
        static_cast<RidePlan&>(movie)=latest->plan;
        movie.replay=latest;
        if(offer.mode==Mode::License)movie.school_ghost_slot=bool(best || offer.ghost);
        movie.best_shot=action=="COMMAND_BEST_SHOT";
        preferences(movie);
        track->prepare_run(movie);
        playing=true;
        return push(std::move(track));
    }
    if(action=="COMMAND_SAVE_REPLAY" || action=="COMMAND_SAVE_GHOST") {
        replay_file(action=="COMMAND_SAVE_GHOST");
        return;
    }
    if(action=="COMMAND_LOAD_GHOST") {
        loading_ghost=options=true;
        g.replay_file.clear();
        g.ghost_course=offer.track;
        g.ghost_car=db->bikes.at(db->bike(offer.model)).label;
        g.next_menu_arg="MODE_LOAD_BESTLAP_REPLAY";
        return start("labomode");
    }
    if(action=="COMMAND_SETTINGS" && card.active()) {
        setting=true;
        start("setting");
        return;
    }
    if(action=="COMMAND_OPTION") {
        options=true;
        start("option");
        return;
    }
    return_to_parent();
}

void RaceProjects::prepare(menu::RaceRequest q) {
    // 107640 sets this across the whole race sequence, including
    // nested Options, setup and file pickers. 14A3A0 exposes it to scripts.
    runtime.game().during_quick_menu=true;
    request=std::move(q);
    const auto draw=random;
    try { offer=build_ride(request); }
    catch(const tour::WriteError&) {
        random=draw; // Retry the same draw if the initial series save failed.
        throw;
    }
    // 10DED4 / 110A04 reset the quick page once per visit, not per ride.
    visit_best=menu::kNoTime;
    if(request.sequence=="freerun" || request.sequence=="practice" || request.sequence=="photo_drive" ||
       (offer.mode==Mode::Championship && !offer.demo))
        offer.measure=[this](tour::Distance d){last_distance=d;};
    if(!offer.demo && (request.sequence=="time_trial" || request.sequence=="freerun")) {
        offer.record=[this,course=offer.track,free_run=request.sequence=="freerun"](const tour::Finish& finish) {
            card.trial(finish,course,visit_best,free_run);
            return tour::Award{};
        };
    }
    if(request.sequence=="license")card.start_license();
    if(offer.mode==Mode::Championship && !offer.championship && !offer.demo)card.start_event();
    latest.reset();
    best.reset();
    offer.keep=[this](auto log,bool can_replay) {
        if(!offer.photo && log->has_lap() && (!best || log->best<best->best))best=log;
        latest=can_replay?std::move(log):nullptr;
    };
    preferences(offer);
    quick_page=menu::quick_project(request.sequence);
    if(offer.mode==Mode::Challenge)quick_page="quick-challenge";
    if(offer.photo)quick_page="quick-photo";
    runtime.game().quick_work.reset();
    grid();
    if(quick_page.empty()) {
        playing=true;
        push(ride(host,offer,parts));
    } else present();
}

bool RaceProjects::between_projects() {
    if(playing || watching || developing || setting || options)return false;
    if(quick_page.empty())return true;
    const auto& action=menu::quick_work(runtime.game()).command;
    return action=="COMMAND_EXIT" || action=="COMMAND_RETIRE_CHAMPIONSHIP";
}

// 10A1B8, 3FAC98. The title's timeout and its Cancel both enter
// this sequence. GT4R runs the configuration's setNextDemo and keeps
// the movie counter and the replay playlist across visits to the title.
bool RaceProjects::demonstration(bool first) {
    auto& g=runtime.game();
    if(first) {
        g.major_menu_project=g.next_menu_project.empty()?"arcade":g.next_menu_project;
        g.last_menu_project=runtime.project()?runtime.project()->name():"arcade";
        g.last_sequence=g.next_sequence;
    }
    g.next_sequence.clear();
    const bool skipped=g.menu_result=="terminate";
    watching=false;
    for(auto step=menu::autodemo_step(runtime,first);step;step=menu::autodemo_step(runtime,false)) {
        attracting=true;
        g.menu_result.clear();
        if(!step->replay.empty()) {
            if(trace_ui())LOG_INFO("TT attract replay phase=%u",g.demonstration.title_phase);
            if(saved_replay(step->replay,step->disc_data))return true;
            continue; // Invalid recording. Consume this attempt like a missing file.
        }
        if(trace_ui())LOG_INFO("TT attract %s %s",step->project.c_str(),step->arg.c_str());
        g.next_menu_arg=step->arg;
        start(step->project);
        g.next_menu_project.clear();
        g.next_menu_arg.clear();
        return true;
    }
    attracting=false;
    if(skipped)runtime.note_input();
    if(g.next_menu_project.empty())g.next_menu_project=g.major_menu_project;
    if(trace_ui())LOG_INFO("TT attract return %s",g.next_menu_project.c_str());
    return runtime.advance();
}

bool RaceProjects::exit(const std::string& name) try {
    if(playing || !quick_page.empty()) { command();return true; }
    auto& g=runtime.game();
    if(attracting)return demonstration(false);
    if(developing) {
        developing=false;
        g.develop_film.clear();
        g.next_sequence="photo_labo";
        return runtime.advance();
    }
    if(g.next_sequence=="photo_develop") {
        try {
            auto film=Shoot::develop(*db,g.develop_film);
            preferences(film);
            auto run=ride(host,std::move(film));
            developing=true;
            push(std::move(run));
        } catch(const std::exception& e) {
            LOG_WARN("Opening TT film: %s",e.what());
            g.next_sequence="photo_labo";
            runtime.advance();
        }
        return true;
    }
    if(watching) {
        watching=false;
        // 10AD00: only end code 2 stops a live list. A missing file
        // counts toward the list's skip limit in play_list_next.
        const bool quit=g.menu_result=="terminate";
        g.menu_result.clear();
        if(menu::play_list_next(runtime,false,quit))return saved_replay(g.replay_file);
        g.next_sequence="load_replay";
        return runtime.advance();
    }
    if(g.next_sequence=="replay")return saved_replay(g.replay_file);
    if(theater_only)return ProjectScreen::exit(name);
    if(auto q=runtime.race_request()) {
        if(q->sequence=="autodemo")return demonstration(true);
        parent_project=g.major_menu_project;
        if(parent_project!="ttmode" && parent_project!="arcade")
            parent_project=runtime.project()?runtime.project()->name():"arcade";
        if(trace_ui())LOG_INFO("TT request %s %s",q->sequence.c_str(),q->race.c_str());
        // Preserve the last qualifying or round distances through
        // COMMAND_NEXT_RACE. The parent menu starts a new visit here.
        last_distance={};
        prepare(*q);
        return true;
    }
    // Confirming the setup dialog unloads the setting project before
    // returning to Home. Save the selected sheet at this transition too.
    if(card.active() && runtime.project() &&
       (runtime.project()->name()=="ttmode" || runtime.project()->name()=="setting"))card.checkpoint();
    if(runtime.advance())return true;
    return ProjectScreen::exit(name);
} catch(const tour::WriteError& ex) {
    if(!card.active())throw;
    LOG_WARN("TT menu save blocked: %s",ex.what());
    save_failed([this]{card.keep_in_memory();});
    return true;
}
void RaceProjects::changed(){if(track)track->scenic_step();}
void RaceProjects::paint(const Widget& w,menu::Project* project,const std::string& page,const menu::Rect& at,const SDL_FRect& dst,float alpha) {
    if(track && w.is("SceneViewFace"))track->scenic_draw(*ui,dst);
    else if(w.is("ModelViewFace"))stages.draw(w,project,page,at,dst,alpha,data.fitted());
    else if(w.is("CarFace"))stages.draw(w,project,page,at,dst,alpha,data.gear());
    else ProjectScreen::paint(w,project,page,at,dst,alpha);
}
} // namespace tt::game
