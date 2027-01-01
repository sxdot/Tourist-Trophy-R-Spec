#pragma once
#include "game/screens.h"
#include "tt/menu_api.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/app/menu_cursor.h"
#include "gt4r/app/menu_slides.h"
#include <set>
#include "gt4r/app/menu_movies.h"
#include "gt4r/app/menu_models.h"
#include "gt4r/app/photo_faces.h"
#include "gt4r/app/menu_pointer.h"

namespace tt::game {
// A GT4R menu VM, project renderer, movie faces and pointer. The scripts
// live in projects-tt. A page that opens a native activity stays alive
// underneath it so its own actors and scroll position are preserved.
class ProjectScreen:public gt4r::Screen {
    struct Pictures;
    std::unique_ptr<Pictures> pictures;
    double clock=0;
    bool finish_project();
    std::vector<menu::DrawnBox> boxes;
    menu::PointerDrag drag;
    float x=0,scale=.75f;
    MenuCursor cursor;
    MenuSlides slides;
    std::set<std::string> reported;
    MenuMovies movies;
    MenuModels models;
    PhotoFaces images;
    std::string problem,last_focus,last_target;
    menu::Runtime& configure(App&);
    void tick();
protected:
    using Widget=menu::LiveWidget;
    using Value=script::Value;
    App& host;
    PageDrawer drawer;
    Library db;
    menu::Runtime runtime;
    tour::Menu data;
    explicit ProjectScreen(App&);
    bool page_accepts_input() const;
    bool presence(App&, gt4r::net::PresenceText&) override;
    void start(const std::string& project);
    void save_failed(std::function<void()> keep);
    void push(ScreenPtr screen);
    static void activate(Widget& w,std::function<void()> fn);
    static std::shared_ptr<Widget> child(Widget& root,const std::string& path);
    virtual void changed(){}
    virtual bool exit(const std::string& project);
    virtual bool between_projects() {return false;}
    virtual bool key(menu::Key k){return false;}
    virtual void paint(const Widget& w,menu::Project* project,const std::string& page,
                       const menu::Rect& at,const SDL_FRect& dst,float opacity);
    Ui* ui=nullptr;
public:
    ~ProjectScreen()override;
    bool follows_aspect()const override{return true;}
    // The menu pad, unless the player hides it under Settings > Touch > Controls in menus.
    gt3r::TouchLayout touch_layout()const override;
    bool menu_input_any_device()const override{return true;}
    void on_event(App&,const SDL_Event&)override;
    void update(App&,double dt)override;
    void render(App&,Ui&)override;
};
} // namespace tt::game
