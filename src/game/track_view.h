#pragma once
#include "game/visual.h"
#include "tt/race_session.h"
#include "gt4r/sim/collide.h"
#include "race/billboards.h"
#include "race/cinema_scene.h"
#include <optional>
#include "race/sun_disc.h"
#include "race/sun_glare.h"

namespace gt4r { class App; }
namespace tt::race { class Session; }

namespace tt::game {
// Course data belongs to the race. Visibility history belongs to a camera.
// Split Battle can cross the same visibility boundary at two different times.
class TrackView {
    using Glows=gt3r::race::CarLampGlows;
    struct History {
        gt3r::race::SceneryFade scenery;
        gt3r::race::OcclusionHistory lights;
    };
    std::array<History,2> history;
    gt3r::race::Billboards boards;
    gt3r::race::SunGlare sun;
    gt3r::race::SunDisc disc;
    gt3r::race::LampGlows lamps;
    Glows bikes;
    render::ScreenBatch overlay;
    std::vector<Glows::Car> lit;
    std::vector<std::pair<const gt3r::race::Occluder*,render::Mat4>> blocks;
    Items sunlight;
    CourseScene& course;
    bool night_flag=false,wet=false;
    std::vector<gt3r::race::LampGlows::WorldLamp> world_lamps;
    std::vector<std::pair<float,size_t>> nearest;
    std::vector<render::CinemaLight> lights;
    gt3r::race::CarLampSet attached;
    bool world_ready=false;
    void beams(const BikeVisual&,bool hidden,bool night,bool rays);
public:
    TrackView(gt4r::App&,CourseScene&,const std::string&);
    void reset(float countdown);
    void advance(float seconds);
    void upload(const tt::race::Session& session);
    void scenery(Items&,int player,CourseScene::View lists,const ViewPose&,float aspect,float far_plane,
                 bool unlimited,bool still);
    std::array<std::optional<render::Mat4>,tt::race::kMaxField> last_body;
    bool night(const render::DrawOptions&)const;
    void lighting(render::DrawOptions&,const ViewPose&,std::span<const std::unique_ptr<BikeVisual>>,
                  int hidden,render::Vec3 focus);
    void glare(render::DrawOptions&,int player,SDL_FRect,const ViewPose&,const render::Mat4& projection,
               std::span<const std::unique_ptr<BikeVisual>> riders,int hidden,bool split);
};
} // namespace tt::game
