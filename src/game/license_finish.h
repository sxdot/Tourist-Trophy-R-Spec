#pragma once

#include "game/screens.h"
#include "game/visual.h"
#include "gt4r/race/license_scene.h"

namespace tt::game {
// The staff and their camera belong to the section. The bike they see
// after the fade is separate from the run still going into the replay.
class LicenseFinish {
    struct Parked {
        motion::Machine bike;
        RiderState rider,passenger;
    };
    std::unique_ptr<gt4r::race::LicenseScene> staff;
    std::unique_ptr<Parked> parked;
public:
    void begin(App&,const Ride&,const tt::race::Session&,const CourseScene&,const BikeRig&);
    void result(bool passed) {if(staff)staff->set_result(passed);}
    void step(const tt::race::Session&,BikeVisual&);
    bool camera(ViewPose&)const;
    const motion::Machine* bike()const {return parked?&parked->bike:nullptr;}
    float brightness()const {return staff?staff->brightness():1.f;}
    void draw(Items& items) {if(staff)staff->add_items(items);}
};
} // namespace tt::game
