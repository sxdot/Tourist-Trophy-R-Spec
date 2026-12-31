#include "game/activity.h"
#include "game/screens.h"
#include "tt/ride_options.h"
#include "tt/race_session.h"
#include "game/ride_controls.h"
#include "game/showroom.h"
#include "gt4r/app/car_picker.h"
#include "gt4r/app/course_picker.h"
#include "rspec/rspec_face.h"
#include "base/log.h"
#include "game/ride_event.h"
#include "app/menu_table.h"
#include <algorithm>
#include <charconv>
#include <numeric>

namespace tt::game {
void restore_selection(App& app,const Catalog& db,Ride& ride) {
    // Host choices are content identifiers, never indexes into today's
    // catalog. A different disc or mod can remove one without the other.
    auto& cfg=app.config();
    if(auto model=cfg.get("ride","model")) {
        auto bike=std::find_if(db.bikes.begin(),db.bikes.end(),[&](const auto& b){return b.model==*model;});
        if(bike!=db.bikes.end()) {
            ride.model=bike->model;
            ride.paint=0;
            if(auto value=cfg.get("ride","paint")) {
                int paint=0;
                const auto end=value->data()+value->size();
                const auto [p,error]=std::from_chars(value->data(),end,paint);
                if(error==std::errc{} && p==end && paint>=0 && paint<int(bike->paints))ride.paint=paint;
            }
        }
    }
    if(auto track=cfg.get("ride","course")) {
        for(auto i:db.circuits)if(db.tracks[i].label==*track) {
            ride.track=*track;
            break;
        }
    }
}

namespace {
class Setup final : public Screen {
    Library db;
    std::shared_ptr<CarCatalog> colors;
    gt3r::PickerFilter bike_filter;
    Ride offer;
    std::shared_ptr<GameOptions> options;
    bool custom;
    PageRows rows;
    gt3r::UiRect preview;
    Showroom scene;
    std::string error;
    NativePage native;
    std::vector<gt3r::PickerCourse> courses;
    std::vector<std::string> laps,fields;
    std::vector<RideEvent> presets;
    size_t selection=0;
    tour::Championship cup;
    std::vector<int> standings; // entry -> zero-based position on the next grid
    gt3r::MenuConfirm abandon;
    const RideEvent* event()const {return selection?&presets[selection-1]:nullptr;}
    bool complete()const {return event() && cup.round==event()->rounds.size();}
    const RideRound* preset()const {
        return event()?&event()->rounds[complete()?cup.round-1:cup.round]:nullptr;
    }
    void reset_cup() {
        cup={};
        standings.clear();
        rows.selected=1;
        error.clear();
    }
    void back(App& app) {
        if(complete())reset_cup();
        else if(cup.round)abandon.ask("Leave championship?","You will lose the points from this event.","Leave");
        else app.pop();
    }
    tour::Award score(const tour::Finish& result) {
        // The race submits one settled classification. No progress, reward
        // or score from this event is ever written to a Tourist Trophy card.
        cup.score(result,event()->points);
        ++cup.round;
        std::vector<size_t> order(cup.points.size());
        std::iota(order.begin(),order.end(),0);
        std::sort(order.begin(),order.end(),[&](size_t a,size_t b){
            if(cup.points[a]!=cup.points[b])return cup.points[a]>cup.points[b];
            return result.places[a]<result.places[b];
        });
        standings.resize(order.size());
        for(size_t i=0;i<order.size();++i)standings[order[i]]=int(i);
        rows.selected=0;
        if(trace_ui())LOG_INFO("TT event round %zu/%zu complete, player points=%d place=%d",
            cup.round,event()->rounds.size(),cup.points[0],standings[0]+1);
        return {};
    }

    // TT has no imported GT Mode events. The existing Event creator can run an installed
    // preset explicitly, without changing a Quick race, a career ride or an online grid.
    void load_presets(App& app) {
        if(!custom || !app.vfs())return;
        for(const auto& mod:app.vfs()->mods())if(mod.active())for(const auto& file:mod.events) {
            try {
                for(auto& preset:read_presets(*db,mod,file,gt3r::u32(SDL_GetTicksNS())))presets.push_back(std::move(preset));
            } catch(const std::exception& e) { LOG_WARN("TT event %s: %s",file.c_str(),e.what()); }
        }
    }

    const Bike& selected() const { return db->bikes[db->bike(offer.model)]; }

    void grid() {
        offer.grid.clear();
        offer.paints={};
        for (auto i : db->opponents(db->bike(offer.model),offer.opponents)) offer.grid.push_back(db->bikes[i].model);
    }
    void choose(App& app, const std::string& model, int paint, int slot) {
        CarPickerOptions opts;
        if (custom) opts.filter = &bike_filter;
        opts.now = {db->bikes[db->bike(model)].label,paint};
        if(!slot && event())opts.allowed=[this](const CarCatalog::Car& bike){return event()->accepts(bike.label);};
        opts.title = slot == 0 ? "Your bike" : slot < 0 ? "Player 2" : "Opponent " + std::to_string(slot);
        app.push(make_car_picker(app,colors, std::move(opts), [this,slot](const PickedCar& result) {
            const auto& m = db->bikes[db->bike(result.label)].model;
            if (slot == 0) { offer.model = m; offer.paint = result.paint; grid(); }
            else if (slot < 0) { offer.second = m; offer.second_paint = result.paint; }
            else {
                offer.grid.at(size_t(slot-1))=m;
                offer.paints.at(size_t(slot-1))=result.paint;
            }
        }));
    }
    void controls(App& app,int player) {
        const auto mode=options->state()->option_text(player?"professional_control_2p":"professional_control_1p");
        rows.action("Controls",mode=="PRO"?"Professional":mode=="SEMIPRO"?"Semi-Pro":"Normal",
                    "riding mode and bindings",[this,&app,player]{
            app.push(make_controls_screen(app,player,false,ControlsSection::Top,options));
        });
    }
    void start(App& app) {
        if(complete())return reset_cup();
        error.clear();
        // The host editor may have changed either player since we
        // opened. The event's own laps and transmission take priority.
        auto run=offer;
        race_options(run,*options->state());
        run.laps=offer.laps;
        if(custom)run.arcade_penalty=0;
        if(const auto* p=preset()) {
            const auto& chosen=*event();
            if(!chosen.accepts(selected().label))return choose(app,run.model,run.paint,0);
            p->apply(run);
            if(chosen.championship) {
                if(!cup.round)cup.points.assign(run.entries(),0);
                else run.places=standings;
                run.championship=true;
                run.series_points=cup.points;
                run.points_by_place=chosen.points;
                run.record=[this](const tour::Finish& finish){return score(finish);};
            }
            LOG_INFO("TT event %s: %s, %d %s, %d opponents",chosen.title.c_str(),run.track.c_str(),
                     p->minutes?p->minutes:p->laps,p->minutes?"minutes":"laps",run.opponents);
        }
        auto race = ride(app,std::move(run));
        app.config().set("ride","model",offer.model);
        app.config().set("ride","course",offer.track);
        app.config().set("ride","paint",std::to_string(offer.paint));
        app.save_config();
        app.push(std::move(race));
    }
    const char* title() const {
        return custom?"Event creator":offer.mode==Mode::TimeTrial?"Time trial":offer.mode==Mode::Duel?"1-on-1":
               offer.split()?"Two-player battle":"Quick race";
    }
    // The game's own page (rspec/rspec_face.h): the bike turns beside the rows.
    NativePage::Look look() {
        const auto& b=selected();
        NativePage::Look l;
        l.place=custom?"creator":"quick";
        l.title=title();
        l.window=db->tracks[db->track(offer.track)].name;
        if(!offer.timed())l.window+="   "+std::to_string(offer.laps)+(offer.laps==1?" lap":" laps");
        l.help=custom?"A race of your own. Nothing is saved to your rider.":"Any bike on any course. Nothing is unlocked and nothing is saved to your rider.";
        l.message=error;
        l.bad=true;
        l.hints.emplace_back("{Start}","ride");
        l.aside.shown=true;
        l.aside.name=b.short_name;
        l.aside.lines={std::string(b.racing?"Racing":"Street")+"   "+std::to_string(b.cc)+" cc   "+b.gearbox(),
                       b.power_label(options->state()->power_unit())+"   "+std::to_string(b.weight)+" kg"};
        l.paint=[this](App& app,Ui& ui,const std::string& place,const gt3r::UiRect& at) {
            if(place!="aside")return;
            preview=at;
            if(app.gpu())scene.draw(app,ui,selected(),offer.paint,{at.x,at.y,at.w,at.h});
        };
        return l;
    }
    void show_grid(const RideRound& p) {
        rows.heading(complete()?"Final standings":cup.round?"Standings and starting grid":"Starting grid");
        const auto& places=cup.round?standings:p.places;
        for(int place=0;place<int(places.size());++place) {
            const size_t i=std::find(places.begin(),places.end(),place)-places.begin();
            const auto& entry=i?db->bikes[db->bike(p.grid.at(i-1))]:selected();
            const auto& name=p.behavior->cars.at(i).driver;
            std::string label=std::to_string(place+1)+(i?"":" (you)");
            if(cup.round)label+="   "+std::to_string(cup.points[i])+" pt";
            rows.info(label,name.empty()?entry.short_name:name);
        }
    }
    void build(App& app) {
        rows.rows.clear();
        const auto& b = selected();
        const auto* p=preset();
        if(complete()) {
            rows.action("Back to events",event()->title,"return",[this]{reset_cup();});
            rows.info("Event",event()->title);
            show_grid(*p);
            return;
        }
        const bool eligible=!event() || event()->accepts(b.label);
        rows.action(!eligible?"Choose bike":cup.round?"Next round":"Ride",db->tracks[db->track(p?p->course:offer.track)].name,
                    "ride",[this,&app]{start(app);});
        if(cup.round)rows.info("Event",event()->title);
        else if(!presets.empty()) {
            std::vector<std::string> names{"Custom"};
            for(const auto& race:presets)names.push_back(race.title);
            rows.choice("Event",names,selection,[this](size_t i){selection=i;error.clear();});
        }
        if(p) {
            if(event()->championship)
                rows.info("Championship","Round "+std::to_string(cup.round+1)+" of "+std::to_string(event()->rounds.size()));
            rows.info("Course",db->tracks[db->track(p->course)].name);
            if(p->minutes)rows.info("Time limit",std::to_string(p->minutes)+" min");
            else rows.info("Laps",std::to_string(p->laps));
            if(p->wear>=0)rows.info("Tire wear",p->wear?"On":"Off");
            rows.info("Start type",p->standing?"Standing":"Rolling");
        } else {
            auto& course=rows.action("Course",db->tracks[db->track(offer.track)].name,"Courses",[this,&app]{
                app.push(make_course_picker(app,title(),courses,offer.track,[this](const std::string& label){
                    offer.track=label;
                }));
            });
            course.change=[this](int d){
                const auto index=std::find(db->circuits.begin(),db->circuits.end(),db->track(offer.track));
                const int n=int(courses.size());
                if(n)offer.track=courses[size_t((int(index-db->circuits.begin())+d+n)%n)].label;
            };
            if (!offer.timed()) rows.choice("Laps",laps,offer.laps-1,[this](size_t i){offer.laps=int(i)+1;});
            if(custom){
                rows.choice("Start type",{"Rolling","Standing"},offer.standing,[this](size_t i){offer.standing=i!=0;});
                rows.choice("Contact penalty",{"Off","5 seconds","10 seconds","15 seconds"},offer.penalty/5,
                    [this](size_t i){offer.penalty=int(i)*5;});
            }
        }
        rows.heading(offer.split()?"Player 1":"Rider");
        if(cup.round)rows.info("Bike",b.short_name);
        else {
            auto& bike = rows.action("Bike",eligible?b.short_name:"Choose an eligible bike","Bikes",
                                     [this,&app]{choose(app,offer.model,offer.paint,0);});
            bike.change = [this](int d) {
                const auto n = int(db->bikes.size());
                int i=int(db->bike(offer.model));
                for(int step=0;step<n;++step) {
                    i=(i+d+n)%n;
                    if(!event() || event()->accepts(db->bikes[i].label))break;
                }
                offer.model=db->bikes[i].model;
                offer.paint=0;
                grid();
            };
            if(eligible) {
                std::vector<std::string> names;
                for(const auto& paint:colors->paints(b.label))names.push_back(paint.name);
                if(names.size()>1)rows.choice("Color",names,offer.paint,[this](size_t i){offer.paint=int(i);});
            }
        }
        rows.choice("Transmission",{"Automatic","Manual"},offer.manual,[this](size_t i){offer.manual=i!=0;});
        controls(app,0);
        if (offer.split()) {
            rows.heading("Player 2");
            const auto& second = db->bikes[db->bike(offer.second)];
            rows.action("Bike",second.short_name,"Bikes",[this,&app]{choose(app,offer.second,offer.second_paint,-1);});
            rows.choice("Transmission",{"Automatic","Manual"},offer.manual2,[this](size_t i){offer.manual2=i!=0;});
            controls(app,1);
        } else if(p) {
            show_grid(*p);
        } else if (!offer.timed()) {
            rows.heading("Starting grid");
            if(offer.mode != Mode::Duel)
                rows.choice("Opponents",fields,offer.opponents,[this](size_t n){offer.opponents=int(n);grid();});
            if (offer.opponents) {
                for (size_t i=0;i<offer.grid.size();++i) {
                    const auto& rival=db->bikes[db->bike(offer.grid[i])];
                    rows.action("Opponent " + std::to_string(i+1),rival.short_name,"change",[this,&app,i]{choose(app,offer.grid[i],offer.paints[i],int(i+1));});
                }
                rows.action("Match opponents", "", "by performance", [this]{grid();});
            }
        }
        rows.action("Settings","","open",[this,&app]{app.push(make_game_settings_screen(app,options));});
    }

public:
    Setup(App& app, Ride r, bool creator, const Bike* initial=nullptr, int paint=0) : db(library(app)),colors(CarCatalog::of(app)),offer(std::move(r)),
          options(pad_options(app,offer.game)),custom(creator) {
        if(!offer.game)restore_selection(app,*db,offer);
        if(initial) { offer.model=initial->model; offer.paint=paint; }
        race_options(offer,*options->state());
        for(auto i:db->circuits) courses.push_back({db->tracks[i].label,db->tracks[i].name});
        if(std::find(db->circuits.begin(),db->circuits.end(),db->track(offer.track))==db->circuits.end())
            offer.track="tt_tsukuba";
        for (int i=1;i<=99;++i) laps.push_back(std::to_string(i));
        for (int i=0;i<tt::race::kMaxField;++i) fields.push_back(i?std::to_string(i):"None");
        if(offer.grid.empty()) grid();
        load_presets(app);
        rows.selected=1; // Course. Start still rides immediately.
        build(app);
    }

    bool landscape_ui()const override {return true;}
    bool presence(App&, gt4r::net::PresenceText& t) override {
        t.details = title();
        t.state = db->tracks[db->track(preset()?preset()->course:offer.track)].name;
        return true;
    }
    void update(App& app,double dt) override {
        scene.advance(dt);
        if(abandon.active()) {
            if(abandon.update(app.menu(),app.pointer()))reset_cup();
            return;
        }
        if(NativePage::ready(app)) {
            try {
                build(app);
                const auto did=native.update(app,dt,look(),rows);
                if(did.back)return back(app);
                if(did.start)start(app);
                build(app);
            } catch (const std::exception& e) { error=e.what(); LOG_WARN("Race setup: %s",e.what()); }
            return;
        }
        if(!rows.choosing() && app.menu().pressed(PadButton::Triangle)) return back(app);
        try {
            build(app);
            if(!rows.choosing() && app.menu().pressed(PadButton::Start)) start(app);
            else rows.update(app);
            build(app);
        } catch (const std::exception& e) { error=e.what(); LOG_WARN("Race setup: %s",e.what()); }
    }
    void on_event(App&,const SDL_Event& e) override {
        if(!abandon.active() && !rows.choosing() && gt3r::menu_view_event(preview,e)) scene.event(e);
    }
    void render(App& app,Ui& ui) override {
        if(NativePage::ready(app))return native.render(app,ui);
        const auto& b=selected();
        const auto& p=ui.palette();
        const char* page=title();
        const auto safe=ui.safe();
        const gt3r::UiRect ride_button{safe.right()-112,safe.y,108,ui.header_height()};
        gt3r::UiRect back;
        const bool pad=ui.menu_device()==gt3r::MenuDevice::Controller;
        gt3r::menu_header(ui,page,{},pad?nullptr:&back,"Back",ride_button.x);
        app.set_back_button(back);
        auto body=gt3r::menu_message(ui,gt3r::menu_body(ui),error,true);
        const float w=std::clamp(body.w*.38f,170.f,350.f);
        body.w-=w;
        rows.render(ui,body,true,0,ride_button,"{Start}");
        const float x=body.right()+12;
        preview={body.right(),body.y,w,std::max(0.f,body.h-100)};
        if(app.gpu() && preview.h>0)scene.draw(app,ui,b,offer.paint,{preview.x,preview.y,w,preview.h});
        else ui.label(preview,"3D rendering unavailable",14,p.muted,.5f);
        const float y=preview.bottom()+5;
        ui.label({x,y,w-24,26},b.short_name,19,p.ink,0,gt3r::FontFace::Title);
        ui.label({x,y+28,w-24,20},std::string(b.racing?"Racing":"Street")+"   "+std::to_string(b.cc)+" cc   "+
                 b.gearbox(),15,p.muted);
        ui.label({x,y+54,w-24,28},b.power_label(options->state()->power_unit())+"      "+
                 std::to_string(b.weight)+" kg",22,p.bright,0,gt3r::FontFace::Title);
        const bool choose_bike=event() && !event()->accepts(b.label);
        const char* start=complete()?"Return":choose_bike?"Choose bike":"Ride";
        ui.footer(rows.hint()+(pad?"":std::string("   {Start} ")+start)+"   {Triangle} Back");
        rows.overlay(ui);
        if(abandon.active())abandon.draw(ui);
    }
};
} // namespace

void PresetInfo::show(App& app, PageRows& rows, const gt3r::ModInfo& mod) {
    if (mod.events.empty()) return;
    if (id != mod.id || generation != app.mods_generation()) {
        id = mod.id;
        generation = app.mods_generation();
        entries.clear();
        Library db;
        for (const auto& file : mod.events) {
            const auto name = file.substr(file.find_last_of("/\\") + 1);
            if (!mod.active()) {
                entries.emplace_back(name, "Inactive");
                continue;
            }
            try {
                if (!db) db = library(app);
                const auto presets = read_presets(*db, mod, file);
                if (presets.empty()) entries.emplace_back(name, "Requires a Tourist Trophy event (game = tt)");
                for (const auto& p : presets)
                    entries.emplace_back(p.title, p.championship ? "Event creator (championship)" : "Event creator");
            } catch (const std::exception& e) {
                entries.emplace_back(name, e.what());
            }
        }
    }
    rows.heading("Events");
    for (const auto& [name, status] : entries) rows.info(name, status);
}

ScreenPtr quick_ride(App& app, const Bike& bike, int paint) {
    return std::make_unique<Setup>(app,Ride{},false,&bike,paint);
}
ScreenPtr setup(App& app, Ride offer, bool custom) {
    return std::make_unique<Setup>(app,std::move(offer),custom);
}
} // namespace tt::game
namespace gt4r {
std::unique_ptr<Screen> make_quick_race_screen(App& app) { return tt::game::setup(app,{}); }
std::unique_ptr<Screen> make_event_creator_screen(App& app) { return tt::game::setup(app,{},true); }
} // namespace gt4r
