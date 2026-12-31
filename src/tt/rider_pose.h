#pragma once

#include "tt/bike_session.h"
#include "tt/bike_rig.h"
#include "tt/rider_targets.h"
#include "tt/rider_feet.h"
#include "tt/rider_arms.h"
#include "tt/rider_controls.h"
#include "tt/rider_torso.h"
#include "tt/rider_gaze.h"
#include "tt/rider_gesture.h"
#include "tt/rider_knee.h"
#include "tt/rider_shift.h"
#include "tt/rider_stride.h"
#include "tt/rider_velocity.h"

namespace tt {
// A separate controller per rider. Springs run on physics ticks so
// multiple viewports and render rates never advance the rider twice.
struct SeatHistory {
    fall::SeatShift shift{};
    fall::SeatImpact impact{};
    stride::Seat walk{};
    std::array<FootReturn,2> feet{};
    DirtFeet dirt{};
    riding::Arms arms{};
    riding::Controls controls{};
    riding::Torso torso{};
    std::array<posture::V3,2> boots{}; // velocities at J+D8/F0
    fall::RiderGaze gaze{};
    fall::RiderGesture gesture{};
    posture::F head_turn_rate{},opening{};
    // 3AD418/28/38. Placement defaults precede the reset-tick reach solve.
    posture::F pitch{},limit=posture::F::raw(0x3fc90fda),torso_length=posture::F::raw(0x3f800000);
    std::int32_t hint=-1; // J+C4C, current road triangle for the wall sweep
    fall::KneeSpread knee_spread{};
    std::array<posture::V3,2> knees{};
    std::array<posture::F,2> shank_rate{},heel_rate{},knee_angle{};
};

// 3BDD78 keeps the first closest eligible slot.
struct NearestBike {
    bool found=false;
    posture::V3 position{};
};
NearestBike nearest_bike(const motion::Field& field,unsigned slot,posture::V3 from);

class RiderPose {
    posture::F neck_angle{};
public:
    Form form;
    SeatHistory history{};
    posture::V3 seat_base(const BikeRig& rig)const;
    int height=175;
    bool tandem=false,passenger=false;
    RidingRecord pose;
    void clear();
    void observe(const posture::Skeleton& previous);
    void update(const motion::Machine& bike,const BikeRig& rig,const motion::Field* field,
                const fall::SeatedMotion& movement,posture::V3 base,
                posture::V3 velocity,posture::F signed_speed,std::uint32_t& seed,bool placed,
                posture::V3 driver_shift={});
};
} // namespace tt
