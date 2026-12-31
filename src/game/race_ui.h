#pragma once

#include "game/screens.h"
#include "tt/race_session.h"
#include "tt/bike_meter.h"
#include "gt4r/app/race_hud.h"
#include "gt4r/race/picture_settings.h"

namespace tt::game {
std::string duration(unsigned ms);
class Playback;
class OnlineRide;
class Instruments {
    std::unique_ptr<gt4r::RaceHud> display;
    std::shared_ptr<const gt4r::race::StrobeMovie> pause_movie;
    std::unique_ptr<gt4r::race::StrobePlayer> pause;
    std::string pause_action;
    motion::SteeringDisplay steering;
public:
    RaceHud& hud(){return *display;}
    bool metric=false;
    void setup(const Ride&);
    gt4r::race::PictureSettings picture;
    void prepare(App&,ByteSpan map);
    void draw(Ui&,const tt::race::Session&,const Ride&,int player,int frame,int count,int camera,
              const Playback* playback,const Bike& entry,const Bike& leader,bool side_by_side,
              gt3r::overlay::Host* overlays,const OnlineRide* network);
    void open_pause(App&,const Ride&);
    bool paused()const{return bool(pause);}
    void resume(){pause.reset();}
    std::string update_pause(App&,double);
    void draw_pause();
};
} // namespace tt::game
