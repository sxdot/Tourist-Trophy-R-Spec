#include "game/track_view.h"
#include "tt/race_session.h"
#include "gt4r/app/app.h"
#include "base/log.h"
#include "platform/render_scale.h"
#include "gt4r/race/picture_scale.h"
#include <algorithm>
#include <cmath>

namespace tt::game {
using render::Vec3;
using gt3r::race::SceneryFade;

TrackView::TrackView(gt4r::App& app,CourseScene& scene,const std::string& name):course(scene),app(app) {
    using namespace gt4r::course;
    const auto env=course.section(kSlotEnv),flare=course.section(kSlotFlareShape);
    night_flag=env.size()>=0x14 && (gt3r::rd32(env,0x10)&0x8000);
    wet=name.find("wet")!=std::string::npos || name.find("rain")!=std::string::npos;
    auto& gpu=*app.gpu();
    sun.load(*app.vfs(),app.renderer(),&gpu,env);
    disc.load(gpu,sun.params());
    lamps.load(app.renderer(),&gpu,course.section(kSlotEffects),env,course.section(kSlotWorldVis),flare);
    bikes.load(app.renderer(),&gpu,env,flare);
    boards.load(gpu,course.section(kSlotBillboards),name);
    if(app.db())weather=app.db()->course_weather(name);
    weather_level=gt3r::render::weather_effects_level(app.video().weather_effects,gt3r::platform::is_mobile());
    if(weather_level==gt3r::render::WeatherEffects::Off)weather={};
    if(!weather.any())return;
    wet|=weather.rain>0;
    lightning=gt3r::race::LightningSchedule(gt3r::race::weather_seed(name));
    if(weather.rain>0)
        drops.load(gpu,weather_level==gt3r::render::WeatherEffects::Full?gt3r::race::Rain::kFull:gt3r::race::Rain::kReduced);
    if(app.sound())weather_sound.load(weather);
    LOG_INFO("TT weather: rain %.2f, lightning %d, darkness %.2f",double(weather.rain),int(weather.lightning),double(weather.darkness));
}

TrackView::~TrackView() {
    if(weather_sound.loaded())weather_sound.stop(app.audio().voices());
}

// The streaks slant against the camera's own movement. A cut or a jump has none.
void TrackView::rain(Items& items,int player,const ViewPose& pose,float aspect,float pixels) {
    if(!drops.loaded())return;
    auto& e=eyes[player];
    if(e.step!=steps) {
        const auto moved=pose.eye-e.at;
        const int n=steps-e.step;
        const bool fresh=e.step>=0 && n>0 && n<=4 && render::length(moved)<5.f*float(n);
        e.velocity=fresh?e.velocity*.7f+moved*(.3f*60/float(n)):Vec3{};
        e.at=pose.eye;
        e.step=steps;
    }
    gt3r::race::Rain::View v;
    const auto axis=[&](int row){return Vec3{pose.view.at(row,0),pose.view.at(row,1),pose.view.at(row,2)};};
    v.eye=pose.eye;v.velocity=e.velocity;
    v.right=axis(0);v.forward=axis(2)*-1.f;
    v.proj_x=1/(std::tan(pose.fovy(aspect)*.5f)*std::max(aspect,1e-3f));
    v.pixels_across=std::max(1.f,pixels);
    drops.add_items(items,v,seconds(),weather.rain,flash());
}

void TrackView::shade(render::DrawOptions& options,SDL_FRect rect) {
    overlay.clear();
    overlay.rect=rect;
    if(!weather.any())return;
    gt3r::race::add_weather_overlay(overlay,weather.darkness,flash());
    options.overlay=&overlay;
}

// Once a picture, paused or not: the loop ends with the race's own sound.
void TrackView::hear(bool on) {
    if(!weather_sound.loaded())return;
    const double now=seconds();
    if(now<heard || now-heard>1)heard=now;
    std::vector<float> thunder;
    if(on && weather.lightning)
        for(size_t k:lightning.thunder_between(heard,now))thunder.push_back(.45f+.55f*lightning.strike(k).strength);
    heard=now;
    weather_sound.update(app.audio().voices(),on,.5f*weather.rain,thunder);
}

void TrackView::reset(float countdown) {
    history={};
    last_body={};
    eyes={};
    steps=0;
    heard=0;
    course.restart_animations();
    course.restart_colors(countdown);
    boards.clut_animations().restart(countdown);
}

void TrackView::advance(float seconds) {
    steps+=int(std::lround(seconds*60));
    course.animate_colors(seconds);
    course.animate(seconds,{});
    boards.clut_animations().animate(seconds);
    lamps.tick(seconds);
}

void TrackView::upload(const tt::race::Session& session) {
    // Course callback 34BEC8. The same number on the float interface
    // asks about spectators. Keep the two separate, even for id zero.
    gt4r::mdls::ScriptCallback signs;
    if(session.rules.signal)signs=[&](auto id,auto cells){return float(session.signals.ask(id,cells));};
    course.upload_animations({},signs);
    boards.clut_animations().upload();
}

void TrackView::scenery(Items& items,int player,CourseScene::View lists,const ViewPose& pose,float aspect,
                        float far_plane,bool unlimited,bool still) {
    // GT4R RaceWorld uses the same Vls0 nodes for scenery and BLBd
    // sprites. A photo's whole list is visible in one exposure.
    const auto* nodes=unlimited?course.unlimited_nodes(pose.eye,lists):course.visible_nodes(pose.eye,lists);
    auto& fade=history[player].scenery;
    fade.update(nodes,pose.eye,still?SceneryFade::kSeconds:1.f/60);
    const auto* solid=fade.solid();
    if(unlimited && solid && aspect>0) {
        auto clip=render::perspective(pose.fovy(aspect),aspect,pose.near,far_plane)*pose.view;
        solid=course.cull_unlimited(solid,pose.eye,lists,clip);
    }
    const auto axis=[&](int row){return Vec3{pose.view.at(row,0),pose.view.at(row,1),pose.view.at(row,2)};};
    const auto right=axis(0);
    course.add_items(items,pose.eye,lists,&fade,unlimited?solid:nullptr,unlimited?15000.f:400.f);
    if(disc.active() && !items.empty()) {
        sunlight.clear();
        const auto gain=gt4r::race::stored_color_scale(course.color_scale());
        for(int i=0;i<std::clamp(int(std::lround(gain)),1,4);++i)disc.add_items(sunlight,pose.eye,right,axis(1));
        for(auto& item:sunlight)item.background=false,item.in_order=true,item.no_fog=true;
        items.insert(items.begin()+1,sunlight.begin(),sunlight.end());
    }
    if(boards.count() && (course.env().view_flags[lists==CourseScene::View::Half?1:0]&1)) {
        boards.add_items(items,right,solid);
        for(const auto& group:fade.faded())
            if(!group.nodes.empty())boards.add_items(items,right,&group.nodes,group.weight,group.leaving);
    }
    gt4r::race::scenery_multiply(items,0,items.size(),course.scenery_fix());
    for(auto& item:items)item.alpha_coverage=true;
}

bool TrackView::night(const render::DrawOptions& o)const {
    return gt3r::race::night_course(lamps.count(),night_flag,sun.params().enabled,o.light_diffuse,o.light_ambient);
}

void TrackView::beams(const BikeVisual& bike,bool hidden,bool dark,bool rays) {
    // Flatten the moving fork into the chassis frame for the shared light
    // builder. The bar's right axis follows the steering without the rake.
    const auto& body=bike.body_matrix;
    attached=bike.lamps.body;
    if(!bike.lamps.fork.empty()) {
        const auto local=render::affine_inverse(body)*bike.fork_matrix;
        auto append=[&](auto& to,const auto& from) {
            for(auto lamp:from) {
                lamp.pos=local.transform_point(lamp.pos);
                to.push_back(lamp);
            }
        };
        append(attached.head,bike.lamps.fork.head);
        append(attached.brake,bike.lamps.fork.brake);
        append(attached.tail,bike.lamps.fork.tail);
    }
    const size_t heads=attached.head.size();
    const bool rear=!hidden && (!attached.tail.empty() || !attached.brake.empty());
    if(!heads && !rear)return;
    const auto& front=bike.lamps.fork.head.empty()?body:bike.fork_matrix;
    gt3r::race::CarLights lamp;
    lamp.lamps=&attached;
    lamp.body=body;
    lamp.up=render::normalize({body.at(0,1),body.at(1,1),body.at(2,1)});
    lamp.forward=render::cross(lamp.up,{front.at(0,0),front.at(1,0),front.at(2,0)});
    lamp.lamps_on=bike.lit;
    lamp.braking=bike.braking;
    lamp.body_hidden=!rear;
    lamp.ray_traced=rays;
    // GT3's two-beam fallback is for cars. Use the real single lamp
    // twice for the calculation, then keep only its first beam. No
    // beams on a machine without lights, even at a night circuit.
    if(heads==1)attached.head.push_back(attached.head.front());
    const size_t first=lights.size();
    gt3r::race::add_car_lights(lights,lamp,dark,wet);
    if((dark || (wet && lamp.lamps_on)) && heads<2 && lights.size()>=first+2)
        lights.erase(lights.begin()+first+heads,lights.begin()+first+2);
}

void TrackView::lighting(render::DrawOptions& o,const ViewPose& pose,
                         std::span<const std::unique_ptr<BikeVisual>> riders,int hidden,Vec3 focus) {
    auto& c=o.cinema;
    if(!c.tier1 && !c.tier2 && !c.tier3 && !c.tier4)return;
    c.frame_dt=1.f/60;
    c.on_board=pose.on_board;
    c.wet_road=wet;
    c.night_course=night(o);
    const auto& env=course.env();
    if(env.has_shadow && !c.night_course) {
        constexpr float rad=-.01745329252f;
        const float a=env.shadow_az*rad;
        c.shadow_dir=gt3r::race::sun_from_shadow_shear(
            Vec3{std::sin(a),0,std::cos(a)}*(env.shadow_len*std::cos(env.shadow_elev*rad)));
        c.has_shadow_dir=true;
    }
    if(!riders.empty()) {
        c.focus_pos=focus;
        c.has_focus_pos=true;
    }
    // The shaders shade the road under six bikes: the nearest of a larger grid.
    std::vector<const BikeVisual*> near;
    for(const auto& rider:riders)near.push_back(rider.get());
    if(near.size()>std::size(c.car_shade))std::stable_sort(near.begin(),near.end(),[&](const auto* a,const auto* b) {
        const auto away=[&](const BikeVisual& v){
            return render::length(Vec3{v.body_matrix.at(0,3),v.body_matrix.at(1,3),v.body_matrix.at(2,3)}-focus);
        };
        return away(*a)<away(*b);
    });
    c.car_shade_count=int(std::min(near.size(),std::size(c.car_shade)));
    for(int i=0;i<c.car_shade_count;++i) {
        const auto& bike=*near[i];
        for(int k=0;k<3;++k)c.car_shade[i][k]=bike.body_matrix.at(k,3);
        c.car_shade[i][3]=std::clamp(bike.lighting.shadow,0.f,1.f);
    }
    if(!c.tier3 || !c.dyn_lights)return;
    lights.clear();
    for(size_t i=0;i<riders.size();++i)beams(*riders[i],int(i)==hidden,c.night_course,c.rt_mode>0);
    if(!world_ready) {
        lamps.collect_world_lamps(world_lamps);
        world_ready=true;
    }
    const Vec3 forward{-pose.view.at(2,0),-pose.view.at(2,1),-pose.view.at(2,2)};
    const float ahead=riders.empty()?40.f:std::min(render::length(focus-pose.eye),40.f);
    gt3r::race::add_course_lights(lights,world_lamps,pose.eye+forward*ahead,nearest);
    c.lights=&lights;
}

void TrackView::glare(render::DrawOptions& options,int player,SDL_FRect rect,const ViewPose& pose,
                      const render::Mat4& projection,std::span<const std::unique_ptr<BikeVisual>> riders,
                      int hidden,bool split) {
    shade(options,rect);
    blocks.clear();
    lit.clear();
    for(size_t i=0;i<riders.size();++i)if(int(i)!=hidden) {
        const auto& bike=*riders[i];
        if(!bike.occluder.empty())blocks.emplace_back(&bike.occluder,render::affine_inverse(bike.body_matrix));
        if(options.cinema.tier3 || !bikes.active() || !bike.lit)continue;
        if(!bike.lamps.body.empty())
            lit.push_back({&bike.lamps.body,bike.body_matrix,bike.brake_strength,bike.braking});
        if(!bike.lamps.fork.empty())
            lit.push_back({&bike.lamps.fork,bike.fork_matrix,bike.brake_strength,bike.braking});
    }
    const auto hits=[&](const Vec3& a,const Vec3& b) {
        for(const auto& [body,inverse]:blocks)
            if(body->segment_blocked(inverse.transform_point(a),inverse.transform_point(b)))return true;
        return course.occluder().segment_blocked(a,b);
    };
    const auto blocked=[&](const Vec3& a,const Vec3& b){return !split && hits(a,b);};
    const float aspect=rect.w/std::max(1.f,rect.h);
    const auto frustum=render::Frustum::symmetric(pose.fovy(aspect),aspect);
    auto& h=history[player].lights;
    h.begin(pose.eye,pose.view);
    sun.add(overlay,rect,pose.view,frustum,sun.params().visibility(pose.eye,pose.fovy(),hits,&h));
    lamps.add(overlay,rect,pose.view,pose.eye,frustum,blocked,&projection,&h,options.cinema.tier3);
    if(!lit.empty())bikes.add(overlay,rect,pose.view,pose.eye,frustum,lit,blocked,&projection,&h);
    options.overlay=&overlay;
}
} // namespace tt::game
