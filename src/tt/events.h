#pragma once

#include "gt4r/formats/db/race_events.h"
#include "tt/release.h"

#include <map>
#include <set>

namespace tt::tour {
using gt3r::u32;
using List = std::vector<std::string>;

// RACE stores the region prefix. Menu text keys omit it.
std::string license_key(const std::string& region, int level, int number);
int license_number(std::string_view key);

// Vehicle ids in the game's scripts and database are GENERIC_CAR labels.
// The file name is separate. Never use an index into a sorted menu as an id.
struct Vehicle {
    std::string label, model;
    int cc=0, paints=1;
    bool racing=false, variable_plate=false, no_wear=false;
    bool mod=false; // a mod's (tt/mod_bike.h): it may be gone the next time
};
struct Equipment {
    std::string model, name;
    int kind=0, maker=0;
    u32 id=0;
};
struct Reward {
    std::string condition, event, kind, item;
    List kit;
    int paint=-1; // dash in PresentData, resolved by its get_car script
    bool mod=false; // a mod bike's. Its number is not kept: it moves as mods come and go
    bool earned(int place,int class_medal) const;
};
struct Event {
    gt4r::db::RaceEvent data;
    std::vector<gt4r::db::Opponent> grid;
    std::string name, briefing;
    List allowed;
    int level=0;
    size_t unit=0; // Database row position used by the menu record, distinct from the row id.
    bool mod=false; // a mod bike's challenge: no unit, the menu keeps its record by the label
    int section=-1, speed=0, approach=0;
    int min_cc=0, max_cc=0;
    bool course_experience=true;
    bool accepts(const Vehicle& bike) const;
    bool test() const {return license_number(data.label)>0;}
    bool challenge() const {return data.label.starts_with("ttc01_");}
    bool timed() const {return data.target_ms[2]!=0;}
    bool overtake() const {return challenge() && !timed();}
    int medal(u32 ms) const;
};
struct Series {
    std::string title, id;
    List rounds;
    std::string championship;
};
class Events {
    std::map<std::string, Event> data_;
public:
    Events(gt4r::db::SpecDb& db, const gt4r::db::SpecDb::Reader& read);
    Release release;
    std::string language;
    // Race templates whose course is supplied by the menu.
    gt4r::db::RaceEvent photo_drive,free_run,time_trial;
    std::map<std::string,u32> course_ids;
    std::map<std::string,Vehicle> bikes;
    std::map<std::string,Equipment> gear;
    std::map<u32,std::string> equipment_ids;
    std::map<std::string,std::array<u32,6>> rider_sets;
    std::map<std::string,List> rider_assignment;
    List licenses, challenges, starter_gear;
    std::set<std::string> arcade_start,starters; // Boot.initAvailable and initGarage are independent
    std::set<std::string> no_experience; // COURSE +8 second digit, 2F0B38
    std::vector<Series> series;
    std::vector<Reward> prizes;
    std::array<std::string,4> classes{};
    const Event& event(const std::string& key) const;
    const Series& cup(const std::string& id) const;
    const Event* arcade(const std::string& label) const;
    bool contains(const std::string& key) const {return data_.contains(key);}
    std::string test(int level,int number) const {return license_key(release.region,level,number);}
};
} // namespace tt::tour
