#include "game/ride_parts.h"
#include "gt4r/app/app.h"

namespace tt::game {
RideParts::Source RideParts::Source::of(gt4r::App& app) {
    const auto& gpu=*app.gpu();
    return {app.mods_generation(),gt3r::texture_pack::current_pack(),gpu.compressed_format(),gpu.ray_tracing()};
}
bool RideParts::Source::operator==(const Source& other)const {
    // Compare owners. A new pack can have the address of one already freed.
    return mods==other.mods && format==other.format && ray_tracing==other.ray_tracing &&
           !pictures.owner_before(other.pictures) && !other.pictures.owner_before(pictures);
}

// The riding form is not listed. It belongs to the simulation, which starts again.
RideParts::Mount::Mount(std::string bike,const Outfit& kit,int color,int plate,bool two,bool per_pixel):
    model(std::move(bike)),outfit(kit.suit,kit.helmet,kit.gloves,kit.boots,kit.pants,kit.height),
    paint(color),number(plate),tandem(two),reflections(per_pixel) {}

std::unique_ptr<BikeVisual> RideParts::take(size_t slot,const Mount& wanted) {
    if(slot>=riders.size())return {};
    auto bike=std::move(riders[slot]);
    if(!(mounts[slot]==wanted))return {};
    // BikeVisual::update puts back everything else with the start of a ride.
    bike->lighting={};
    bike->body_matrix=bike->fork_matrix={};
    return bike;
}
} // namespace tt::game
