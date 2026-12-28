#include "game/race_ui.h"
#include "online/lobby.h"
#include "game/playback.h"
#include "gt4r/app/game_area.h"
#include "gt4r/menu/game.h"
#include "gt4r/race/race_flow.h"
#include "gt4r/race/race_display.h"
#include "gt4r/audio/app_sound.h"
#include "base/log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace tt::game {
namespace ui_race=gt4r::race;
std::string duration(unsigned ms){return ui_race::format_lap_time(ms);}

void Instruments::prepare(App& app,ByteSpan map) {
    display=std::make_unique<RaceHud>(app,map);
    display->set_language(app,menu_language(*app.db()));
    if(!display->ready())throw FormatError("Cannot read Tourist Trophy's race display");
}

void Instruments::setup(const Ride& ride) {
    steering={};
    if(!ride.settings)return;
    const auto& settings=*ride.settings;
    metric=settings.velocity.factor>.9f;
    // 2D2450 selects the live record only in race mode 0. The
    // demonstration driver (mode 4) has no replay file.
    picture.v=(ride.replay || ride.demo)?settings.replay_picture:settings.race_picture;
}
void Instruments::draw(Ui& ui,const tt::race::Session& race,const Ride& ride,int player,int frame,int count,int camera,
                       const Playback* playback,const Bike& entry,const Bike& leader,bool side_by_side) {
    gt4r::game_area::set_width(ui.width());
    display->set_mph(!metric);
    const auto& e=race.entries.at(player);
    const auto& b=race.field.bikes.at(player);
    const auto& s=b.state;
    const auto& rules=race.rules;
    const auto ms=race.elapsed();
    HudState h;
    h.split=ride.halves()?(side_by_side?2:1):0;
    h.half=ride.online?0:player;
    h.place=e.place;
    h.lap=e.laps+(e.finished?0:1);
    h.laps=rules.trial?0:rules.laps;
    h.license=ride.mode==Mode::License;
    h.challenge=ride.mode==Mode::Challenge;
    h.show_position=rules.trial || race.entries.size()>1;
    h.show_lap=!h.challenge;
    h.total_display=!h.license && !h.challenge && ui_race::total_time_display(rules.laps,rules.limit_minutes*60000u);
    h.lap_ms=rules.circle?ms:race.lap_time(player);
    h.total_ms=ms;
    if(e.best)h.best_ms=e.best;
    if(e.last)h.last_ms=e.last;
    for(size_t i=0;i<3;++i)if(rules.targets[i])h.targets[i]=rules.targets[i];
    h.time=frame/60.;
    h.run_time=ms*.001;
    // 3531DC and 35320C use the damped tachometer and absolute speed.
    h.speed=s.get(0x5e0);
    h.rpm=int(s.get(0x650));
    // 3154F0. Redline and face choice are independently specifiable.
    h.red_line=b.params.bytes[0x10c0]*100;
    h.rev_dial=b.params.bytes[0x10c1]*1000;
    h.gear=s.bytes[0x540];
    h.clutch_closed=s.bytes[0x542]!=0;
    const auto meter=motion::meter(b.input());
    h.throttle=meter.throttle.host();
    h.brake=meter.front.host();
    h.rear_brake=meter.rear.host();
    h.air_load=meter.air.host();
    h.show_inputs=true;
    h.tires_on=motion::tire_display(s.read(),rules.show_wear());
    if(h.tires_on)for(unsigned wheel=0;wheel<2;++wheel)
        h.tire_rgb[wheel]=ui_race::tire_color(motion::tire_level(s.read(),wheel));
    h.stepless=b.params.bytes[0x252]==7;
    h.show_suggested_gear=!h.stepless;
    h.shift_lamp=meter.shift;
    h.odometer_m=meter.metres;
    if(b.driver.bytes[0x41] && b.driver.bytes[0x40]<h.gear) {
        h.suggested_gear=b.driver.bytes[0x40];
        h.suggested_blink=true;
    }
    h.meter=camera==0?1:camera==6?2:0;
    if(h.meter==1)h.bike_maker=entry.label.substr(0,entry.label.find('_'));
    for(size_t i=0;i<race.entries.size();++i) {
        const auto index=(i+player)%race.entries.size();
        const auto& state=race.field.bikes[index].state;
        if(ride.online) {
            if(state.bytes[0x461])continue;
            if(ride.online->seats.size()<=6)h.letters.push_back(ride.online->seats[index].place); // the disc has A to F
        }
        h.cars.push_back({state.get(0),-state.get(4)});
    }
    if(e.ghost)h.cars.push_back({e.ghost->x,e.ghost->z});
    if(count>0 && !playback) {
        // 372200. The medals have a separate fade and remain on top
        // of the opening while the rest of the display is hidden.
        const auto unit=[](float x){return std::clamp(x,0.f,1.f);};
        const float length=std::clamp((frame+count)/60.f-5,0.f,5.f);
        h.targets_opacity=unit((frame-30)/30.f);
        h.logo_opacity=length>0?std::min(h.targets_opacity,unit(length+.5f-frame/60.f)):0;
        h.opacity=unit((270-count)/30.f);
    }
    if(e.finished && !playback) {
        if(race.result_step) {
            const float elapsed=float(ms>=e.time?ms-e.time:0);
            h.opacity=std::clamp((1250.f-elapsed)/250.f,0.f,1.f);
            h.message_opacity=std::clamp((4000.f-elapsed)/300.f,0.f,1.f);
        } else h.message_opacity=1;
        h.message=display->word(e.failed?"ExamFail":"RaceFinish");
    } else if((rules.standing || e.handover) && !playback) {
        // TT 352360, as in GT4. The word is latched one tick before
        // each second. A standing launch starts the clock on step 1.
        // Rolling starts use the handover step itself.
        const auto msg=ui_race::countdown_message(count,frame+count,false,
            std::max(0,int(race.field.steps)-int(e.handover)-(rules.standing?1:0)),true);
        if(msg.start)h.message=display->word("RaceStart");
        else if(msg.seconds>0)h.message=std::to_string(msg.seconds);
        if(!h.message.empty())h.message_opacity=motion::signal_opacity(msg.steps,msg.start);
    }
    const auto& timer=race.timer;
    if(!playback && timer.display()>=0) {
        h.limit_seconds=timer.display();
        h.limit_title=display->word("TimeLimit");
        h.limit_count=display->word("TimeLimitCount");
        const auto index=h.limit_count.find("%d");
        if(index!=std::string::npos)h.limit_count.replace(index,2,std::to_string(h.limit_seconds));
        if(!h.limit_seconds)h.limit_end=display->word("GameOver");
    }
    const auto& line=e.status;
    if(line.level()>motion::F{}) {
        using Line=timing::StatusLine;
        h.status_opacity=line.level().host();
        h.wrong_way=line.kind==Line::WrongWay;
        if(line.kind==Line::Penalty) {
            h.status=display->word("Penalty");
            h.status_red=true;
            const auto pos=h.status.find("%d");
            if(pos!=std::string::npos)h.status.replace(pos,2,std::to_string(line.seconds));
        } else if(line.kind==Line::Throttle || line.kind==Line::Ready) {
            h.status=display->word(line.kind==Line::Ready?"AutoDriveReadyTT":"AutoDriveFullThrottle");
        }
    }
    if(e.panels.notice.level>motion::F{}) {
        // 355DC0 and 355F78. Normal names a section. Simple and
        // Split also identify each lap, with a denominator when known.
        if(e.panels.section) {
            h.event=display->word("WordOfSectionTime")+std::to_string(e.panels.section)+"   "+duration(e.split);
        } else {
            if(ride.split() || (ride.settings && ride.settings->display.config)) {
                h.event=display->word("WordOfLapTime")+std::to_string(e.laps);
                if(h.laps>0)h.event+="/"+std::to_string(h.laps);
                h.event+="   ";
            }
            h.event+=duration(e.last);
        }
        h.event_opacity=e.panels.notice.level.host();
    }
    // 38C840 and 3552D8. The sign belongs to the player's bike.
    // Its three strings are separate from the ordinary timing notices.
    if(h.challenge && !player && e.board.fade.level>motion::F{}) {
        h.board_rider=ride.game && !ride.game->username.empty()?ride.game->username.substr(0,7):"Guest";
        h.board_order=e.board.order;
        h.board_value=e.board.value;
        h.board_urgent=e.board.urgent;
        h.board_opacity=e.board.fade.level.host();
    }
    if(e.panels.gap.level>motion::F{}) {
        const auto laps=e.panels.gap_laps;
        if(laps) {
            const auto count_laps=std::abs(laps);
            h.event_gap=(laps<0?"\x7f":"+")+std::to_string(count_laps)+" "+
                display->word(count_laps==1?"WordOfLap":"WordOfLaps");
        } else h.event_gap=ui_race::format_gap(e.panels.gap_ms);
        h.event_gap_lead=laps?laps<0:e.panels.gap_ms<=0;
        h.event_gap_opacity=e.panels.gap.level.host();
    }
    if(ride.settings) {
        const auto& parts=ride.settings->display;
        h.show_map=parts.map;
        h.show_time=parts.time;
        h.show_meter=parts.meter;
        // 351BF8 and 355370. TT's own meter slot 26 (35C638) leaves
        // the G-meter switch inert. Keep steering independent of it.
        h.show_g_meter=false;
        const auto angle=s(0x47c);
        h.steering_shown=steering.update(angle,s.bytes[0x485],
            parts.steering && !playback && !ride.demo,ride.split());
        h.steering=angle.host();
        if(parts.config && !ride.demo && !(playback && ride.halves())) {
            h.position_opacity=e.panels.place.level.host();
            h.times_opacity=e.panels.times.level.host();
        }
        h.show_position&=parts.position;
        h.show_lap&=parts.lap;
        h.show_car_name=parts.car_name;
        h.show_suggested_gear&=parts.suggested_gear;
    }
    if(playback && ride.halves()) {
        h.replay=true;
        h.replay_display=ride.settings && ride.settings->replay_display;
        h.replay_paused=playback->paused();
        h.lap_ms=gt3r::s64(playback->frame())*1000/60;
        h.message.clear();
        h.message_opacity=0;
    } else if(playback)playback->display(*display,h,entry,leader);
    if(trace_ui() && !playback && frame%60==0 && h.status_opacity>0 && (h.wrong_way || !h.status.empty()))
        LOG_INFO("TT status slot=%d tick=%u code=%u message=[%s] sign=%d",player,race.field.steps,
                 s.bytes[0x616],h.status.c_str(),int(h.wrong_way));
    if(trace_ui() && !playback && frame%60==0 && (frame==1200 || !h.event.empty()))
        LOG_INFO("TT panels slot=%d place=%.2f times=%.2f event=%s gap=%s",player,h.position_opacity,
                 h.times_opacity,h.event.c_str(),h.event_gap.c_str());
    static const bool trace=std::getenv("TTR_TRACE_METERS")!=nullptr;
    if(trace)LOG_INFO("TT meter frame=%d slot=%d view=%d count=%d auto=%u s=%.9g mps=%.9g speed=%d "
                     "rpm=%.0f throttle=%.4f front=%.4f rear=%.4f air=%.4f m=%u wear=%d tires=%06x,%06x",
                     frame,player,camera,count,s.read().word(0x5b0),s.get(0x4c4),h.speed,
                     motion::meter_speed(motion::F(h.speed),!metric),h.rpm,h.throttle,h.brake,h.rear_brake,
                     h.air_load,meter.metres,int(h.tires_on),h.tire_rgb[0],h.tire_rgb[1]);
    display->draw(ui,h);
}

bool Instruments::open_pause(App& app,const Ride& ride) {
    using Player=ui_race::StrobePlayer;
    using Movie=ui_race::StrobeMovie;
    using V=Player::Value;
    // RacePause +28/+2C/+30, read at 377B3C/7BEC/7B94.
    const bool retry=ride.split() || ride.mode==Mode::License || ride.mode==Mode::Challenge;
    const bool picture_enabled=!ride.split();
    const bool confirm=ride.championship || ride.photo || (!ride.event.empty() && !retry);
    pause_action.clear();
    if(!pause_movie) {
        auto data=app.vfs()->read("menu/common/pause.strb");
        if(!data || !Movie::is_movie(*data))return false;
        pause_movie=std::make_shared<const Movie>(Movie::parse(*data));
    }
    pause=std::make_unique<Player>(pause_movie,[this,&app,retry,confirm,picture_enabled](std::string op,const std::vector<V>& args){
        for(char& c:op)c=char(std::toupper(static_cast<unsigned char>(c)));
        const auto arg=args.empty()?std::string{}:args.front().to_string();
        const int control=arg=="BRIGHTNESS"?0:1;
        if(op=="RETRYENABLE")return V::number(retry);
        if(op=="SCREENSETTINGENABLE")return V::number(picture_enabled);
        if(op=="CONFIRMEXIT")return V::number(confirm);
        if(op=="EXIT_MENU")pause_action=arg;
        if(op=="PLAY_SOUND")if(auto* system=app.sound())system->menu().play(arg);
        if(op=="NAVIGATEVERTICAL" && pause)pause->navigate(true,false);
        if(op=="NAVIGATEALL" && pause)pause->navigate(true,true);
        if(op=="DEFAULTVAL")return V::number(picture.v[control]);
        if(op=="SETVAL" && args.size()>1)picture.v[control]=std::clamp(int(args[1].to_number()),-5,5);
        return V{};
    });
    return true;
}

std::string Instruments::update_pause(App& app,double dt) {
    const auto& m=app.menu();
    if(m.pressed(PadButton::Start) || m.pressed(PadButton::Triangle))return "continue";
    if(m.vertical())pause->key(m.vertical()<0?0x26:0x28);
    if(m.horizontal())pause->key(m.horizontal()<0?0x25:0x27);
    if(m.pressed(PadButton::Cross))pause->key(0x20);
    RaceHud::point_movie(app,*pause);
    pause->advance(float(dt));
    return pause_action;
}
void Instruments::draw_pause() {
    if(pause)display->draw_movie(*pause_movie,*pause);
}
} // namespace tt::game
