#pragma once
#include "game/screens.h"
#include "game/visual.h"
#include "tt/race_session.h"
#include "gt4r/app/race_photo.h"
#include "gt4r/race/replay_script.h"

namespace tt::game {
using PhotoLens=RaceWorld::Lens;
using Grade=render::DrawOptions::PostGrade;
using PhotoRows=std::vector<std::unique_ptr<BikeVisual>>;
struct Exposure {
    const ViewPose& pose;
    const PhotoLens* lens;
    const Grade& grade;
    float ahead;
};
class Shoot {
    using Film=gt4r::photo::film::Film;
    using Session=tt::race::Session;
public:
    struct Figure {
        posture::Skeleton body;
        bool separated=false,visible=true;
    };
    struct Instant {
        motion::Fields state{0x90c};
        RidingRecord rider;
        std::optional<Figure> driver,passenger;
    };
    using Frames=std::array<std::vector<Instant>,2>;
    struct ExposurePair {
        Frames frames;
        ViewPose pose;
    };
    static Frames capture(const Ride&,Session&,const PhotoRows&);
private:
    Frames frames;
    int focus;
    const Ride& offer;
    Session& race;
    PhotoRows& riders;
    std::unique_ptr<RacePhotoPause> finder;
    bool saving=false;
    void restore(const Film&);
    Bytes negative(const Catalog&)const;
    gt4r::race::photo::ShotScene compose(const ViewPose&,const gt4r::race::ReplayScript&,const CourseScene&)const;
public:
    using Draw=std::function<void(Ui&,SDL_FRect,const Exposure&)>;
    Shoot(App&,RaceHud&,const Ride&,Session&,PhotoRows&,const CourseScene&,int,const ViewPose&,
          const gt4r::race::ReplayScript&,Draw,const ExposurePair* best=nullptr);
    void sample(Items&,const ViewPose& lens,float ahead);
    void render(Ui& ui){finder->render(ui);}
    bool update(App&,double dt,const Catalog&);
    static Ride develop(const Catalog&,ByteSpan);
};
ScreenPtr photograph(App&,std::shared_ptr<menu::PhotoPicture>,bool film);
} // namespace tt::game
