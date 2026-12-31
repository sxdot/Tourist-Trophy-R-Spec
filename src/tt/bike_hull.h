#pragma once

#include "tt/bike_motion.h"
#include "gt4r/race/posture_math.h"
#include "gt4r/sim/ground.h"

namespace tt::motion {
using gt4r::race::posture::V3;
using gt4r::race::posture::Mat3;

// Only the geometric result is used by the motorcycle body.
struct Plane {
    V3 normal;
    F d,fraction;
    int triangle=-1;
};
Plane segment(const gt4r::course::Runway& r,V3 start,V3 end);
struct Hull {
    V3 position;
    Mat3 orientation;
    V3 velocity,spin;
    V3 rates;
    bool touching=false;
    unsigned sweeps=0,crossings=0,downward=0;
    F impulse;
};

// 42A420. Pose at collision manager +464, previous transform at
// +1DD0, model points in their own local coordinate system.
Hull hull_step(const Input& b,Record pose,Record previous,Record model,const gt4r::sim::RoadGround& ground);
} // namespace tt::motion
