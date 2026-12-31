#pragma once

#include "tt/bike_setup.h"
#include "tt/ride_log.h"
#include "tt/motorcycle.h"
#include "gt4r/audio/race_sound.h"
#include "gt4r/menu/game_settings.h"
#include "gt4r/sim/showroom.h"
#include "vfs/vfs.h"
#include <functional>

namespace gt4r::photo::film {struct Film;}
namespace tt::online {struct Round; class Race;}
namespace tt::game {
using gt4r::db::CarEntry;
using gt4r::db::CourseEntry;

struct Bike : CarEntry {
    float ps = 0; // replay card
    int power = 0; // opponent matching, in HP
    int weight = 0, gears = 0, cc = 0;
    bool racing = false;
    std::string short_name;

    // The garage's stock figures use the full TT curve. Some works bikes
    // have no published rating, even though the race has an engine model.
    gt4r::sim::EngineFigures engine;
    int display_power(gt4r::menu::GameState::Unit unit) const;
    std::string power_label(gt4r::menu::GameState::Unit unit) const;
    std::string torque_label(gt4r::menu::GameState::Unit unit) const;
    std::string gearbox() const { return gears ? std::to_string(gears) + "-speed" : "CVT"; }
};

struct Catalog {
    Catalog(gt4r::db::SpecDb& db, gt3r::Vfs& vfs);
    void read_courses(gt4r::db::SpecDb& db, gt3r::Vfs& vfs);
    tour::Events events;
    std::vector<Bike> bikes;
    std::vector<CourseEntry> tracks;
    std::vector<size_t> circuits;
    std::map<std::string,std::string> enemy_bikes;
    bool courses_only=false; // the bikes are older than the courses (rescan_courses)
    size_t bike(const std::string& name) const;
    size_t track(const std::string& name) const;
    std::vector<size_t> opponents(size_t player, int count) const;
};

gt3r::Bytes required(gt3r::Vfs&, const std::string& path);
Motorcycle painted_bike(gt3r::Vfs&,gt3r::ByteSpan file,gt3r::ByteSpan colors,int paint,int lod=0,int number=-1,bool frame_alpha=false);
std::vector<Motorcycle> painted_levels(gt3r::Vfs&,gt3r::ByteSpan file,gt3r::ByteSpan colors,int paint,int first,int count,
                                       int number=-1,bool frame_alpha=false);
Motorcycle motorcycle(gt3r::Vfs&, const Bike&, int paint, bool showroom, bool frame_alpha = false);
std::string compact_name(std::string name);

struct Ride : RidePlan {
    std::shared_ptr<const online::Round> online;
    std::function<void(std::string)> online_exit;
    std::function<void(const online::Race&)> online_frame; // each displayed frame of an online ride
    bool demo=false,theater=false,attract=false,attract_dive=false,best_shot=false,replay_split=true;
    bool school_preview=false; // guide or last ride behind Quick, never a scored attempt
    bool halves()const{return split() && (!replay || replay_split);}
    gt4r::menu::GameState* game=nullptr;
    std::weak_ptr<gt4r::ProgramRandom> random; // script runtime's timed draws
    std::shared_ptr<const gt4r::photo::film::Film> develop;
    std::optional<gt4r::menu::GameSettings> settings;
    std::vector<int> series_points; // +5454 at race entry, indexed by rider
    std::vector<int> points_by_place; // empty uses TT's own points table
    std::function<tour::Award(const tour::Finish&)> record;
    std::function<void(std::shared_ptr<const RideLog>,bool)> keep;
    std::function<void(const std::vector<gt3r::s64>&)> qualify;
    std::function<void(tour::Distance)> measure;
    std::shared_ptr<const RideLog> replay,ghost;
};

void race_options(Ride&,gt4r::menu::GameState&);

} // namespace tt::game
