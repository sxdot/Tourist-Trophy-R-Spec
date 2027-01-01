#include "game/project.h"
#include "game/activity.h"
#include "game/tt_achievements.h"
#include "game/display.h"
#include "game/ride_controls.h"
#include "gt4r/app/options_tiles.h"
#include "gt4r/app/page.h"
#include "game/option_pages.h"
#include "gt4r/app/menu_painter.h"
#include "gt4r/app/menu_loading.h"
#include "gt4r/app/text_field.h"
#include "gt4r/menu/keyboard_typing.h"
#include "gt4r/menu/runtime_internal.h"
#include "gt4r/menu/native.h"
#include "gt4r/menu/game_settings.h"
#include "gt4r/menu/photo_natives.h"
#include "gt4r/menu/race_natives.h"
#include "gt4r/audio/app_sound.h"
#include "base/log.h"
#include "tt/mod_course.h"
#include <cstdlib>

namespace tt::game {
bool trace_ui() {
    static const bool on=std::getenv("TTR_TRACE_UI")!=nullptr;
    return on;
}
namespace {
#include "menu_sound.inc"
std::string project_path(std::string name) {
    if(name.starts_with("projects/"))name.insert(8,"-tt");
    if(name=="font/system.fnt")return "font/TTsystem.fnt";
    if(name=="font/menu.fnt")return "font/TTmenu.fnt";
    return name;
}
menu::Runtime::Config config(App& app,const std::string& language) {
    menu::Runtime::Config c;
    const auto& info=app.disc()->info();
    c.product=info.key;
    c.region=info.region;
    c.data_dir=profile_dir(app);
    c.language=language;
    c.list=[vfs=app.vfs()](const std::string& folder){return vfs->list_dir(project_path(folder));};
    return c;
}
}

// Use GT4R's page history and its loader, independently for each live
// menu VM. Returning from a race or the lab restores the parent VM.
struct ProjectScreen::Pictures {
    App* app_;
    menu::Runtime* runtime_;
    u64 darkened_frame_=0;
    SDL_Texture *page_picture_=nullptr,*held_=nullptr,*trail_=nullptr;
    MenuLoading loading;
    gt4r::PageQuestion save_retry;
    bool waiting=false,capture=false;
    OptionsTiles tiles;

    // The tiles handle normal navigation. Protect direct script entry
    // into the old tables as GT4R's MenuViewer does as well.
    using LiveWidget=menu::LiveWidget;
    using Way=menu::AppButton;
    gt3r::UiRect menu_button_{};
    Way way() const {return OptionPage(*runtime_).way;}
    bool table_hidden() const {return OptionPage(*runtime_).hidden();}
#include "menu_option_button.inc"
#include "menu_typing.inc"
    void tidy() {
        if(table_hidden())hide_key_table();
        tiles.tidy(*runtime_);
    }
    void open_setting(bool screen) {
        auto& r=*runtime_;
        if(screen) {
            if(trace_ui())LOG_INFO("TT Options -> Display Settings");
            app_->push(make_game_settings_screen(*app_,pad_options(*app_,&r.game())));
            return;
        }
        const int player=OptionPage::player(r);
        auto section=ControlsSection::Top;
        if(auto* page=r.current_page()) {
            if(page->name=="ControllerRoot")section=ControlsSection::Rumble;
            if(page->name=="SteeringRoot")section=ControlsSection::Steering;
        }
        if(trace_ui())LOG_INFO("TT Options -> Controller Settings player=%d",player+1);
        app_->push(make_controls_screen(*app_,player,true,section,pad_options(*app_,&r.game())));
    }

    Pictures(App& app,menu::Runtime& run):app_(&app),runtime_(&run),loading(app) {}
    ~Pictures() {
        typing_stop();
        for(auto* image:{page_picture_,held_,trail_})if(image)SDL_DestroyTexture(image);
    }
#include "menu_transitions.inc"
};

ProjectScreen::ProjectScreen(App& app):
    slides(app),movies(app.renderer(),*app.vfs(),app.audio().output_device_id(),app.audio().music_volume()),
    models(app),images(app),host(app),drawer(app),
    db(library(app)),
    runtime([vfs=app.vfs()](const std::string& path){return vfs->read(project_path(path));},config(app,db->events.language)),
    data(configure(app),db->events) {}

// Boot each project's VM before installing TT's rider and closet classes.
// The photo save project runs TT's boot script too, in its own VM.
menu::Runtime& ProjectScreen::configure(App& app) {
    pictures=std::make_unique<Pictures>(app,runtime);
    movies.set_root(db->events.release.movies());
    images.picture=[this]{return runtime.photo_picture.get();};
    // MenuSlides checks the disc's demo flag before asking for the
    // active album. Empty lists fall back to TT's demonstration reel.
    slides.card_list=[this] {
        auto folders=menu::slide_folders(runtime);
        if(trace_ui())LOG_INFO("TT album photos=%zu",folders.size());
        return folders;
    };
    slides.card_photo=[this](const std::string& folder) {
        auto jpeg=menu::slide_photo(runtime,folder);
        if(trace_ui())LOG_INFO("TT album load=%d",int(jpeg && !jpeg->empty()));
        return jpeg;
    };
    auto photos=app.vfs()->list_dir("photoTT");
    slides.set_count(int(std::count_if(photos.begin(),photos.end(),[](const auto& path){
        return path.ends_with(".jpg") || path.ends_with(".JPG");
    })));
    movies.on_event=[this](Widget& face,const std::string& function){
        auto e=std::make_shared<menu::Object>("MScriptEvent");
        e->set("module",menu::widget_value(face.self()));
        e->set("function",Value::string(function));
        runtime.push_event(menu::object_value(e));
    };
    movies.expand_alpha=[this]{return runtime.movie_expand_alpha;};
    movies.other_still=[&app,photo=std::make_shared<std::optional<gt3r::Tex1::Image>>()](const std::string& name) {
        *photo=tt::mods::course_photo(*app.db(),[&app](const std::string& path){return app.vfs()->read(path);},name);
        return *photo?&**photo:nullptr;
    };
    drawer.draw_live=[this](const Widget& w,menu::Project* project,const std::string& page,
                           const menu::Rect& at,const SDL_FRect& dst,float opacity){paint(w,project,page,at,dst,opacity);};
    runtime.stream_playing=[this]{return host.sound() && host.sound()->menu().is_playing_stream();};
    runtime.on_sound=[this](const menu::SoundCall& call){
        if(trace_ui() && call.method=="startStreamEx" && call.args.size()>=5)
            LOG_INFO("TT menu stream=%s volume=%.6f",call.args[1].to_string().c_str(),call.args[4].as_float());
        auto* s=host.sound();
        if(!s)return;
        if(call.object=="sound" && call.method=="loadShutter")
            s->library_ptr()->set_shutter(call.args.empty()?std::string{}:call.args[0].to_string());
        else play_sound_call(s->menu(),call);
    };
    runtime.on_options=[this](const menu::GameSettings& settings){
        if(auto* sound=host.sound()){
            sound->set_mono(settings.sound_type=="MONOPHONIC");
            sound->menu().set_music_option(settings.menu.music);
            sound->menu().set_effect_option(settings.menu.effects);
        }
    };
    runtime.boot();
    if(trace_ui())LOG_INFO("TT disc %s v%s %s region=%s language=%s bikes=%zu tracks=%zu challenges=%zu series=%zu",
        runtime.config().product.c_str(),app.disc()->info().version.c_str(),app.disc()->info().video.c_str(),
        runtime.region().c_str(),runtime.language().c_str(),db->bikes.size(),db->tracks.size(),
        db->events.challenges.size(),db->events.series.size());
    // The host handles aspect ratio. TT's menu pages always have a
    // 640 by 480 canvas, even while riding in widescreen.
    runtime.game().options["wide_mode"]=gt3r::s32(0);
    if(runtime.vm().lookup("MenuForceCategory").as_string()!="arcade")
        LOG_WARN("Tourist Trophy menu configuration not loaded");
    return runtime;
}
gt3r::TouchLayout ProjectScreen::touch_layout() const {
    return host.config().get("touch","menus").value_or("on")=="off"?gt3r::TouchLayout::None:gt3r::TouchLayout::Menu;
}

ProjectScreen::~ProjectScreen() {
    if(auto* sound=host.sound())sound->stop();
}

struct Measure {
    decltype(menu::text_measure().measure) previous;
    explicit Measure(PageDrawer& drawer):previous(std::move(menu::text_measure().measure)) {
        menu::text_measure().measure=[&drawer](const menu::LiveWidget& w,float& x,float& y){drawer.measure(w,x,y);};
    }
    ~Measure(){menu::text_measure().measure=std::move(previous);}
};

void ProjectScreen::start(const std::string& name) {
    Measure on(drawer);
    pictures->typing_stop();
    boxes.clear();
    if(trace_ui())LOG_INFO("TT project %s quick=%d",name.c_str(),int(runtime.game().during_quick_menu));
    runtime.start_project(name);
}
void ProjectScreen::push(ScreenPtr next) {
    pictures->typing_stop();
    movies.stop_all();
    host.push(std::move(next));
}
void ProjectScreen::activate(Widget& w,std::function<void()> fn) {
    auto action=script::Vm::native(w.path()+"::onActivate",
        [fn=std::move(fn)](script::Vm&,const Value&,script::Args){fn();return Value{};});
    w.members["onActivate"]=std::make_shared<script::Variable>(std::move(action));
}
std::shared_ptr<ProjectScreen::Widget> ProjectScreen::child(Widget& root,const std::string& path) {
    auto c=root.self();
    for(auto& part:gt3r::split(path,'/')) {
        c=c->child(std::string(part));
        if(!c)break;
    }
    return c;
}
bool ProjectScreen::exit(const std::string&) {host.pop();return true;}
void ProjectScreen::save_failed(std::function<void()> keep) {
    pictures->save_retry.ask("Could not save rider data",
        {"Check disk space and write access.","Progress kept in memory is lost","if you quit before saving."},
        "Keep in memory","Retry save",std::move(keep));
}
bool ProjectScreen::finish_project() {
    auto& p=*pictures;
    auto& loading=p.loading;
    auto& g=runtime.game();
    if(!p.waiting && between_projects()) {
        p.capture=g.loading_mode=="capture";
        const auto& next=g.next_sequence;
        // Free Run starts a quick menu without a Veil or a capture.
        // TT uses the ordinary logo here. Split Battle starts directly.
        const bool page=next.empty() || next=="menu" || next=="load_replay" || next=="photo_labo" ||
                        !menu::quick_project(next).empty();
        if(p.capture || (page && g.loading_mode!="off")) {
            if(loading.active())return true;
            loading.set_quick(host.video().quick_loading);
            if(p.capture)loading.begin_capture();
            else loading.begin(unsigned(runtime.frame()/7));
            p.waiting=true;
            if(trace_ui())LOG_INFO("TT loading %s %s",p.capture?"capture":"black",host.video().quick_loading?"quick":"original");
        }
    }
    if(p.waiting) {
        if(!loading.covered())return true;
        p.waiting=false;
        if(p.capture) {
            host.fade_out_picture(loading.take_picture(),gt4r::loading::kFadeOut);
            loading.stop();
        } else loading.end();
        g.loading_mode="default";
    }
    return exit(runtime.wanted_project());
}
void ProjectScreen::tick() {
    runtime.set_pad(pictures->loading.active() || pictures->table_hidden()?menu::Runtime::Pad{}:menu_runtime_pad(host.menu_pad()));
    runtime.update();
    if(auto* m=host.achievements.memory()) {
        tt_menu(*m,db->events,runtime.game(),runtime.project()?runtime.project()->name():"");
        host.achievements.frame();
    }
    if(runtime.language()!=db->events.language)library(host,runtime.language());
    pictures->tidy();
    for(auto& line:runtime.log())
        if(line.starts_with("script error") && reported.insert(line).second)LOG_WARN("TT: %s",line.c_str());
    cursor.step(runtime);
    if(trace_ui() && runtime.project()) {
        const auto* focus=runtime.cursor_widget();
        std::string path=runtime.project()->name()+" "+(focus?focus->path():"-");
        if(path!=last_focus) {
            LOG_INFO("TT focus %s",path.c_str());
            last_focus=std::move(path);
        }
        const auto* target=runtime.cursor_target();
        const auto aim=target && target!=focus?target->path():std::string{};
        if(aim!=last_target) {
            if(!aim.empty())LOG_INFO("TT cursor target %s",aim.c_str());
            last_target=aim;
        }
    }
    changed();
}
bool ProjectScreen::presence(App&, gt4r::net::PresenceText& t) {
    const auto& pages = runtime.open_pages();
    t = menu_activity(runtime.project() ? runtime.project()->name() : "", pages.empty() ? "" : pages.back()->name);
    return true;
}

bool ProjectScreen::page_accepts_input() const {
    return problem.empty() && !pictures->save_retry.open() && !pictures->loading.active() && !runtime.finished();
}

void ProjectScreen::on_event(App& app,const SDL_Event& e) {
    pictures->on_event(app,e);
}

void ProjectScreen::update(App&,double dt) {
    Measure on(drawer);
    try {
        auto& m=host.menu();
        if(pictures->save_retry.open()) {
            // A closed question resumes the pending transition. Require
            // a choice before either retrying I/O or deferring the save.
            if(!m.pressed(PadButton::Triangle) && !m.pressed(PadButton::Circle))
                pictures->save_retry.update(host);
            return;
        }
        if(!problem.empty()) {
            if(m.pressed(PadButton::Triangle))host.pop();
            else if(m.pressed(PadButton::Cross))problem.clear();
            return;
        }
        auto& loading=pictures->loading;
        if(!loading.active() && !runtime.finished()) {
            auto& p=*pictures;
            p.tidy();
            const OptionPage page(runtime);
            const bool blocked=page.hidden();
            if(blocked) {
                bool open=m.pressed(PadButton::Cross) || m.pressed(PadButton::Circle) || m.pressed(PadButton::Select);
                for(auto& a:host.pointer())
                    if(a.kind==gt3r::PointerInput::Action::Kind::Click && p.menu_button_.contains(a.x,a.y))open=true;
                if(open)return p.open_setting(page.way==menu::AppButton::Display);
            }
            // A typing key can also be bound to a pad button or stick.
            // Let the page's own keyboard handle it just once.
            p.typing_frame(host);
            const bool typing=p.typing_on_ && (!p.typing_held_.empty() || p.typing_.pending());
            send_menu_directions(runtime,m,!blocked && !typing);
            for(auto [button,k]:menu_button_keys())
                if(!typing && m.pressed(button) && page.allows(k) && !key(k))runtime.key(k);
            if(p.typing_on_)p.typing_.step(runtime);
            if(!blocked)menu_pointer_actions(host.pointer(),runtime,boxes,drag,x,scale,nullptr,page_top*scale);
            p.tiles.take_accept(runtime);
            const auto tile=p.tiles.take_wanted();
            if(tile!=OptionsTiles::Tile::None)return p.open_setting(tile==OptionsTiles::Tile::Screen);
        }
        clock+=dt*60;
        for(int i=0;clock>=1 && i<10;++i) {
            clock-=1;
            loading.step(1.f/60);
            if(!runtime.finished())tick();
            if(runtime.finished() && finish_project())return;
        }
        if(clock>1)clock=0;
    } catch(const std::exception& e) {
        problem=e.what();
        LOG_WARN("TT menu: %s",e.what());
    }
}

void ProjectScreen::paint(const Widget& w,menu::Project* project,const std::string& page,
                           const menu::Rect& at,const SDL_FRect& dst,float opacity) {
    if(w.is("MovieFace"))movies.draw(w,dst,opacity);
    else if(w.is("SlideShowFace"))slides.draw(w,at,dst,opacity);
    else if(w.is("PhotoRenderFace"))images.draw(at,dst,opacity);
    else if(w.is("ModelFace"))models.draw(w,project,page,at,dst,opacity);
}
void ProjectScreen::render(App&,Ui& target) {
    ui=&target;
    Measure on(drawer);
    scale=target.height()/480.f;
    x=.5f*(target.width()-640*scale);
    const auto transition=menu::transition_picture(runtime.vm().attribute(runtime.context(),"transition"));
    menu::Affine grown;
    grown.a=grown.d=transition.page_scale;
    grown.e=320*(1-transition.page_scale);
    grown.f=240*(1-transition.page_scale);
    drawer.menu_frame=runtime.frame();
    drawer.tip_hold=(runtime.pad().buttons&menu::Runtime::Pad::kL3)!=0;
    const auto& options=runtime.game();
    slides.set_options(options.option_int("album_slide_play_time",8),options.option_int("album_slide_transition_time",4),
                       options.option_int("album_slide_effect",1)!=0);
    slides.begin_frame(runtime.frame());
    movies.begin_frame();
    models.set_page_scale(transition.page_scale);
    models.begin_frame();
    auto& effects=*pictures;
    auto& loading=effects.loading;
    const bool hold=!loading.active() && runtime.game().loading_mode=="capture" &&
        !runtime.finished() && !runtime.open_pages().empty();
    auto* renderer=target.renderer();
    SDL_FRect shown{};
    const float pixels=SDL_GetRenderLogicalPresentationRect(renderer,&shown) && shown.w>0?
        shown.w/target.width():1.f;
    const int tw=std::max(1,int(640*scale*pixels+.5f)),th=std::max(1,int(480*scale*pixels+.5f));
    auto*& page=effects.page_picture_;
    auto*& trail=effects.trail_;
    const bool own=(hold || transition.trail || transition.blocks) && effects.page_target(page,tw,th);
    SDL_Texture* before=SDL_GetRenderTarget(renderer);
    const float px=own?0:x,ps=own?tw/640.f:scale;
    if(own) {
        SDL_SetRenderTarget(renderer,page);
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(renderer,0,0,0,255);
        SDL_RenderClear(renderer);
    }
    const bool frozen=own && transition.frozen && trail;
    boxes.clear();
    drawer.boxes=&boxes;
    if(!frozen)for(const auto& p:runtime.open_pages())
        if(auto* files=runtime.project_of(*p))drawer.draw(*files,*p,px,page_top*ps,ps,0,grown,transition.page_opacity);
    drawer.boxes=nullptr;
    models.end_frame();
    movies.end_frame();
    slides.end_frame();
    if(own) {
        effects.draw_trail(transition,ps,frozen);
        if(transition.trail && !pictures->table_hidden())cursor.draw(runtime,drawer,0,ps,page_top*ps);
        SDL_SetRenderTarget(renderer,before);
        const SDL_FRect dst{x,0,640*scale,480*scale};
        SDL_SetTextureBlendMode(page,SDL_BLENDMODE_NONE);
        SDL_SetTextureAlphaMod(page,255);
        SDL_RenderTexture(renderer,page,nullptr,&dst);
        if(hold)loading.keep(page);
    }
    pictures->menu_button_={};
    if(pictures->table_hidden()) {
        if(!loading.active())pictures->draw_key_button(target,x,scale);
    } else if(!own || !transition.trail)cursor.draw(runtime,drawer,x,scale,page_top*scale);
    effects.draw_blocks(transition,x,scale);
    if(own && transition.trail)std::swap(page,trail);
    else if(trail)SDL_DestroyTexture(std::exchange(trail,nullptr));
    if(!own && page)SDL_DestroyTexture(std::exchange(page,nullptr));
    if(float fade=runtime.fade_cover();fade>0)
        ui->fill(x,0,640*scale,480*scale,{0,0,0,u8(255*std::clamp(fade,0.f,1.f))});
    loading.draw(x,scale);
    if(effects.save_retry.open())effects.save_retry.render(target);
    if(!problem.empty()) {
        ui->fill(0,target.height()-26,target.width(),26,{36,8,8,240});
        ui->text_center(target.height()-18,Ui::elide(problem,target.width()-22),colors::kBad);
    }
    ui=nullptr;
}
} // namespace tt::game
