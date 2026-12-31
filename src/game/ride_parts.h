#pragma once

#include "game/visual.h"
#include "formats/texture_pack.h"
#include <tuple>

namespace gt4r { class App; }
namespace tt::game {
// What takes long to load for a ride and stays the same while riding: the course,
// the bikes and their riders. A ride leaves them here when it closes. The next ride
// of the same visit takes each part it would otherwise load again, and the others
// are let go before it loads its own.
struct RideParts {
    // The app's state that goes into every model.
    struct Source {
        gt3r::u32 mods=0;
        std::weak_ptr<const gt3r::texture_pack::Pack> pictures;
        render::BlockFormat format{};
        bool ray_tracing=false;
        static Source of(gt4r::App&);
        bool operator==(const Source&)const;
    } source;
    // The arguments of CourseScene.
    struct Place {
        std::string track;
        int section=-1;
        bool operator==(const Place&)const=default;
    } place;
    // The arguments of BikeVisual, by entry. Its lights and shadow also depend on the course.
    struct Mount {
        std::string model;
        std::tuple<std::string,std::string,std::string,std::string,std::string,int> outfit;
        int paint=0,number=-1;
        bool tandem=false,reflections=false;
        Mount(std::string model,const Outfit&,int paint,int number,bool tandem,bool reflections);
        bool operator==(const Mount&)const=default;
    };
    std::vector<Mount> mounts;
    std::unique_ptr<CourseScene> scene;
    std::vector<std::unique_ptr<BikeVisual>> riders; // after the course they point to

    // The bike of entry `slot` as it was loaded. Null when it was another one, which is then gone.
    std::unique_ptr<BikeVisual> take(size_t slot,const Mount&);
};
} // namespace tt::game
