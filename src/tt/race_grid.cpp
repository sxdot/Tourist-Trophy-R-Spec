#include "tt/race_grid.h"
#include "tt/bike_setup.h"
#include "gt4r/sim/ai/entrant.h"
#include "gt4r/sim/ai/grid.h"
#include <algorithm>

namespace tt::race {
using gt4r::sim::ai::RaceRandom;

RaceRandom& grid_random() {
    // 370820 initializes +584580 once. 5357F8 uses the Online variant.
    static RaceRandom stream(RaceRandom::kStart,true);
    return stream;
}

static std::vector<GridBike> fill_grid(gt4r::db::SpecDb& db,const tour::Event& event,
                                       std::vector<GridBike> grid,int draws,RaceRandom& random) {
    using gt3r::ee::int_to_f;
    using gt3r::ee::to_int;
    const auto& pool=event.grid;
    const auto first=grid.size();
    if(draws<0 || draws>4-int(first) || pool.empty() ||
       (!first && (!draws || event.test() || event.challenge())))
        throw gt3r::FormatError("Invalid TT starting grid for "+event.data.label);
    if(event.test() || event.challenge()) {
        // RaceTrainingInformation 388088 / 114AE8. Slot zero comes from
        // the selection. Later slots take their own rows, clamped to the
        // last. No draws, even when an opponent's paint is unspecified.
        if(event.challenge())grid.front().plate=0;
        for(int i=1;i<=draws;++i) {
            const auto& row=pool[std::min(size_t(i),pool.size()-1)];
            grid.push_back({row.car,std::max(0,row.paint)});
        }
        return grid;
    }
    if(!draws)return grid;

    // 37A958, 36E990 and 3493E8 all pass entry zero to 370788.
    // In 3704E8 the starting index spans the entire pool. Entries for the
    // same GENERIC_CAR as the player begin marked used. When all rows
    // have been used, take the randomly selected row without advancing.
    for(const auto& drawn:gt4r::sim::ai::draw_pool(pool,draws,random,first?grid.front().car:std::string{}))
        grid.push_back({drawn.car,drawn.paint});

    // 3CB2D0. Include the player's chosen paint when weighing the
    // remaining candidates and draw in entry order, before the plates.
    std::vector<gt4r::sim::Equipment> equipment;
    for(const auto& bike:grid) {
        auto& parts=equipment.emplace_back(stock_bike(db,bike.car));
        parts.set_b(0x18,gt3r::u8(bike.paint));
    }
    gt4r::sim::ai::choose_paints(db,equipment,[&]{return random.next().host();});
    for(size_t i=0;i<grid.size();++i)grid[i].paint=equipment[i].b(0x18);

    // 3CB420 / 535758. Reject a collision with any assigned number,
    // including the player's. A rejection consumes another draw.
    for(size_t i=first;i<grid.size();++i) {
        auto& bike=grid[i];
        int plate;
        do plate=to_int(int_to_f(5)+int_to_f(95)*random.next());
        while(std::any_of(grid.begin(),grid.end(),[&](const GridBike& b){return b.plate==plate;}));
        bike.plate=plate;
    }
    return grid;
}
std::vector<GridBike> draw_grid(gt4r::db::SpecDb& db,const tour::Event& event,GridBike player,
                                int opponents,RaceRandom& random) {
    return fill_grid(db,event,{std::move(player)},opponents,random);
}

std::vector<GridBike> preview_grid(gt4r::db::SpecDb& db,const tour::Event& event,RaceRandom& random) {
    // RaceArcadeDemoInformation 3398D8 clears +2D0. Its slot 14
    // (339A00) passes first=0 and exclude=-1 to the same drawer.
    return fill_grid(db,event,{},event.data.grid,random);
}
} // namespace tt::race
