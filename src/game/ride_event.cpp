#include "game/ride_event.h"
#include "base/file.h"
#include "game/data/mod_events.h"
#include <algorithm>
#include <random>

namespace tt::game {
using gt3r::FormatError;
void RideRound::apply(Ride& run)const {
    run.track=course;
    run.laps=laps;
    run.event_minutes=minutes;
    run.event_catch_up=catch_up;
    if(wear>=0)run.tire_damage=wear;
    run.grid=grid;
    run.opponents=int(grid.size());
    run.paints=paints;
    run.places=places;
    run.standing=standing;
    run.behavior=behavior;
    run.penalty=0;
    run.arcade_penalty=0;
}

bool RideEvent::accepts(const std::string& label)const {
    return allowed.empty() || std::find(allowed.begin(),allowed.end(),label)!=allowed.end();
}

std::vector<RideEvent> read_presets(const Catalog& db,const gt3r::ModInfo& mod,const std::string& file,gt3r::u32 seed) {
    const auto bytes=gt3r::read_host_file(file);
    if(!bytes || bytes->size()>256*1024)throw FormatError("Cannot read event or file exceeds 256 KiB");
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()),bytes->size());
    std::string why;
    const auto event=gt3r::data::parse_mod_event(text,mod.id,&why);
    if(!event)throw FormatError(why);
    if(event->game!="tt")return {};
    if(event->license || event->drivetrain || event->aspiration || event->car_class || event->limits.any_entry())
        throw FormatError("Use [entry] allowed to specify eligible TT bikes");
    const auto& title=gt3r::data::mod_event_title(*event,db.events.language);
    std::vector<RideEvent> presets;
    std::mt19937 random(seed);
    for(size_t index=0;index<event->races.size();++index) {
        const auto& r=event->races[index];
        const auto course=db.track(r.course);
        if(std::find(db.circuits.begin(),db.circuits.end(),course)==db.circuits.end() || r.section)
            throw FormatError("Choose a full TT circuit");
        if(r.skill>=0)throw FormatError("Use the rider settings in [raceN.rules] for TT");
        if(r.rules) {
            if(r.rules->refuel_dl_s || r.rules->stops)throw FormatError("TT has no refuelling or service stops");
            for(const auto& car:r.rules->cars)if(car.change_at)throw FormatError("TT has no rider changes");
            if(r.rules->source.serialize().size()>48*1024)throw FormatError("Event exceeds the recording limit");
        }
        if(!index || !event->championship) {
            auto& item=presets.emplace_back();
            item.title=title;
            item.championship=event->championship;
            if(item.championship)item.points=event->points;
            else if(event->races.size()>1)item.title+=" "+std::to_string(index+1);
            for(const auto& label:event->allowed)item.allowed.push_back(db.bikes[db.bike(label)].label);
        }
        auto& rounds=presets.back().rounds;
        auto& p=rounds.emplace_back();
        p.course=r.course;
        p.laps=r.laps;
        p.minutes=event->limits.time_limit(index);
        p.wear=r.wear;
        p.catch_up=r.catch_up;
        p.standing=r.start==0;
        // Even a grid-only event must be identifiable in a recording.
        p.behavior=r.rules?r.rules:std::make_shared<const gt3r::rules::Book>();
        if(event->championship && !r.opponents.empty())throw FormatError("Use one [field] for a championship");
        if(rounds.size()>1) {
            // Points, driver rules and results all refer to original entry IDs.
            const auto& first=rounds.front();
            if(r.cars>=0 && r.cars!=int(first.grid.size()))throw FormatError("Keep the championship field size fixed");
            p.grid=first.grid;
            p.paints=first.paints;
            continue;
        }
        const auto& opponents=r.opponents.empty()?event->field:r.opponents;
        const int count=r.cars<0?std::min(int(opponents.size()),RidePlan::max_opponents):r.cars;
        if(count>RidePlan::max_opponents)throw FormatError("TT supports up to five opponents");
        if(count && opponents.empty())throw FormatError("Add opponent bike labels to the field");
        if(!count && event->championship)throw FormatError("A championship needs opponents");
        std::vector<std::pair<std::string,int>> pool;
        for(const auto& entry:opponents) {
            const auto& bike=db.bikes[db.bike(entry.label)];
            const auto paint=entry.color==0xffffffffu?0:entry.color;
            if(paint>=bike.paints)throw FormatError("Unknown paint on "+entry.label);
            pool.emplace_back(bike.model,int(paint));
        }
        p.places=gt3r::data::mod_event_places(count,r.place);
        for(int i=0;i<count;++i) {
            const size_t slot=size_t(i)%pool.size();
            if(!slot && !r.grid)std::shuffle(pool.begin(),pool.end(),random);
            p.grid.push_back(pool[slot].first);
            p.paints[i]=pool[slot].second;
        }
    }
    return presets;
}
} // namespace tt::game
