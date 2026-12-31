// Run the disc's menu projects without a renderer or an emulator. The test
// gets an isolated directory from the caller and never opens a host profile.
#include "base/file.h"
#include "gt4r/menu/game.h"
#include "gt4r/menu/image_pack.h"
#include "gt4r/menu/keyboard_typing.h"
#include "gt4r/menu/no_card.h"
#include <set>
#include "gt4r/menu/photo_natives.h"
#include "gt4r/app/options_tiles.h"
#include "game/option_pages.h"
#include "gt4r/input/key_config.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/menu/runtime_internal.h"
#include "gt4r/menu/transform.h"
#include "tt/menu_graph_strip.h"
#include "tt/menu_letters.h"
#include "gt4r/menu/race_natives.h"
#include "tt/assets.h"
#include "release_counts.h"
#include "tt/bike_engine.h"
#include "tt/bike_lamps.h"
#include "tt/card.h"
#include "tt/rider_edit.h"
#include "tt/menu_studio.h"
#include "tt/menu_motion.h"
#include <bit>
#include "tt/motorcycle.h"
#include "tt/tuning.h"
#include "tt/ride_log.h"
#include "tt/race_session.h"
#include "tt/ride_options.h"
#include "tt/rider_dimensions.h"
#include "gt4r/race/race_flow.h"
#include "gt4r/formats/course/course_file.h"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>

namespace {
using namespace gt4r;
using namespace gt4r::menu;
using namespace tt::tour;
using std::string;
using std::vector;
using gt3r::FormatError;

void check(bool condition,const string& reason) {
    if(!condition) throw FormatError(reason);
}

string resolve(string name) {
    if (name.starts_with("projects/")) name.insert(8,"-tt");
    if (name=="config/config-main.adc")return "config/config-tt.adc";
    return name;
}
struct Scripts {
    gt3r::Volume& v;
    std::optional<gt3r::Bytes> operator()(const string& path) const {
        if(auto* item=v.find(resolve(path)))return v.read(*item);
        return {};
    }
    Runtime::Config config(const string& dir) const {
        Runtime::Config c;
        const auto& disc=tt::release_for_volume(v);
        c.product=disc.key;
        c.region=disc.region;
        c.language=disc.language;
        c.data_dir=dir;
        c.list=[this](const string& path){return v.list_dir(resolve(path));};
        return c;
    }
};

// Menu installs callbacks that keep both objects' addresses. Boot the
// runtime before the menu, then start the boot project and update once.
struct BootedMenu {
    Runtime rt;
    Menu menu;
    BootedMenu(const Scripts& files,const Runtime::Config& cfg,const Events& book)
        :rt(files,cfg),menu(boot(rt),book) {
        rt.start_project("boot");
        rt.update();
    }
    static Runtime& boot(Runtime& rt) {
        rt.boot();
        return rt;
    }
};

struct Page {
    Runtime& rt;
    void step(int frames) {
        for(int i=0;i<frames;++i)rt.update();
        for(auto& line:rt.log())
            if(line.starts_with("script error")) throw FormatError(line);
    }
    void press(const string& key,int frames=24) {
        rt.key(key_by_name(key).value());
        step(frames);
    }
    void focus(const string& expected) {
        auto* w=rt.cursor_widget();
        const string name=w?w->path():"no selection";
        check(name.ends_with(expected),"Expected "+expected+" but found "+name);
    }
    LiveWidget& find(const string& name) {
        auto search=[&](auto self,LiveWidget& w)->LiveWidget* {
            if(w.name==name && w.shown())return &w;
            for(auto& c:w.children)if(c->shown())if(auto* found=self(self,*c))return found;
            return nullptr;
        };
        for(auto& p:rt.open_pages())if(auto* hit=search(search,*p))return *hit;
        throw FormatError("Missing TT widget "+name);
    }
    void world() {
        rt.start_project("ttmode");
        step(216);
        focus("::Home");
    }
    void setup() {
        press("accept",190);
        focus("::SelectBox::Garage");
        press("right");
        press("accept",180);
        check(rt.wanted_project()=="setting" && rt.advance(),"Enter bike setup");
        step(165);
        focus("::SettingRoot::Edit");
    }
    void closet() {
        press("right");
        press("accept",185);
        focus("::Tab::RacingA");
        auto tab=find("RacingA").child("label");
        check(tab && tab->data.text("key")=="RacingA" && tab->data.text("text").empty(),"Tab text overrides translation");
        auto& list=*find("HelmetScroll").child("ListBox");
        check(list.children.size()==3 && list.children[0]->child("icon")->data.text("image_path").ends_with("arai0014.png"),"Closet inventory");
        press("accept");
        focus("::HelmetScroll::ListBox::SmallItem");
    }
    void helmet(const string& code) {
        auto scene=tt::studio::scene(find("ModelViewFace"));
        check(scene && scene->groups.at(1).models.at(1)=="/rider/menu/"+code,"Helmet preview "+code);
    }
};

// A race reads every detail level together. Each must match the level
// read alone, and use the pictures already decoded for the nearest one.
void detail_levels(gt3r::Volume& vol,const Events& book) {
    using M=tt::Motorcycle;
    size_t bikes=0,shared=0;
    for(const auto& [label,bike]:book.bikes) {
        if(bikes++%4)continue;
        const auto name="car/open/"+bike.model;
        const auto file=tt::require(vol,name),paint=tt::require(vol,name+".pat");
        const auto tag=M::plate(file);
        const auto plate=tag.empty()?Bytes{}:tt::require(vol,tag);
        const auto together=M::levels(file,paint,0,0,3,plate,true);
        const auto& near=together[0];
        for(int lod=1;lod<3;++lod) {
            const auto& next=together[size_t(lod)];
            const auto alone=M::read(file,paint,0,lod,plate,true);
            check(next.tire_meshes==alone.tire_meshes && next.script_state.registers==alone.script_state.registers,
                  "Motorcycle level state "+label);
            for(int part=0;part<M::Count;++part) {
                const auto &a=next.parts[part],&b=alone.parts[part];
                check(a.meshes.size()==b.meshes.size() && a.textures.size()==b.textures.size(),"Motorcycle level parts "+label);
                for(size_t i=0;i<a.textures.size();++i)
                    check(a.textures[i].name==b.textures[i].name && a.textures[i].rgba==b.textures[i].rgba,"Motorcycle level picture "+label);
                for(size_t i=0;i<a.meshes.size();++i) {
                    const auto &x=a.meshes[i],&y=b.meshes[i];
                    check(x.vertices.size()==y.vertices.size() && x.indices==y.indices && x.primitives.size()==y.primitives.size() &&
                          !std::memcmp(x.vertices.data(),y.vertices.data(),x.vertices.size()*sizeof(x.vertices[0])),
                          "Motorcycle level mesh "+label);
                    for(size_t k=0;k<x.primitives.size();++k)
                        check(x.primitives[k].texture==y.primitives[k].texture && x.primitives[k].flags==y.primitives[k].flags,
                              "Motorcycle level draw "+label);
                }
                // The engine writes a new copy of each cut-out picture (_cutk) for every model.
                for(const auto& t:a.textures)for(const auto& n:near.parts[part].textures)
                    if(t.name==n.name && t.rgba==n.rgba && !t.name.ends_with("_cutk")) {
                        check(t.rgba.data()==n.rgba.data(),"Decoded a motorcycle picture twice "+label);
                        ++shared;
                    }
            }
        }
    }
    check(shared>bikes,"Motorcycle levels share no pictures");
}

void models(gt3r::Volume& vol,gt4r::db::SpecDb& db,const Events& book) {
    size_t count=0, gears=0,parts=0, scripts=0, gauges=0, forks=0, numbered=0;
    size_t lit=0,steered=0,head=0,tail=0,brake=0;
    using E=gt4r::sim::Equipment;
    for(const auto& [label,bike]:book.bikes) {
        const auto stock=tt::stock_bike(db,label);
        const auto s=tt::bike_spec(db,stock);
        if(s.b(0x158)!=7) {
            auto chart=tt::gear_chart(s);
            for(int i=1;i<=chart.gears;++i) {
                check(chart.high_rpm[i]>chart.low_rpm[i] && chart.high_speed[i]>chart.low_speed[i],"Gear endpoints "+label);
                ++gears;
            }
        }
        // The menu supplies only category numbers. Verify the lookup on
        // each bike, including categories shared by many different parts.
        auto file=db.car_file(stock.part(E::Car));
        check(file && file->size()>=8,"No parts for "+label);
        for(size_t i=8;i+16<=file->size();i+=16){
            const auto id=gt3r::read_le<gt3r::u64>(*file,i);
            const int table=int(id>>32);
            if(table!=20 && table!=25 && table!=26)continue;
            auto slot=table==20?E::Muffler:table==25?E::FrontTire:E::RearTire;
            auto sheet=stock;
            sheet.set_part(slot,id);
            auto t=changes(db,stock,sheet);
            auto applied=tt::tour::apply(db,stock,t);
            check(applied.part(slot)==sheet.part(slot) && prepared(db,label,t).bytes==tt::bike_spec(db,sheet).bytes,
                  "Wrong setup part "+label);
            ++parts;
        }
        auto rebound=stock;
        rebound.set_b(E::Dampers+2,1);
        rebound.set_b(E::Dampers+3,1);
        auto t=changes(db,stock,rebound);
        check(tt::tour::apply(db,stock,t).b(E::Dampers+2)==1 && prepared(db,label,t).bytes==s.bytes,"Front rebound "+label);
        auto e=tt::bike_figures(s);
        check(s.weight_kg()>0 && e.ps.host()>0 && e.kgfm.host()>0 && e.rpm.size()>1,"Invalid figures for "+label);
        for(string folder:{"menu","open","lod"}) {
            const auto bytes=tt::require(vol,"car/"+folder+"/"+bike.model);
            const auto r=tt::BikeRig::block(bytes);
            const auto stand=tt::Motorcycle::parked(tt::BikeRig::parse(r),r);
            check(stand.rise>0 && stand.rise<1 && std::abs(stand.lean)<.6f && std::abs(stand.steer)<1.5f,"Bad stand for "+label);
            if(label=="honda_forza_z_05" && folder=="menu") {
                check(std::abs(stand.lean-.159161f)<.0003f && std::abs(stand.steer-.523599f)<.0001f &&
                    std::abs(stand.rise-.3018f)<.0001f && std::abs(stand.shift-.19416f)<.0001f,"Garage stand reference");
            }
            if(folder!="lod" && !tt::Motorcycle::plate(bytes).empty()) {
                // Test the actual MDLS draw, not just a valid path. Each
                // number must survive extraction and use the painted bike's
                // own palette, independent of the motorcycle's paint index.
                const auto key="car/"+folder+"/"+bike.model+".pat";
                auto paint=vol.find(key)?tt::require(vol,key):Bytes{};
                auto tag=tt::Motorcycle::plate(bytes,1);
                if(bike.model=="ttya0024")
                    check(tt::Motorcycle::plate(bytes)=="decken/s50" && tag=="decken/s01","TMAX plate");
                check(tt::Motorcycle::plate(bytes,104)=="decken/w04","Special plate");
                auto tex=tt::require(vol,tag);
                auto model=tt::Motorcycle::read(bytes,paint,0,0,tex);
                const auto file=car::painted_file(bytes,paint,0);
                const auto palette=file.at(car::CarFile::parse(file).info+0x67);
                vector<gt3r::scene::Texture> expected;
                gt3r::gtm1::decode_texture_set(tex,expected,"",palette);
                bool found=false;
                for(auto part:{tt::Motorcycle::Chassis,tt::Motorcycle::Bars})
                    for(const auto& t:model.parts[part].textures)
                        found|=t.width==64 && t.height==64 && t.rgba.vec()==expected.at(0).rgba.vec();
                check(found,"Missing plate on "+folder+"/"+bike.model);
                ++numbered;
            }
            if(folder=="open"){
                auto m=tt::Motorcycle::read(bytes,tt::require(vol,"car/open/"+bike.model+".pat"),0);
                const auto lamps=tt::BikeLamps::read(bytes);
                lit+=!lamps.body.empty() || !lamps.fork.empty();
                steered+=lamps.fork.head.size();
                head+=lamps.body.head.size()+lamps.fork.head.size();
                tail+=lamps.body.tail.size();
                brake+=lamps.body.brake.size();
                check(lamps.fork.brake.empty() && lamps.fork.tail.empty(),"Lamp parent "+label);
                if(!lamps.fork.empty()) {
                    auto lamp=[&](float angle) {
                        // 41B7D8 uses the same raked frame as joint 20.
                        const auto frame=m.transforms(angle)[tt::Motorcycle::Bars];
                        const auto axis=frame.transform_point({0,1,0})-m.rig.head;
                        check(gt3r::render::length(axis-m.rig.steering_axis)<.00001f,"Lamp steering axis "+label);
                        return frame.transform_point(lamps.fork.head.front().pos);
                    };
                    const auto a=lamp(-.2f), b=lamp(.2f);
                    check(a.z<0 && b.z<0 && gt3r::render::length(b-a)>.001f,"Headlamp did not turn on "+label);
                }
                scripts+=!m.script.empty();
                m.instruments(3863.06958f,8.249505f,0,true);
                m.instruments(3879.30005f,8.25303f,0);
                if(label=="honda_forza_z_05"){
                    // Consecutive 60 Hz samples in Laguna Seca Practice. Compare
                    // the second frame's actual MDLS register values, in degrees.
                    check(std::abs(m.gauges[0].degrees+84.985992f)<.0001f &&
                          std::abs(m.gauges[1].degrees+38.607689f)<.0001f,"Forza dashboard script timing");
                }
                for(unsigned i=0;i<m.gauges.size();++i){
                    const auto& g=m.gauges[i];
                    if(g.cell<0)continue;
                    ++gauges;
                    forks+=g.parent==tt::Motorcycle::Bars;
                    check(!m.parts[tt::Motorcycle::Gauge0+i].meshes.empty(),"No needle for "+label);
                    const auto matrices=m.transforms(.2f);
                    const auto axis=g.pivot.transform_point({});
                    const auto at=matrices[tt::Motorcycle::Gauge0+i].transform_point(axis);
                    const auto pivot=matrices[g.parent].transform_point(axis);
                    check(gt3r::render::length(at-pivot)<.00001f,"Gauge moved off its face on "+label);
                }
            }
            ++count;
        }
    }
    std::cout<<"dashboards="<<scripts<<" gauges="<<gauges<<" on_fork="<<forks<<"\n";
    const bool eu=book.release.zone=="EU",jp=book.release.zone=="JP";
    using Lamps=std::array<size_t,5>;
    using Dash=std::array<size_t,3>;
    check(numbered==(eu?102u:jp?94u:100u),"Incomplete race number catalog");
    check(Lamps{lit,head,tail,brake,steered}==(eu?Lamps{83,116,94,86,24}:jp?Lamps{77,110,88,81,22}:Lamps{81,114,92,85,23}),
          "Incomplete lamp catalog");
    check(Dash{scripts,gauges,forks}==(eu?Dash{130,201,64}:jp?Dash{120,183,59}:Dash{127,197,61}),
          "Incomplete instrument catalog");
    check(count==3*tt::test::counts(book.release).bikes,"Incomplete bike set");
    check(gears==(eu?741u:jp?685u:726u) && parts>600,"Incomplete setup catalog");
    std::cout<<"model_sets="<<count<<" gears="<<gears<<" parts="<<parts<<"\n";
}

// Publish by value through MGame, just like SetupEnemyRiders. A copied
// MRider must retain its set until the script explicitly clears it.
void rider_entries(Runtime& rt,Menu& menu,const Events& book) {
    using script::Value;
    auto& vm=rt.vm();
    auto game=vm.lookup("game");
    auto call=[&](const Value& owner,const string& name,vector<Value> args={}) {
        return vm.call(vm.attribute(owner,name),args);
    };
    const auto slot=Value::integer(1);
    auto form=call(game,"getRidingForm",{slot});
    call(form,"setPresetValues",{Value::integer(2)});
    form.as<Object>()->set("riderHeight",Value::integer(167));
    call(game,"setRidingForm",{slot,form});
    const auto style=menu.gear(1).form;
    check(style.type==2 && menu.gear(1).height==167,"Enemy form publication");
    auto same=[&](const Gear& a,const Gear& b) {
        return a.suit==b.suit && a.helmet==b.helmet && a.gloves==b.gloves &&
               a.boots==b.boots && a.pants==b.pants && a.height==b.height && a.form==b.form;
    };
    auto named=[&](const string& name) {
        auto rider=call(game,"getRider",{slot});
        check(call(rider,"getRiderSet",{Value::string(name)}).as_float()==1,"Unknown set "+name);
        call(game,"setRider",{slot,rider});
        return menu.gear(1);
    };
    size_t preserved=0,changed=0;
    std::map<string,Gear> outfits;
    for(const auto& [name,_]:book.rider_sets)outfits[name]=named(name);
    check(book.rider_assignment.size()==(book.release.zone=="US"?26u:25u),"RIDER_SET_ASSIGN rows");
    for(const auto& [bike,choices]:book.rider_assignment) {
        check(!choices.empty() && book.bikes.contains(bike),"Bad rider assignments for "+bike);
        for(const auto& [name,kit]:outfits) {
            named(name);
            unsigned calls=0;
            const bool accepted=std::find(choices.begin(),choices.end(),name)!=choices.end();
            for(unsigned draw=0;draw<=choices.size();++draw) {
                auto result=menu.race_gear(1,bike,[&]{++calls;return draw;});
                check(same(result,accepted?kit:outfits.at(choices[draw%choices.size()])),
                      "Entry rider mismatch "+bike+" "+name);
                check(same(menu.gear(1),kit),"Overwrote script rider");
                check(result.form==style && result.height==167,"Overwrote enemy form");
                if(accepted)++preserved;else ++changed;
            }
            check(calls==(accepted?0:choices.size()+1),"Rider RNG sequence");
            auto copy=call(game,"getRider",{slot});
            call(copy,"clearRiderSetID");
            call(game,"setRider",{slot,copy});
            const auto custom=menu.race_gear(1,bike,[]{throw FormatError("Redrew custom outfit");return 0u;});
            check(same(custom,kit),"Replaced custom outfit");
        }
    }
    check(changed && preserved,"Rider assignment coverage");
    std::cout<<"assigned="<<changed<<" preserved="<<preserved<<" sets="<<outfits.size()<<"\n";
}

void challenge_turntable() {
    // FTR selection. 13C0A8 runs once per picture, starting after warp.
    CarMotion m;
    m.t[2]=-6;
    m.r[1]=330;
    m.warp();
    m.t[2]=0;
    m.pos_speed=.025f;
    m.motion=1;
    for(int i=0;i<23;++i)tt::studio::advance(m);
    check(std::bit_cast<unsigned>(m.cur[2])==0xc0568146 &&
          std::bit_cast<unsigned>(m.spin_velocity)==0x416d915d &&
          std::bit_cast<unsigned>(m.yaw)==0x43a6d866 &&
          std::bit_cast<unsigned>(m.cur_alpha)==0x3e444440,"FTR turntable at picture 23");
}

void display_options() {
    using namespace tt::options;
    GameState state;
    state.option_defaults("us");
    check(state.option_int("display_license_bestline")==1 && camera_id(state,0)==1 && camera_id(state,1)==1,
          "TT view and license line defaults");
    check(!store_camera(state,1,20) && !store_camera(state,0,1),"Host camera must not replace the original views");
    check(store_camera(state,0,6) && store_camera(state,1,0),"Change both riding cameras");
    check(store_picture(state,false,{4,3,-2,1}) && store_picture(state,true,{-2,0,0,1}),"Set both picture profiles");
    check(!store_picture(state,true,{-2,0,0,1}),"Unchanged replay grade");
    state.options["unit_power"]=string("KW");
    GameState again;
    again.options_from_text(state.options_text());
    const auto settings=settings_of(again);
    check(camera_id(again,0)==6 && camera_id(again,1)==0 && again.option_text("view_type_1p")=="BONNET",
          "Both camera IDs survive reload");
    check(settings.race_picture==std::array{4,3,-2,1} && settings.replay_picture==std::array{-2,0,0,1},
          "Replay and race grades stay separate");
    check(settings.velocity.factor<.9f && power(100,settings.power)=="73kW" && power(100,power_unit_of("HP"))=="98HP",
          "Power units independent of speed");
}

// Use TT's original project without folding the tiles to exercise
// the direct script entry guard. Keep a legacy map on both ports so
// an accidental Default, OK or boot-time reset is observable.
void direct_options(const Scripts& files,const Events& book,const string& dir) {
    namespace ctl=gt4r::input;
    using tt::game::OptionPage;
    const auto ds=ctl::Device::DualShock2;
    ctl::Controllers ports;
    std::array<string,2> bindings;
    const auto cfg=files.config(dir+"/direct");
    std::filesystem::create_directories(cfg.data_dir);
    {
        Runtime seed(files,cfg);
        seed.boot();
        auto& g=seed.game();
        g.options["game_zone"]=string("JP");
        for(int i:{0,1}) {
            auto& c=ports.port[i];
            ctl::set_option(c,"VIBRATION",i==1);
            ctl::set_axis(c.of(ds),ds,"RYF",ctl::AxisAction::Brake);
            ctl::set_axis(c.of(ds),ds,"RYL",ctl::AxisAction::Accel);
            ctl::set_button(c.of(ds),ds,i?"CIRCLE":"CROSS",ctl::ButtonAction::BackView);
            bindings[i]=ctl::port_text(c);
            g.options[i?"controllers_2p":"controllers_1p"]=bindings[i];
            g.options[i?"professional_control_2p":"professional_control_1p"]=string(i?"SEMIPRO":"PRO");
        }
        seed.save_options();
    }
    for(int port:{0,1}) {
        auto&& [rt,menu]=BootedMenu(files,cfg,book);
        const auto& g=rt.game();
        auto check_saved=[&] {
            check(g.option_text("game_zone")==book.release.zone,"config-tt region");
            check(g.option_text("controllers_1p")==bindings[0] && g.option_text("controllers_2p")==bindings[1],
                  "A script overwrote the controller assignments");
            check(g.option_text("professional_control_1p")=="PRO" && g.option_text("professional_control_2p")=="SEMIPRO",
                  "A script overwrote the riding mode");
        };
        check_saved();
        rt.start_project("option");
        Page p{rt};
        p.step(175);
        const auto& items=p.find("ScrollWindow").child("clip")->child("space")->children;
        const string tile=port?"DS2_port1.png":"DS2_port0.png";
        auto item=std::find_if(items.begin(),items.end(),[&](auto& w) {
            auto bg=w->child("bg");
            return bg && bg->data.text("image_path").ends_with(tile);
        });
        check(item!=items.end(),"Missing "+tile);
        rt.set_focus(*rt.current_page(),*item);
        p.step(12);
        p.press("accept",145);
        const OptionPage page(rt);
        check(rt.current_page() && rt.current_page()->name=="KeyconfigRoot" && page.hidden() &&
              page.way==AppButton::Keys && page.player(rt)==port,"Missing direct redirect for "+tile);
        for(auto k:{Key::Accept,Key::Select,Key::Start,Key::Up,Key::Down,Key::Left,Key::Right})
            check(!page.allows(k),"Key reached the hidden controller page");
        check(page.allows(Key::Cancel),"Cancel must return to the options grid");
        p.press("cancel",135);
        check(rt.current_page() && rt.current_page()->name=="OptionRoot" && !OptionPage(rt).hidden(),"Return after direct link");
        check_saved();
        rt.save_options();
    }
    std::cout<<"TT direct controller links, boot and saved settings passed\n";
}

// Exercise the same OptionsTiles as the desktop game, including both
// answers to the script's question and navigation after the grid folds.
void controller_pages(const Scripts& files,const Events& book,const string& dir) {
    auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
    rt.start_project("option");
    Page p{rt};
    OptionsTiles tiles;
    using Tile=OptionsTiles::Tile;
    auto step=[&](int frames) {
        for(int i=0;i<frames;++i) {
            tiles.take_accept(rt);
            rt.update();
            tiles.tidy(rt);
            if(auto* w=rt.current_page())
                check(app_button("option",w->name)==AppButton::None,"Exposed original settings page "+w->name);
        }
        p.step(0);
    };
    auto press=[&](const string& key,int frames=28) {rt.key(key_by_name(key).value());step(frames);};
    step(175);
    auto& space=p.find("ScrollWindow").child("clip")->child("space")->children;
    size_t shown=0,hidden=0;
    for(auto& c:space)if(auto bg=c->child("bg")) {
        const auto path=bg->data.text("image_path");
        if(path.find("DS2_port")!=string::npos) {
            check(!c->visible(),"Native controller tile exposed");
            ++hidden;
        }
        if(c->visible())++shown;
    }
    check(hidden==2 && shown==(book.release.zone=="EU"?12u:11u),"TT's two DS2 tiles fold into one Settings entry");
    auto tile=[&](const string& image) {
        auto* w=rt.focused();
        check(w && w->child("bg") && w->child("bg")->data.text("image_path").ends_with("/"+image+".png"),
              "Options focus expected "+image);
    };
    tile("Race");
    press("down");press("right");press("right");
    tile("Controller");
    check(rt.focused()->child("label")->data.text("text")=="Settings","Controller tile label");
    press("right");tile("Album");
    press("left");tile("Controller");
    for(auto target:{Tile::Controller,Tile::Screen}) {
        if(target==Tile::Screen)press("up");
        for(bool confirm:{false,true}) {
            tile(target==Tile::Screen?"Screen":"Controller");
            press("accept",125);
            p.focus("::YesNo::Yes");
            check(tiles.take_wanted()==Tile::None,"Opened host page before confirmation");
            press(confirm?"accept":"cancel",115);
            check(tiles.take_wanted()==(confirm?target:Tile::None),"Incorrect host settings destination");
            check(tiles.take_wanted()==Tile::None,"Host settings opened twice");
        }
    }
    press("right");tile("Color");
    press("accept",145);
    check(rt.current_page() && rt.current_page()->name=="ColorRoot","Picture Quality must stay in game");
    std::cout<<"TT options fold, navigation, cancellation, controls and display redirects passed\n";
}

// A render face owns both a preview and a card JPEG. USB uses the
// uncompressed preview and its own setting, even on a later export.
void photo_output(Runtime& rt) {
    auto& p=*(rt.photo_picture=std::make_shared<PhotoPicture>());
    p.width=32;
    p.height=16;
    vector<u8> rgb;
    for(unsigned i=0;i<512;++i) {
        const u8 r=u8(i*31),g=u8(i*7),b=u8(i*13);
        p.rgba.push_back(0xff000000u|r|u32(g)<<8|u32(b)<<16);
        rgb.insert(rgb.end(),{r,g,b});
    }
    p.focus=JpegPicture::Focus{.5f,.5f,.2f,.3f,.7f,.8f};
    const auto card=photo::encode_jpeg(rgb,p.width,p.height,80,p.focus);
    p.jpeg=card;
    auto face=std::make_shared<LiveWidget>();
    face->data.type="PhotoRenderFace";
    auto& vm=rt.vm();
    auto out=photo_member(rt,face,"outUSBStorage")->get(vm);
    auto save=[&](const string& file,int quality) {
        check(vm.call(out,{}).as_string()=="OK","USB export");
        const auto path=std::filesystem::path(rt.data_dir())/"photos"/file;
        auto bytes=gt3r::read_host_file(path.string());
        check(bytes && *bytes==photo::encode_jpeg(rgb,p.width,p.height,quality,p.focus),
              "Incorrect photo quality in "+file);
        check(p.jpeg==card,"USB export changed the card photo");
    };
    save("img0001.jpg",80);
    rt.game().options["ustorage_photo_quality"]=string("SUPER_FINE");
    save("img0002.jpg",95);
    rt.game().options["ustorage_photo_quality"]=string("STANDARD");
    save("img0003.jpg",50);
    const auto release=photo_member(rt,face,"freeJPEGData")->get(vm);
    vm.call(release,{});
    vm.call(release,{});
    check(p.jpeg.capacity()==0 && p.rgba.size()==512 && p.focus.has_value(),"Photo save released the wrong buffer");
    check(vm.call(out,{}).as_string()=="OK" && p.jpeg.empty(),"USB export after freeJPEGData");
    p.rgba.pop_back();
    check(vm.call(out,{}).as_string()=="ERROR","Incomplete preview exported");
    rt.photo_picture.reset();
}

// The US option project resolves KW only on UnitRoot. On entry to
// CourseRoot an unqualified face must read the key again (1F2D88).
void option_labels(Runtime& rt) {
    auto& vm=rt.vm();
    auto system=vm.attribute(vm.lookup("menu"),"MSystem");
    auto get=[&](const string& name){return vm.call(vm.attribute(system,name),{});};
    const auto& disc=*tt::release_for_product(rt.config().product);
    check(get("GetVersionBranch").to_string()=="current" && !get("IsManagerMode").truthy() &&
          get("GetProductCode").to_string()==disc.key && get("GetVideoSystem").to_string()==disc.video &&
          get("GetRegionCode").to_string()==disc.region,"TT menu build properties");
    if(disc.zone=="US")check(get("GetBuildNumber").i==124,"US menu build number");
    auto from=LiveWidget::build(parse_layout(R"(RootWindow {
        name string {"UnitRoot"}
        children [2] {
            TextFace { name string {"plain"} key string {"KW"} }
            TextFace { name string {"fixed"} key string {"KW"}
                       localized_text_page string {"TTOptionProject::UnitRoot"} }
        }
    })"),{},&rt);
    auto to=LiveWidget::build(parse_layout(R"(RootWindow { name string {"CourseRoot"} })"),{},&rt);
    const auto label=[&](int i){return vm.attribute(widget_value(from->children.at(i)),"text").to_string();};
    const string kw=disc.zone=="EU"?"KW":"kW";
    check(label(0)==kw && label(1)==kw,"Unit page keys");
    for(auto& child:from->children)child->parent=to;
    check(label(0)=="KW" && label(1)==kw,"Rebind implicit page on copy");
    auto page=vm.member(widget_value(from->children[1]),"localized_text_page");
    check(bool(page),"Missing text page override");
    page->set(vm,script::Value::string(""));
    check(label(1)=="KW","Clearing override returns to current page");
    page->set(vm,script::Value::string("TTOptionProject::UnitRoot"));
    check(label(1)==kw,"Override restored through the script VM");
}

// Select a different value on each visible control using only the
// page's keys. Reopen the options file through a new VM before checking
// the effects. GT4R's two host dialogs are exercised separately.
void option_changes(const Scripts& files,const Events& book,const string& dir) {
    auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
    Page p{rt};
    p.rt.start_project("option");
    p.step(175);
    option_labels(rt);
    const auto& words=rt.project()->text();
    const bool english=book.release.zone!="JP";
    for(const auto* page:{"TTOptionProject::ReplayRoot","TTOptionProject::AlbumRoot"}) {
        const auto* label=words.find(page,"LabelMcSlot");
        const auto* tip=words.find(page,"TOOLTIP|McSlot");
        check(label && !label->empty() && tip && !tip->empty(),"Missing localized storage label");
        if(english)check(*label=="Save slot" && tip->find("MEMORY CARD")==string::npos,
                         "TT storage page missed GT4R desktop wording");
    }
    const auto* quality=words.find("TTOptionProject::AlbumRoot","LabelQuality");
    check(quality && !quality->empty() && (!english || *quality=="Saved images"),"Album quality label");
    OptionsTiles tiles;
    auto press=[&](const string& key,int frames=26){
        tiles.tidy(rt);
        rt.key(key_by_name(key).value());
        tiles.take_accept(rt);
        p.step(frames);
        tiles.tidy(rt);
        check(tiles.take_wanted()==OptionsTiles::Tile::None,"Unexpected settings redirect");
    };
    // Directions from the previous tile. One direction per field,
    // including the two chroma sliders whose maximum is zero.
    auto page=[&](string name,string route,string changes) {
        for(char c:route)press(c=='r'?"right":c=='l'?"left":"down");
        press("accept",168);
        check(rt.current_page() && rt.current_page()->name==name+"Root","Open TT "+name+" options");
        for(char change:changes) {
            auto* control=rt.cursor_widget();
            check(control && (control->is("OptionMenu") || control->is("SliderBar")),"Editable control on "+name);
            const string before=control->data.text("index");
            press("accept");
            press(change=='r'?"right":change=='l'?"left":change=='u'?"up":"down");
            press("accept",48);
            check(rt.cursor_widget()==control && control->data.text("index")!=before,"Change "+control->path());
            press("down");
        }
        p.focus("::Buttons::OK");
        press("accept",168);
        check(rt.current_page() && rt.current_page()->name=="OptionRoot","Apply "+name+" options");
    };
    page("Race","","dddud");
    page("Replay","r","dud");
    page("Color","rr","rrlrrrlr");
    page("Sound","r","rrrrrrruu");
    page("Misc","d","drrd");
    page("Album","l","dddudrr");
    page("SplitBattle","ll","rdru");
    page("Arcade","l","rddr");
    page("Unit","d",book.release.zone=="US"?"uuu":english?"uud":"ddd");
    press("cancel",110);
    p.focus("::YesNo::Yes");
    press("accept",230);
    check(rt.finished(),"Leave the Options project");
    Runtime reopened(files,files.config(dir));
    reopened.boot();
    auto& g=reopened.game();
    auto value=[&](const string& key,int expected) {
        check(g.option_int(key,-1)==expected,key+" after reopening TT options");
    };
    auto text=[&](const string& key,const string& expected) {
        check(g.option_text(key)==expected,key+" after reopening TT options");
    };
    for(const char* key:{"automatic_gear","race_display_map","race_display_lap","race_display_car_name",
                        "race_display_suggested_gear","race_display_g_meter","race_display_steering","display_license_bestline",
                        "auto_save","opening_after_autoload","album_slide_effect","split_boost_level"})value(key,0);
    for(const char* key:{"strict_judgment","race_display_config","replay_display_enable","replay_memory_card_slot",
                        "album_memory_card_slot","enableAC3","tire_damage","split_tire_damage"})value(key,1);
    for(const char* key:{"menu_bgm_volume_raw","menu_se_volume_raw","race_bgm_volume_raw","race_se_volume_raw",
                        "replay_bgm_volume_raw","replay_se_volume_raw","slide_bgm_volume_raw"})value(key,120);
    value("demo_movie_interval",4); value("timeout_count_to_autodemo",30);
    value("album_slide_play_time",9); value("album_slide_transition_time",5);
    value("race_laps",3); value("arcade_time_limit",30); value("split_race_laps",3); value("split_handicap",5);
    text("replay_mode","DIVE"); text("sound_type","MONOPHONIC"); text("penalty_type","SPEED_LIMITATION");
    text("race_color_correction","4 1 -1 1"); text("replay_color_correction","1 1 -1 1");
    text("photo_shutter","typeB"); text("photo_quality","FINE"); text("ustorage_photo_quality","FINE");
    text("unit_velocity",english?"KMPH":"MPH");
    text("unit_power",book.release.zone=="US"?"PS":"HP");
    text("unit_torque",book.release.zone=="US"?"KGFM":"FTLB");
    const auto settings=settings_of(g);
    check(!settings.automatic && settings.laps==3 && settings.replay_display && !settings.display.map &&
          settings.display.config && !settings.display.steering && !settings.display.g_meter &&
          !settings.display.lap && !settings.display.car_name && settings.menu.effects==120.f/128 &&
          settings.race.music==120.f/128 && settings.replay.effects==120.f/128,"GT4R settings readers");
    photo_output(reopened);
    std::cout<<"Applied all nine TT Options pages and reloaded their settings\n";
}

// TT boot registers Arcade motorcycles separately from initGarage.
// PresentRoot grants access even if it cannot insert another paint.
void arcade_access(const Scripts& files,gt4r::db::SpecDb& db,const Events& book,const string& dir) {
    using script::Value;
    Saves slots(dir,book);
    const string starter="suzuki_skywave250_types_05",won="aprilia_rsv1000r_05",extra="bmw_k1200r_05";
    auto rider=Progress::fresh(book.release);
    rider.garage.clear();
    rider.selected=starter;
    rider.garage[starter][0]={};
    const auto first=slots.add(rider);
    auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
    auto& g=rt.game();
    check(g.available_cars==book.arcade_start && book.arcade_start.size()==tt::test::counts(book.release).starters && book.starters.size()==6,
          "Boot availability differs from the disc list");
    Card card(rt,menu,book,db,dir);
    check(card.resume(),"Read Skywave rider");
    rt.start_project("ttmode");
    auto& vm=rt.vm();
    auto game=vm.lookup("game");
    auto available=[&](const string& key) {
        return vm.call(vm.attribute(game,"isCarAvailable"),std::array{Value::string(key)}).truthy();
    };
    auto prize=[&](const string& key) {
        auto grant=vm.lookup("TTmodeProject::PresentRoot::CarPane::present_new_car");
        check(grant.kind==script::Kind::Function,"Missing TT prize function");
        vm.call(grant,std::array{Value::string(key),Value::integer(0),Value{}});
    };
    auto total=[&] {return vm.call(vm.attribute(game,"getTotalPrizeCars"),{}).i;};
    check(g.garage_count()==1 && !available(starter) && !available(won) && !available(extra) && total()==0,
          "Loading a starter unlocked a bike in Arcade");
    prize(won);
    check(g.garage_count()==2 && available(won) && total()==1,"Ordinary prize grant");
    const auto count=g.garage.size();
    g.garage.resize(GameState::kGarageSize);
    for(size_t i=count;i<g.garage.size();++i)g.garage[i].used=true;
    check(g.garage_count()==int(GameState::kGarageSize),"Full garage fixture");
    prize(extra);
    g.garage.resize(count);
    check(available(extra) && total()==2 && g.garage_count()==2,"A full garage lost the Arcade prize");
    card.store();
    check(card.resume() && !available(starter) && available(won) && available(extra) && total()==2 &&
          card.profile.owns(won,0) && !card.profile.owns(extra,0),"Prize grant changed during reload");
    slots.add(Progress::fresh(book.release));
    check(card.resume() && g.available_cars==book.arcade_start && total()==0,"Cross-rider Arcade unlock");
    slots.select(first);
    check(card.resume() && available(extra) && available(won) && !available(starter) && total()==2,
          "Lost an Arcade unlock on rider switch");
    auto old=rider;
    old.garage[won][0]={};
    auto text=old.encode();
    auto at=text.find("prize_bikes");
    check(at!=string::npos,"No prize counter in new file");
    text.erase(at,text.find('\n',at)-at+1);
    auto migrated=Progress::decode(book,text);
    check(migrated.arcade_unlocks==std::set<string>{won} && migrated.prize_bikes==1,
          "Legacy starter or prize migration");
    std::cout<<"Arcade initial=78 starters=6 awards=2 full=1 switches=2\n";
}

// Share the event list, then ask both the TT disc's Adhoc regulation
// function and the native race code to decide every stock entry.
void race_entries(const Scripts& files,const Events& book,const string& dir) {
    using script::Value;
    auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
    rt.start_project("ttmode");
    auto& vm=rt.vm();
    const auto check_entry=vm.lookup("TTmodeProject::getViolatedRegulation");
    check(check_entry.kind==script::Kind::Function,"Missing TT regulation function");
    const auto car=vm.attribute(vm.lookup("menu"),"MCarGarage");
    std::set<string> events;
    for(const auto& group:book.series) {
        if(!group.championship.empty())events.insert(group.championship);
        events.insert(group.rounds.begin(),group.rounds.end());
    }
    unsigned checks=0,accepted=0,withheld=0;
    vm.stub_uses.clear();
    for(const auto& [label,bike]:book.bikes) {
        const auto owned=vm.call(car,std::array{Value::string(label),Value::integer(0)});
        const auto data=vm.call(vm.attribute(owned,"buildEngineCurveData"),{});
        auto* plot=data.items();
        check(plot && plot->size()==6,"Engine curve tuple for "+label);
        if(plot->front().is_nil()) {
            ++withheld;
            check(std::all_of(plot->begin(),plot->end(),[](const Value& v){return v.is_nil();}),
                  "Partial works figures for "+label);
        } else {
            const auto* power=plot->at(0).items();
            const auto* torque=plot->at(1).items();
            check(power && torque && power->size()>1 && power->size()==torque->size() &&
                  plot->at(5).as_float()>plot->at(4).as_float(),"Missing engine chart on "+label);
        }
        for(const auto& key:events) {
            vm.instructions=0;
            const auto result=vm.call(check_entry,std::array{owned,Value::string(key)});
            const auto violation=vm.attribute(result,"violated");
            check(violation.kind==script::Kind::Int,"Missing regulation verdict for "+key);
            const bool allowed=!violation.truthy();
            check(book.event(key).accepts(bike)==allowed,"Entry mismatch for "+key+" on "+label);
            ++checks;
            accepted+=allowed;
        }
    }
    check(withheld==(book.release.zone=="EU"?6u:5u),"Withheld engine curves");
    if(!vm.stub_uses.empty())throw FormatError("Missing regulation binding "+vm.stub_uses.begin()->first);
    const bool eu=book.release.zone=="EU",jp=book.release.zone=="JP";
    check(events.size()==(jp?88u:92u) && checks==events.size()*book.bikes.size() &&
          accepted==(eu?1714u:jp?1575u:1671u),"Event entry coverage");
    std::cout<<"regulations="<<events.size()<<" decisions="<<checks<<" accepted="<<accepted<<"\n";
}

// Exercise the actual TT script members on both sides of a fresh boot.
void garage_history(const Scripts& files,gt4r::db::SpecDb& db,const Events& book,const string& dir) {
    using script::Value;
    Saves slots(dir,book);
    auto starter=Progress::fresh(book.release);
    const auto file=slots.add(starter); // legacy slot, no saved order
    constexpr int first=GameState::kFirstDay;
    const string labels[]{starter.selected,"yamaha_tmax_rm_05","honda_cbr1000rr_rm_05",starter.selected};
    for(int pass=0;pass<3;++pass) {
        auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
        Card card(rt,menu,book,db,dir);
        check(card.resume(),"Read garage history");
        auto& state=rt.game();
        auto& vm=rt.vm();
        auto garage=vm.attribute(vm.lookup("game"),"garage");
        auto cars=vm.attribute(vm.lookup("menu"),"MCarGarage");
        auto call=[&](const Value& owner,const char* member,vector<Value> args={}) {
            return vm.call(vm.attribute(owner,member),args);
        };
        const auto num=Value::integer;
        if(!pass) {
            check(state.riding_car==0 && state.garage[0].ride_rank==0,"Select legacy starter");
            for(int i=1;i<4;++i) {
                state.today=first+i;
                const auto place=call(garage,"addNewCar",{Value::string(labels[i]),num(i==3)});
                check(place.i==i,"Allocate next garage place");
            }
            // Ride the second paint, switch models twice, select the same model again.
            for(int i:{3,0,1,1})check(call(garage,"changeRidingCar",{num(i)}).to_string()=="OK","Ride garage bike");
            card.store();
            continue;
        }
        auto list=call(garage,"pickup");
        check(list.items() && list.items()->size()==4,"Restore all garage paints");
        const int expected[]{pass==1?1:2,pass==1?0:1,1023,pass==1?2:0};
        for(int i=0;i<4;++i) {
            const auto& c=(*list.items())[i];
            check(call(c,"getGarageIndex").i==i && call(c,"getCarLabel").to_string()==labels[i] &&
                  state.garage[i].paint==(i==3),"Preserve original garage slots");
            check(call(c,"getDate").i==first+i,"Keep acquisition day after loading");
            check(vm.attribute(c,"rideHistory").i==expected[i],"Keep ride history after loading");
        }
        check(state.riding_car==(pass==1?1:3),"Keep ridden place across loads");
        call(cars,"sortByRideHistory",{list,num(1)});
        for(int i=0;i<4;++i)
            check(vm.attribute((*list.items())[i],"rideHistory").i==(i<3?i:1023),"History sort");
        // Like Online, TT first orders equal keys by garage place. Run
        // the same sort twice with the input paint order reversed.
        auto pair=call(garage,"pickupCar",{Value::string(labels[0])});
        check(pair.items() && pair.items()->size()==2,"Both starter paints");
        call(cars,"sortByPower",{pair,num(1)});
        const int before=call(pair.items()->front(),"getGarageIndex").i;
        std::reverse(pair.items()->begin(),pair.items()->end());
        call(cars,"sortByPower",{pair,num(1)});
        check(call(pair.items()->front(),"getGarageIndex").i==before,"Tie depends on previous sort");
        if(pass==1) {
            call(garage,"changeRidingCar",{num(3)});
            card.store();
        }
    }
    const auto saved=slots.load(file);
    check(saved.selected==starter.selected && saved.selected_paint==1 && saved.riding().place==3,
          "Different colors of the starter share a history");
    std::cout<<"garage places=4 history=8 reloads=2\n";
}

void course_records(const Scripts& files,gt4r::db::SpecDb& db,const Events& book,const string& dir) {
    using script::Value;
    auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
    Card card(rt,menu,book,db,dir);
    Saves slots(dir,book);
    const string course="tt_tsukuba";
    const string one="honda_ftr223_tri_05",two="yamaha_tw225e_05";
    auto& vm=rt.vm();
    auto call=[&](const Value& owner,const string& name,vector<Value> args={}) {
        return vm.call(vm.attribute(owner,name),args);
    };
    auto unit=[&] {
        return call(vm.attribute(vm.lookup("game"),"course_record"),"getUnit",{Value::string(course)});
    };
    auto count=[&] {return call(unit(),"getRankNum").as_float();};
    u32 best=kNoTime;
    auto lap=[&](u32 ms,const string& bike,bool free=false) {
        Finish f;
        f.best=ms;
        f.bike=bike;
        card.trial(f,course,best,free);
    };
    lap(0,one);
    lap(kNoTime,one);
    check(count()==0 && best==kNoTime,"Empty visit");
    lap(81000,one);
    check(!card.active() && slots.list().empty() && count()==1,"Guest rankings");
    auto first=slots.add(Progress::fresh(book.release));
    check(card.resume() && count()==0,"New rider inherited a guest ranking");
    best=kNoTime;
    lap(85000,one);
    lap(85000,two);
    lap(87000,one);
    lap(82000,one);
    check(count()==2 && best==82000,"Only improvements within a visit");
    best=kNoTime;
    lap(82000,two,true);
    check(count()==3 && best==82000,"Free Run shares the ranking");
    auto top=slots.load(first).course_times.at(course);
    check(top[0].bike==one && top[0].ms==82000 && top[0].date!=0 &&
          top[1].bike==two && top[1].ms==82000 && top[2].ms==85000,"Stable ranking ties");
    for(int i=0;i<7;++i) {
        best=kNoTime;
        lap(86000+i,one);
    }
    auto ten=slots.load(first).course_times.at(course);
    check(ten.size()==10 && ten.back().ms==86006,"Course ranking capacity");
    best=kNoTime;
    lap(95000,two);
    check(best==95000 && slots.load(first).course_times.at(course)==ten,"Outside the top ten");
    lap(83000,two);
    ten=slots.load(first).course_times.at(course);
    check(ten.size()==10 && ten[2].bike==two && ten[2].ms==83000 && ten.back().ms==86005,"Drop tenth");
    slots.add(Progress::fresh(book.release));
    check(card.resume() && count()==0,"Unrelated rider inherited a course ranking");
    slots.select(first);
    check(card.resume() && count()==10,"Restored ranking");
    const auto zero=Value::integer(0);
    auto date=call(unit(),"getDate",{zero}).as_string();
    auto rider=call(unit(),"getCarName",{zero}).as_string();
    check(!date.empty() && !rider.empty() && call(unit(),"getBestTime",{zero}).as_string()=="1'22.000","Disc course getters");
    for(const string& project:{"tt","freerun"}) {
        auto& g=rt.game();
        g.quick_work.reset();
        auto& w=quick_work(g);
        w.rows.resize(1);
        w.rows[0].car=one;
        w.set("numberOfEntries",1);
        w.set("playerGridNumber",0);
        w.set("BestTime",kNoTime);
        w.race_label=project=="tt"?"time_trial":"freerun";
        w.course_label=course;
        w.player_car=one;
        fill_player_car(rt,w,one);
        rt.start_project("quick-"+project);
        Page p{rt};
        p.step(135);
        p.press("right");
        p.focus("::Ranking");
        p.press("accept",97);
        p.focus("::RankingRoot::ScrollBox::SelectBox::Item0");
        auto& row=p.find("SelectBox").children.at(0);
        auto text=[&](const string& name){return row->child(name)->data.text("text");};
        check(text("time")=="1'22.000" && text("date")==date && !text("car").empty(),"Visible "+project+" row");
        if(project=="freerun") {
            p.press("accept",70);
            p.focus("::ConfirmDialog::Dialog::Buttons::YesNo::Yes");
            p.press("accept",98);
        }
    }
    check(count()==9,"Removal in RankingRoot");
    card.store();
    check(card.resume() && count()==9 && card.profile.course_times.at(course).front()==ten[1],"Persistent row removal");
    // 110C10 writes one calendar event for a whole visit. Even the
    // no-lap path advances the day. A best tied with second is note 14.
    using Course=Card::Course;
    const auto start=card.profile.days;
    best=kNoTime;
    lap(83000,one,true);
    lap(82000,two,true);
    check(card.profile.days==start,"Advanced the calendar for a ride");
    // A valid profile followed by a failed atomic replacement. The
    // caller must be able to retry with the current visit still armed.
    const auto obstacle=std::filesystem::path(dir)/"riders"/(first+".tmp")/"occupied";
    auto blocked=[&](auto save) {
        const auto date=rt.game().today;
        const auto old=slots.load(first).encode();
        const auto current=card.profile.encode();
        std::filesystem::create_directories(obstacle);
        bool failed=false;
        try {save();} catch(const WriteError&){failed=true;}
        std::filesystem::remove(obstacle);
        std::filesystem::remove(obstacle.parent_path());
        check(failed && rt.game().today==date && card.profile.encode()==current &&
              slots.load(first).encode()==old,"A failed visit save changed the rider or calendar");
    };
    blocked([&]{card.close_course(Course::FreeRun,course,best,{1380,63});});
    check(rt.game().race_session.course_kind==1 && rt.game().aspec_distance==0,"Lost pending Free Run");
    card.close_course(Course::FreeRun,course,best,{1380,63});
    check(card.resume() && card.profile.days==start+1 && rt.game().diary.size()==1,"Free Run day");
    auto day=rt.game().diary.back();
    check(day.type==8 && day.b3==1 && day.b2==14 && day.b1==15 && day.word==82000,"Tied course best");
    best=kNoTime;
    lap(79001,one,true);
    card.close_course(Course::FreeRun,course,best,{343,0});
    check(card.resume() && rt.game().diary.back().b2==13 && rt.game().diary.back().word==79001,
          "Unique course best");
    card.close_course(Course::FreeRun,course,kNoTime,{});
    check(card.resume() && rt.game().diary.back().b2==14 && rt.game().diary.back().word==kNoTime,"Empty visit");
    card.close_course(Course::Practice,course,kNoTime,{25,500});
    card.close_course(Course::Photo,course,kNoTime,{21,7});
    check(card.resume() && rt.game().diary.size()==1 && rt.game().diary.back().b3==4 &&
          card.profile.days==start+5 && rt.game().aspec_distance==1769 && rt.game().bspec_distance==70,
          "Course days or distance totals");
    // 113FA8 starts the counter once per quick page. A medal updates
    // the ranking immediately. Only EXIT or NEXT_RACE records a day.
    const auto& exam=book.event(book.test(1,1));
    auto attempt=[&](u32 time,bool failed=false) {
        Finish f{exam.data.label,exam.grid.front().car};
        f.places={1};
        f.elapsed=time;
        f.failed=failed;
        return card.record(f,false,exam.data.course);
    };
    auto close=[&](u32 expected) {
        card.close_visit();
        rt.game().end_race_sequence();
        card.store();
        check(card.resume() && card.profile.days==start+expected && rt.game().diary.size()==1,
              "One day per test visit");
        return card.profile.last_day;
    };
    card.start_license();
    const auto gold=exam.data.target_ms[0],silver=exam.data.target_ms[1],bronze=exam.data.target_ms[2];
    check(attempt(bronze).medal==1 && attempt(gold).medal==3 && attempt(silver).medal==2 &&
          !attempt(1,true).medal && !attempt(bronze+1).medal,"License retries");
    check(card.profile.days==start+5 && card.profile.rankings.at(exam.data.label).size()==3,
          "Saving mid-test advanced the calendar or counted failures");
    blocked([&]{card.close_visit();});
    check(rt.game().race_session.license_open && rt.game().race_session.license_best==gold,
          "Lost pending license result");
    auto pass=close(6);
    check(pass.type==4 && pass.b1==9 && pass.b2==14 && pass.word==gold &&
          pass.code==((gt3r::u64(0x23)<<32)|exam.data.id),"License calendar uses the visit best");
    card.start_license();
    check(attempt(bronze-1).medal==1,"Second test visit");
    check(close(7).word==bronze-1,"Retained an earlier test visit");
    card.start_license();
    attempt(1,true);
    check(close(8).type==0,"Failed visit");
    card.start_license();
    check(close(9).type==0,"Unstarted visit");
    const auto& challenge=book.event("ttc01_honda_forza_z_05");
    Finish run{challenge.data.label,challenge.grid.front().car};
    for(int i=1;i<=challenge.data.grid;++i)run.places.push_back(i);
    run.elapsed=challenge.timed()?challenge.data.target_ms[0]:93000;
    run.test_code=0;
    check(!card.record(run,false,challenge.data.course).win,"Challenge failure");
    run.test_code=1;
    check(card.record(run,false,challenge.data.course).win,"Challenge success");
    check(close(9).type==0 && rt.game().aspec_distance==1769 && rt.game().bspec_distance==70 &&
          rt.game().rank_counts==std::array<u32,7>{},"Challenge or License changed the race totals");
    // TT's own Save button and the background updates follow different
    // paths. Both the day and the fastest-lap table must stay live.
    rt.game().options["auto_save"]=gt3r::s32(0);
    best=kNoTime;
    lap(77555,one,true);
    card.close_course(Course::FreeRun,course,best,{123,0});
    card.checkpoint();
    check(card.profile.days==start+10 && card.profile.course_times.at(course).front().ms==77555 &&
          rt.game().need_save,"Manual mode lost live progress");
    const auto disk=slots.load(first);
    check(disk.days==start+9 && disk.course_times.at(course).front().ms==79001,
          "Auto Save Off wrote progress");
    check(call(vm.lookup("game"),"writeRiderFile").truthy() && card.resume() &&
          card.profile.days==start+10 && card.profile.course_times.at(course).front().ms==77555,
          "Explicit save while Auto Save is off");
    rt.game().options["auto_save"]=gt3r::s32(1);
    card.close_course(Course::Practice,course,kNoTime,{});
    const auto saved=slots.load(first);
    check(saved.days==start+11,"Auto Save did not resume");
    const auto previous=rt.game().diary.back();
    blocked([&]{card.close_course(Course::Photo,course,kNoTime,{100,25});});
    check(rt.game().diary.size()==1 && rt.game().diary.back().b3==previous.b3,"Lost previous diary");
    card.keep_in_memory();
    card.close_course(Course::Photo,course,kNoTime,{100,25});
    check(rt.game().need_save && rt.game().option_int("auto_save",0) &&
          slots.load(first).encode()==saved.encode() && card.profile.days==start+12 &&
          card.profile.aspec_distance==saved.aspec_distance+100 &&
          card.profile.bspec_distance==saved.bspec_distance+25,"Keep current visit in memory");
    card.checkpoint();
    check(card.resume() && card.profile.days==start+12 && card.profile.last_day.b3==4 &&
          card.profile.aspec_distance==saved.aspec_distance+100 &&
          card.profile.bspec_distance==saved.bspec_distance+25,"Next save lost or doubled the visit");
    RiderEdit edit(slots,first);
    auto remaining=card.profile.course_times.at(course);
    remaining.erase(remaining.begin());
    edit.remove_time(course,0);
    check(!edit.save().empty() && card.resume() && count()==remaining.size() &&
          card.profile.course_times.at(course)==remaining &&
          call(unit(),"getBestTime",{zero}).as_string()=="1'19.001","Edited ranking did not reach the game");
    std::cout<<"rankings=2 rows=10 removed=1 data=1 guests=1 slots=2 visits=8 license=4 challenge=2 blocked=3 editor=1\n";
}

// Exercise the imported classes through the same VM dispatch as the
// TT scripts, including sibling links through non-window faces.
void widget_motion(Runtime& rt) {
    using script::Value;
    auto& vm=rt.vm();
    auto create=[&](const string& type) {
        auto w=std::make_shared<LiveWidget>();
        w->data.type=type;
        w->name=type;
        w->runtime=&rt;
        return w;
    };
    auto put=[&](const Value& owner,const string& key,Value value) {
        vm.member(owner,key)->set(vm,value);
    };
    auto actor=[&](const string& name,vector<Value> args) {
        return vm.call(vm.attribute(vm.lookup("menu"),name),args);
    };
    auto group=create("Composite"),box=create("SelectBox");
    auto art=create("FrameImageFace"),label=create("TextFace");
    group->append(box);
    group->append(art);
    group->append(label);
    auto a=widget_value(art),b=widget_value(box),c=widget_value(label);
    check(vm.attribute(a,"prev_widget").p==b.p && vm.attribute(a,"next_widget").p==c.p &&
          vm.attribute(b,"prev_widget").is_nil() && vm.attribute(c,"next_widget").is_nil(),"Widget region traversal");
    put(b,"unit_width",Value::number(80.5f));
    put(b,"unit_height",Value::number(26));
    check(box->item_w==80.5f && box->item_h==26 && vm.attribute(b,"unit_width").as_float()==80.5f &&
          vm.attribute(b,"unit_height").as_float()==26,"SelectBox cell dimensions");
    check(vm.attribute(rt.context(),"frame_rate").as_float()==60,"TT script clock");
    art->set_property("sy",Value::number(188));
    auto spin=actor("MRotateActor",{a,Value::number(90)});
    attach_actor(*art,spin);
    put(spin,"axis",Value::string("x"));
    put(spin,"out",Value::integer(1));
    put(spin,"event",Value::array({Value::array({Value::number(90),Value::number(.1f)})}));
    step_actor(*art->actor);
    const auto events=vm.attribute(spin,"event");
    check(events.items() && events.items()->size()==1 && vm.attribute(spin,"axis").as_string()=="x" &&
          vector_item(art->data,"scale",0,1)==1 && std::abs(vector_item(art->data,"scale",1,1)-.965926f)<.00001f &&
          art->get("sy").as_float()==188,"Award card turns about X without resizing the face");
    auto move=actor("MMoveActor",{c,Value::number(90),Value::number(28)});
    attach_actor(*label,move);
    label->set_property("x",Value::number(30));
    label->set_property("y",Value::number(8));
    vm.call(vm.attribute(move,"resetGeometry"),{});
    step_actor(*label->actor);
    check(label->get("x").as_float()==78 && label->get("y").as_float()==24,"Moving list geometry reset");
    group->clear();
}

void license_maps(Page& page) {
    using script::Value;
    using namespace tt::studio;
    auto& rt=page.rt;
    auto& vm=rt.vm();
    rt.set_focus(*rt.current_page(),page.find("School").self());
    page.step(28);
    page.press("accept",180);
    page.focus("::LicenseRoot::lt1");
    page.press("accept",150);
    page.focus("::SelectBox::item0");
    auto& inner=page.find("gf0_in");
    auto& outer=page.find("gf0_out");
    auto in=graph_face(inner),out=graph_face(outer);
    check(in && out && in->line.points.size()==256 && in->line.index>1 && in->line.index==out->line.index &&
          in->line.enabled && inner.data.text("type")=="continuity_line" && inner.data.text("action_type")=="distance",
          "License detail did not animate both route layers");
    check(in->tail.image.ends_with("line_tail.png") && in->head.length>0 && in->head.ratio==2 &&
          inner.data.number("line_width")*16==outer.data.number("line_width"),"License route pens and caps");
    auto full=GraphStrip(*in,true,248,165,inner.data.number("line_width"));
    check(full.ribbon.size()>1 && full.ribbon.size()<=256,"No connected route segments");
    const auto read=vm.attribute(rt.update_context(),"getGpbBinary");
    auto load=[&](const string& name){return vm.call(read,vector<Value>{Value::string(name)});};
    auto route=vm.member(widget_value(inner.self()),"mpnt");
    for(int level=1;level<=4;++level)for(int lesson=1;lesson<=10;++lesson) {
        const auto key="lt"+std::to_string(level);
        const auto path="image/ttmode/license/map/"+key+"/"+key+std::to_string(10000+lesson).substr(1);
        for(bool second:{false,true}) {
            const auto file=load(path+(second?"b.mpnt":".mpnt"));
            const bool present=!second || ((level==2 || level==3) && lesson==3);
            check(!file.is_nil()==present,"Unexpected GPB route lookup "+path);
            if(!present)continue;
            route->set(vm,file);
            check(in->line.index==1 && in->line.points.size()==256 && in->line.total>0,"Route reset "+path);
            in->line.index=1.5f;
            const GraphStrip first(*in,false,248,165,1);
            check(first.ribbon.size()==2,"Fractional route endpoint "+path);
            const auto& end=first.ribbon.back();
            const float x=(in->line.points[0].x+in->line.points[1].x)*124;
            check(std::abs((end[0].x+end[1].x)*.5f-x)<.0001f,"First segment interpolation "+path);
        }
    }
    check(!in->line.load({}) && in->line.points.size()==256 && in->line.index==1.5f,"Invalid MPNT replaced valid points");
    auto target=vm.member(rt.context(),"target_widget");
    auto* selected=rt.cursor_widget();
    target->set(vm,widget_value(inner.self()));
    check(rt.cursor_target()==&inner && rt.cursor_widget()==selected,"Cursor aim changed the input target");
    target->set(vm,Value{});
    check(!rt.cursor_target() && rt.cursor_widget()==selected,"Explicit nil moved focus");
    page.press("right",48);
    page.focus("::SelectBox::item1");
    check(rt.cursor_target()==rt.cursor_widget(),"New focus retained a cursor override");
}

// TT's Home page opens a model description by its database id. The
// content branch in the archive path is independent of the build branch.
void bike_details(Page& p,gt4r::db::SpecDb& db,const string& current) {
    using script::Value;
    auto& vm=p.rt.vm();
    const auto api=vm.lookup("menu");
    auto system=vm.attribute(api,"MSystem");
    const auto version=vm.call(vm.attribute(system,"GetContainmentVersion"),{}).to_string();
    check(version==tt::release_for_database(db).branch(),"Motorcycle description version");
    const auto& lang=p.rt.language();
    const string path="description/"+lang+"/"+lang+"_"+version+"_description.gpb";
    const auto bytes=p.rt.reader()(path);
    check(bytes.has_value(),"TT bike descriptions");
    auto pack=ImagePack::parse(*bytes);
    const auto get=vm.attribute(vm.attribute(api,"MCarData"),"GetDescriptionID");
    const auto archive=vm.call(vm.attribute(api,"MGpb"),vector<Value>{Value::string(path)});
    const auto read=vm.attribute(archive,"get");
    std::set<u32> ids;
    string expected;
    auto cars=db.cars();
    for(const auto& bike:cars) {
        const auto id=db.description_id(bike.label);
        const auto script_id=vm.call(get,vector<Value>{Value::string(bike.label)});
        check(id && id<100000000 && u32(script_id.i)==id,"Description ID for "+bike.label);
        ids.insert(id);
        auto key=std::to_string(id);
        key.insert(0,8-key.size(),'0');
        auto entry=pack.find(key);
        check(entry!=nullptr,"Description entry for "+bike.label);
        auto body=vm.call(read,vector<Value>{Value::string(key)}).to_string();
        check(!body.empty() && body==pack.text(*entry),"Description text for "+bike.label);
        if(bike.label==current)expected=body;
    }
    const auto& disc=tt::release_for_database(db);
    check(cars.size()==tt::test::counts(disc).bikes && ids.size()==(disc.zone=="EU"?131u:disc.zone=="JP"?121u:129u) &&
          !expected.empty(),"TT description coverage");

    p.press("accept",190);
    p.focus("::SelectBox::Garage");
    for(int n=0;n<9 && p.rt.cursor_widget() && !p.rt.cursor_widget()->path().ends_with("::SelectBox::Doc");++n)
        p.press("right",34);
    p.focus("::SelectBox::Doc");
    p.press("accept",180);
    p.focus("::DocRoot::ScrollWindow");
    const auto box=p.find("ScrollWindow").child("clip")->child("space");
    check(box->child("Info")->child("label")->data.text("text")==expected,"Garage description displayed");
    // The desktop test uses the disc font to measure the scroll range.
    p.press("cancel",175);
    p.focus("::SelectBox::Doc");
}

void rider_entry(const Scripts& files,const Events& book,const string& dir) {
    for(bool console:{false,true}) {
        auto cfg=files.config(dir);
        cfg.console_card=console;
        Runtime rt(files,cfg);
        rt.boot();
        Menu menu(rt,book);
        rt.start_project("boot");
        auto answer=[&](const char* page,const string& key) {
            const auto* original=rt.project()->text().find(page,key);
            check(original && !original->empty(),"Missing dialog "+key);
            string message=*original;
            for(auto at=message.find("%d");at!=string::npos;at=message.find("%d"))message.replace(at,2,"123");
            return card_answer(rt,message);
        };
        const auto size=answer("MemoryCardTT","create_game_data_need_n_byte_confirm");
        check(console?!size:size && size->answer==1 && size->shown.empty(),"TT game size notice");
        for(auto key:{"Do you save?","delete selected data ok?","broken_file","save_error_retry?"})
            check(!answer("MemoryCardTT",key),"Unexpected automatic reply to "+string(key));
        check(!answer("TTBootProject::CheckRoot","invalid_file_create?"),"Damaged rider prompt");
        if(console)continue;

        Page p{rt};
        p.step(315);
        if(rt.current_page() && rt.current_page()->name=="LanguageRoot") {
            p.press("accept",140);
            check(rt.wanted_project()=="boot" && rt.advance(),"Restart boot in the selected language");
            p.step(250);
        }
        p.focus("::Keyboard::key_enter");
        auto* keyboard=KeyboardTyping::keyboard_of(rt.current_page());
        check(keyboard && keyboard->child("input"),"Rider name keyboard");
        const auto input=keyboard->child("input");
        KeyboardTyping typing;
        typing.type("rIDx\bEr 1!abcdefg");
        for(int i=0;i<600 && typing.pending();++i) {
            typing.step(rt);
            rt.update();
        }
        p.step(20);
        check(!typing.pending() && input->data.text("value")=="Riderabcde","Rider case, keys and length");
    }
}

void arcade_circles(const Scripts& files,const Events& book,const string& dir) {
    auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
    rt.start_project("arcade");
    Page p{rt};
    p.step(96);
    p.press("accept",100);
    p.focus("::GameRoot::HScrollBox::SelectBox::Race1On1");
    auto& box=*rt.cursor_widget()->parent_widget();
    auto circle=[&](int i){return box.children.at(i)->child("image")->screen_rect();};
    auto center=[](Rect r){return Point{r.x+r.w/2,r.y+r.h/2};};
    std::array<Point,4> centers;
    for(int i=0;i<4;++i)centers[i]=center(circle(i));
    const float large=circle(0).w,small=circle(1).w;
    check(large>small,"Arcade selection magnifies the circle");
    auto move=[&](const char* key,int next,int frames) {
        rt.key(key_by_name(key).value());
        for(int frame=0;frame<frames;++frame) {
            p.step(1);
            check(rt.cursor_widget()==box.children.at(next).get(),"Arcade focus follows input");
            for(int i=0;i<4;++i) {
                const auto at=center(circle(i));
                check(std::abs(at.x-centers[i].x)<.01f && std::abs(at.y-centers[i].y)<.01f,
                      "Arcade circle moved when focus changed");
            }
        }
    };
    move("right",1,3);
    check(circle(1).w>small && circle(1).w<large,"Arcade circle grows gradually");
    move("left",0,2);
    move("right",1,2);
    move("right",2,2);
    move("right",3,30);
    for(int i=0;i<4;++i)
        check(std::abs(circle(i).w-(i==3?large:small))<.01f,"Arcade circle did not settle");
}

void script_tests(const Scripts& files,gt4r::db::SpecDb& db,const Events& book,const string& dir) {
    arcade_circles(files,book,dir);
    rider_entry(files,book,dir);
    {
        Runtime rt(files,files.config(dir));
        rt.boot();
        Menu menu(rt,book);
        rider_entries(rt,menu,book);
        widget_motion(rt);
    }
    Saves slots(dir,book);
    auto rider=Progress::fresh(book.release);
    rider.days=2;
    rider.height=181;
    rider.gear.suit="kush0005";
    rider.gear.helmet="arai0014";
    rider.gear.boots="kush0015";
    rider.gear.gloves="kush0011";
    rider.closet={"arai0014","arai0015","arai0016","kush0005","kush0011","kush0015"};
    rider.outfits.fill(rider.gear);
    const auto name=slots.add(rider);
    auto run=[&](auto test,bool reward=false) {
        auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
        Card card(rt,menu,book,db,dir);
        check(card.resume(),"Resume TT test rider");
        Page p{rt};
        if(reward) { rt.start_project("ttmode");p.step(280); }
        else p.world();
        test(p,menu,card);
    };
    run([](Page& p,Menu&,Card&){license_maps(p);});
    run([&](Page& p,Menu&,Card&){bike_details(p,db,rider.selected);});
    run([&](Page& p,Menu&,Card&) {
        auto& rt=p.rt;
        auto challenge=std::static_pointer_cast<LiveWidget>(p.find("TTChallenge").shared_from_this());
        rt.set_focus(*rt.current_page(),challenge);
        p.step(32);
        p.press("accept",166);
        if(rt.cursor_widget() && rt.cursor_widget()->path().ends_with("::Dialog::Buttons::OK"))p.press("accept",160);
        p.focus("::MakerRoot::Tab::Maker");
        p.press("accept",156);
        p.focus("::space::honda");
        p.press("accept",190);
        p.focus("::CarScroll::SelectBox::MiniItem");
        auto* page=rt.current_page();
        auto tip=page->child("Common")->child("ToolTip")->child("tip");
        auto tab=page->child("ToolTip2")->child("tip");
        // ChallengeRoot enters the shared Common panel, attaches its tip,
        // then calls remove on a *different* face, clearing the one slot.
        check(page->tooltip.expired() && tip->data.number("detached") && tab->data.number("detached"),
              "Challenge focus must leave the specifications alone");
        const auto ftr=tip->data.text("value");
        const auto power=book.release.zone=="EU"?"18BHP/7000rpm":book.release.zone=="JP"?"19PS/7000rpm":"18HP/7000rpm";
        check(ftr.find(power)!=string::npos && ftr.find("119kg")!=string::npos,"Missing FTR figures "+ftr);
        p.press("accept",202);
        p.focus("::ColScroll::SelectBox::ColItem");
        check(tip->data.text("value")==ftr,"Paint selection erased the FTR specifications");
        p.press("cancel",177);
        p.press("right",146);
        check(tip->data.text("value").find("164kg")!=string::npos,"The next bike must replace the specifications");
    });
    run([&](Page& p,Menu&,Card&) {
        p.press("accept",190);
        p.focus("::SelectBox::Garage");
        const auto spec=p.find("Spec").data.text("text");
        const bool eu=book.release.zone=="EU",jp=book.release.zone=="JP";
        for (string value:{"2165×755×1180","174kg",jp?"(mm)：1545":"1545mm","249cc",
                           eu?"22BHP/7500rpm":jp?"22PS/7500rpm":"22HP/7500rpm",
                           eu||jp?"2.39kgf.m/5500rpm":"17.29ft.lb/5500rpm"})
            check(spec.find(value)!=string::npos,"Incorrect garage specification "+value+" in "+spec);
        p.press("right");
        p.press("right");
        p.press("accept",230);
        p.focus("::Tab::FormA");
        auto scene=tt::studio::scene(p.find("ModelViewFace"));
        check(scene && scene->groups.at(1).seated && scene->groups.at(1).car==rider.selected,"Riding Form geometry");
        const auto& view=scene->groups.at(1);
        check(view.profile && view.height==181 && view.profile->type==1 && view.profile->values[6]==9,
              "Initial model-view form and build");
        p.press("down");
        p.press("down");
        p.press("down");
        p.focus("::SwingSlider");
        p.press("accept");
        p.press("right",8);
        p.press("right",8);
        check(view.profile->values[6]==11,"Live torso roll");
        p.press("accept");
        p.press("up");
        p.press("up");
        p.press("up");
        p.focus("::Tab::FormB");
        p.press("accept");
        check(view.profile->type==0 && view.profile->values[6]==-2 && view.height==181,"Form B preset");
        p.press("left");
        p.press("accept");
        check(view.profile->type==1 && view.profile->values[6]==11,"Return to edited Form A");
    });
    for(bool save:{true,false}) {
        run([&](Page& p,Menu& data,Card&) {
            p.closet();
            const string old=save?"arai0014":"arai0015";
            check(data.fitted().helmet==old,"Previously equipped helmet");
            p.press("right",7);
            p.helmet(old);
            p.step(48);
            p.helmet(save?"arai0015":"arai0016");
            check(data.fitted().helmet==old,"Changed outfit before confirmation");
            p.press("accept",62);
            p.focus("::Yes");
            if(!save)p.press("left");
            p.press("accept",65);
            if(!save) {
                p.focus("::HelmetScroll::ListBox::SmallItem");
                p.press("cancel",60);
            }
            p.focus("::Tab::RacingA");
            p.press("cancel",260);
            p.focus("::Closet");
            check(data.fitted().helmet=="arai0015","Wrong equipped helmet after dialog");
        });
        check(slots.load(name).gear.helmet=="arai0015","Saved gear did not survive restart");
    }
    run([&](Page& p,Menu&,Card& card) {
        p.setup();
        check(p.find("maxRPM").data.text("text")=="9000rpm","Engine chart scale");
        p.press("up");
        p.focus("::SetB");
        p.press("accept");
        p.press("down");
        p.press("accept",160);
        p.focus("::SelectBox::Suspension");
        p.find("bikeC");
        p.press("accept",140);
        p.press("up");
        p.press("up");
        p.press("up");
        p.focus("::PreLoad::slider_r");
        p.press("accept",55);
        p.press("right");
        p.press("accept",36);
        for(int i=0;i<3;++i)p.press("down");
        p.focus("::Buttons::OK");
        p.press("accept",160);
        p.press("right");
        p.press("right");
        p.press("accept",146);
        p.press("up");
        p.focus("::Type::OptionMenu");
        p.press("accept",55);
        p.press("down");
        p.press("accept",55);
        p.press("down");
        p.press("right");
        p.focus("::Buttons::OK");
        p.press("accept",166);
        p.press("cancel",162);
        p.press("cancel",110);
        p.focus("::Yes");
        p.press("accept",195);
        check(p.rt.wanted_project()=="ttmode","Return to Home from settings");
        card.store();
    });
    run([&](Page& p,Menu&,Card& card) {
        card.collect();
        const auto& entry=card.profile.garage.at(rider.selected).at(0);
        const auto& b=entry.active();
        check(entry.slot==1 && b.rear_preload==7 && b.front_tire==2 && b.rear_tire==2,"Set B did not survive restart");
        check(entry.setups[0]==Tune{} && entry.setups[2]==Tune{},"Settings leaked into another sheet");
        check(prepared(db,rider.selected,b).bytes!=prepared(db,rider.selected,{}).bytes,"Edited setup unused in race");
        p.setup();
        check(p.find("PreLoad").child("Rear")->child("value")->data.text("text")=="7","Rear preload label after restart");
        p.press("up");
        p.press("left");
        p.press("accept");
        card.collect();
        check(card.profile.garage.at(rider.selected).at(0).slot==0,"Return to Set A");
        check(p.find("PreLoad").child("Rear")->child("value")->data.text("text")=="6","Set A preload");
    });
    auto rider2=slots.load(name);
    rider2.selected="honda_cbr1000rr_rm_05";
    rider2.garage[rider2.selected][0]={};
    slots.write(name,rider2);
    auto number_dialog=[&](Page& p) {
        p.press("accept",184);
        for(int i=0;i<6;++i)p.press("right",25);
        p.focus("::SelectBox::Decken");
        p.press("accept",94);
        p.focus("::NumberInput::edit::number::input");
        return p.find("input").data.number("value");
    };
    run([&](Page& p,Menu&,Card& card) {
        check(number_dialog(p)==5,"First available race number");
        p.press("right");
        p.press("up");
        check(p.find("input").data.number("value")==16,"Tens and single digits");
        p.press("down");
        p.press("accept");
        p.focus("::Buttons::Yes");
        p.press("accept",112);
        p.focus("::SelectBox::Decken");
        const auto& game=p.rt.game();
        const auto& bike=game.garage.at(game.riding_car);
        for(int sheet=0;sheet<3;++sheet)
            check(bike.record && bike.record->sheet(sheet)[0x169]==15,"Number in race equipment");
        card.store();
    });
    check(slots.load(name).garage.at(rider2.selected).at(0).plate==15,"Save number from Home");
    run([&](Page& p,Menu&,Card&) {check(number_dialog(p)==15,"Resume with garage plate");});
    auto gears=[&](Page& p) {
        p.setup();
        p.press("accept",165);
        p.press("right",48);
        auto& brake=p.find("BrakeBalance");
        check(brake.child("BrakeBalance") && brake.child("BrakeBalance")->child("Front")->child("value")->data.text("text")=="3","Brake preview");
        for(int i=0;i<3;++i)p.press("right",35);
        p.focus("::SelectBox::GearRatio");
        p.press("accept",160);
        p.focus("::GearRatioRoot::Pane::Buttons::Cancel");
        check(p.find("redLine").data.text("text")=="11800rpm" && p.find("gf_red").data.find("points") &&
            p.find("gf_red").data.find("points")->values.size()==8,"Redline band");
        p.press("up");
        p.press("up");
        p.focus("::Auto::slider");
    };
    run([&](Page& p,Menu&,Card& card) {
        gears(p);
        p.press("accept",55);
        p.press("right");
        p.press("accept",50);
        card.collect();
        check(card.profile.garage.at(rider2.selected).at(0).active().gear==33,"Auto slider");
        p.press("cancel",158);
        card.collect();
        check(card.profile.garage.at(rider2.selected).at(0).active()==Tune{},"Gear cancel");
        check(card.profile.garage.at(rider.selected).at(0).active().rear_preload==7,"Second bike overwrote Forza tune");
    });
    // Set a final drive, calculate the gears, then change only Final.
    // Reopening the editor must keep the limits from the Auto edit.
    Tune manual;
    using GearLimits=std::array<std::pair<int,int>,6>;
    auto gear_ranges=[](Page& p) {
        GearLimits bounds;
        for(unsigned i=0;i<bounds.size();++i) {
            auto gear=p.rt.current_page()->child("Pane")->child("HBox")->child("VBox")->child("Gear"+std::to_string(i+1));
            const auto& slider=gear->child("slider")->data;
            bounds[i]={int(slider.number("min")),int(slider.number("max"))};
            check(bounds[i].first>0 && bounds[i].first<bounds[i].second,"Gear slider limits");
        }
        return bounds;
    };
    GearLimits automatic;
    run([&](Page& p,Menu&,Card& card) {
        gears(p);
        p.press("down");
        p.focus("::GearF::slider");
        p.press("accept",55);
        p.press("left");
        p.press("accept",50);
        p.press("up");
        p.focus("::Auto::slider");
        p.press("accept",55);
        p.press("right");
        p.press("accept",50);
        automatic=gear_ranges(p);
        p.press("down");
        p.press("accept",55);
        p.press("right");
        p.press("accept",50);
        card.collect();
        manual=card.profile.garage.at(rider2.selected).at(0).active();
        check(manual.gear==33 && manual.last_final>0 && manual.final!=manual.last_final,"Last Auto final");
        check(automatic==gear_ranges(p),"Editing Final changed ratio ranges");
        p.press("down");
        p.focus("::Buttons::Default");
        p.press("right");
        p.press("right");
        p.focus("::Buttons::OK");
        p.press("accept",168);
        p.press("cancel",162);
        p.press("cancel",110);
        p.focus("::Yes");
        p.press("accept",195);
        card.store();
    });
    run([&](Page& p,Menu&,Card& card) {
        gears(p);
        card.collect();
        check(card.profile.garage.at(rider2.selected).at(0).active()==manual,"Saved Final and Auto");
        check(automatic==gear_ranges(p),"Reopening the sheet changed ratio ranges");
    });
    // A repeat podium uses the last series rank, even with a better
    // career result. Only the original Yes branch changes the garage.
    auto podium=slots.load(name);
    podium.selected="yamaha_tmax_rm_05";
    podium.garage[podium.selected][0].plate=15;
    podium.records["tt_tmax_0300"].place=1;
    for(bool accept:{false,true}) {
        podium.records.at("tt_tmax_0300").present=3;
        podium.last_place=3;
        slots.write(name,podium);
        run([&](Page& p,Menu&,Card& card) {
            p.focus("::GetDeckenPopup::Dialog::Buttons::Yes");
            check(p.find("message").data.text("text").find(book.release.zone=="JP"?"15 を、ナンバー 3":"15 to 3")!=string::npos,"Offered number");
            if(!accept)p.press("left");
            p.press("accept",200);
            p.focus("::Home");
            card.store();
        },true);
        podium=slots.load(name);
        const auto& result=podium.records.at("tt_tmax_0300");
        check(result.place==1 && result.present==15 && !podium.last_place,"Consume only transient award results");
        check(podium.riding().plate==(accept?3:15) && podium.numbers.contains(3)==accept,"Confirm or decline plate");
        run([&](Page& p,Menu&,Card&) {p.focus("::Home");});
    }
    const auto& challenge=book.event("ttc01_honda_forza_z_05");
    auto win=[&](Card& card,int paint) {
        Finish f{challenge.data.label,challenge.grid.front().car,paint};
        for(int i=0;i<challenge.data.grid;++i)f.places.push_back(i+1);
        f.elapsed=challenge.timed()?challenge.data.target_ms[0]:76000;
        return card.record(f,false,challenge.data.course);
    };
    // Resume after the result is saved and before the script opens. The
    // starter is the same model in color zero. Adding the prize early
    // would suppress the whole presentation via isExistInGarage.
    run([&](Page&,Menu&,Card& card) {
        check(win(card,1).win && !card.profile.owns(rider.selected,1),"Challenge delivery must await the script");
    });
    run([&](Page& p,Menu&,Card& card) {
        p.focus("::PresentRoot::CarPane::FG::OK");
        check(p.rt.game().race.paint==1 && p.rt.game().race.car==rider.selected,"Resumed Challenge entry");
        p.press("accept",260);
        p.focus("::ConfirmDialog::Dialog::Buttons::OK");
        p.press("accept",260);
        p.focus("::PresentRoot::CarPane::FG::OK");
        p.press("accept",260);
        p.focus("::Home");
        card.store();
        const auto& profile=card.profile;
        check(profile.challenge.empty() && profile.displayed.contains(24) &&
              profile.result(challenge.data.label).present==15,"Challenge presentation consumption");
        check(profile.owns(rider.selected,1) && profile.garage.at(rider.selected).at(0).active().rear_preload==7 &&
              profile.garage.at(rider.selected).at(1).active()==Tune{},"Prize overwrote the starter setup");
    },true);
    run([&](Page& p,Menu&,Card& card) {
        check(card.profile.owns(rider.selected,1),"Resumed prize");
        check(win(card,1).bikes.empty(),"Duplicate paint");
        p.world();
        card.store();
        check(card.profile.garage.at(rider.selected).size()==2,"Duplicate grant after re-entering TT mode");
    });
    std::cout<<"garage=1 form=1 confirm=1 cancel=1 setups=3 plates=2 paints=2\n";
}
// Simulate one complete round. Only the test selects the CPU for entry
// zero. All four bikes must cross the timing line to get a lap time.
// There is no injected classification, qualifying time or championship score.
Award run_round(const Scripts& files,db::SpecDb& db,const Events& book,Card& card) {
    using tt::game::Mode;
    using tt::game::RidePlan;
    const auto& cup=card.profile.cup;
    const auto& key=book.cup(cup.series).rounds.at(cup.round);
    const auto& e=book.event(key);
    const auto bytes=tt::require(files.v,"crs/"+e.data.course);
    const auto file=course::CourseFile::parse(bytes);
    const auto section=file.section(bytes,course::kSlotRunway);
    const auto road=course::Runway::parse(section);
    const auto lines=tt::require(files.v,"crs/"+e.data.course+".ad");
    const auto clip=tt::fall::recovery_clip(tt::require(files.v,"pit/getupTEST"));
    RidePlan plan;
    plan.track=e.data.course;
    plan.model=book.bikes.at(cup.riders.front()).model;
    plan.paint=cup.paints.front();
    plan.laps=e.data.laps;
    plan.plates=cup.plates;
    plan.tune=card.profile.garage.at(cup.riders.front()).at(plan.paint).active();
    for(size_t i=1;i<cup.riders.size();++i) {
        plan.grid.push_back(book.bikes.at(cup.riders[i]).model);
        plan.paints[i-1]=cup.paints[i];
    }
    for(const auto mode:{Mode::Practice,Mode::Championship}) {
        plan.mode=mode;
        plan.championship=mode==Mode::Championship;
        if(plan.championship)plan.event=key;
        plan.qualifying_pool=plan.championship?"":key;
        tt::race::Session game(road,section,lines,plan.rules(book));
        auto objects=race::Gadgets::parse(file.section(bytes,47),section,game.rules.section);
        game.obstacles(objects);
        std::vector<tt::race::RiderSetup> mounts;
        for(const auto& label:cup.riders) {
            const auto& info=book.bikes.at(label);
            check(e.accepts(info),"Ineligible two-stroke entry");
            const auto car=tt::require(files.v,"car/open/"+info.model);
            const auto eq=plan.equipment(db,book,label,game.field.bikes.size());
            auto& bike=game.field.bikes.emplace_back();
            bike.equip(tt::bike_spec(db,eq),car);
            mounts.push_back({tt::BikeRig::from_car(car),tt::RiderDimensions(175).skeleton(),175});
        }
        game.seats(std::move(mounts),clip);
        game.begin(true);
        if(!plan.championship) {
            // Pit on pole, or at the end of the fourth flying lap.
            const auto& player=game.entries.front();
            while(player.laps<4 && game.field.steps<45000) {
                game.tick({});
                if(player.improved) {
                    plan.places=race::qualify_places(RidePlan::qualifying_laps(game));
                    if(plan.places.front()==0)break;
                }
            }
            check(player.best && plan.places.size()==cup.riders.size(),"Qualifying did not complete");
            std::cout<<key<<" qualifying="<<player.best<<" start="<<plan.places.front()+1<<std::endl;
            continue;
        }
        while(!game.done && game.field.steps<45000)game.tick({});
        const auto result=plan.result(game,cup.riders.front());
        check(game.done && result && !result->failed && result->elapsed && result->best &&
              game.entries.front().laps==e.data.laps && result->places.size()==4 &&
              result->times[0]==result->elapsed,"Race did not complete");
        std::cout<<key<<" laps="<<e.data.laps<<" ms="<<result->elapsed<<" place="<<result->places[0]<<std::endl;
        const auto days=card.profile.days;
        const auto total=card.profile.aspec_distance+card.profile.bspec_distance;
        const auto distance=RidePlan::distance(game);
        auto expected=cup.points;
        constexpr std::array<int,4> points{10,6,4,3};
        for(size_t i=0;i<4;++i)expected.at(i)+=points.at(result->places[i]-1);
        const auto award=card.record(*result,true,plan.track);
        check(award.points==expected,"Points must follow each entrant across qualifying");
        std::cout<<"Standings";
        for(auto value:award.points)std::cout<<" "<<value;
        std::cout<<std::endl;
        auto day=card.profile.last_day;
        check(card.profile.days==days+1 && day.type==3 && day.b1==result->places[0]-1 &&
              day.b2==(award.overall==1?0:14) && day.word==result->best &&
              day.code==((gt3r::u64(0x23)<<32)|e.data.id),"Championship day and lap");
        card.close_visit(distance);
        check(distance.aspec+distance.bspec>1000 &&
              card.profile.aspec_distance+card.profile.bspec_distance==total+distance.aspec+distance.bspec,
              "Championship distance");
        return award;
    }
    throw FormatError("Missing race");
}

// Finish the seven-round World Championship with supplied results. Leave
// the three awards pending on disk for the desktop project/restart test.
void world_podium(const Events& book,const string& dir) {
    auto p=Progress::fresh(book.release);
    const auto& series=book.cup("tt_world");
    const auto& field=book.event(series.rounds.front()).grid;
    p.selected=field.at(0).car;
    p.garage[p.selected][0].plate=15;
    p.enter(book,series.id,{p.selected,field.at(1).car,field.at(2).car,field.at(3).car});
    for(const auto& key:series.rounds) {
        Finish result{key,p.selected,0,{1,2,3,4}};
        result.elapsed=300000;
        result.best=58000;
        p.finish(book,result,true,Delivery::Menu);
    }
    const auto ending=std::find_if(book.prizes.begin(),book.prizes.end(),[&](const Reward& prize) {
        return prize.event==series.championship && prize.kind=="movie" && prize.item=="ending";
    });
    const auto id=size_t(ending-book.prizes.begin());
    check(ending!=book.prizes.end() && p.last_place==1 && !p.ending && p.cup.series.empty() &&
          p.received.contains(id) && !p.displayed.contains(id),"Missing World awards");
    Saves(dir,book).add(p);
}

// Use the disc's PresentRoot for either a driven cup or the exhaustive
// award table. Only the table path supplies championship finish orders.
void career(const Scripts& files,gt4r::db::SpecDb& db,const Events& book,const string& dir,bool cup_test) {
    Saves saves(dir,book);
    auto initial=Progress::fresh(book.release);
    initial.days=2;
    const auto file=saves.add(initial);
    auto podium=[&](const string& name,auto results) {
        auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
        Card card(rt,menu,book,db,dir);
        check(card.resume(),"Resume before "+name);
        card.start_event();
        results(card);
        auto count=card.profile.displayed.size();
        rt.start_project("ttmode");
        Page page{rt};
        string where;
        for(int i=0;i<32;++i) {
            page.step(300);
            auto* focus=rt.cursor_widget();
            where=focus?focus->path():"";
            if(where.ends_with("::space::Home") || rt.wanted_project()=="demo_movie") {
                card.store();
                auto p=saves.load(file);
                std::cout<<name<<" shown="<<p.displayed.size()-count<<" bikes="<<p.bike_count()
                         <<" models="<<p.garage.size()<<" closet="<<p.closet.size()<<std::endl;
                return p;
            }
            if(where.empty())continue;
            check(where.find("PresentRoot")!=string::npos || where.find("ConfirmDialog")!=string::npos ||
                  where.find("NumberInput")!=string::npos || where.find("GetDeckenPopup")!=string::npos,
                  name+" unexpected focus "+where);
            // A change from a regular to a special number has a
            // second confirmation. Its default selection is No.
            if(where.ends_with("::YesNo::No")) {
                page.press("right");
                page.focus("::Yes");
            }
            page.press("accept",1);
        }
        for(auto& line:rt.log())std::cerr<<line<<"\n";
        if(where.find("ConfirmDialog")!=string::npos)
            std::cerr<<page.find("message").data.text("text")<<"\n";
        throw FormatError(name+" stuck at "+where+" next "+rt.wanted_project());
    };
    auto win=[&](Card& card,const string& key,bool series=false,int color=0) {
        const auto& event=book.event(key);
        const bool stock=event.test() || event.challenge();
        Finish finish{key,stock?event.grid.at(0).car:card.profile.selected,stock?color:card.profile.selected_paint};
        for(int i=0;i<event.data.grid;++i)finish.places.push_back(i+1);
        finish.elapsed=event.timed()?event.data.target_ms[0]:81000;
        check(card.record(finish,series,event.data.course).win,"Synthetic win "+key);
    };
    for(int level=1;level<=4;++level) {
        auto p=podium("license"+std::to_string(level),[&](Card& card){
            for(int n=1;n<=10;++n)win(card,book.test(level,n));
        });
        check(p.license()==level && p.displayed.contains(level-1),"Missing license certificate");
    }
    if(cup_test) {
        // Set up a licensed owner through the ordinary award script.
        const string player="honda_nsr250r_se_rm_93";
        auto user=podium("NSR250R",[&](Card& card){win(card,"ttc01_"+player);});
        check(user.owns(player,0),"Missing two-stroke prize bike");
        user.selected=player;
        user.selected_paint=0;
        saves.write(file,user);
        const auto& series=book.cup("tt_2sto");
        const auto& pool=book.event(series.rounds.front()).grid;
        // A fixed legal draw from the event pool. Entry numbers persist
        // even when qualifying changes the grid.
        const List labels{player,pool.at(3).car,pool.at(4).car,pool.at(5).car};
        for(unsigned round=0;round<2;++round) {
            auto&& [rt,menu]=BootedMenu(files,files.config(dir),book);
            Card card(rt,menu,book,db,dir);
            check(card.resume(),"Missing championship save");
            if(!round) {
                card.begin(series.id,labels,{});
                auto& vm=rt.vm();
                const auto game=vm.lookup("game");
                check(rt.game().suspended,"Missing suspended series");
                vm.call(vm.attribute(game,"abandonRace"),std::vector<script::Value>{});
                check(!rt.game().suspended && card.profile.cup.series.empty() &&
                      saves.load(file).cup.series==series.id,"World menu wrote the rider inside abandonRace");
                card.checkpoint();
                check(card.resume() && card.profile.cup.series.empty(),"World menu abandonment was not saved");
                card.begin(series.id,labels,{});
                const auto old=saves.load(file);
                const auto obstacle=std::filesystem::path(dir)/"riders"/(file+".tmp")/"occupied";
                std::filesystem::create_directories(obstacle);
                bool failed=false;
                try {card.close_visit({13,5},true);} catch(const WriteError&){failed=true;}
                std::filesystem::remove(obstacle);
                std::filesystem::remove(obstacle.parent_path());
                check(failed && rt.game().suspended && card.profile.cup.series==series.id &&
                      saves.load(file).encode()==old.encode(),"Blocked retirement lost the series");
                card.close_visit({13,5},true);
                check(card.resume() && !rt.game().suspended && card.profile.cup.series.empty() &&
                      card.profile.aspec_distance==old.aspec_distance+13 &&
                      card.profile.bspec_distance==old.bspec_distance+5,"Retirement or trip lost on Retry");
                card.begin(series.id,labels,{});
            }
            const auto& cup=card.profile.cup;
            check(cup.round==round && cup.riders==labels && cup.paints.size()==4,"Lost starting field");
            const auto award=run_round(files,db,book,card);
            const auto saved=saves.load(file);
            check(!award.overall && saved.cup.round==round+1 && saved.cup.points==award.points &&
                  saved.cup.riders==labels && saved.cup.paints==vector<int>(4,0),
                  "Round state did not survive restart");
            check(saved.result(series.rounds[round]).best>0,"Missing winning or placed time");
            if(round==1) {
                auto tie=saved;
                tie.cup.points={16,8,16,6};
                Saves ties(dir+"/tie",book);
                const auto restored=ties.load(ties.add(tie));
                check(restored.cup.points==tie.cup.points && restored.cup.overall()==2 &&
                      restored.cup.plate_place()==1,"Incorrect standing on a saved points tie");
            }
        }
        const auto before=saves.load(file);
        Award final;
        const auto result=podium(series.id,[&](Card& card) {
            check(card.profile.cup.points==before.cup.points && card.profile.cup.round==2,"Missing final grid");
            final=run_round(files,db,book,card);
            const vector<int> points=book.release.zone=="EU"?vector<int>{30,14,16,9}:vector<int>{30,12,18,9};
            check(final.overall==1 && final.points==points,"Incorrect final standings");
        });
        check(result.cup.series.empty() && result.result(series.championship).place==1 &&
              result.displayed.size()>before.displayed.size() && result.starts==user.starts+3 &&
              result.wins==user.wins+3 && result.rank_counts[1]==user.rank_counts[1]+3 &&
              result.rank_counts[2]==user.rank_counts[2] && result.aspec_distance>before.aspec_distance,
              "Missing championship result or prize");
        for(const auto& bike:final.bikes)check(result.garage.contains(bike),"Missing prize bike "+bike);
        for(const auto& item:final.gear)check(result.closet.contains(item),"Missing prize gear "+item);
        check(final.plate && result.riding().plate==final.plate,"Missing championship number offer");
        std::cout<<"Driven cup saved after all three rounds, points "<<final.points[0]<<"/"<<final.points[1]
                 <<"/"<<final.points[2]<<"/"<<final.points[3]<<" and prize delivery verified\n";
        return;
    }
    for(const auto& key:book.challenges) {
        auto bike=book.event(key).grid.at(0).car;
        const int color=bike==initial.selected?1:0;
        auto p=podium(key,[&](Card& card){win(card,key,false,color);});
        check(p.owns(bike,color) && p.result(key).present==15,"No Challenge bike "+key);
    }
    for(auto& s:book.series) {
        const bool series=!s.championship.empty();
        for(const auto& round:s.rounds) {
            auto p=saves.load(file);
            const auto& e=book.event(round);
            auto pick=std::find_if(p.garage.begin(),p.garage.end(),[&](const auto& row){
                if(!e.accepts(book.bikes.at(row.first)))return false;
                if(!series)return true;
                return std::all_of(s.rounds.begin(),s.rounds.end(),[&](auto& id){
                    return book.event(id).accepts(book.bikes.at(row.first));
                });
            });
            check(pick!=p.garage.end(),"No eligible bike "+round);
            p.selected=pick->first;
            p.selected_paint=pick->second.begin()->first;
            saves.write(file,p);
            const auto result=podium(series?s.id:round,[&](Card& card){
                if(!series)return win(card,round);
                List grid{p.selected};
                for(int i=1;i<e.data.grid;++i)grid.push_back(e.grid.at((i-1)%e.grid.size()).car);
                card.begin(s.id,grid,{});
                for(const auto& key:s.rounds)win(card,key,true);
            });
            if(series && s.championship=="tt_400_80_0300") {
                // The bike already wears 1 from the previous series. A
                // second-place finish must make this offer appear again.
                const auto offer=std::find_if(book.prizes.begin(),book.prizes.end(),[&](const auto& row) {
                    return row.event==s.championship && row.kind=="decken";
                });
                check(offer!=book.prizes.end(),"Missing number offer");
                const int number=int(offer-book.prizes.begin());
                check(result.riding().plate==1 && !result.displayed.contains(number),"Redundant number offer");
                auto repeat=podium("repeat "+s.id,[&](Card& card){
                    List grid{p.selected};
                    for(int i=1;i<e.data.grid;++i)grid.push_back(e.grid.at((i-1)%e.grid.size()).car);
                    card.begin(s.id,grid,{});
                    for(const auto& key:s.rounds) {
                        Finish second{key,p.selected,p.selected_paint,{2,1,3,4}};
                        second.elapsed=85000;
                        card.record(second,true,book.event(key).data.course);
                    }
                });
                check(repeat.riding().plate==2 && repeat.displayed.contains(number) &&
                      repeat.result(s.championship).place==1,"Repeat cup number and best place");
            }
            if(series)break;
        }
    }
    const auto p=saves.load(file);
    std::cout<<"career shown="<<p.displayed.size()<<" eligible="<<p.received.size()
             <<" results="<<p.cleared(book)<<" numbers="<<p.numbers.size()<<std::endl;
    for(const auto& [key,_]:book.bikes)check(p.garage.contains(key),"Missing prize "+key);
    const auto counts=tt::test::counts(book.release);
    check(p.closet.size()==counts.earned_gear && p.ending && p.cleared(book)==counts.results,"Incomplete career");
    check(p.displayed==p.received && p.displayed.size()==counts.prizes-1 && !p.displayed.contains(counts.unused_prize),
          "The script and prize table disagree");
    check(p.numbers.contains(1) && p.numbers.contains(2) && p.numbers.contains(101),"Number offers");
}
} // namespace

int main(int argc,char** argv)try {
    const bool world=argc==4 && string(argv[3])=="--world";
    const bool awards=argc==4 && string(argv[3])=="--awards";
    const bool cup=argc==4 && string(argv[3])=="--cup";
    const bool history=argc==4 && string(argv[3])=="--history";
    const bool ranks=argc==4 && string(argv[3])=="--ranks";
    const bool pads=argc==4 && string(argv[3])=="--pads";
    if(argc!=3 && !world && !awards && !cup && !ranks && !pads && !history)throw FormatError("Expected TT ISO and an empty test directory [--world | --awards | --cup | --ranks | --pads | --history]");
    const auto directory=std::filesystem::path(argv[2]);
    check(std::filesystem::is_directory(directory) && std::filesystem::is_empty(directory),"Supply an empty test directory");
    auto file=gt3r::File::open(argv[1]);
    if(!file)throw FormatError("Cannot open test disc");
    auto image=tt::mount(*file);
    gt3r::Volume v(image,0,image.size(),"TT.VOL");
    auto db=tt::database(v);
    Scripts files{v};
    Events book(db,files);
    if(world) { world_podium(book,directory.string());return 0; }
    if(pads) {
        display_options();
        direct_options(files,book,directory.string());
        controller_pages(files,book,directory.string());
        option_changes(files,book,directory.string());
        return 0;
    }
    if(history) {
        garage_history(files,db,book,directory.string());
        arcade_access(files,db,book,directory.string());
        race_entries(files,book,directory.string());
        return 0;
    }
    if(ranks) { course_records(files,db,book,directory.string());return 0; }
    if(awards || cup) { career(files,db,book,directory.string(),cup);return 0; }
    if(book.release.language=="JP") {
        const auto font=menu::KanjiFont::parse(tt::require(v,"font/jp_menu.kf"));
        for(const auto& face:font.faces) {
            const auto ink=tt::menu_letter(font,face,U'ア');
            check(ink && std::count(ink->begin(),ink->end(),255)>10 &&
                  std::count(ink->begin(),ink->end(),0)>face.cell_width*2,"Japanese menu glyph coverage");
        }
    }
    challenge_turntable();
    models(v,db,book);
    detail_levels(v,book);
    script_tests(files,db,book,directory.string());
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"TT menu test: "<<e.what()<<"\n";
    return 1;
}
