#pragma once

#include "tt/bike_motion.h"
#include "gt4r/sim/rules_near.h"

namespace tt::motion {
// Directed tables with a column per bike (six on the disc, see
// tools/big_grid.patch). Diagonal values are inputs, normally zero. Keep inactive entries untouched when bikes leave the race.
using Pairs=gt4r::sim::rules::NearPairs;
struct Traffic {
    std::array<gt4r::sim::rules::NearExtra,Pairs::kCars> driver{};
    std::array<F,Pairs::kCars> draft{};
    Pairs pairs;
};
bool excluded(const Input& b);
Traffic traffic(std::span<const Input> bikes,Pairs pairs,F lap,u8 rule);

struct MovingPart {
    u8 mode,side;
    F position,offset;
};
MovingPart speed_part(const Input& b);
} // namespace tt::motion
