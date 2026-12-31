#pragma once
#include "tt/bike_rules.h"
#include "gt4r/sim/ground.h"

namespace tt::motion {
using gt4r::sim::RoadGround;
struct ContactPatch {
    bool lost = false;
    bool notify = false;
    int off = 0;
    int pit = 0;
    bool operator==(const ContactPatch&) const = default;
};
// 30A7A8 / 311CC0. Slot 51 gates the bit, never the wheel counts.
void surface_status(Fields& state, int off, int pit, bool signal_pit);
// Resolve the axle probes in place in a native state record after the
// collision pass. The record is also b.state until the next phase.
ContactPatch find_ground(Fields& state, const Input& b, const RoadGround& ground, bool placing, bool signal_pit);
} // namespace tt::motion
