// Exercise the same host adapters as the race and the Controls preview.
// Only the two explicitly named virtual pads may be sent feedback.
#include "tt/assets.h"
#include "tt/bike_session.h"
#include "tt/bike_tire.h"
#include "tt/race_device.h"
#include "base/file.h"
#include "gt4r/formats/course/course_file.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace gt3r;
namespace ctl=gt4r::input;
namespace m=tt::motion;
constexpr double dt=1./60;
void check(bool ok,const std::string& name) {
    if(!ok)throw std::runtime_error(name);
}

struct Pad {
    const char* name;
    Uint16 product;
    SDL_JoystickID id=0;
    SDL_Joystick* stick=nullptr;
    Uint16 low=0,high=0,left=0,right=0;
    static bool SDLCALL triggers(void* context,Uint16 l,Uint16 r) {
        auto& p=*static_cast<Pad*>(context);
        p.left=l;
        p.right=r;
        return true;
    }
    static bool SDLCALL rumble(void* context,Uint16 l,Uint16 h) {
        auto& p=*static_cast<Pad*>(context);
        p.low=l;
        p.high=h;
        return true;
    }
    void attach(bool wheel=false) {
        SDL_VirtualJoystickDesc d{};
        SDL_INIT_INTERFACE(&d);
        d.type=wheel?SDL_JOYSTICK_TYPE_WHEEL:SDL_JOYSTICK_TYPE_GAMEPAD;
        d.vendor_id=0xfffe;
        d.product_id=product; // a distinct SDL mapping for each name
        d.naxes=wheel?3:SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons=wheel?12:SDL_GAMEPAD_BUTTON_COUNT;
        d.nhats=wheel?1:0;
        d.name=name;
        d.userdata=this;
        d.Rumble=rumble;
        d.RumbleTriggers=triggers;
        id=SDL_AttachVirtualJoystick(&d);
        if(!id || !(stick=SDL_OpenJoystick(id)))throw std::runtime_error(SDL_GetError());
        if(wheel) {
            check(SDL_SetJoystickVirtualAxis(stick,1,SDL_MAX_SINT16) &&
                SDL_SetJoystickVirtualAxis(stick,2,SDL_MAX_SINT16),"Resting pedals");
        } else for(auto a:{SDL_GAMEPAD_AXIS_LEFT_TRIGGER,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER})
            check(SDL_SetJoystickVirtualAxis(stick,a,SDL_MIN_SINT16),"Resting trigger");
        low=high=left=right=0;
    }
    void press(SDL_GamepadButton button,bool on) {
        check(SDL_SetJoystickVirtualButton(stick,button,on),"Set virtual button");
    }
    void detach() {
        if(stick)SDL_CloseJoystick(stick);
        if(id)SDL_DetachVirtualJoystick(id);
        stick=nullptr;
        id=0;
    }
    ~Pad(){detach();}
};

void update(InputManager& input) {
    SDL_UpdateJoysticks();
    SDL_Event e;
    while(SDL_PollEvent(&e))input.handle_event(e);
    input.update(dt);
}
void verify_device(const InputManager& input,int i,const Pad& pad) {
    check(SDL_IsJoystickVirtual(pad.id) && input.device_name(i)==pad.name,"Virtual pad selection");
    int n=0,matches=0;
    auto ids=SDL_GetJoysticks(&n);
    for(int j=0;j<n;++j) {
        const auto* name=SDL_GetJoystickNameForID(ids[j]);
        if(name && std::string_view(name)==pad.name)++matches;
    }
    SDL_free(ids);
    check(matches==1,"Ambiguous virtual pad");
}

ctl::CarFeel road(m::Field& field) {
    auto& bike=field.bikes.front();
    auto& s=bike.state;
    s.put(0x55c,-18);
    s.values(0x4a8,{1,.25f});
    s.put(0x6ac,.875f);
    s.byte(0x6b8,1);
    s.put(0x490,2);
    s.put(0x498,-1);
    s.byte(0x648,1);
    bike.feedback.byte(0,1);
    bike.feedback.byte(1,57);
    bike.feedback.byte(2,128);
    for(unsigned i=0;i<2;++i) {
        const auto w=m::wheel_offset(i);
        s.put(w+0x48,200);
        s.put(w+0x38,i?-1:1);
        s.put(w+0x3c,1);
        s.put(w+0xb4,i?.8f:.5f);
        s.byte(w+0x89,i?0:10);
    }
    const auto first=m::wheel_offset(0),rear=m::wheel_offset(1);
    auto sample=[&]{return tt::input::bike_feel(field,0);};
    const auto f=sample();
    check(f.pad_output && f.speed==18 && f.brake==.875f && f.throttle==1,"Pedals and speed");
    check(f.wheels[0].kerb && !f.wheels[1].kerb && !f.wheels[2].grounded && !f.wheels[3].grounded &&
        f.wheels[1].slide==.8f && f.offroad,"Two tire contacts");
    check(f.understeer==1 && f.oversteer==0 && f.steer_force==0,"TT steering channels");
    check(f.abs_level>=.4f && f.traction>.5f,"Lock and rear wheelspin");
    s.put(first+0x38,-1);
    s.put(rear+0x48,0);
    check(sample().traction==0 && sample().abs_level==0,"Only a grounded rear tire drives");
    s.byte(0x615,2);
    check(sample().traction>.5f,"Traction control cut");
    s.byte(0x542,3);
    check(sample().traction==0,"Gear change");
    s.byte(0x615,0);
    s.byte(0x542,0);
    s.put(first+0x38,1);
    s.put(rear+0x48,200);
    for(unsigned tag=0;tag<24;++tag) {
        s.byte(first+0x89,tag);
        check(sample().wheels[0].kerb==(tag==1 || tag==10 || tag==11 || tag==21),"Kerb tag");
    }
    s.byte(first+0x89,10);
    for(auto off:{0x486u,0x487u,0x4d2u}) {
        s.byte(off,1);
        check(!sample().pad_output,"Disabled source or finish");
        s.byte(off,0);
    }
    s.half(0x69e,12);
    check(!sample().pad_output,"Rider down");
    s.half(0x69e,-180);
    check(sample().pad_output,"Rejoined rider");
    s.half(0x69e,0);
    check(!tt::input::bike_feel(field,1).pad_output,"Absent second bike");
    auto hit=[&](int car,int kind,float strength) {
        auto& h=field.hits.emplace_back();
        h.car=car;
        h.kind=kind;
        h.strength=m::F(strength);
    };
    hit(1,0,5000);
    hit(0,2,6000);
    hit(0,1,-.125f);
    hit(0,0,900);
    const auto result=sample();
    check(result.impulse==1875 && result.impact==1875/bike.params.f(0x48).host(),"Player impact routing");
    return result;
}

void mouse_pedals() {
    // The desktop mouse profile contributes only to the race pad. Use
    // its output directly so the test never needs a physical mouse.
    for(auto button:{PadButton::Cross,PadButton::Square}) {
        PadState race;
        race.connected=true;
        race.buttons=1u<<unsigned(button);
        race.pressure[size_t(button)]=255;
        race.set_axis(PadAxis::LX,-1);
        const auto classic=tt::input::classic_input({},race,true).frame;
        const auto steer=tt::input::classic_input({},race,false).frame;
        const auto modern=ctl::modern_input({},race).frame;
        const bool gas=button==PadButton::Cross;
        check(classic.steer==4096 && steer.steer==4096 && modern.steer==4096,"Mouse lock in both layouts");
        check(!steer.throttle && !steer.brake,"Steering alone leaves Classic pedals alone");
        check(classic.throttle==gas && classic.brake==!gas && !classic.third,"Classic mouse pedals");
        check(modern.throttle==4096*gas && modern.brake==4096*!gas && !modern.third,"Modern mouse pedals");
    }
}

void keyboard() {
    for(bool classic:{false,true}) {
        IniDocument cfg;
        cfg.set("player1","controller","keyboard");
        if(classic)cfg.set("player1","race","original");
        ctl::translate_config(cfg);
        InputManager input;
        input.load(cfg);
        check(ctl::console_layout(input,0)==classic,"Fresh keyboard uses Modern unless Classic is selected");
        tt::input::DigitalSteering keys;
        auto read=[&]{return tt::input::device_input(input,0,{},keys).frame;};
        auto hold=[&](SDL_Scancode code) {
            SDL_Event key{};
            key.type=SDL_EVENT_KEY_DOWN;
            key.key.scancode=code;
            key.key.down=true;
            m::PadFrame frame{};
            for(int i=0;i<12;++i) {
                input.handle_event(key);
                input.update(dt);
                frame=read();
            }
            const auto held=frame;
            for(int i=0;i<7;++i) {
                input.update(dt);
                frame=read();
            }
            check(!frame.steer,"Released steering centers");
            return held;
        };
        check(hold(SDL_SCANCODE_LEFT).steer==4096 && hold(SDL_SCANCODE_A).steer==4096,"Keyboard left");
        check(hold(SDL_SCANCODE_RIGHT).steer==-4096 && hold(SDL_SCANCODE_D).steer==-4096,"Keyboard right");
        auto down=hold(SDL_SCANCODE_DOWN);
        if(classic)check(!down.brake && down.nitrous==4,"Classic Down moves the rider back");
        else check(down.brake==4096 && !down.nitrous,"Modern Down brakes");
        check(hold(SDL_SCANCODE_S).brake,"Keyboard main brake");
        const auto rear=hold(classic?SDL_SCANCODE_C:SDL_SCANCODE_SPACE);
        check(rear.third && !rear.brake,"Rear brake stays independent of the main brake");
        check(hold(classic?SDL_SCANCODE_Z:SDL_SCANCODE_F).nitrous==1,"Keyboard tuck");
        check(hold(classic?SDL_SCANCODE_UP:SDL_SCANCODE_V).nitrous==2,"Keyboard moves the rider forward");
        check(hold(SDL_SCANCODE_W).throttle==(classic?1:4096),"Classic button and Modern pedal requests");
    }
}

void devices(const ctl::CarFeel& f) {
    ctl::register_extra_controls();
    ctl::register_original_race_copy();
    keyboard();
    mouse_pedals();
    Pad a{"P1 TT virtual test",1},b{"P2 TT virtual test",2},rim{"TT virtual wheel test",3};
    a.attach();
    b.attach();
    InputManager input;
    IniDocument cfg;
    cfg.set("input","background","on");
    cfg.set("player1","controller",a.name);
    cfg.set("player2","controller",b.name);
    cfg.set("player1","race","original");
    cfg.set("player1","rumble","original");
    cfg.set("player2","race","modern");
    cfg.set("player2","rumble","modern");
    ctl::translate_config(cfg);
    input.load(cfg);
    update(input);
    verify_device(input,0,a);
    verify_device(input,1,b);
    check(input.gt3_rumble(0) && !input.gt3_rumble(1),"Distinct rumble choices");
    check(ctl::console_layout(input,0) && !ctl::console_layout(input,1),"Distinct layouts");
    tt::input::DigitalSteering keys[2];
    auto read=[&](int p){return tt::input::device_input(input,p,{},keys[p]).frame;};
    auto axis=[&](Pad& pad,SDL_GamepadAxis id,Sint16 value) {
        check(SDL_SetJoystickVirtualAxis(pad.stick,id,value),"Move virtual stick");
        update(input);
    };
    auto response=[&](int p){return tt::input::device_input(input,p,{},keys[p]);};
    // Classic and Modern both feed the bike's signed 1/4096 steering
    // channel. A held direction must reach the same lock as the stick.
    for(int p=0;p<2;++p) {
        auto& pad=p?b:a;
        for(auto key:{SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT}) {
            const bool left=key==SDL_GAMEPAD_BUTTON_DPAD_LEFT;
            pad.press(key,true);
            update(input);
            auto frame=read(p);
            check(frame.steer==(left?348:-348) && (frame.flags&1),"Digital steering starts gradually");
            for(int i=1;i<12;++i)frame=read(p);
            check(frame.steer==(left?4096:-4096) && !read(1-p).steer,"Full digital steering");
            pad.press(key,false);
            update(input);
            for(int i=0;i<7;++i)frame=read(p);
            check(!frame.steer && !(frame.flags&1),"Released steering centers");
            axis(pad,SDL_GAMEPAD_AXIS_LEFTX,left?SDL_MIN_SINT16:SDL_MAX_SINT16);
            check(read(p).steer==(left?4096:-4096),"Stick reaches lock immediately");
            axis(pad,SDL_GAMEPAD_AXIS_LEFTX,0);
            check(!read(p).steer,"Released stick centers immediately");
        }
    }
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,-10000);
    check(!read(1).nitrous,"Modern rider threshold");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,SDL_MIN_SINT16);
    check(read(1).nitrous==2,"Modern stick moves forward");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,0);
    PadTarget gas{PadTarget::Kind::Button,PadButton::Cross};
    check(input.bind(0,gas,{InputSource::Kind::PadButton,SDL_GAMEPAD_BUTTON_WEST},true),"Classic host binding");
    check(input.bind_race(1,extra_control(ctl::kRiderFore),
        {InputSource::Kind::PadButton,SDL_GAMEPAD_BUTTON_NORTH},true),"Custom rider binding");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,SDL_MIN_SINT16);
    check(!read(1).nitrous,"Replacing Move forward removes the old axis");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,SDL_MAX_SINT16);
    check(read(1).nitrous==4,"The opposite direction keeps its binding");
    input.clear_race_target(1,extra_control(ctl::kRiderAft),BindingSet::Controller);
    update(input);
    check(!read(1).nitrous,"Clearing Move back removes the old axis");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,0);
    const InputSource brake{InputSource::Kind::PadAxis,SDL_GAMEPAD_AXIS_LEFT_TRIGGER};
    const InputSource throttle{InputSource::Kind::PadAxis,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};
    check(input.bind_race(1,{PadTarget::Kind::Button,PadButton::Square},brake,true) &&
        input.bind_race(1,gas,throttle,true),"Modern pedals");
    a.press(SDL_GAMEPAD_BUTTON_WEST,true);
    b.press(SDL_GAMEPAD_BUTTON_NORTH,true);
    update(input);
    check(!(read(0).flags&2) && read(0).throttle==1 && !read(1).throttle,"Classic host remap and player isolation");
    check((read(1).nitrous&2) && !(read(0).nitrous&2),"Modern rider shift");
    IniDocument saved;
    ctl::save_config(input,saved);
    check(saved.get("player1","rumble")=="original" && saved.get("player2","rumble")=="modern",
        "Launcher rumble words");
    ctl::translate_config(saved);
    input.load(saved);
    update(input);
    check(read(0).throttle==1 && (read(1).nitrous&2),"Reload bindings");
    a.press(SDL_GAMEPAD_BUTTON_WEST,false);
    b.press(SDL_GAMEPAD_BUTTON_NORTH,false);
    update(input);
    check(!read(0).throttle && !(read(1).nitrous&2),"Release both players");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,SDL_MAX_SINT16);
    check(!read(1).nitrous,"Cleared axis stays clear after reload");
    // A port profile from before rider axes were editor bindings.
    auto legacy=saved;
    legacy.remove("input","tt_rider_axes");
    legacy.remove("player2.race","Extra2");
    legacy.remove("player2.race","Extra3");
    legacy.set("player2.race","LY","pad.lefty deadzone=0.08");
    ctl::translate_config(legacy);
    input.load(legacy);
    update(input);
    check(read(1).nitrous==4,"Legacy stick moves back");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,SDL_MIN_SINT16);
    check(read(1).nitrous==2,"Legacy stick moves forward");
    axis(b,SDL_GAMEPAD_AXIS_LEFTY,0);
    input.load(saved);
    update(input);
    check(SDL_SetJoystickVirtualAxis(b.stick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,SDL_MAX_SINT16),"Trigger press");
    update(input);
    check((read(1).flags&2) && read(1).throttle==4096 && !read(0).throttle,"Analog throttle");
    check(SDL_SetJoystickVirtualAxis(b.stick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,SDL_MIN_SINT16),"Trigger release");
    update(input);

    ctl::RaceFeedback p1,p2;
    const ctl::FeedbackOptions on{true,true},off{false,false};
    auto send=[&](ctl::RaceFeedback& output,int i,const Pad& pad,ctl::FeedbackOptions o=ctl::FeedbackOptions{}) {
        verify_device(input,i,pad);
        output.frame(input,i,o,dt);
    };
    p1.step(f,dt);
    p2.step(f,dt);
    const auto modern=p2.rumble(false,false);
    auto neutral=f;
    neutral.impulse=neutral.impact=0;
    p2.step(neutral,dt);
    const auto force=p2.force({false,true});
    check(!force.triggers_on && force.wheel_on && force.jolt==.375f && force.abs_level==f.abs_level &&
        force.traction==f.traction,"Strongest impact between displayed frames");
    send(p1,0,a);
    send(p2,1,b);
    check(a.low==57*257 && a.high==65535,"Classic motor levels");
    check(b.low==modern.large*257 && b.high==modern.small*257 && b.low!=a.low && b.high,
        "Modern motor levels");
    input.set_rumble_strength(0,.5f);
    input.set_rumble(0,{120,80});
    check(a.low==40*257 && a.high==60*257 && b.low==modern.large*257 && b.high==modern.small*257,
        "Per-player rumble strength scales only the selected device");
    input.set_rumble_strength(0,1);
    check(!p2.force(on).jolt,"Impact consumed");
    update(input); // The shared manager applies trigger effects on the next update.
    check(b.left && b.right && !a.left && !a.right,"Brake and throttle impulses");
    p1.stop(input,0);
    check(!a.low && !a.high && b.low && b.high,"Pause one rider");
    send(p2,1,b,off);
    update(input);
    check(!b.low && !b.high && !b.left && !b.right,"Disable vibration");
    p2.step(f,dt);
    send(p2,1,b);
    p2.step({},dt);
    send(p2,1,b);
    check(!b.low && !b.high,"Automatic control stops feedback");
    p1.step(f,dt);
    for(int j=0;j<10;++j)send(p1,0,a);
    check(!a.low && !a.high && !p1.feeling(),"No new physics step");
    p1.step(f,dt);
    send(p1,0,a);
    a.detach();
    update(input);
    check(input.device_name(0)!=a.name && input.device_name(1)==b.name,"Hot unplug");
    p1.stop(input,0);
    a.attach();
    update(input);
    send(p1,0,a);
    check(!a.low && !a.high,"Reconnected device starts idle");
    input.set_rumble_mode(0,"auto");
    p1.step(f,dt);
    send(p1,0,a);
    // The kerb pulse depends on the running clock even after stop().
    const auto current=p1.rumble(false,false);
    check(a.low==current.large*257 && a.high==current.small*257 && a.low>57*257,"Auto uses Modern after reconnect");
    p1.stop(input,0);
    p2.stop(input,1);

    // First race edit while Classic is selected. The host converts
    // the current menu assignments to TT actions before applying it.
    axis(a,SDL_GAMEPAD_AXIS_RIGHTY,SDL_MIN_SINT16);
    check(read(0).throttle && !response(0).stick[3],"Classic uses the stick for throttle");
    axis(a,SDL_GAMEPAD_AXIS_RIGHTY,0);
    axis(b,SDL_GAMEPAD_AXIS_RIGHTX,SDL_MAX_SINT16);
    check(response(1).stick[2]>.99f && !read(1).throttle,"Modern look to the right");
    axis(b,SDL_GAMEPAD_AXIS_RIGHTX,0);
    check(ctl::console_layout(input,0),"Classic before an edit");
    check(input.bind_race(0,{PadTarget::Kind::Button,PadButton::R1},
        {InputSource::Kind::PadButton,SDL_GAMEPAD_BUTTON_NORTH},true),"Assign camera while Classic");
    update(input);
    check(!ctl::console_layout(input,0),"Classic converts to Custom");
    auto converted=[&] {
        a.press(SDL_GAMEPAD_BUTTON_NORTH,true);
        a.press(SDL_GAMEPAD_BUTTON_DPAD_UP,true);
        a.press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);
        update(input);
        auto in=response(0);
        check(in.views==ctl::RaceInput::kPlayView && in.frame.shift==-1 && in.frame.nitrous==2,
            "Converted change view, downshift and move forward");
        a.press(SDL_GAMEPAD_BUTTON_NORTH,false);
        a.press(SDL_GAMEPAD_BUTTON_DPAD_UP,false);
        a.press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);
        a.press(SDL_GAMEPAD_BUTTON_EAST,true);
        a.press(SDL_GAMEPAD_BUTTON_WEST,true);
        update(input);
        in=response(0);
        check(in.views==ctl::RaceInput::kBackView && in.frame.nitrous==8 && in.frame.throttle,
            "Converted look back and player throttle");
        a.press(SDL_GAMEPAD_BUTTON_EAST,false);
        a.press(SDL_GAMEPAD_BUTTON_WEST,false);
        axis(a,SDL_GAMEPAD_AXIS_LEFTY,10000);
        check(!read(0).nitrous,"Converted stick keeps its rider threshold");
        axis(a,SDL_GAMEPAD_AXIS_LEFTY,SDL_MAX_SINT16);
        check(read(0).nitrous==4 && !read(1).nitrous,"Converted left stick moves rider back");
        axis(a,SDL_GAMEPAD_AXIS_LEFTY,0);
        axis(a,SDL_GAMEPAD_AXIS_RIGHTY,SDL_MIN_SINT16);
        check(read(0).throttle==4096 && !response(0).stick[3],"Converted right stick throttle");
        axis(a,SDL_GAMEPAD_AXIS_RIGHTY,0);
    };
    converted();
    IniDocument custom;
    ctl::save_config(input,custom);
    ctl::translate_config(custom);
    input.load(custom);
    update(input);
    converted();

    // Switch to a wheel without touching player two's custom controls.
    rim.attach(true);
    update(input);
    input.set_device_filter(0,rim.name);
    input.set_race_layout(0,"modern");
    update(input);
    verify_device(input,0,rim);
    verify_device(input,1,b);
    check(input.wheel_steering(0) && !input.wheel_steering(1),"Wheel steering assignment");
    check(SDL_SetJoystickVirtualAxis(rim.stick,0,SDL_MAX_SINT16) &&
        SDL_SetJoystickVirtualAxis(rim.stick,1,SDL_MIN_SINT16) &&
        SDL_SetJoystickVirtualButton(rim.stick,6,true) &&
        SDL_SetJoystickVirtualButton(rim.stick,4,true),"Wheel inputs");
    update(input);
    for(const auto& wheel:{ctl::WheelSettings{2,200},ctl::WheelSettings{3,900}}) {
        const auto in=tt::input::device_input(input,0,wheel,keys[0]);
        check(in.frame.kind==(wheel.wheel==2?4:6) && in.frame.steer==-4096,"Wheel type and rotation");
        check(in.frame.throttle==4096 && !in.frame.brake && in.frame.shift==1,"Wheel pedals and paddle");
        check((in.frame.nitrous&1) && (in.special&0x10),"Tuck on wheel");
    }
    check(SDL_SetJoystickVirtualAxis(rim.stick,0,SDL_MIN_SINT16) &&
        SDL_SetJoystickVirtualAxis(rim.stick,1,SDL_MAX_SINT16) &&
        SDL_SetJoystickVirtualAxis(rim.stick,2,SDL_MIN_SINT16) &&
        SDL_SetJoystickVirtualButton(rim.stick,1,true),"Wheel release and braking");
    update(input);
    const auto frame=read(0);
    check(frame.steer==4096 && !frame.throttle && frame.brake==4096 && frame.third==1,"Wheel and rear brake");
    rim.detach();
    update(input);
    input.set_device_filter(0,a.name);
    update(input);
    verify_device(input,0,a);
    check(!input.wheel_steering(0) && !read(0).steer,"Return to gamepad");
}
} // namespace

int main(int argc,char** argv)try {
    if(argc!=2)throw std::runtime_error("usage: tt_device_test DISC");
    auto file=gt3r::File::open(argv[1]);
    auto image=tt::mount(*file);
    gt3r::Volume vol(image,0,image.size(),"TT.VOL");
    auto db=tt::database(vol);
    auto data=tt::require(vol,"crs/tt_tsukuba");
    using namespace gt4r::course;
    auto runway=Runway::parse(CourseFile::parse(data).section(data,kSlotRunway));
    m::Field field(runway);
    auto bikes=db.cars();
    auto bike=std::find_if(bikes.begin(),bikes.end(),[](auto& x){return x.model=="ttsu0020";});
    check(bike!=bikes.end(),"Missing bike");
    field.bikes.emplace_back().equip(tt::bike_spec(db,tt::stock_bike(db,bike->label)),tt::require(vol,"car/open/"+bike->model));
    auto f=road(field);
    if(!SDL_Init(SDL_INIT_GAMEPAD))throw std::runtime_error(SDL_GetError());
    devices(f);
    SDL_Quit();
    std::cout<<"TT device tests passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    SDL_Quit();
    return 1;
}
