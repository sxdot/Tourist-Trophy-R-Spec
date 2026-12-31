#include "game/route.h"
#include "tt/race_session.h"
#include "tt/race_grid.h"
#include "gt4r/menu/race_natives.h"
#include "gt4r/race/race_flow.h"
#include "base/log.h"
#include <algorithm>

namespace tt::game {
using std::string;

Ride RaceProjects::career_ride(const menu::RaceRequest& q) {
    card.collect();
    auto& book=db->events;
    auto& user=card.profile;
    if(!card.active())throw FormatError("No active rider for Tourist Trophy mode");
    Ride r;
    r.mode=q.sequence=="practice"?Mode::Practice:Mode::Free;
    r.track=q.course;
    r.separate=user.separate;
    r.auto_tuck=user.auto_tuck;
    r.manual=q.manual!=0;
    r.opponents=0;
    r.photo=q.sequence=="photo_drive";
    r.demo=q.sequence=="race_view";

    r.championship=q.sequence=="championship";
    string id=q.race.starts_with("lt")?book.release.region+q.race:q.race;
    const bool solo=q.sequence=="practice" || q.sequence=="freerun" || r.photo;
    string bike=user.selected;
    bool stock=false;
    if(q.sequence=="practice" && q.overwrite_enemy_num>0) {
        // Free Race is an open practice with one opponent. FreeBattleRoot
        // writes a GENERIC_CAR and paint to entry 1, after choosing a track.
        if(q.entries.size()<2)throw FormatError("Missing Free Race opponent");
        const auto& other=db->bikes.at(db->bike(q.entries[1]));
        r.opponents=1;
        r.grid.push_back(other.model);
        r.paints[0]=q.entry_paints.size()>1?std::clamp(q.entry_paints[1],0,int(other.paints)-1):0;
    }
    if(!solo) {
        const tour::Series* series=nullptr;
        if(r.championship) {
            for(auto& s:book.series)if(s.championship==id || s.id==id ||
                std::find(s.rounds.begin(),s.rounds.end(),id)!=s.rounds.end()){series=&s;break;}
            if(!series)throw FormatError("Missing championship "+id);
            if(!user.cup.series.empty() && user.cup.series!=series->id)
                throw FormatError("An earlier championship is still in progress");
            id=series->rounds.at(user.cup.round);
        }
        const auto& event=book.event(id);
        r.event=id;
        r.mode=event.test()?Mode::License:event.challenge()?Mode::Challenge:Mode::Championship;
        r.track=event.data.course;
        r.laps=std::max(1,event.data.laps);
        stock=event.test() || event.challenge() || r.demo;
        if(event.test() || event.challenge()) {
            bike=event.grid.at(0).car;
            int color=event.challenge()?q.paint:event.grid.at(0).paint;
            r.paint=std::clamp(color,0,book.bikes.at(bike).paints-1);
        }
        if(!series || user.cup.series.empty()) {
            tt::race::GridBike player{bike,r.paint};
            if(!stock) {
                player.paint=user.selected_paint;
                player.plate=user.garage.at(bike).at(player.paint).plate;
            }
            auto& random=tt::race::grid_random();
            const auto grid=r.demo?tt::race::preview_grid(*host.db(),event,random)
                                  :tt::race::draw_grid(*host.db(),event,player,event.data.grid-1,random);
            if(r.demo) {
                // race_view uses RaceArcadeDemoInformation. There is
                // no reserved entry or equipment from the garage.
                bike=grid.front().car;
                r.paint=grid.front().paint;
            }
            tour::List entries;
            std::vector<int> colors;
            for(size_t i=0;i<grid.size();++i) {
                entries.push_back(grid[i].car);
                colors.push_back(grid[i].paint);
                r.plates.at(i)=grid[i].plate;
                if(i) {
                    r.grid.push_back(book.bikes.at(grid[i].car).model);
                    r.paints.at(i-1)=grid[i].paint;
                }
            }
            if(series) {
                // TT 3494A8 takes 3493E8 -> 3760D8 -> 376120 on a
                // fresh draw. Keep the opponents in order, player last.
                // Saving the grid makes the *next* visit a retained one.
                r.places=gt4r::race::grid_places(entries.size(),0);
                card.begin(series->id,entries,std::move(colors),r.plates);
            }
        } else {
            // 3493E8 saves the first grid. 3494A8 / 3495C8 copy it
            // back by entry number, even if qualification changed order.
            bike=user.cup.riders.front();
            for(size_t i=1;i<user.cup.riders.size();++i) {
                r.grid.push_back(book.bikes.at(user.cup.riders[i]).model);
                r.paints.at(i-1)=user.cup.paints.at(i);
            }
            r.plates=user.cup.plates;
        }
        r.opponents=int(r.grid.size());
        if(series)r.series_points=user.cup.points;
    }
    r.model=book.bikes.at(bike).model;
    if(!stock) {
        r.paint=r.championship?user.cup.paints.front():user.selected_paint;
        const auto& entry=user.garage.at(bike).at(r.paint);
        r.tune=entry.active();
        r.plates[0]=entry.plate;
    }
    if(!r.demo && !r.photo)r.record=[this,cup=r.championship,name=r.track](const tour::Finish& finish){
        auto award=card.record(finish,cup,name);
        if(offer.mode==Mode::Championship)standings(finish,award);
        return award;
    };
    return r;
}

void RaceProjects::qualify() {
    // 1118C8..1119F0 replaces RaceChampionship with RaceFreePractice,
    // then rebuilds the grid only when the player has a complete lap.
    Ride run=offer;
    run.mode=Mode::Practice;
    run.championship=false;
    run.qualifying_pool=run.event;
    run.event.clear();
    run.places.clear();
    run.record={};
    run.keep={};
    run.qualify=[this](const std::vector<gt3r::s64>& laps){
        if(!laps.empty() && laps[0]>0)offer.places=gt4r::race::qualify_places(laps); // 348EB8
        if(trace_ui())LOG_INFO("TT qualifying time=%lld grid=%d",static_cast<long long>(laps.at(0)),offer.places.at(0)+1);
        grid();
    };
    track.reset();
    playing=true;
    push(ride(host,std::move(run),parts));
}

void RaceProjects::standings(const tour::Finish& f,const tour::Award& a) {
    auto& w=menu::quick_work(runtime.game());
    const auto n=f.places.size();
    const auto old=w.rows;
    const auto start=[&](size_t i){return offer.places.empty()?(i?i-1:n-1):size_t(offer.places.at(i));};
    for(size_t i=0;i<n;++i) {
        const bool retired=f.failed && !i;
        const auto place=f.failed?(retired?int(n):f.places[i]-int(f.places[i]>f.places[0])):f.places[i];
        auto& row=w.rows.at(place-1);
        row=old.at(start(i));
        row.time_ms=i<f.times.size() && f.times[i]?f.times[i]:menu::QuickWork::kNoTime;
        if(offer.championship) {
            row.weight=retired?0:tour::Championship::points_for(place);
            row.power=a.points.at(i);
        }
        if(!i)w.set("playerGridNumber",place-1);
    }
    w.set("IsSessionFinished",1);
    w.set("SeriesRank",a.overall-1);
    w.set("cursorPosition",0);
}

void RaceProjects::next_event() {
    auto next=request;
    if(offer.mode==Mode::License) {
        auto& exams=db->events.licenses;
        auto it=std::find(exams.begin(),exams.end(),offer.event);
        if(it==exams.end() || (it-exams.begin())%10==9)return return_to_parent();
        // NEXT_RACE ends the old visit just like EXIT (114580..11459C).
        card.close_visit();
        const auto& test=db->events.event(*++it);
        next.race=test.data.label.substr(2);
        next.car=test.grid.front().car;
        next.paint=std::max(0,test.grid.front().paint);
        next.course=test.data.course;
        runtime.game().major_menu_widget="item"+std::to_string((it-exams.begin())%10);
    }else if(offer.championship && !card.profile.cup.series.empty()){
        next.race=db->events.cup(card.profile.cup.series).championship;
    }else return return_to_parent();
    track.reset();
    runtime.game().race=next;
    prepare(std::move(next));
}
} // namespace tt::game
