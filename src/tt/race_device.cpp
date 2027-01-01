#include "tt/race_device.h"
#include "tt/bike_session.h"
#include "tt/bike_tire.h"
#include "input/touch_controls.h"

#include <algorithm>
#include <cmath>

namespace tt::input {
namespace ctl=gt4r::input;
// The on-screen D-pad and stick hold these by number (tools/touch.patch).
static_assert(gt3r::kTouchRiderFore==int(ctl::kRiderFore) && gt3r::kTouchRiderAft==int(ctl::kRiderAft));

Response classic_input(const gt3r::PadState& menu,const gt3r::PadState& race,bool mouse_pedals) {
    auto port=ctl::pad_port(menu,race);
    if(mouse_pedals)ctl::press_mouse_pedals(port,race,{});
    // Only the host editor assigns physical inputs. Old KeyconfigRoot
    // data must never remap them a second time.
    return read_pad(port,{},0);
}

gt4r::input::RaceInput device_input(const gt3r::InputManager& input,int index,
    const gt4r::input::WheelSettings& wheel,
    DigitalSteering& keys) {
    const auto& buttons=input.race_pad(index);
    ctl::RaceInput in;
    if(ctl::console_layout(input,index) && !input.wheel_steering(index)) {
        const auto response=classic_input(input.pad(index),buttons,
            input.mouse_steering(index)==gt3r::InputManager::MouseSteering::Pedals);
        in.frame=response.frame;
        in.views=response.views;
        in.special=response.special;
    } else {
        in=ctl::read_player(input,index,wheel);
        // Modern Up/Down already mean ghost and driving line.
        // Stick halves are normal bindings. Reading LY here would
        // silently reactivate a cleared or replaced rider command.
        in.frame.nitrous=rider_actions(in.frame.nitrous&1,
            buttons.extra_down(ctl::kRiderFore),
            buttons.extra_down(ctl::kRiderAft),
            in.views&ctl::RaceInput::kBackView);
    }
    // A host D-pad reports a direction (Classic uses +/-2). TT's
    // steering expects the same range as a stick in either layout.
    keys.apply(in.frame);
    return in;
}

ctl::CarFeel bike_feel(const motion::Field& field,size_t slot) {
    ctl::CarFeel f;
    if(slot>=field.bikes.size())return f;
    const auto& machine=field.bikes[slot];
    const auto b=machine.input();
    const auto s=b.state,p=b.params;
    // 315548 suppresses pad output during automatic control and a fall.
    // A negative recovery timer only excludes contact after rejoining.
    if(b.alternate() || s.half(0x69e)>0 || s.byte(0x4d2))return f;
    f.pad_output=true;
    f.speed=std::abs(s(0x55c).host());
    f.throttle=s(0x4a8).host();
    f.brake=std::max(s(0x4ac).host(),b.rear_pedal().host());
    const auto& pad=machine.feedback.bytes;
    f.small=pad[0];
    f.rumble=pad[1];
    f.steer_force=std::clamp((0x80-int(pad[2]))/127.f,-1.f,1.f);
    f.offroad=s.byte(0x648)!=0;
    f.understeer=std::clamp(s(0x490).host(),0.f,1.f);
    f.oversteer=std::clamp(s(0x498).host(),0.f,1.f);

    // Modern rumble and trigger effects use GT4R's response to slip.
    // 303EA0 selects the same tire row and brake gains by bike axle.
    for(unsigned i=0;i<2;++i) {
        const auto w=motion::wheel(b,i);
        const auto tag=w.byte(0x89);
        auto& t=f.wheels[i];
        t.grounded=w(0x48).host()>0;
        t.slip_ratio=w(0x38).host();
        t.slide=w(0xb4).host();
        t.kerb=tag==1 || tag==10 || tag==11 || tag==21;
        if(!t.grounded)continue;
        const auto row=motion::tire_base(b,i);
        ctl::tire_feedback(f,{t.slip_ratio,w(0x34).host(),w(0x60).host(),
            w(0x68).host(),w(0x6c).host(),w(0x58).host()*w(0x4c).host(),
            p(row+0x164).host(),p(row+0xb8).host(),p(row+0x168).host()*p(0x1078+4*i).host(),
            p(0x1070+4*i).host(),w(0x3c).host()},i==1);
    }
    ctl::traction_feedback(f,s.byte(0x615)==2 && s.byte(0x542)!=3,s(0x4b4).host());
    for(const auto& h:field.hits)if(h.car==int(slot) && (h.kind==0 || h.kind==1))
        f.impulse=std::max(f.impulse,std::abs(h.strength.host())*(h.kind==1?15000.f:1.f));
    if(const float mass=p(0x48).host();mass>0)f.impact=f.impulse/mass;
    return f;
}

} // namespace tt::input
