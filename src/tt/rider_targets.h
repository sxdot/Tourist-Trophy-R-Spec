#pragma once

#include "gt4r/race/posture_solver.h"

namespace tt {
namespace posture = gt4r::race::posture;

// The 0x140-byte TT riding record is distinct from GT4's car DriverRecord.
// The caller supplies lengths from the selected rider's skeleton.
struct RidingRecord {
    std::array<posture::F, 80> values{};
    posture::F at(gt4r::u32 off) const { return values.at(off / 4); }
    void put(gt4r::u32 off, posture::V3 v) {
        values[off / 4] = v.x;
        values[off / 4 + 1] = v.y;
        values[off / 4 + 2] = v.z;
    }
    static RidingRecord read(gt3r::ByteSpan data);
};

struct RiderTargets {
    posture::Controls controls;
    posture::Target target;
    posture::V3 look;
    posture::F minimum_pitch, maximum_pitch, pitch;
    posture::F head_turn;
};

// The upright, seated solver path from a riding record to world-space
// targets for inverse kinematics. A separated rider takes a different path.
RiderTargets rider_targets(const RidingRecord& record, const posture::Skeleton& skeleton);
// Reduced updates transport an existing skeleton from the old bike
// frame to the new one. Angles use TT record order and signs.
struct RiderFrame {
    posture::V3 origin;
    posture::V3 angles;
};
void carry_rider(posture::Skeleton& skeleton,const RiderFrame& previous,const RiderFrame& current);

// Solve in world space, preserving the dimensions of the supplied skeleton.
void solve_rider(posture::Skeleton& skeleton, const RiderTargets& targets);
} // namespace tt
