#pragma once
#include "tt/bike_setup.h"
#include "tt/progress.h"

namespace tt::tour {
// Each slider belongs to a particular part, whose row owns the range.
// Keep zero as the profile's "use the bike's own default" sentinel.
struct Adjustment {
    const char* name;
    int Tune::*setting;
    int low,high,stock,offset;
    bool pair=false;
    int value(const Tune& tune) const {
        return tune.*setting ? std::clamp(tune.*setting,low,high) : stock;
    }
};
std::vector<Adjustment> adjustments(gt4r::db::SpecDb&,const gt4r::sim::Equipment&);
struct PartChoices {
    int Tune::*setting;
    int stock;
    std::vector<int> categories;
};
// Display names of the tires fitted to this entry, front then rear. Empty if unavailable.
std::array<const char*,2> fitted_tires(gt4r::db::SpecDb&,const gt4r::sim::Equipment&);
// Standard and optional categories listed for this individual bike.
// The save stores category + 1. Zero leaves the stock part in place.
std::array<PartChoices,3> part_choices(gt4r::db::SpecDb&,const gt4r::sim::Equipment& stock);
// The live menu uses three GT4R CarRecord sheets. Persist only rider edits
// and resolve catalog categories against the same bike on the next boot.
Tune changes(gt4r::db::SpecDb&, const gt4r::sim::Equipment& stock, const gt4r::sim::Equipment& sheet);
gt4r::sim::Equipment apply(gt4r::db::SpecDb&,const gt4r::sim::Equipment& stock,const Tune&);
// Arcade settings belong to the run. They never change a garage sheet.
// The menu uses zero-based tire categories here. Other entrants retain
// the initial choice after a player changes Quick Tune. In Battle the
// other entry has a separate selection.
struct ArcadeTune {
    int front=-1,rear=-1,other=-1;
    int power=0,weight=0,speed=0;
    bool operator==(const ArcadeTune&) const=default;
    bool valid_levels()const {
        return power>=-20 && power<=20 && weight>=-10 && weight<=10 && speed>=0 && speed<=255;
    }
    void fit(gt4r::db::SpecDb&,gt4r::sim::Equipment&,bool player)const;
};
// Both physics and the two sound banks read the fitted equipment.
gt4r::sim::Equipment fitted_bike(gt4r::db::SpecDb&,const std::string& label,const Tune&,
                                 ArcadeTune arcade={},bool player=true);
gt4r::sim::Spec prepared(gt4r::db::SpecDb&,const std::string& label,const Tune&,
                         ArcadeTune arcade={},bool player=true);
} // namespace tt::tour
