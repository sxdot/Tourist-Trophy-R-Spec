#pragma once

#include "tt/rider_launch.h"
#include "tt/rider_walls.h"
#include "tt/rider_writeback.h"

namespace gt4r::sim {class RoadGround;}

namespace tt::fall {

// 3BBE08..3BC3C4. Both surface pairs come from the same two options.
// The ground callback is optional. Its argument is the center of mass,
// before the one-meter offset for the road query at 34B5B0.
struct Scene {
    Plane ground{posture::axis_y(),F{}};
    std::function<Plane(V3)> lookup;
    walls::EdgeQuery edges;
    std::int32_t hint=-1;
    Surface surface{F::raw(0x3e4ccccc),F::raw(0x3c449ba5)};
    Surface barrier=surface;
    bool detail=true;
    bool launch_wall(const WallProbe& probe) const;
    // 3B27BC..3B2848 queries below the detached rider, not the bike.
    void locate(const gt4r::sim::RoadGround& road,V3 origin);
    void road(const gt4r::sim::RoadGround& ground,const gt4r::sim::collide::Walls& walls);
    Rate rate{F::raw(0x3c888888),F::raw(0x3eb33333),posture::f(5),
              F::raw(0x41de38e3),F::raw(0x4116cbe3)};
};

struct Doll {
    using Bodies=std::array<Body,nodes.size()>;
    using Planes=std::array<Plane,nodes.size()>;
    Bodies body{};
    Head head{};
    JointState joints{};
    LimbClock clock{};
    int state=-1;
    F state_time{};
    unsigned substeps=0;
    walls::Point previous{};

    LaunchResult initialize(const posture::Skeleton& seated,const LaunchInput& input,
                            const WallQuery& wall={});
    // Reread the displayed skeleton at the start of each step. Velocities
    // and the pending forces from the previous joint pulls stay with us.
    void advance(posture::Skeleton& skeleton,const Scene& scene);
    Planes ground_planes(const Scene& scene) const;
    void integrate(const Scene& scene,const Planes& planes,walls::Detector& detector);
    void probes(walls::Detector& detector) const;
private:
    F settling(const ContactHits& hits,bool detail);
};

} // namespace tt::fall
