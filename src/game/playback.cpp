#include "game/playback.h"
#include "tt/ride_options.h"
#include "base/log.h"
#include "gt4r/race/simulation.h"
#include <algorithm>
#include <cmath>

namespace tt::game {
using Style=gt4r::race::ReplayStyle;

ReplayShots::ReplayShots(tt::race::Session& session,const Ride& ride,Rows& rows,tt::view::OnBoard& views)
    :riders(rows),race(session),mounted(views),before_cut(views) {
    if(ride.game)muted=!gt4r::audio::race_sound_options(ride.game->options).replay_music_on;
    auto style=Style::Plain;
    // 33AF10 -> 31B360. 31D0FC forces display 0 to plain (1)
    // for mode 4. Dive (2) remains available.
    if(ride.attract) {
        title_focus.emplace();
        style=ride.attract_dive?Style::Dive:Style::Plain;
        if(trace_ui())LOG_INFO("TT title camera dive=%d riders=%zu",int(ride.attract_dive),riders.size());
    } else if(ride.settings && !ride.best_shot) {
        if(ride.settings->replay_mode=="DIVE")style=Style::Dive;
        else if(!ride.demo && ride.settings->replay_display)style=Style::Display;
    }
    view.begin(style);
    // RaceBase slot 48 runs the first update before it attaches the pad.
    title_camera_step();
    director.configure(tt::replay::camera_tables());
}
Playback::Playback(tt::race::Session& session,const Ride& ride,Rows& rows,RaceEffects& particles,
                   tt::view::OnBoard& views,const std::unique_ptr<Ghost>& attached,std::function<void(bool)> update)
    :ReplayShots(session,ride,rows,views),log(*ride.replay),effects(particles),ghost(attached),
     update_views(std::move(update)),keys(120,320,32u<<20) {
    if(ride.settings)power_unit=ride.settings->power;
    scrub.set_options({.short_labels=true});
}
void Playback::capture() {
    Snapshot saved{race.capture(),{},effects.capture(),mounted,before_cut,tv,subject,{}};
    size_t bytes=saved.session.size_bytes()+sizeof(saved.effects)+saved.effects.post_bytes+sizeof(saved.mounted)+sizeof(saved.before_cut)+sizeof(saved.tv);
    saved.riders.reserve(riders.size());
    for(auto& rider:riders) {
        saved.riders.push_back(rider->capture());
        bytes+=saved.riders.back().size_bytes();
    }
    if(ghost && race.entries.front().on_clock) {
        saved.ghost=std::make_unique<Ghost::Snapshot>(ghost->capture());
        bytes+=saved.ghost->size_bytes();
    }
    keys.put(frame(),std::move(saved),bytes);
}
bool Playback::restore(const Snapshot& saved) {
    if(saved.riders.size()!=riders.size() || !race.restore(saved.session))return false;
    if(saved.ghost) {
        if(!ghost || !ghost->restore(*saved.ghost))return false;
    } else if(ghost && !ghost->restart(log))return false;
    for(size_t i=0;i<riders.size();++i)riders[i]->restore(saved.riders[i],race,i);
    effects.restore(saved.effects);
    mounted=saved.mounted;
    before_cut=saved.before_cut;
    if(subject==saved.subject && !view.ride_on() && !is_dive())tv=saved.tv;
    else tv.reset();
    return true;
}
void Playback::advance(bool reset) {
    for(size_t i=0;i<riders.size();++i)
        riders[i]->update(race,i,reset || race.entries[i].relocated);
    update_views(reset);
    if(reset)effects.reset();
    else effects.step(race,riders);
}
void Playback::restart() {
    log.begin_playback(race);
    if(ghost && !ghost->restart(log))throw gt3r::FormatError("Wrong ghost at replay restart");
    advance(true);
}
// Seeking advances instrument and light state even on undrawn frames.
bool Playback::step() {
    while(log.play_hold(race))advance();
    if(!(ghost?ghost->replay(race):log.play(race)))return false;
    if(ghost && race.entries.front().scored && trace_ui())
        LOG_INFO("TT replay ghost tick=%u best=%u place=%d",frame(),ghost->best(),race.entries.front().place);
    advance();
    return true;
}
bool Playback::tick() {
    if(!step())return false;
    if(keys.should_capture(frame()))capture();
    return true;
}
void Playback::pause(bool on) {
    if(on && !held)scrub.timeline().close();
    held=on;
    scrub.transport().set_paused(on);
    if(trace_ui())LOG_INFO("TT replay paused=%d tick=%u",int(on),race.field.steps);
}

void Playback::seek(App& app,double dt) {
    const auto& m=app.menu();
    scrub.timeline().tick(float(dt));
    gt3r::race::ReplayScrubPad p;
    p.speed=m.pressed(PadButton::Circle);
    p.back=m.held(PadButton::L2);
    p.fwd=m.held(PadButton::R2);
    p.back_pressed=m.pressed(PadButton::L2);
    p.fwd_pressed=m.pressed(PadButton::R2);
    p.jump_back=m.pressed(PadButton::L1);
    p.jump_fwd=m.pressed(PadButton::R1);
    if(scrub.update(p,app.pointer(),frame(),end(),dt))pause(!held);
    if(scrub.seek().active()) {
        gt3r::race::KeyframeSeekHost<Snapshot,Playback> host{*this,keys};
        scrub.run(host);
        camera_valid=dive_active=false;
    }
}
void ReplayShots::say(const char* word) {
    message=word;
    age=2;
}
void Playback::controls(App& app,double dt) {
    const auto& m=app.menu();
    age=std::max(0.f,age-float(dt));
    mention=std::max(0.f,mention-float(dt));
    scrub.transport().tick_ui(dt);
    if(m.pressed(PadButton::Select) || (held && m.pressed(PadButton::Triangle)))pause(!held);
    if(paused()) {
        zoom_held=false;
        return seek(app,dt);
    }
    look_around(app,false,scrub.transport().normal_speed());
}
void ReplayShots::look_around(App& app,bool preview,bool allow_speed) {
    const auto& m=app.menu();
    gt4r::race::ReplayPad p;
    p.up=m.pressed(PadButton::Up);
    p.down=m.pressed(PadButton::Down);
    p.cross=m.pressed(PadButton::Cross);
    p.square=m.pressed(PadButton::Square);
    p.circle=m.pressed(PadButton::Circle);
    p.l1=m.pressed(PadButton::L1);
    p.r1=m.pressed(PadButton::R1);
    p.l2=m.pressed(PadButton::L2);
    p.r2=m.pressed(PadButton::R2);
    p.l3=allow_speed && m.pressed(PadButton::L3);
    p.left_held=m.held(PadButton::Left);
    p.right_held=m.held(PadButton::Right);
    // Sample the button here. Apply the spring once per camera tick.
    zoom_held=m.held(PadButton::Triangle);
    // TT 3A64D8. The bit assignments and the changes of view match
    // 3FB1E0. Up and down are relative to the order at this instant.
    auto changes=tt::replay::step_view(view,p,preview || title_focus.has_value());
    if(changes.select_car) {
        const int n=race.rank.count;
        subject=race.rank.order[(race.entries[subject].place-1+n+changes.select_car)%n];
        mention=4;
    }
    if(changes.style)say(view.display()?"ReplayModeNormalDisplay":view.style()==Style::Dive?"ReplayModeDive":"ReplayModeNormal");
    if(changes.speed)say(view.fast()?"ReplayModeAccelerate":"ReplayModeNormalSpeed");
    if(changes.music){ muted=!muted;say(muted?"ReplayModeBGMOff":"ReplayModeBGMOn"); }
    if(changes.style) {
        dive_active=false;
        if(view.style()==Style::Dive)muted=false;
    }
    if(changes.director)requested_cut=true;
    if(changes.style || changes.view || changes.select_car || changes.director) {
        manual_camera=true;
        tv.reset();
    }
    if(preview && trace_ui() && (changes.style || changes.view || changes.select_car))
        LOG_INFO("TT preview view=%d target=%d dive=%d",view.ride_on()?view.mount():-1,subject,int(view.style()==Style::Dive));
}

int ReplayShots::crossings()const {
    const auto& e=race.entries[subject];
    if(race.rules.goal>=0) {
        // A section can start mid-lap or run across the line. A section
        // gate is not a lap crossing. The 500 m and slalom cameras start
        // before the line, with marks at the end of variant zero.
        const float length=race.field.length;
        const auto& r=race.rules;
        if(r.stop_box || r.slalom)return e.station<r.start-length*.5f;
        if(!e.on_clock && e.station>r.start && e.station-r.start>length*.5f)return 0;
        return 1+int(e.on_clock && e.station<r.start && r.start-e.station>length*.5f);
    }
    return e.on_clock?e.laps+1:0;
}

float ReplayShots::distance(const gt4r::race::ReplayScript& script)const {
    // 183B28 -> 37C6A0. Do not wrap through period() after the last
    // variant. The original stops generating icons at the last mark.
    return crossings()*script.lap_length+race.entries[subject].station;
}

void ReplayShots::title_camera_step() {
    if(!title_focus)return;
    const auto before=subject;
    subject=title_focus->step(subject,int(riders.size()),!view.ride_on() && !is_dive());
    if(subject!=before)tv.reset();
    if(trace_ui() && (subject!=before || title_focus->updates%900==1))
        LOG_INFO("TT title camera update=%u target=%d",title_focus->updates-1,subject);
}

// Run the designer once per simulation tick, including ticks skipped
// by the renderer or reconstructed by the replay scrubber.
bool ReplayShots::begin_view_step(const gt4r::race::ReplayScript& script,bool reset,bool opening) {
    before_cut=mounted;
    if(reset)tv.reset();
    if(opening || view.ride_on() || is_dive()) {
        tv.reset();
        return false;
    }
    const auto& bike=race.field.bikes[subject];
    auto stream=mounted.random;
    stream.step();
    const auto state=bike.state.read();
    if(!tv.step(script,state,{bike.points},state.half(0x4cc)+int(race.rules.practice),
                race.field.length,stream,mounted.magnification(zoom_held).host()))return false;
    mounted.random=stream;
    return true;
}

void ReplayShots::position(const gt4r::race::ReplayScript& script) {
    shot={};
    mount=-1;
    mode=3;
    look=0;
    back=false;
    if(view.style()==Style::Dive)return dive(script);
    camera_valid=!view.ride_on() && tv.record();
    if(camera_valid)shot=tv.pose();
}
void ReplayShots::music_step(gt3r::Vfs& vfs,const std::string& playing,bool quiet) {
    music.advance(vfs,playing,quiet?0:1.f/60);
}

void ReplayShots::dive(const gt4r::race::ReplayScript& script) {
    using render::Vec3;
    // 31D228, case 8. Seed a private stream once. Replays re-simulate
    // the original inputs, so camera controls must never consume race RNG.
    if(!dive_active) {
        director.reset(race.field.seed,subject);
        clock.reset();
        requested_cut=dive_active=true;
    }
    std::array<gt4r::race::CarState,tt::race::kMaxField> cars{};
    Director::World world;
    world.cars=riders.size();
    world.lap_length=race.field.length;
    world.script=&script;
    world.allow_switch=frame()>=120;
    world.car=[&](size_t i) {
        const auto& rider=*riders.at(i);
        const auto& b=race.field.bikes[i];
        const auto& s=b.state;
        const auto body=BikeVisual::body_of(b);
        auto& car=cars.at(i);
        const motion::BikeSample sample{s.read()};
        const auto anchor=[&](unsigned axis){return sample.position(axis,motion::F{}).host();};
        const auto speed=[&](unsigned axis){return (sample.displacement(axis)*motion::F(60.f)).host();};
        car.position={anchor(0),anchor(4),anchor(8)};
        car.forward={-body.at(0,2),-body.at(1,2),-body.at(2,2)};
        car.up={body.at(0,1),body.at(1,1),body.at(2,1)};
        car.right={body.at(0,0),body.at(1,0),body.at(2,0)};
        car.velocity={speed(0),speed(4),speed(8)};
        car.speed=s.get(0x55c);
        car.course_v=race.entries[i].station;
        car.lap=race.entries[i].laps-1;
        return Director::Car{&car,body,rider.box_min,rider.box_max,rider.cameras};
    };
    world.roadside=[&](size_t i,float seconds,float draw,Vec3& at,Vec3& before) {
        return replay::roadside(race.field.lines,{race.field.bikes.at(i).state.read()},seconds,draw,at,before);
    };
    world.mounted=[&](size_t i,int id,bool rear,ViewPose& out) {
        // Dive chooses the actual subject and mount here. Replace the
        // provisional shot from this same tick, keeping the same draws.
        const auto& b=race.field.bikes[i];
        mounted=before_cut;
        mounted.step(0,b.state.read(),b.view.read(),id,rear);
        auto v=riders[i]->camera(b,race.field.ground,id,rear,mounted.filters[0]);
        out=v.pose;
        mount=id;
        back=rear;
        mode=v.sound_mode;
        look=v.look;
        return true;
    };
    const auto& scene=*riders.front()->track;
    world.ground=[&](const Vec3& p,float top,float& y){return scene.road().height_at(p.x,p.z,top,y);};
    world.blocked=[&](const Vec3& a,const Vec3& b){return scene.occluder().segment_blocked(a,b);};
    const bool beat=music.tick(clock);
    camera_valid=director.step(world,beat || requested_cut,clock.length(),shot);
    requested_cut=false;
    subject=int(director.car());
    if(director.kind()==Director::Kind::Fixed)mode=2;
    if(camera_valid && !shot.on_board) {
        const float lens=2*std::atan(std::tan(shot.fov*.5f)*(293.1175f/426.6667f));
        shot.near=gt4r::race::lens_near(lens);
    }
    if(trace_ui() && director.is_cut())
        LOG_INFO("TT Dive tick=%u target=%d kind=%d mount=%d mode=%d",frame(),subject,int(director.kind()),mount,mode);
}
void ReplayShots::effects(render::DrawOptions& options,bool trail)const {
    if(!dive_active || !camera_valid)return;
    options.post_grade=director.grade(options.post_grade);
    if(trail) {
        options.trail=std::min(director.trail(),.8f);
        options.keep_last=true;
    }
}
bool ReplayShots::pose(ViewPose& out)const {
    if(camera_valid)out=shot;
    return camera_valid;
}

void Playback::display(RaceHud& hud,HudState& h,const Bike& entry,const Bike& player)const {
    auto unit=[](float a){return std::clamp(a,0.f,1.f);};
    h.replay=true;
    h.replay_display=view.display();
    h.replay_paused=paused();
    h.half=h.split=0;
    h.message.clear();
    h.message_opacity=0;
    if(mention>0) {
        h.car_name=entry.name;
        h.car_name_opacity=unit(mention*2);
    }
    if(age>0) {
        h.mode_text=hud.word(message);
        h.mode_opacity=unit(age*2);
    }
    const float t=float(h.time);
    if(t<7 && !paused()) {
        h.card_opacity=unit(std::min(t-.1f,6.1f-t));
        h.logo_opacity=h.card_opacity;
        h.replay_cover=unit((2.9f-t)*1.25f);
        h.replay_shown=unit((t-6.1f)*2);
        h.card_title=player.name;
        const auto tire=hud.word(player.racing?"TireShort_03":"TireShort_00");
        auto mode=log.plan.mode_name();
        if(log.plan.split())mode="ARCADE_SINGLE_RACE";
        std::string line=hud.word("RaceInfoFormat");
        auto rating=tt::options::power(player.ps,power_unit);
        auto event=hud.word(mode);
        if(const int sub=log.plan.submode();sub>=0)event+=std::to_string(sub);
        for(const auto& text:{rating,tire+"/"+tire,event}) {
            const auto i=line.find("%s");
            if(i!=std::string::npos)line.replace(i,2,text);
        }
        h.card_line=line;
    }
}

void Playback::overlay(Ui& ui) {
    auto& timeline=scrub.timeline();
    const auto& control=scrub.transport();
    if(!paused()) {
        timeline.forget();
        if(!control.normal_speed())timeline.draw_speed(ui,control.speed_label());
        return;
    }
    gt3r::ReplayScrubPrompts prompt;
    prompt.speed="{Circle}";
    auto line=scrub.view(frame(),end(),60.,prompt);
    line.paused=true;
    line.width=270;
    const auto safe=ui.safe();
    auto bar=safe;
    bar.h=std::max(0.f,std::min(bar.bottom(),ui.height()*.925f)-bar.y);
    const bool touch=ui.touch();
    ui.set_layout(ui.width(),ui.height(),bar,touch);
    timeline.draw(ui,line);
    ui.set_layout(ui.width(),ui.height(),safe,touch);
}
} // namespace tt::game
