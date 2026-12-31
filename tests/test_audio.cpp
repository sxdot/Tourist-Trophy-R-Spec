// Mix the original banks offline with the same sound code as the application.
#include "tt/race_audio.h"
#include "tunnel_road.h"
#include "tt/ride_log.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/menu/game.h"
#include "tt/replay_camera.h"
#include "gt4r/race/simulation.h"
#include "tt/assets.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/audio/sound_library.h"
#include "gt4r/audio/stream_voices.h"
#include "audio/voice_mixer.h"
#include "base/file.h"
#include "vfs/vfs.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string_view>
#include <vector>

namespace {
using namespace gt4r;
void check(bool good,const std::string& why) { if(!good)throw FormatError(why); }
struct Output {
    gt3r::VoiceMixer mixer;
    audio::SoundDriver driver{mixer};
    int peak[2]{};
    void step() {
        constexpr auto n=audio::SoundDriver::kSamplesPerUpdate;
        std::array<s16,2*n> pcm{};
        driver.update();
        mixer.mix(pcm.data(),n);
        for(size_t i=0;i<pcm.size();++i)peak[i%2]=std::max(peak[i%2],std::abs(int(pcm[i])));
    }
    int audible(const std::string& name)const {
        const int low=std::min(peak[0],peak[1]);
        check(low>8,"Silent output: "+name);
        return low;
    }
};

// The motorcycle's shift transient and the engine layers are independent.
// Use the same banks and listener for both runs, reloading after changing the mod.
void mod_mix(gt3r::Volume& vol,const audio::CarSoundFiles& files) {
    gt3r::Vfs vfs(&vol);
    const auto render=[&] {
        Output out;
        auto lib=std::make_shared<audio::SoundLibrary>(vfs);
        audio::CarSound car(vfs,out.mixer,&out.driver,lib);
        auto mix=std::make_shared<audio::RaceMix>();
        mix->tables=tt::race::sound_tables();
        car.set_mix(mix);
        check(car.load(files),"Mod test motorcycle banks");
        audio::CarSoundState bike;
        bike.engine_level=bike.exhaust_level=64;
        bike.rpm=6000;
        bike.shift_change=true;
        bike.bank_gain=.5f;
        audio::SoundListener camera;
        camera.kind=audio::SoundListener::Kind::InCar;
        car.update(bike,camera,true);
        return car.report();
    };
    const auto stock=render();
    gt3r::ModInfo mod;
    mod.sound_gains={{"shift_change",0},{"exhaust",.25f}};
    vfs.apply_mods({mod});
    const auto adjusted=render();
    check(stock.notes==1 && adjusted.notes==0,"Mute only the shift effect");
    check(stock.engine_gain>0 && adjusted.engine_gain==stock.engine_gain &&
          stock.exhaust_gain>0 && adjusted.exhaust_gain==stock.exhaust_gain*.25f,"Exhaust gain during shift");
}

// Exercise the actual GT4R mixer's gain rows, placements and pitch.
// x-right, y-up, forward -z. After a cut the first sample has no shift.
void listener_checks(audio::CarSound& car,audio::CarSoundState bike) {
    using Row=audio::SoundView;
    tt::race::Listener listener;
    race::ViewPose pose{};
    pose.view=gt3r::render::look_at({0,0,0},{0,0,-1},{0,1,0});
    const auto hear=[&](int mode,bool target,bool cut=false,float look=0.f) {
        auto source=bike;
        const auto l=listener.step(pose,mode,look,{mode},cut,std::span(&source,1));
        car.update(source,l,target);
        return car.report();
    };
    bike.position={0,0,-5};
    bike.velocity={0,0,-60};
    check(hear(2,true).doppler==1,"First sound sample");
    constexpr float step=5.5241666f;
    auto r=hear(2,false);
    check(r.view==Row::ChaseOther && std::abs(r.doppler-step/(step+1))<1e-6f,"Passing a stationary eye");
    pose.eye.z=-1;
    r=hear(2,true);
    check(r.view==Row::ChaseTarget && r.doppler==1,"Travelling with the bike");
    pose.eye.z=-1.5f;
    check(std::abs(hear(2,true).doppler-(step+.5f)/(step+1))<1e-6f,"Moving eye");
    check(hear(2,true,true).doppler==1,"Cut at same camera id");
    r=hear(0,true,false,std::numbers::pi_v<float>/2);
    check(r.view==Row::InCarTarget && r.doppler==1 && r.engine.x<-.99f && r.exhaust.x>.99f,"Look across bike");
    check(hear(1,false).view==Row::InCarOther,"Other bike from onboard");
    pose.view=gt3r::render::look_at({0,0,0},{0,0,-1},{-1,0,0});
    bike.position={0,4,-4.5f};
    r=hear(3,true);
    check(r.view==Row::Other && std::abs(r.engine.x-.8f)<1e-5f && std::abs(r.engine.z-.6f)<1e-5f,
          "Rolled camera right vector");
    bike.position.z=0;
    check(hear(-1,false).view==Row::Other,"Unclassified camera");
    check(std::string(audio::CarSound::wheel_note_name(0))=="on_skill_motorcycle","TT squeal program");
    bike.engine_level=64;
    bike.exhaust_level=32;
    bike.wind_pitch=3141;
    bike.bank_gain=1;
    bike.contact=0;
    bike.shift_change=false;
    const auto full=hear(0,true);
    bike.bank_gain=.5f;
    bike.shift_change=true;
    bike.contact=.4f;
    bike.contact_kind=2;
    const auto loud=hear(0,true);
    check(full.engine_gain>0 && full.exhaust_gain>0 && loud.engine_gain==.5f*full.engine_gain &&
          loud.exhaust_gain==.5f*full.exhaust_gain && loud.wind_rpm==3141,"Mixer bank gains and wind pitch");
    check(loud.notes==full.notes+2 && hear(2,true).notes==full.notes+1 && hear(2,false).notes==full.notes,
          "Shift and impact mix gates");
}
void director_checks(gt3r::Vfs& vfs,const std::string& path,const std::string& region) {
    using D=race::DiveDirector;
    using Kind=D::Kind;
    using V=gt3r::render::Vec3;
    const auto data=vfs.read(path);
    check(data.has_value(),"Missing motorcycle");
    const auto mounts=race::read_camera_mounts(*data);
    check(mounts.size()>=21,"TT replay camera places");
    race::CarState state{};
    state.forward={0,0,-1};
    state.velocity={0,0,-20};
    state.speed=20;
    auto tables=tt::replay::camera_tables();
    check(tables.ways[0][2]==.09f && tables.ways[1][2]==.11f && tables.ways[2][0]==.22f &&
          tables.tints.size()==21 && tables.hues.size()==12,"TT Dive presets");
    race::ReplayScript script;
    D::World w;
    w.cars=4;
    w.script=&script;
    w.lap_length=4000;
    w.car=[&](size_t i) {
        return D::Car{&state,gt3r::render::translate({float(i),0,0}),{-.4f,0,-1},{.4f,1,1},mounts};
    };
    int place=-1;
    w.mounted=[&](size_t,int id,bool,race::ViewPose& out) {
        place=id;
        out.eye={0,1,0};
        out.view=gt3r::render::look_at(out.eye,{0,1,-1},{0,1,0});
        out.on_board=true;
        return true;
    };
    bool surface=false;
    w.ground=[&](const V&,float,float& y){y=0;return surface;};
    w.blocked=[](const V&,const V&){return true;};
    auto force=[&](int table,int way) {
        auto& weights=tables.ways[table];
        weights.fill(0);
        weights[way]=1.01f;
    };
    D director;
    race::ViewPose pose;
    auto expect=[&](float length,Kind kind) {
        director.configure(tables);
        director.reset(1207,0);
        pose={};
        check(director.step(w,true,length,pose) && director.is_cut() && director.kind()==kind &&
              std::isfinite(pose.eye.y) && std::isfinite(pose.fov),"Dive shot at "+std::to_string(length));
    };
    force(0,4); // AutoFix, no ground for the eye
    force(1,8); // CameraPoint, no roadside placement
    force(2,7);
    expect(1.999f,Kind::Above);
    expect(2,Kind::Above);
    expect(7.8f,Kind::Above);
    surface=true;
    expect(1.999f,Kind::Fixed);
    force(2,0);
    expect(7.8f,Kind::OnBoard);
    check(pose.on_board && place>=0 && size_t(place)<mounts.size(),"TT on-board callback");
    for(int way:{1,2,3}) {
        force(2,way);
        expect(7.801f,Kind::Round);
    }
    // The clock counter runs from Dive entry. A manual cut does not
    // reset it. No target draw on tick 240, enabled starting at 241.
    bool moved=false;
    force(2,7);
    director.configure(tables);
    for(unsigned seed=1;seed<=12;++seed) {
        director.reset(seed,0);
        for(int tick=1;tick<=240;++tick)
            check(director.step(w,tick==1 || tick==240,8,pose) && director.car()==0,"Dive early target");
        check(director.step(w,true,8,pose),"Dive eligible target");
        moved|=director.car()!=0;
        w.requested=3;
        check(director.step(w,false,8,pose) && director.car()==3 && director.is_cut(),"Requested rider");
        w.requested.reset();
        check(director.step(w,false,8,pose) && director.car()==3 && !director.is_cut(),"Single cut request");
    }
    check(moved,"Dive never selected another rider");

    race::DiveClock clock;
    tt::replay::Music music;
    for(int i=1;i<=480;++i)check(music.tick(clock)==(i==480),"Dive without music");
    const std::string track="sound_tt/ads/"+region+"/tt_race01.ads";
    music.advance(vfs,track,0);
    check(music.markers.length>0 && !music.markers.at.empty(),"TT race music markers");
    const auto next=music.markers.next(0);
    check(next && *next>0,"Upcoming cut");
    music.advance(vfs,track,*next*.99f);
    check(!music.tick(clock),"Before marker");
    music.advance(vfs,track,*next*.01f+.00001f);
    check(music.tick(clock),"Music marker");
    music.advance(vfs,track,music.markers.length-music.now+.0001f);
    check(music.tick(clock) && music.now<.001f,"Looped music marker");
    music.advance(vfs,{},0);
    check(music.markers.at.empty() && music.now==0 && !music.tick(clock),"Changing track");
}

// Leave the engine players and the music silent. Only a course
// effect can account for the signal on either side of the mixer.
void course_audio(const gt3r::Volume& vol,gt3r::Vfs& vfs,const std::shared_ptr<audio::SoundLibrary>& lib) {
    const auto [road,eye]=tt::test::TunnelRoad(vol);
    for(unsigned kind:{1,2,3,0}) {
        Output out;
        out.mixer.set_reverb(4,0xfff,0xfff);
        {
            audio::RaceSound race(vfs,out.mixer,out.driver,lib,tt::race::sound_tables());
            // Trial Mountain has its own crowd bed. Keep real road
            // triangles while removing the other ambience players.
            race.set_course({},road);
            auto play=[&](unsigned camera) {
                for(int i=0;i<60;++i) {
                    race.update(std::span<const audio::CarSoundState>{},eye[camera],0);
                    out.step();
                }
            };
            play(kind);
            const auto& a=race.report();
            check(out.driver.voices()==9,"Zero-gain course loops lost their position");
            check((a.tunnel1>0)==(kind==1) && (a.tunnel2>0)==(kind==2),"Tunnel pair selection");
            check(out.mixer.reverb_depth()==(kind==0?0xfff:kind==1?0x3fff:0x1fff),"Tunnel depth");
            // 34EFF0 / 34F00C cross the second pair. Its instruments
            // are hard-panned, leaving zero on both sides after 4C8428.
            if(kind==1)out.audible("Tunnel 1");
            else check(!out.peak[0] && !out.peak[1],"Unexpected ambient voice");
            if(kind==1) {
                race.set_more_cameras({eye[2]});
                play(kind);
                check(a.tunnel1>0 && a.tunnel2>0 && out.mixer.reverb_depth()==0xfff,
                      "Both tunnel pairs in Battle");
                race.set_more_cameras({});
                play(0);
                check(!a.tunnel1 && !a.tunnel2,"Loop survived tunnel exit");
            }
        }
        check(out.mixer.reverb_depth()==0xfff,"Menu reverb after leaving the race");
    }
    // The second instruments still contain a real sample. Verify
    // both without the crossed sends so a missing bank cannot pass.
    for(int i=0;i<2;++i) {
        Output direct;
        const auto* e=lib->effects().find(i?"tunnel2_r":"tunnel2_l");
        check(e && direct.driver.note_on(lib->effect_bank(e->bank),e->index),"Tunnel 2 tone");
        for(int j=0;j<60;++j)direct.step();
        check(direct.peak[i]>8 && !direct.peak[1-i],"Tunnel 2 instrument pan");
    }
    const auto city=tt::require(vol,"crs/tt_hongkong");
    const auto hk=course::CourseFile::parse(city);
    Output out;
    audio::RaceSound race(vfs,out.mixer,out.driver,lib,tt::race::sound_tables());
    race.set_course(hk.section(city,course::kSlotSound),
        std::make_shared<course::Runway>(course::Runway::parse(hk.section(city,course::kSlotRunway))));
    audio::SoundListener sky;
    sky.position={1e5f,1e5f,1e5f};
    for(int i=0;i<90;++i) {
        race.update(std::span<const audio::CarSoundState>{},sky,0);
        out.step();
    }
    check(race.report().ambience[audio::CourseSound::City]>0,"City bed");
    out.audible("Hong Kong city");
}

void music_checks(gt3r::Vfs& vfs,db::SpecDb& db,const std::shared_ptr<audio::SoundLibrary>& lib) {
    using Kind=audio::RaceMusic;
    using tt::game::Mode;
    const auto read=[&](std::string path) {
        if(path.starts_with("projects/"))path.insert(8,"-tt");
        return vfs.read(path);
    };
    menu::Runtime::Config config;
    const auto& disc=tt::release_for_database(db);
    config.product=disc.key;
    config.region=disc.region;
    config.language=disc.language;
    menu::Runtime rt(read,config);
    rt.boot();
    auto& game=rt.game();
    const auto book=tt::tour::Events(db,read);
    tt::game::RidePlan plan;
    auto list=tt::race::music_playlist(game,0);
    const bool europe=disc.zone=="EU",japan=disc.zone=="JP";
    check(list && list->rows().size()==(europe?26u:japan?14u:21u),"TT startup playlist");
    std::vector<int> pieces{6,7,8,9,10,11,12};
    if(europe)pieces.insert(pieces.begin(),{14,15,16,17,18,19,20,21,22,23,24,25});
    else if(!japan)pieces.insert(pieces.end(),{14,15,16,17,18,19,20});
    for(int lap=0;lap<2;++lap)for(int i:pieces)check(list->next()==i,"TT song order");
    auto piece=[&](size_t n){return pieces.at(n%pieces.size());};
    check(tt::race::music_playlist(game,7)->next()==piece(7),"Playlist resume");
    check(sound::stream_group("challenge_win")==27 && sound::stream_group("license_quick")==28,
          "TT stream groups");
    Output out;
    std::string playing;
    audio::StreamPlayer player;
    float volume=-1;
    player.set_level=[&](float v){volume=v;};
    player.play=[&](const std::string& file,bool loop,float level) {
        check(vfs.exists(file) && level>=0 && !loop,"Stream "+file);
        volume=level;
        playing=file;
        return true;
    };
    player.stop=[&] { playing.clear(); };
    audio::YourMusic music;
    audio::RaceSound mix(vfs,out.mixer,out.driver,lib,tt::race::sound_tables(),player);
    mix.set_playlist(list);
    mix.set_your_music(&music);
    auto expect=[&](int group,int piece=0,bool audible=true) {
        const auto file=lib->stream_file(group,piece);
        check(!file.empty() && file==playing && playing==mix.report().music && (volume>0)==audible,
              "Cue "+std::to_string(group)+" expected "+file+", heard "+playing);
    };
    auto silent=[&] { check(playing.empty() && !mix.now_playing().valid(),"Unexpected music "+playing); };
    auto kind=[&] { return tt::race::music_kind(plan,book); };
    for(Mode mode:{Mode::Single,Mode::Duel,Mode::Battle,Mode::TimeTrial,Mode::Free,Mode::Practice,Mode::Championship}) {
        plan.mode=mode;
        const auto k=kind();
        const int group=mode==Mode::Practice?23:(mode==Mode::TimeTrial || mode==Mode::Free)?19:0;
        mix.begin_run(k,2);expect(group);
        mix.finish();expect(group+1);
    }
    plan.championship=true;
    int cups=0;
    for(const auto& cup:book.series)if(cup.rounds.size()>1) {
        ++cups;
        for(const auto& round:cup.rounds) {
            plan.event=round;
            const int group=round==cup.rounds.back()?25:17;
            check(kind()==(group==25?Kind::Last:Kind::Championship),"Championship round "+round);
            mix.begin_run(kind(),1);expect(group);
            mix.finish();expect(group+1);
        }
    }
    check(cups>0,"No series checked");
    plan.championship=false;
    plan.mode=Mode::Challenge;
    for(int code:{-2,-1,0,2,3,4}) {
        mix.begin_run(kind(),1);expect(0);
        mix.count(0);silent();
        mix.finish(code);expect(code>0?27:code==-1?14:10);
    }
    mix.begin_run(kind(),-1);silent();
    mix.begin_run(kind(),-1,true);expect(2,piece(0));
    mix.finish(2);expect(1);
    plan.mode=Mode::License;
    for(int grade=0;grade<4;++grade) {
        mix.begin_run(kind(),2);expect(9);
        mix.start();silent();
        mix.license_result(grade);expect(11+grade);
    }
    mix.begin_run(kind(),-1,true);silent();
    mix.finish();expect(10);
    plan.mode=Mode::Single;
    mix.begin_run(kind(),-1);expect(2,piece(1));
    check(mix.skip_song(1),"Skip");expect(2,piece(2));
    check(mix.skip_song(-1),"Previous");expect(2,piece(1));
    check(mix.skip_song(1),"Next");expect(2,piece(2));
    mix.set_playlist(tt::race::music_playlist(game,music.list_position()));
    mix.begin_run(kind(),-1);expect(2,piece(3));
    music.set_same_song(true);
    mix.begin_run(kind(),-1);expect(2,piece(3));
    music.set_same_song(false);
    auto options=audio::race_sound_options({{"race_bgm",s32(0)},{"replay_bgm",s32(1)}});
    mix.set_options(options);
    mix.begin_run(kind(),1);expect(0,0,false);
    mix.start();expect(2,piece(4),false);
    mix.finish();expect(1,0,false);
    mix.begin_run(kind(),-1,true);expect(2,piece(5));
    mix.set_music_muted(true);expect(2,piece(5),false);
    mix.set_music_muted(false);expect(2,piece(5));
    options.music_on=true;
    options.replay_music_on=false;
    mix.set_options(options);
    mix.begin_run(kind(),-1,true);expect(2,piece(6),false);
    mix.set_music_muted(false);expect(2,piece(6));
    mix.begin_run(kind(),-1);expect(2,piece(7));

    // Listen to a real two-voice stream. The gain can change on a held
    // piece and takes effect when the transport resumes, without a seek.
    Output stream;
    audio::StreamVoices voices(stream.mixer,vfs);
    check(voices.play(lib->stream_file(27,0),false,0.f),"Open Challenge win");
    for(int i=0;i<12;++i)stream.step();
    check(voices.playing() && !stream.peak[0] && !stream.peak[1],"Muted voices");
    voices.pause(true);
    voices.set_level(.5f);
    for(int i=0;i<12;++i)stream.step();
    check(voices.playing() && !stream.peak[0] && !stream.peak[1],"Pause holds music");
    voices.pause(false);
    for(int i=0;i<36;++i)stream.step();
    stream.audible("Challenge win");
    voices.set_level(0);
    stream.step();
    stream.peak[0]=stream.peak[1]=0;
    for(int i=0;i<8;++i)stream.step();
    check(voices.playing() && !stream.peak[0] && !stream.peak[1],"Volume change holds no pitch");
    std::cout<<"Race music, "<<pieces.size()<<" enabled songs, "<<cups<<" series\n";
}

// Render one disc song and a real engine through the same mixer. Use
// unit output gain and a dry mixer to compare the two buses sample by
// sample without host trimming, channel effects or a soundtrack device.
void combined_output(gt3r::Vfs& vfs,db::SpecDb& db,const std::shared_ptr<audio::SoundLibrary>& lib,
                     const std::string& label,const sim::Equipment& eq,
                     const audio::CarSoundState& state,const audio::SoundListener& camera) {
    constexpr int samples=audio::SoundDriver::kSamplesPerUpdate;
    constexpr int width=2*samples, ticks=84;
    using Signal=std::vector<s16>;
    const auto render=[&](bool replay,const std::string& mode,bool music,bool effects,bool controls=false) {
        Output out;
        out.mixer.set_master_volume(1.f);
        out.mixer.set_volume_ramp(false);
        audio::StreamVoices stream(out.mixer,vfs);
        audio::StreamPlayer player;
        int opens=0;
        player.play=[&](const std::string& file,bool repeat,float level){
            ++opens;
            return stream.play(file,repeat,level);
        };
        player.stop=[&]{stream.stop();};
        player.pause=[&](bool hold){stream.pause(hold);};
        player.playing=[&]{return stream.playing();};
        player.set_level=[&](float level){stream.set_level(level);};
        audio::RaceSound sound(vfs,out.mixer,out.driver,lib,tt::race::sound_tables(),player);
        check(sound.add_car(db,label,&eq),"Combined engine bank");
        // The unused mode deliberately has the opposite switches.
        const auto levels=audio::race_sound_options({{"sound_type",mode},
            {"race_bgm",s32(music!=replay)},{"race_se",s32(effects!=replay)},
            {"replay_bgm",s32(music==replay)},{"replay_se",s32(effects==replay)},
            {"race_se_volume_raw",s32(91)},{"replay_se_volume_raw",s32(51)},
            {"race_bgm_volume_raw",s32(93)},{"replay_bgm_volume_raw",s32(117)}});
        const auto output=[&](bool mono){stream.set_mono(mono);out.driver.set_mono(mono);};
        output(levels.mode==audio::OutputMode::Mono);
        sound.set_options(levels);
        sound.begin_run(audio::RaceMusic::Race,-1,replay);
        Signal data(width*ticks);
        for(int i=0;i<ticks;++i) {
            if(controls) {
                if(i==22)sound.set_music_muted(true);
                if(i==30)sound.set_music_muted(false);
                if(i==41)sound.pause(true);
                if(i==45)output(true);
                if(i==49)sound.pause(false);
                if(i==66)output(false);
            }
            sound.update(std::span(&state,1),camera,0);
            out.driver.update();
            out.mixer.mix(data.data()+width*i,samples);
        }
        check(opens==1 && stream.playing(),"Unexpected music restart or stop");
        return data;
    };
    const auto signal=[](const Signal& s){
        return std::any_of(s.begin(),s.end(),[](s16 x){return std::abs(int(x))>8;});
    };
    unsigned compared=0;
    for(bool replay:{false,true}) {
        Signal stereo,mono;
        for(const auto& mode:{"STEREO","MONOPHONIC","PROLOGIC2"}) {
            auto song=render(replay,mode,true,false);
            auto bike=render(replay,mode,false,true);
            auto both=render(replay,mode,true,true);
            const auto off=render(replay,mode,false,false);
            check(signal(song) && signal(bike) && std::all_of(off.begin(),off.end(),[](s16 sample){return sample==0;}),
                  "Race/replay bus isolation");
            bool spatial=false;
            for(size_t i=0;i<both.size();++i) {
                check(both[i]==std::clamp(int(song[i])+int(bike[i]),-32768,32767),"Song and engine differ from separate mix");
                spatial|=both[i]!=both[i^1];
                ++compared;
            }
            const bool flat=std::string_view(mode)=="MONOPHONIC";
            check(flat!=spatial,"Race/replay channel separation");
            if(flat)mono=std::move(song);
            else if(stereo.empty())stereo=std::move(song);
        }
        const auto changed=render(replay,"STEREO",true,false,true);
        for(int tick=0;tick<ticks;++tick) {
            const bool silent=(tick>=22 && tick<30) || (tick>=41 && tick<49);
            const auto& ref=tick>=49 && tick<66?mono:stereo;
            for(int j=0;j<width;++j) {
                const int expected=silent?0:ref[(tick-(tick>=49?8:0))*width+j];
                if(changed[tick*width+j]!=expected)throw FormatError("Music position at tick "+std::to_string(tick));
                ++compared;
            }
        }
    }
    std::cout<<"Combined race/replay audio, "<<compared<<" samples\n";
}

}
int main(int argc,char** argv)try{
    check(argc==2,"Usage: tt_audio_test <disc>");
    auto file=gt3r::File::open(argv[1]);
    check(bool(file),"Cannot open disc");
    auto image=tt::mount(*file);
    gt3r::Volume vol(image,0,image.size(),"TT.VOL");
    gt3r::Vfs vfs(&vol);
    auto db=tt::database(vol);
    auto lib=std::make_shared<audio::SoundLibrary>(vfs);
    check(lib->effects().entries.size()==81,"Effects index");
    for(int i=0;i<5;++i)check(bool(lib->effect_bank(i)),"Effect bank");
    // No motorcycle or stream is present here. Each named Challenge
    // tone must start its own voice and reach both output channels.
    using Board=tt::timing::ChallengeBoard;
    for(auto cue:{Board::Lead,Board::Count,Board::Final,Board::Zero,Board::Lost,Board::Gap}) {
        Output out;
        audio::RaceSound mix(vfs,out.mixer,out.driver,lib,tt::race::sound_tables());
        mix.begin_run(audio::RaceMusic::Challenge,-1);
        for(int i=0;i<24;++i) {
            mix.update(std::span<const audio::CarSoundState>{},{},0);
            out.step();
        }
        check(!out.peak[0] && !out.peak[1],"Unexpected sound before Challenge tone");
        const auto* effect=Board::effect(cue);
        check(mix.board_effect(effect),"Missing Challenge board tone "+std::string(effect));
        for(int i=0;i<60;++i)out.step();
        std::cout<<effect<<" "<<out.audible(effect)<<"\n";
    }
    course_audio(vol,vfs,lib);
    for(auto group:{"","map","home","race","powerspeed","hall","mission","license","gtauto","arcade","replaytheater"}) {
        Output out;
        audio::MenuSound menu(lib,out.driver);
        if(!*group)check(menu.play("ok"),"Effect lookup");
        else check(menu.start_music(group),std::string("Music ")+group);
        for(int tick=0;tick<150;++tick)out.step();
        std::cout<<(*group?group:"ok")<<" "<<out.audible(group)<<"\n";
        menu.unload();
    }
    check(lib->streams().groups.size()==29,"Streams");
    music_checks(vfs,db,lib);
    int streams=0;
    for(size_t i=0;i<lib->streams().groups.size();++i)
        for(size_t j=0;j<lib->streams().groups[i].size();++j){
            const auto path=lib->stream_file(i,j);
            check(!path.empty() && vfs.exists(path),"Missing "+std::to_string(i)+"/"+std::to_string(j)+": "+path);
            ++streams;
        }
    const auto course=tt::require(vol,"crs/tt_tsukuba");
    const auto section=course::CourseFile::parse(course).section(course,course::kSlotRunway);
    const auto runway=course::Runway::parse(section);
    tt::race::Rules rules;
    rules.standing=true;
    tt::race::Session game(runway,section,tt::require(vol,"crs/tt_tsukuba.ad"),rules);
    auto bikes=db.cars();
    director_checks(vfs,"car/open/"+bikes.front().model,tt::release_for_database(db).region);
    int quietest=32768;
    for(auto& model:bikes) {
        const auto eq=tt::stock_bike(db,model.label);
        const auto files=audio::car_sound_files(db,eq);
        tt::race::BikeSound source;
        if(&model==&bikes.front())mod_mix(vol,files);
        check(vfs.exists(files.engine)&&vfs.exists(files.exhaust),"Missing bank "+model.label);
        game.field.bikes.clear();
        auto& bike=game.field.bikes.emplace_back();
        bike.equip(tt::bike_spec(db,eq),tt::require(vol,"car/open/"+model.model));
        game.begin();
        // Stock TT does not exercise nonzero spool. Use distinct values
        // for the two adjacent halfwords, then restore the real state.
        if(&model==&bikes.front()) {
            const auto saved=bike.state;
            bike.state.half(0x518,0x8045);
            bike.state.half(0x51a,7530);
            bike.state.byte(0x622,73);
            bike.state.put(0x524,.625f);
            bike.state.put(0x7f0,9.f);
            bike.state.put(0x80c,8.5f);
            bike.state.put(0x470,.25f);
            const auto v=source.step(bike,game.entries[0],true);
            check(v.rpm==7530 && v.position.x==8.875f && v.velocity.x==30.f,"Body interpolation and rpm");
            check(v.turbine_pitch==0x8045 && v.turbine_level==73 && v.blow_off==.625f,"TT mixer inputs");
            bike.state=saved;
            const auto penalties=game.field.penalties;
            tt::race::BikeSound bus;
            const auto packet=[&](bool target=true){return bus.step(bike,game.entries[0],target);};
            const auto hit=[&](int kind,float level) {
                game.field.report_contact(0,kind,9,tt::motion::F(level));
            };
            game.field.penalties.max_objects=0;
            hit(2,20);
            hit(0,1499);
            check(packet().contact==0,"Uncounted object or weak hit");
            hit(0,3000);
            const auto wall=packet();
            check(wall.contact_kind==0 && std::abs(wall.contact-.4f)<1e-6f &&
                  packet().contact==wall.contact,"TT wall threshold, scale and retention");
            game.field.penalties.max_objects=3;
            hit(2,-10);
            check(packet().contact_kind==0,"Weak object replaced stronger hit");
            bike.state.put(0x624,0.f);
            hit(2,-20);
            check(!packet(false).contact && bike.state.get(0x624)>0,"Inactive camera consumed object");
            const auto object=packet();
            check(object.contact_kind==2 && std::abs(object.contact-.4f)<1e-6f && !packet().contact,
                  "Counted object plays once");
            bike.state.byte(0x540,1);
            for(int i=0;i<20;++i)packet();
            check(std::abs(packet().bank_gain-1)<1e-6f,"Engine fade in");
            bike.state.byte(0x540,3);
            auto up=packet();
            check(up.shift_change && std::abs(up.bank_gain-.35f)<1e-6f,"Upshift gain");
            bike.state.byte(0x540,0);
            auto down=packet();
            check(down.shift_change && std::abs(down.bank_gain-.4f)<1e-6f && !packet().shift_change,
                  "Downshift gain and neutral");
            bike.state.half(0x69e,1);
            check(packet().bank_gain==0,"Fall restarts bank ramp");
            game.field.penalties=penalties;
            bike.state=saved;
            source={};
        }
        Output out;
        audio::RaceSound sound(vfs,out.mixer,out.driver,lib,tt::race::sound_tables());
        check(sound.add_car(db,model.label,&eq),"Cannot load "+model.label);
        if(&model==&bikes.front())listener_checks(sound.car(0),source.step(bike,game.entries[0],true));
        tt::race::Listener listener;
        std::array<tt::motion::PadFrame,1> pads{};
        pads[0].flags=7;
        pads[0].kind=3;
        pads[0].throttle=4096;
        bool engine=false,exhaust=false;
        for(int i=0;i<120;++i) {
            game.tick(pads);
            auto state=source.step(bike,game.entries[0],true);
            if(state.engine_level>0)engine=true;
            if(state.exhaust_level>0)exhaust=true;
            check(state.rpm>0 && std::isfinite(state.rpm),"Bad rpm");
            check(state.turbine_level==bike.state.bytes[0x622] && state.turbine_pitch==gt3r::rd16(bike.state.bytes,0x518),
                  "Bad TT turbine mapping "+model.label);
            check(state.blow_off==bike.state.get(0x524),"Bad TT blow-off mapping "+model.label);
            const auto& front=state.wheels[0];
            const auto& rear=state.wheels[1];
            check(!state.wheels[2].rolling && !state.wheels[3].rolling &&
                  front.width==bike.params.f(0x2e0).host() && rear.width==bike.params.f(0x2e4).host() &&
                  front.position.x==rear.position.x && front.position.y==rear.position.y &&
                  front.position.z==rear.position.z,
                  "Bad TT wheel slot mapping "+model.label);
            race::ViewPose pose;
            const int mode=i>=60?0:2;
            pose.eye={state.position.x,state.position.y+1.f,state.position.z+(mode==2?4.f:0.f)};
            pose.view=gt3r::render::look_at(pose.eye,pose.eye+gt3r::render::Vec3{0,0,-1},{0,1,0});
            auto sources=std::span(&state,1);
            auto camera=listener.step(pose,mode,0,{mode},false,sources);
            if(i==51 && &model==&bikes.front())combined_output(vfs,db,lib,model.label,eq,state,camera);
            sound.update(sources,camera,0);
            out.step();
        }
        check(engine&&exhaust,"Missing engine or exhaust level "+model.label);
        quietest=std::min(quietest,out.audible(model.label));
    }
    std::cout<<bikes.size()<<" motorcycles, "<<streams<<" stream entries, minimum channel peak "<<quietest<<"\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
