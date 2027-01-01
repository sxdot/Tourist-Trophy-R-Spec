#include "game/ghost.h"
#include "tt/mod_course.h"
#include "tt/tuning.h"
#include "tt/bike_cues.h"

namespace tt::game {
Ghost::Ghost(App& app,const Catalog& db,const CourseScene& scene,std::shared_ptr<const RideLog> input,
             const Session& live,const Moment* start):log(std::move(input)) {
    const auto& p=log->plan;
    if(!log->has_lap() || (!p.timed() && p.mode!=Mode::License) || !p.grid.empty())throw FormatError("Not a solo lap");
    auto& vfs=*app.vfs();
    ride=std::make_unique<Session>(scene.road(),scene.section(course::kSlotRunway),
        tt::mods::rider_lines(*app.db(),p.track,scene.road().length,required(vfs,"crs/"+p.track+".ad")),p.rules(db.events));
    ride->rules.playback=live.rules.playback;
    ride->obstacles(scene.gadgets());
    const auto& bike=db.bikes.at(db.bike(p.model));
    auto model=required(vfs,"car/open/"+bike.model);
    auto colors=vfs.read("car/open/"+bike.model+".pat");
    auto& b=ride->field.bikes.emplace_back();
    b.equip(ride->rules.race_spec(bike_spec(*app.db(),p.equipment(*app.db(),db.events,bike.label,0))),model);
    b.start.form=p.gear.form;
    p.controls(b.start,0);
    rider=std::make_unique<BikeVisual>(*app.gpu(),vfs,p.gear,model,colors?ByteSpan(*colors):ByteSpan{},p.paint,app.per_pixel_reflections(),nullptr,false,p.plates[0],ride->rules.tandem);
    ride->seats({{rider->model.rig,rider->human.dimensions(),p.gear.height}},
                fall::recovery_clip(required(vfs,"pit/getupTEST")));
    ride->begin();
    rider->update(*ride,0,true);
    lap=std::make_unique<GhostLap>(*ride,*log,[this](GhostLap::Action action) {
        switch(action) {
        case GhostLap::Action::Update:
            rider->update(*ride,0,ride->entries.front().relocated);
            break;
        case GhostLap::Action::Save: appearance=rider->capture();break;
        case GhostLap::Action::Restore: rider->restore(*appearance,*ride,0);break;
        }
    });
    if(start && lap->adopt(live,start->race))appearance=start->rider;
}
void Ghost::draw(Items& out,const motion::Machine& player,const ViewPose& pose,int picture,const BikeDetail::View& detail) {
    if(!lap->visible())return;
    const auto& b=ride->field.bikes.front();
    // The saved lap runs as slot zero in its own session. Supply the
    // display slot here without changing its timing or controller state.
    const int mode=motion::draw_mode(b.state.read(),true,true,false);
    const view::Vec3 eye{view::F(pose.eye.x),view::F(pose.eye.y),view::F(pose.eye.z)};
    if(view::ghost_visible(mode,b.input(),player.state.read(),pose.on_board?&eye:nullptr))
        rider->add(out,b,-1,false,picture,detail,true);
}
} // namespace tt::game
