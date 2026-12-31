#pragma once
#include "game/project.h"
#include "game/ride_parts.h"
#include "tt/card.h"
#include <random>
#include "game/bike_stage.h"
#include "gt4r/menu/game.h"

namespace tt::game {
// The original projects yield MGame race parameters, then MQuickWork
// commands. Keep the same VM and menu stack on both sides of a ride.
class RaceProjects:public ProjectScreen {
    std::string quick_page, parent_project;
    // A closing ride leaves its course and bikes here for the quick page behind it.
    const std::shared_ptr<RideParts> parts=std::make_shared<RideParts>();
    std::unique_ptr<TrackScreen> track;
    bool playing=false,options=false,setting=false,loading_ghost=false,watching=false,developing=false;
    bool attracting=false;
    bool demonstration(bool first);
    std::shared_ptr<const RideLog> latest,best;
    void preferences(Ride&);
    void replay_file(bool lap);
    void load_recording(const std::string&);
    std::shared_ptr<const RideLog> demo_recording(const std::string& slot,bool school) const;
    bool saved_replay(const std::string&,gt3r::ByteSpan disc_data={});
    void replay_flags();
    std::mt19937 random{std::random_device{}()};
    Ride make_grid(const menu::RaceRequest&);
    Ride career_ride(const menu::RaceRequest&);
    void next_event();
    void prepare(menu::RaceRequest);
    menu::RaceRequest request;
    gt3r::u32 visit_best=menu::kNoTime;
    tour::Distance last_distance;
    void refresh_best();
    void grid();
    void standings(const tour::Finish&,const tour::Award&);
    void qualify();
    std::optional<Ride> lesson_movie(bool background);
    void present();
    void command();
    void return_to_parent(bool retire=false);
protected:
    BikeStage stages;
    tour::Card card;
    Ride offer;
    bool theater_only=false;
    explicit RaceProjects(App&);
    Ride build_ride(const menu::RaceRequest&);
    bool exit(const std::string& name)override;
    bool between_projects()override;
    void changed()override;
    void paint(const Widget&,menu::Project*,const std::string&,const menu::Rect&,const SDL_FRect&,float)override;
};
} // namespace tt::game
