#include "tt/race_audio.h"
#include "tt/bike_tire.h"
#include "tt/bike_sample.h"
#include "tt/ride_log.h"
#include "gt4r/menu/game.h"
#include <algorithm>
#include <cmath>

namespace tt::race {
namespace audio = gt4r::audio;

namespace {
namespace menu=gt4r::menu;
#include "race_playlist.inc"

// 2F4178 works in speed magnitude, truncating the interpolated pitch
// once before handing it to the layer player (36B584).
const auto wind_lo=motion::F::raw(0x41de38e1),wind_hi=motion::F::raw(0x43348e37);
constexpr int pitch_lo=2500,pitch_hi=7500;
int wind_pitch(motion::F speed) {
    const auto v=gt3r::ee::abs(speed);
    if(v<wind_lo)return pitch_lo;
    if(wind_hi<v)return pitch_hi;
    return gt3r::ee::to_int(motion::F(pitch_lo)+
        (v-wind_lo)*motion::F(pitch_hi-pitch_lo)/(wind_hi-wind_lo));
}
}
std::shared_ptr<audio::RacePlaylist> music_playlist(const gt4r::menu::GameState& game,int position) {
    auto list=playlist_from(game.bgm_playlist);
    if(list) {
        list->set_shuffle(game.bgm_playlist.shuffle!=0,game.bgm_playlist.seed,true);
        list->resume(position);
    }
    return list;
}

audio::RaceMusic music_kind(const game::RidePlan& ride,const tour::Events& book) {
    using game::Mode;
    using Kind=audio::RaceMusic;
    switch(ride.mode) {
    case Mode::Challenge:return Kind::Challenge;
    case Mode::License:return Kind::License;
    case Mode::Practice:return Kind::Other;
    case Mode::TimeTrial:case Mode::Free:return Kind::TimeTrial;
    case Mode::Championship:
        if(!ride.championship)return Kind::Race;
        // 349A70 compares one-based round and count. Recover it from
        // the recorded event even after the player has left the cup.
        for(const auto& cup:book.series)
            if(!cup.rounds.empty() && cup.rounds.back()==ride.event)return Kind::Last;
        return Kind::Championship;
    default:return Kind::Race;
    }
}

// 307150 reads RNW4 +94/+98, then 347298 expands the course mask
// into switch bytes used at 347D28. The first ten are the played
// wheel channels. The eleventh (course bit 8) has no producer here.
unsigned wheel_sounds(unsigned surfaces,unsigned flags) {
    constexpr unsigned paved=0x1381; // 0, 7..9, 12
    const unsigned road=flags&2?7:3;
    unsigned mask=surfaces&paved?road:0;
    constexpr unsigned other[]{0,0x10,0x20,0x20,0x20,8,4,0,0,0,0x40,0x81,0,0x200,0x400};
    for(unsigned i=0;i<std::size(other);++i)if(surfaces&(1u<<i))mask|=other[i];
    constexpr unsigned order[]{0,1,2,3,5,9,10,4,6,7};
    unsigned selected=0;
    for(unsigned i=0;i<std::size(order);++i)if(mask&(1u<<order[i]))selected|=1u<<i;
    return selected;
}

audio::RaceSoundTables sound_tables() {
    // SCUS-97502. The view matrix and distance law use the same units as
    // GT4 Online. Give the shared mixer the TT gains in its channel order.
    audio::RaceSoundTables t;
    // 3A0B48 converts hundredths using the EE product. 3A0AE8
    // remaps five columns through 584BC0 for the bike layout.
    constexpr int gains[][24]={
        {650,700,400,1200,150,400,1300,200,1000,100,600,350,400,320,700,100,155,900,1100,250,600,130,100,100},
        {350,470,0,0,40,30,20,0,50,30,300,50,400,160,700,0,0,480,780,0,50,30,100,100},
        {300,650,0,0,100,150,450,0,500,100,450,220,400,240,700,0,0,350,1200,130,250,100,100,100},
        {250,420,0,0,20,0,20,0,50,0,225,50,400,160,700,0,0,260,670,0,50,0,100,100},
        {500,1500,50,400,0,700,200,0,6000,30,600,500,800,120,1100,0,0,1000,1850,0,6000,30,100,100},
    };
    constexpr int channel[]{17,18,2,3,4,5,6,19,20,21,10,11,12,13,14,15,16,17,18,19,20,21,22,23};
    for(size_t i=0;i<t.gain.size();++i)for(size_t j=0;j<t.gain[i].size();++j)
        t.gain[i][j]=(gt3r::ee::int_to_f(gains[i][channel[j]])*motion::F::raw(0x3c23d70a)).host();
    for (size_t mode=0;mode<t.mics.size();++mode) {
        t.mics[mode][0]={.5f,9};
        t.mics[mode][1]={motion::F::raw(std::array{0x3e2e147au,0x3dccccccu,0x3d8f5c28u}[mode]).host(),9};
        t.mics[mode][2]={mode==2?.16f:.22f,9};
    }
    // 2FED98 selects the second 0x34-byte wind and cabin block.
    // Use the converted EE values. Wheel and impact settings follow it.
    const auto word=[](unsigned bits){return motion::F::raw(bits).host();};
    t.params = {
        word(0x3a1a2401),wind_lo.host(),wind_hi.host(),pitch_lo,pitch_hi,6,.4f,
        word(0x3b9d4951),word(0x4031c71b),word(0x432c38e2),.6f,1.5f,2.8f,
        .5f,1,1,word(0x41055554),word(0x428ae38d),.5f,1,1,
        .3f,1,word(0x43f4fffe),word(0x3b484368),.3f,.1f,.1f,.2f,2.5f,.6f,.3f,.5f,
    };
    t.online_test=t.found_mics=t.found_params=t.found_gains=true;
    return t;
}

audio::CarSoundState BikeSound::step(motion::Machine& bike,const Entry& timing,bool hear_impacts,
                                      std::array<motion::F,3> depths) {
    const auto& s=bike.state;
    audio::CarSoundState v;
    // 36AF8C..AFC4 and 36B148..B174 call 2E5E40/EA0/ED0 at 0
    // and one step back. These are the body anchor in course space
    // and its displacement, distinct from the mass centre and speed.
    using motion::F;
    const motion::BikeSample sample{s.read()};
    const auto position=[&](unsigned axis){return sample.position(axis,F{}).host();};
    const auto velocity=[&](unsigned axis){return (sample.displacement(axis)*F(60.f)).host();};
    // 36B188..36B1A8 calculates the length of the source displacement.
    // 36B5EC..36B730 reads spark point groups 2,1,3 in that order for
    // a moving rider. Ghost entries (type 1) do not have a live source.
    const F x=sample.displacement(0),y=sample.displacement(4),z=sample.displacement(8);
    if(bike.params.bytes[0x30]==1 && gt3r::ee::sqrt(x*x+y*y+z*z)>=F(.01f)) {
        auto level=[](F depth){const F v=depth*F(150.f);return v<F(1.5f)?v:F(1.5f);};
        const F second=level(depths[1]),first=level(depths[0]);
        v.scrape[0]=second.host();
        v.scrape[1]=first.host();
        const F hit=s.read().half(0x69e)!=0?second+first+level(depths[2]):F{};
        // Both branches around the target's contact read join at
        // 36B86C. Other bikes can also trigger the model impact.
        v.scrape_hit=(hit-F::raw(0x3727c5ac)).host();
    }
    v.position={position(0),position(4),position(8)};
    v.velocity={velocity(0),velocity(4),velocity(8)};
    v.course_distance=timing.station;
    if(timing.ghost)v.ghost_distance=timing.ghost->station;
    v.rank=timing.place;
    v.rpm=gt3r::rd16(s.bytes,0x51a); // 36B234, unsigned engine rpm
    v.idle_rpm=bike.params.h(0x20e);
    v.throttle=s.get(0x510);
    v.torque_full=s.get(0x508);
    v.torque_friction=s.get(0x50c);
    v.clutch=s.bytes[0x542];
    // 347128 initializes (fade,gear) to (0,1). 36B344..3D0 fades
    // back in over 20 updates. Upshifts restart at 7, downshifts
    // only play the shift sample. A fall's first tick resets the ramp.
    if(s.read().half(0x69e)==1)fade=-1,gear=1;
    if(fade<20)++fade;
    const int selected=std::max<int>(1,s.bytes[0x540]);
    if(selected>gear)fade=7;
    v.shift_change=selected!=gear;
    gear=selected;
    v.bank_gain=(gt3r::ee::int_to_f(fade)*F::raw(0x3d4ccccc)).host();
    v.engine_place=bike.params.bytes[0x111e];
    if(v.engine_place==4)v.engine_place=1;
    v.engine_level=s.bytes[0x620];
    v.exhaust_level=s.bytes[0x621];
    // 36B4A8..36B4F8, 36B7C0. The mixer applies /128 and /6144.
    // The pitch word is unsigned and separate from engine rpm at +51A.
    v.turbine_level=s.bytes[0x622];
    v.turbine_pitch=gt3r::rd16(s.bytes,0x518);
    v.blow_off=s.get(0x524);
    v.speed=s.get(0x55c);
    // 2F4178 and 2F42F8 both use the filtered wake on a bike. The
    // tucked riding flag quarters the rush before the 2.8 cap.
    const bool road=s.read().half(0x69e)<0 || !s.bytes[0x461]; // 30E928 >= 3
    if(road)v.wind_pitch=wind_pitch(s(0x55c));
    v.drag=road?bike.params.f(0x10b0).host():0.f;
    v.slipstream=v.cabin_wake=s.get(0x5c0);
    v.rush_gain=s.bytes[0x69d]&2?.25f:1.f;
    // 36B7F4..36B868 -> 2F4CC0. Field::report_contact already kept
    // the strongest TT impulse. RaceSound takes this normalized level
    // directly and applies its clash_scale exactly once. Only an object
    // is cleared on read. 2F4A90 clears wall and bike hits next tick.
    if(hear_impacts) {
        v.contact=s.get(0x624);
        v.contact_kind=s.bytes[0x628];
        if(v.contact_kind==2)bike.state.put(0x624,0.f);
    }
    // 36B96C..BB88 retains four mixer slots. 2E6568 maps their
    // positions as 0,0,1,1. 306DB8 and the other level readers use
    // the slot directly, so both audible wheels use the front anchor.
    for(unsigned i=0;i<4;++i) {
        auto& tire=v.wheels[i];
        const auto at=[&](unsigned axis){return sample.contact(i/2,axis,F{}).host();};
        tire.position={at(0),at(4),at(8)};
        tire.rolling=false;
        const auto w=motion::wheel_offset(i);
        // The paved-surface reader (306DB8) still copies the
        // reserved slot's zero squeal pitch to the silent note.
        tire.pitch=s.get(w+0xb8);
        if(i>=2)continue;
        tire.surface=s.bytes[w+0x89];
        tire.rolling=road && s.bytes[w+0xb3]!=0; // 2F4448 retains six unloaded steps
        tire.slip=s.get(w+0xb4);
        tire.rim_speed=std::abs(s.get(w+0x20));
        tire.width=bike.params.f(0x2e0+4*i).host();
    }
    return v;
}

audio::SoundListener Listener::step(const gt4r::race::ViewPose& pose,int mode,float look,
        const audio::CameraVelocity::View& key,bool cut,std::span<audio::CarSoundState> sources) {
    using Kind=audio::SoundListener::Kind;
    audio::SoundListener l;
    const auto& m=pose.view.m;
    l.position={pose.eye.x,pose.eye.y,pose.eye.z};
    l.right={m[0],m[4],m[8]};
    l.up={m[1],m[5],m[9]};
    l.forward={-m[2],-m[6],-m[10]};
    // 36B1B8..36B234. The mixer's target switch selects the row
    // within each pair. All other camera modes share row four.
    l.kind=(mode==0 || mode==1)?Kind::InCar:mode==2?Kind::Chase:Kind::Other;
    l.look=look;
    const auto velocity=motion.step(l.position,key,cut);
    if(velocity)l.velocity=*velocity;
    else {
        // 36B000. Skip the pitch shift for every source in this view.
        // GT4R divides two radial speeds. Zeroing both yields exactly 1.
        l.velocity={};
        for(auto& s:sources)s.velocity={};
    }
    return l;
}
} // namespace tt::race
