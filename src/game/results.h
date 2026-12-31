#pragma once
#include "game/race_ui.h"
#include "game/visual.h"
#include "game/standings.h"
#include "tt/race_result.h"
#include "gt4r/race/license_trophy.h"
#include "gt4r/race/race_flow.h"

namespace tt::game {
class Results {
    using Player=gt4r::race::StrobePlayer;
    using Movie=gt4r::race::StrobeMovie;
    using V=Player::Value;
    struct Row {
        int bike;
        int place,points;
        bool changed=true;
        std::string name,time;
    };
    std::vector<Row> rows;
    std::vector<int> before,points_by_place;
    std::vector<size_t> previous_order,total_order;
    gt4r::race::ResultBoard board;
    std::shared_ptr<const Movie> movie;
    std::unique_ptr<Player> player;
    std::string action;
    tt::race::TestBoard test;
    bool school=false,challenge=false,championship=false,first_round=false;
    bool table=false; // more riders than the disc's page has rows for
    std::string course;
    gt3r::UiRect next;
    int phase=0;
    HudState goals;
    // SDL queues the composites until the frame is presented. Each bike
    // needs its own target until then. A trophy uses the first one alone.
    std::array<std::unique_ptr<render::View3D>,tt::race::kMaxField> views;
    std::unique_ptr<render::GpuModel> trophy;
    gt4r::race::LicenseTrophy movement;
    App& host;
    RaceHud& hud;
    V call(std::string op,const std::vector<V>& args);
    std::string points(int n,bool add)const;
    Row& displayed(size_t index);
    void load_trophy();
    void models(Ui&,std::span<const RaceHud::MovieExternal>,const std::vector<std::unique_ptr<BikeVisual>>&,render::DrawOptions);
public:
    Results(App&,RaceHud&,const tt::race::Session&,const Ride&,const std::vector<const Bike*>&);
    bool is_test()const{return school || challenge;}
    bool has_movie()const{return bool(player);} // of a test
    SDL_FRect test_view(Ui&)const;
    bool orbit()const{return test.orbit;}
    int grade()const{return test.grade;}
    bool test_exit(gt3r::u32 edges){return challenge && test.step(edges);}
    void follow(const tt::race::Session&,const std::vector<const Bike*>&);
    bool settled()const {return board.all_fixed() || phase>=2;}
    std::string step(double dt);
    void draw(Ui&,const std::vector<std::unique_ptr<BikeVisual>>&,render::DrawOptions);
};
} // namespace tt::game
