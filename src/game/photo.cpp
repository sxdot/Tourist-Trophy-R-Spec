#include "game/photo.h"
#include "game/project.h"
#include "game/screens.h"
#include "gt4r/photo/picture.h"
#include "gt4r/app/race_hud.h"
#include "gt4r/menu/game.h"
#include "base/log.h"

#include <algorithm>
#include <cmath>

namespace tt::game {
namespace {
using render::Vec3;
using render::Mat4;
using Focus=menu::JpegPicture::Focus;
using Frame=gt4r::photo::film::Frame;
using Mat=render::Mat4;
using tt::motion::Fields;
Vec3 position(const Fields& state){return {state.get(0x7f0),state.get(0x7f4),state.get(0x7f8)};}
Mat4 body(const Fields& s){
    return render::translate(position(s))*render::rotate_y(s.get(0x590))*render::rotate_x(s.get(0x588))*render::rotate_z(-s.get(0x58c));
}
// Project the bike and rider together, including the helmet. A frame's
// focus box and the thumbnail in Photo Lab refer to this same subject.
struct Subject {
    Mat4 world;
    Vec3 lo,hi;
    Vec3 corner(int k)const {
        return world.transform_point({k&1?hi.x:lo.x,k&2?hi.y:lo.y,k&4?hi.z:lo.z});
    }
    bool contains(Vec3 point,float margin)const {
        auto p=render::affine_inverse(world).transform_point(point);
        return p.x>=lo.x-margin && p.x<=hi.x+margin && p.y>=lo.y && p.y<=hi.y+margin &&
               p.z>=lo.z-margin && p.z<=hi.z+margin;
    }
    std::optional<float> nearest(const Mat& view)const {
        float d=1e5f;
        for(int i=0;i<8;++i)d=std::min(d,-view.transform_point(corner(i)).z);
        if(d<=0)return std::nullopt;
        return d;
    }
    std::optional<Focus> frame(const Mat& view,float px,float py)const {
        Focus p{};
        p.x0=p.y0=1;
        p.x1=p.y1=-1;
        for(int i=0;i<8;++i) {
            auto q=view.transform_point(corner(i));
            if(q.z>=-.001f)continue;
            const float x=std::clamp(-q.x*px/q.z,-1.f,1.f);
            const float y=std::clamp(-q.y*py/q.z,-1.f,1.f);
            p.x0=std::min(p.x0,x);
            p.y0=std::min(p.y0,y);
            p.x1=std::max(p.x1,x);
            p.y1=std::max(p.y1,y);
        }
        if(p.x0>=p.x1 || p.y0>=p.y1)return std::nullopt;
        p.x=(p.x0+p.x1)/2;
        p.y=(p.y0+p.y1)/2;
        return p;
    }
};

class PhotoPage final:public ProjectScreen {
public:
    PhotoPage(App& app,std::shared_ptr<menu::PhotoPicture> picture,bool film):ProjectScreen(app) {
        start("boot");
        runtime.update();
        runtime.photo_picture=std::move(picture);
        runtime.game().next_menu_arg=film?"filmphoto":"";
        start("photo_save");
    }
    bool exit(const std::string&)override {
        runtime.photo_picture.reset();
        host.pop();
        return true;
    }
};
} // namespace

ScreenPtr photograph(App& app,std::shared_ptr<menu::PhotoPicture> picture,bool film) {
    return std::make_unique<PhotoPage>(app,std::move(picture),film);
}

gt4r::race::photo::ShotScene Shoot::compose(const ViewPose& pose,const gt4r::race::ReplayScript& path,
                                           const CourseScene& track) const {
    gt4r::race::photo::ShotScene s;
    const auto& state=race.field.bikes[focus].state;
    s.car=position(state);
    const auto basis=render::rotate_y(state.get(0x590));
    s.right=basis.transform_point({1,0,0});
    s.back=basis.transform_point({0,0,1});
    const auto& rig=riders[focus]->model.rig;
    s.half_width=.45f;
    s.front=rig.front_radius-rig.front_axle.z;
    s.rear=rig.rear_radius+rig.rear_axle.z;
    s.eye=pose.eye;
    s.view=pose.view;
    s.lens=2*std::atan(std::tan(pose.fov*.5f)*(293.1175f/426.6667f));
    auto& e=race.entries[focus];
    const auto at=path.distance(e.on_clock?e.laps+1:0,e.station);
    for(const auto& point:path.points) {
        for(int i=-1;i<=1;++i) {
            const auto d=at+i*path.period();
            if(point.start<=d && d<point.end) {
                s.points.push_back({point.kind,point.at});
                break;
            }
        }
        if(s.points.size()==63)break;
    }
    s.ground=[&track](float x,float z,float from,float& y){
        return track.road().height_at(x,z,from,y);
    };
    s.clear=[&track](const Vec3& from,const Vec3& to){
        const auto& occ=track.occluder();
        if(occ.empty() || !occ.segment_blocked(from,to))return to;
        float l=0,h=1;
        for(int i=0;i<20;++i){
            const float m=(l+h)/2;
            (occ.segment_blocked(from,from+(to-from)*m)?h:l)=m;
        }
        return from+(to-from)*std::max(0.f,l-.15f/std::max(.01f,length(to-from)));
    };
    s.seed=u32(SDL_GetTicksNS()>>10)|1;
    return s;
}

Shoot::Frames Shoot::capture(const Ride& offer,Session& race,const PhotoRows& models) {
    // Keep the actual neighboring states of the replay for a moving
    // subject. Advancing the shutter must not consume the next input.
    Frames pair;
    auto saved=race.capture();
    auto store=[&](size_t frame,size_t i,const RiderState& rider) {
        const auto figure=[](const RiderState& seat) {
            return Figure{seat.skeleton(),seat.detached.active,seat.detached.visible};
        };
        auto& shot=pair[frame].emplace_back();
        shot.state=race.field.bikes[i].state;
        shot.rider=rider.riding.pose;
        shot.driver=figure(rider);
        if(race.rules.tandem)shot.passenger=figure(race.pose(1));
    };
    for(size_t i=0;i<models.size();++i)store(0,i,race.pose(i));
    try {
        if(offer.replay)offer.replay->play(race);
        else if(!race.done)race.tick({});
        for(size_t i=0;i<models.size();++i)store(1,i,race.pose(i));
    } catch(...) {
        race.restore(saved);
        throw;
    }
    race.restore(saved);
    return pair;
}

Shoot::Shoot(App& app,RaceHud& hud,const Ride& request,Session& session,PhotoRows& models,
             const CourseScene& track,int target,const ViewPose& view,
             const gt4r::race::ReplayScript& path,Draw draw,const ExposurePair* best)
    :focus(target),offer(request),race(session),riders(models) {
    if(offer.develop)restore(*offer.develop);
    else if(best)frames=best->frames;
    else frames=capture(offer,race,models);
    if(trace_ui() && !frames[0].empty() && frames[0].front().passenger)
        LOG_INFO("TT tandem photo %s exposures=%zu",offer.develop?"develop":"capture",frames.size());
    auto scene=compose(view,path,track);
    Subject subject{body(frames[0][focus].state),{-scene.half_width,0,-scene.front},{scene.half_width,1.65f,scene.rear}};
    RacePhotoPause::Race camera;
    camera.draw=[fn=std::move(draw)](Ui& ui,const SDL_FRect& area,const ViewPose& pose,
                                       const PhotoLens* lens,const Grade& grade,float t){
        fn(ui,area,{pose,lens,grade,t});
    };
    camera.world.in_car=[subject](Vec3 p,float m){return subject.contains(p,m);};
    camera.world.middle_depth=[subject,clear=scene.clear](const Vec3& eye,const Mat& view){
        const Vec3 direction{-view.at(2,0),-view.at(2,1),-view.at(2,2)};
        float depth=length(clear(eye,eye+direction*1000)-eye);
        if(auto box=subject.frame(view,1,1);box && box->x0<=0 && box->x1>=0 && box->y0<=0 && box->y1>=0)
            if(auto d=subject.nearest(view))depth=std::min(depth,*d);
        return std::max(.1f,depth);
    };
    camera.world.car_focus=[subject](const Mat& view,float aperture,float fov)->std::optional<float>{
        auto d=subject.nearest(view);
        if(!d)return {};
        return std::max(.1f,gt4r::photo::auto_focus(*d,aperture,1.f/std::tan(fov*.00872664626f)));
    };
    camera.car_frame=[subject](const Mat& view,float px,float py){return subject.frame(view,px,py);};
    camera.car_motion=[this]{
        return body(frames[1][focus].state)*render::affine_inverse(body(frames[0][focus].state));
    };
    if(offer.develop)
        finder=std::make_unique<RacePhotoPause>(app,&hud,std::move(camera),*offer.develop,offer.game);
    else if(best) {
        // BestShotDevelop goes straight to the developed photograph.
        // The replay camera has a horizontal 4:3 FOV, the same as PCAM.
        const auto& pose=best->pose;
        Film film;
        film.course=offer.track;
        film.frames.resize(2);
        auto& c=film.frames.front().camera;
        const auto& eye=pose.eye;
        const auto& v=pose.view;
        c.eye={eye.x,eye.y,eye.z};
        const auto d=std::max(1.f,pose.focus);
        c.target={eye.x-v.at(2,0)*d,eye.y-v.at(2,1)*d,eye.z-v.at(2,2)*d};
        c.up={v.at(1,0),v.at(1,1),v.at(1,2)};
        c.fov=pose.fov*57.29577951f;
        c.f_number=pose.f_number;
        film.frames.back().camera=c;
        film.photo.shutter_frames=c.shutter*60;
        if(offer.game)film.photo.saturation=1+offer.game->option_int("photo_saturation")*.1f;
        finder=std::make_unique<RacePhotoPause>(app,&hud,std::move(camera),film,offer.game);
    }
    else finder=std::make_unique<RacePhotoPause>(app,&hud,std::move(camera),scene,offer.game);
}

void Shoot::sample(Items& items,const ViewPose& lens,float t) {
    Items bikes; // (after every shadow: BikeVisual::cast)
    // Interpolate dynamic pivots and the rider's IK targets in world space.
    // The suspended game keeps its own springs, inputs and collision state.
    for(size_t i=0;i<riders.size();++i) {
        const auto& a=frames[0][i];
        const auto& b=frames[1][i];
        auto pose=a.rider;
        auto bike=race.field.bikes[i];
        bike.state=a.state;
        constexpr float tau=6.28318531f;
        for(int o:{0x7f0,0x7f4,0x7f8,0x588,0x58c,0x590,0x680,0x84,0x178,0x94,0x188}) {
            auto x=a.state.get(o),d=b.state.get(o)-x;
            if(o==0x590 || o==0x84 || o==0x178)d=std::remainder(d,tau);
            bike.state.put(o,x+d*t);
        }
        for(size_t j=0;j<pose.values.size();++j) {
            const float x=a.rider.values[j].host();
            float d=b.rider.values[j].host()-x;
            if(j>=8 && j<=10)d=std::remainder(d,tau);
            if(std::isfinite(d) && d!=0)pose.values[j]=gt3r::ee::F(x+d*t);
        }
        auto& display=*riders[i];
        const auto show=[&](Human& model,const Figure& first,const Figure& next,bool& separated,bool& visible) {
            const auto& current=t>=1?next:first;
            separated=current.separated;
            visible=current.visible;
            auto body=current.body;
            // Never smear a respawn or interpolate through a visibility cut.
            if(t>0 && t<1 && first.visible && next.visible && !(first.separated && !next.separated))
                fall::GetUp::blend(body,next.body,posture::F(t));
            model.update(body);
        };
        if(a.driver && b.driver)show(display.human,*a.driver,*b.driver,display.separated,display.rider_visible);
        else {
            display.rider_visible=true;
            display.separated=false;
            display.human.update(pose);
        }
        display.passenger_visible=false;
        if(display.passenger && a.passenger && b.passenger)
            show(*display.passenger,*a.passenger,*b.passenger,display.passenger_separated,display.passenger_visible);
        riders[i]->cast(items,bike,lens.eye,lens.near);
        riders[i]->add(bikes,bike,-1);
    }
    items.insert(items.end(),bikes.begin(),bikes.end());
}

Bytes Shoot::negative(const Catalog& catalog)const {
    auto film=finder->film();
    film.course=offer.track;
    // Retain the course, grid, paint, tune and riding forms in the film.
    // No saved game or environment preferences are needed to develop it.
    RideLog setup;
    setup.plan=offer;
    setup.steps.emplace_back();
    auto field=setup.file(catalog.events,false);
    film.display=field.encode();
    for(auto& bike:field.cars)film.cars.push_back({bike.label,std::to_string(bike.paint)});
    for(size_t k=0;k<film.frames.size();++k) {
        auto& frame=film.frames[k];
        for(const auto& shot:frames[k]) {
            auto& saved=frame.cars.emplace_back();
            auto& p=saved.params;
            constexpr float deg=57.2957795f;
            const auto& s=shot.state;
            p.at=p.ground_at={s.get(0x7f0),s.get(0x7f4),s.get(0x7f8)};
            p.turn=p.ground_turn={s.get(0x588)*deg,s.get(0x590)*deg,-s.get(0x58c)*deg};
            p.rpm=s.get(0x51c)*9.549297f;
            // TTF1 stored only a seated input record. TTF2 appends a GT4R
            // figure with identity axes because our pose is in course space.
            Bytes payload{'T','T','F',gt3r::u8(shot.driver?'2':'1')};
            payload.insert(payload.end(),s.bytes.begin(),s.bytes.end());
            const auto off=payload.size();
            payload.resize(off+0x140);
            for(size_t j=0;j<shot.rider.values.size();++j)gt3r::wr32(payload,off+j*4,shot.rider.values[j].bits);
            const auto append=[](Bytes& dst,const Figure& seat) {
                dst.push_back((seat.separated?1:0)|(seat.visible?2:0));
                auto figure=gt4r::photo::film::figure_payload(seat.body,{},{1,0,0},{0,1,0},{0,0,-1});
                dst.insert(dst.end(),figure.begin(),figure.end());
            };
            if(shot.driver)append(payload,*shot.driver);
            // Use the existing co-driver slot. Single-seat films stay unchanged.
            if(shot.passenger)append(saved.navigator.emplace(),*shot.passenger);
            saved.driver=std::move(payload);
        }
    }
    return film.encode();
}
Ride Shoot::develop(const Catalog& db,ByteSpan data) {
    auto film=Film::decode(data);
    if(!film || !film->display || film->frames.size()!=2 || film->cars.empty() || film->cars.size()>size_t(tt::race::kMaxField) ||
       film->display->size()<16 || gt3r::rd32(*film->display,8)>65536)throw FormatError("Invalid TT film");
    const auto field=RideLog::File::decode(*film->display);
    const auto setup=RideLog::read(db.events,field);
    if(film->course!=field.course || film->cars.size()!=field.cars.size())throw FormatError("Mismatched film entries");
    Ride play;
    static_cast<RidePlan&>(play)=setup.plan;
    play.develop=std::make_shared<const Film>(std::move(*film));
    return play;
}
void Shoot::restore(const Film& film) {
    for(size_t k=0;k<frames.size();++k) {
        const auto& f=film.frames.at(k);
        if(f.cars.size()!=riders.size())throw FormatError("Incomplete TT film");
        for(const auto& c:f.cars) {
            constexpr size_t record=4+0x90c,base=record+0x140;
            if(!c.driver)throw FormatError("Missing rider in TT film");
            const auto data=ByteSpan(*c.driver);
            const bool full=data.size()==base+1+gt4r::photo::film::kFigureBytes && gt3r::has_magic(data,"TTF2");
            if(!full && !(data.size()==base && gt3r::has_magic(data,"TTF1")))
                throw FormatError("Invalid rider in TT film");
            auto& model=*riders[frames[k].size()];
            auto& pose=frames[k].emplace_back();
            std::copy_n(data.begin()+4,pose.state.bytes.size(),pose.state.bytes.begin());
            pose.rider=RidingRecord::read(data.subspan(record,0x140));
            const auto read_figure=[](ByteSpan src,const Human& human) {
                if(src.size()!=1+gt4r::photo::film::kFigureBytes || src[0]>3)throw FormatError("Invalid TT seat");
                const auto figure=gt4r::photo::film::figure_of(src.subspan(1),{},{1,0,0},{0,1,0},{0,0,-1},
                                                              human.dimensions());
                if(!figure)throw FormatError("Invalid figure in TT film");
                for(const auto& bone:figure->bone) {
                    const auto& p=bone.pos;
                    const auto& q=bone.q;
                    for(auto f:{p.x,p.y,p.z,q.x,q.y,q.z,q.w})
                        if(!std::isfinite(f.host()))throw FormatError("Nonfinite TT figure");
                }
                return Figure{*figure,bool(src[0]&1),bool(src[0]&2)};
            };
            if(full)pose.driver=read_figure(data.subspan(base),model.human);
            if(c.navigator) {
                if(!model.passenger || !full)throw FormatError("Unexpected TT passenger");
                pose.passenger=read_figure(*c.navigator,*model.passenger);
            }
            if(k && frames[0].at(frames[1].size()-1).passenger.has_value()!=pose.passenger.has_value())
                throw FormatError("Missing TT passenger exposure");
        }
    }
}

bool Shoot::update(App& app,double dt,const Catalog& db) {
    if(saving) {
        if(finder->developing())return true;
        saving=false;
        finder->back_from_saving();
    }
    finder->update(app.menu(),app.menu_pad(),dt);
    if(finder->wants_saving()) {
        auto p=finder->picture();
        auto model=focus==0?offer.model:offer.split()?offer.second:offer.grid.at(focus-1);
        p->car_label=db.bikes.at(db.bike(model)).label;
        p->course=offer.track;
        p->mode=offer.timed()?4:1;
        if(!finder->developing())p->film=negative(db);
        app.push(photograph(app,p,!finder->developing()));
        saving=true;
    }
    return finder->closed();
}
} // namespace tt::game
