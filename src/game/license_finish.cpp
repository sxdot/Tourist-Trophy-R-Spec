#include "game/license_finish.h"
#include "tt/race_session.h"
#include "gt4r/race/sections.h"
#include "base/log.h"

namespace tt::game {
void LicenseFinish::begin(App& app,const Ride& ride,const tt::race::Session& race,
                          const CourseScene& course,const BikeRig& rig) {
    parked.reset();
    const int section=race.rules.section;
    if(ride.mode!=Mode::License || ride.demo || ride.replay || ride.school_preview || section<0) {
        staff.reset();
        return;
    }
    try {
        const auto sections=gt4r::race::road_sections(course.section(gt4r::course::kSlotRunway));
        const auto& places=sections.at(section).staff;
        if(places.empty()) {
            staff.reset();
            return;
        }
        if(!staff) {
            const auto& release=release_for_database(*app.db());
            staff=std::make_unique<gt4r::race::LicenseScene>(app.gpu(),
                required(*app.vfs(),"pit/TT_license_"+release.video));
            if(course.env().has_shadow)staff->set_shadow_shear(shadow_shear(course));
        }
        // GT4 places the crew beside the driver's seat and front wheels.
        // Use the saddle, bar ends and front axle of the mounted bike.
        gt4r::race::LicenseScene::CarSizes sizes;
        sizes.seat_x=rig.seats[1].x;
        sizes.seat_z=rig.seats[1].z;
        for(int i=0;i<2;++i) {
            sizes.wheel_x[i]=rig.local_grips[i].x;
            sizes.wheel_z[i]=rig.front_axle.z;
        }
        staff->start(places,sizes,[&ground=race.field.ground](float x,float z,float& y,render::Vec3* normal) {
            gt4r::sim::GroundHit hit;
            if(!ground.cast_down({x,1000,z},hit))return false;
            y=hit.point.y;
            if(normal)*normal={hit.normal.x,hit.normal.y,hit.normal.z};
            return true;
        });
    } catch(const std::exception& ex) {
        staff.reset();
        LOG_WARN("TT license staff: %s",ex.what());
    }
}

void LicenseFinish::step(const tt::race::Session& race,BikeVisual& visual) {
    if(!staff)return;
    const bool arrived=staff->step(1.f/60);
    if(arrived) {
        gt4r::race::LicenseScene::CameraShot shot;
        if(!staff->camera(shot)) {
            staff.reset();
            return;
        }
        parked=std::make_unique<Parked>();
        parked->bike=race.field.bikes.front();
        auto at=parked->bike.start;
        const auto& p=staff->place();
        at.x=p.x;at.y=p.y;at.z=p.z;
        at.heading=staff->heading();
        at.speed=0;
        parked->bike.place(race.field.ground,at);
        visual.separated=visual.passenger_separated=false;
        visual.rider_visible=true;
        visual.passenger_visible=bool(visual.passenger);
        visual.update_machine(parked->bike,true);
        if(trace_ui())LOG_INFO("TT license staff result=%d tick=%u",staff->result(),race.field.steps);
    }
    if(!parked)return;
    auto seat=[&](RiderState& state,Human& human,int index,posture::V3 shift={}) {
        if(arrived)state=race.pose(index);
        state.advance(parked->bike,visual.model.rig,human.dimensions(),arrived,&race.field,nullptr,shift);
        human.update(state.skeleton());
    };
    seat(parked->rider,visual.human,0);
    if(visual.passenger) {
        const auto& r=parked->rider.riding.pose;
        seat(parked->passenger,*visual.passenger,1,{r.at(0xcc),r.at(0xd0),r.at(0xd4)});
    }
}

bool LicenseFinish::camera(ViewPose& pose)const {
    gt4r::race::LicenseScene::CameraShot shot;
    if(!parked || !staff->camera(shot))return false;
    pose.eye=shot.eye;
    pose.view=shot.view;
    pose.near=gt4r::race::lens_near(shot.angle);
    pose.fov=gt4r::race::shown_angle(shot.angle);
    return true;
}
} // namespace tt::game
