#include "game/results.h"
#include "game/screens.h"
#include "gt4r/formats/model/mdls.h"
#include "gt4r/audio/app_sound.h"
#include "gt4r/app/game_area.h"
#include "base/log.h"
#include <algorithm>
#include <cctype>
#include <charconv>

namespace tt::game {
namespace page=gt4r::race;
using std::string;
Results::Results(App& app,RaceHud& display,const tt::race::Session& race,const Ride& ride,
                 const std::vector<const Bike*>& bikes)
    :host(app),hud(display) {
    const auto& me=race.entries.front();
    school=ride.mode==Mode::License;
    challenge=ride.mode==Mode::Challenge;
    championship=ride.championship && ride.series_points.size()==bikes.size();
    if(school || challenge) {
        test=tt::race::TestBoard::open(challenge,race.entries.size(),me.test_code,race.judge_time(),
                                      race.rules.targets[2],hud.word(ride.mode_name()),ride.submode());
        if(!test.movie)return;
        goals.license=true;
        for(int i=0;i<3;++i)goals.targets[i]=race.rules.targets[i];
    } else {
        // ResultChampionship::vf2 calls ResultArcade::vf2. Unfinished
        // opponents remain on the same live board in both modes.
        before=ride.series_points;
        points_by_place=ride.points_by_place;
        first_round=championship && std::all_of(before.begin(),before.end(),[](int v){return v==0;});
        board.begin(bikes.size(),0,{hud.word("WordOfLap"),hud.word("WordOfLaps"),hud.word("Running")},
                    ride.event_minutes>0);
        follow(race,bikes);
        if(bikes.size()>kResultRows) {
            table=true;
            for(const auto& track:library(app)->tracks)if(track.label==ride.track)course=track.name;
            return;
        }
    }
    const string path=school||challenge?"menu/"+menu_language(*app.db())+"/result_license.strb":"menu/common/result.strb";
    movie=std::make_shared<const Movie>(Movie::parse(required(*host.vfs(),path)));
    player=std::make_unique<Player>(movie,[this](const string& op,const std::vector<V>& args){return call(op,args);});
    if(school||challenge)player->navigate(true,true);
    else player->smooth(true);
}

void Results::follow(const tt::race::Session& race,const std::vector<const Bike*>& bikes) {
    if(settled())return;
    tt::race::update_results(board,race);
    rows.resize(board.rows().size());
    for(size_t i=0;i<rows.size();++i) {
        if(!board.take_changed(i))continue;
        const auto& r=board.rows()[i];
        const int total=championship?before.at(r.car)+tour::Championship::points_for(int(i)+1,points_by_place):0;
        rows[i]={r.car,int(i)+1,total,true,bikes.at(r.car)->short_name,r.time};
    }
}
string Results::points(int n,bool add)const {
    string s=hud.word("ChampionShipPointFormat");
    if(s.find("%d")==string::npos)s="%c%d pt";
    if(auto p=s.find("%c");p!=string::npos)s[p]=add?'+':' ',s.erase(p+1,1);
    s.replace(s.find("%d"),2,std::to_string(n));
    return s;
}

// 37F790 and 37F860 change the bike ID (+374) alongside the name.
// 37DF24 uses that ID again when drawing the external icon.
Results::Row& Results::displayed(size_t i) {
    if(phase==2)i=previous_order.at(i);
    if(phase==3)i=total_order.at(i);
    return rows.at(i);
}

Results::V Results::call(string op,const std::vector<V>& args) {
    for(auto& c:op)c=char(std::toupper(static_cast<unsigned char>(c)));
    if(op=="PLAY_SOUND") {
        if(auto* system=host.sound();system && !args.empty())system->menu().play(args.front().to_string());
    }
    if(op=="NAVIGATEALL" && player)player->navigate(true,true);
    if(op=="EXIT_MENU" || op=="CB_RACEEXIT")
        action=!args.empty() && args.front().to_string()=="retry"?"retry":"exit";
    if(op=="PRIZELEVEL")return V::number(test.grade);
    if(op=="GETTIME")return V::string(test.time);
    if(op=="GETTIMEDIF")return V::string(test.difference);
    if(op=="GETTITLE")return V::string(test.title);
    if(op=="GETLECTURE")return V::string({});
    if(op=="ISCHAMPIONSHIP")return V::boolean(championship);
    if(op=="ISSTAGE1")return V::boolean(first_round);
    if(championship) {
        if(op=="TOPOINTDISP") {
            phase=1;
            for(auto& row:rows)row.changed=true;
        }
        if(op=="TOPOINTADDPHASE" || op=="TOPOINTRANKINGPHASE") {
            phase=op=="TOPOINTADDPHASE"?2:3;
            std::vector<int> old,now;
            for(auto& row:rows) {
                old.push_back(before.at(row.bike));
                now.push_back(row.points);
                row.changed=true;
            }
            previous_order=tt::race::point_order(old);
            total_order=tt::race::point_order(now);
        }
        if(trace_ui() && (op=="TOPOINTDISP" || op=="TOPOINTADDPHASE" || op=="TOPOINTRANKINGPHASE")) {
            for(size_t i=0;i<rows.size();++i) {
                const auto& row=displayed(i);
                LOG_INFO("TT series points phase=%d row=%d slot=%d before=%d add=%d total=%d",phase,int(i),
                         row.bike,before.at(row.bike),tour::Championship::points_for(row.place,points_by_place),row.points);
            }
        }
        if(op=="GETPOINT") {
            const int i=args.empty()?-1:tt::race::point_row(args[0].to_string());
            if(i<0 || size_t(i)>=rows.size())return V::string({});
            // 37F72C reads the separate +398 field. The ranking transition
            // rewrites only +378 (CB_GETTIME), leaving +398 in add order.
            if(!phase)return V::string({});
            return V::string(phase>=2?points(rows[previous_order[i]].points,false):
                points(tour::Championship::points_for(i+1,points_by_place),true));
        }
    }
    const int i=args.empty()?-1:int(args.front().to_number());
    Row* row=i>=0 && size_t(i)<rows.size()?&displayed(i):nullptr;
    if(op=="CB_ISVISIBLE")return V::boolean(row);
    if(op=="CB_STABLE")return V::boolean(row && std::exchange(row->changed,false));
    if(op=="CB_PLAYERRANK") {
        for(size_t k=0;k<rows.size();++k)if(displayed(k).bike==0)return V::number(k);
        return V::number(0);
    }
    if(op=="CB_GETNAME")return V::string(row?row->name:string{});
    if(op=="CB_GETTIME") {
        if(!row)return V::string({});
        if(phase==3)return V::string(points(row->points,false));
        if(phase==2)return V::string(std::to_string(before.at(row->bike))+" +"+
            points(tour::Championship::points_for(row->place,points_by_place),false));
        return V::string(row->time);
    }
    if(op=="CB_ENABLEEXIT")return V::number(1);
    return V::number(0);
}

std::string Results::step(double dt) {
    if(table) {
        const auto& m=host.menu();
        if(m.pressed(PadButton::Cross) || m.pressed(PadButton::Triangle) || m.pressed(PadButton::Start))return "exit";
        for(const auto& a:host.pointer())
            if(a.kind==gt3r::MenuAction::Kind::Click && next.contains(a.x,a.y))return "exit";
        return {};
    }
    if(!player)return {};
    const auto& m=host.menu();
    if(m.vertical())player->key(m.vertical()<0?0x26:0x28);
    if(m.horizontal())player->key(m.horizontal()<0?0x25:0x27);
    if(m.pressed(PadButton::Cross))player->key(0x20);
    if(m.pressed(PadButton::Triangle))player->key(0x1b);
    RaceHud::point_movie(host,*player);
    player->advance(float(dt));
    if(trophy)for(float t=float(std::min(dt,.1));t>0;t-=1.f/120)movement.step(std::min(t,1.f/120));
    return action;
}

void Results::load_trophy() {
    const int kind=page::LicenseTrophy::kind_for(test.grade);
    auto data=required(*host.vfs(),challenge?"race/trophy_ttc.mdl":"race/trophy_tt.mdl");
    gt3r::gtm1::Options o;
    o.program_alpha_test=true;
    o.static_env_maps=true;
    o.gs_mip_levels=true;
    o.paint=page::LicenseTrophy::material_for(kind,int(mdls::read_header(data).variations));
    trophy=std::make_unique<render::GpuModel>(*host.gpu(),mdls::build_model(data,o,mdls::Scene{},"trophy"));
    movement.start(kind);
}

SDL_FRect Results::test_view(Ui& ui)const {
    const SDL_FRect full{0,0,ui.width(),ui.height()};
    if(!player || test.grade<3)return full;
    // The failure movie animates its live "screen" from full size to
    // the left of the verdict. Use this frame's track, including its box.
    gt4r::game_area::set_width(ui.width());
    const auto page=RaceHud::canvas();
    for(const auto& d:player->draw_list()) {
        if(!d.box || (d.external!="screen" && d.external!="_EXT"))continue;
        const float sx=page.w/640.f,sy=page.h/480.f;
        const auto& box=*d.box;
        const float w=sx*d.m[0]*(box.x1-box.x0),h=sy*d.m[3]*(box.y1-box.y0);
        if(w<=0 || h<=0)continue;
        ui.fill(0,0,full.w,full.h,{0,0,0,255});
        return {page.x+sx*(d.m[4]+d.m[0]*box.x0),page.y+sy*(d.m[5]+d.m[3]*box.y0),w,h};
    }
    return full;
}

void Results::models(Ui& ui,std::span<const RaceHud::MovieExternal> ext,
                     const std::vector<std::unique_ptr<BikeVisual>>& bikes,render::DrawOptions options) {
    using namespace render;
    if(!host.gpu())return;
    auto view=[&](size_t slot)->View3D& {
        auto& target=views.at(slot);
        if(!target)target=std::make_unique<View3D>(*host.gpu());
        return *target;
    };
    options.fog=options.frustum_cull=false;
    for(float& c:options.clear)c=0;
    const auto page=RaceHud::canvas();
    const float k=page.h/480.f;
    for(const auto& box:ext) {
        if(box.opacity<=0)continue;
        options.composite_alpha=std::clamp(box.opacity,0.f,1.f);
        if(box.name=="TropyPanel" && is_test() && test.grade<3) {
            if(!trophy)load_trophy();
            ItemLights light{};
            light.count=1;
            for(int j=0;j<3;++j)light.ambient[j]=.3f,light.diffuse[0][j]=light.specular[0][j]=.5f;
            light.dir[0][1]=1;
            Items item{{trophy.get(),movement.matrix(),0}};
            item[0].lights=&light;
            item[0].sphere_map=true;
            options.composite_alpha*=std::clamp(movement.fade.value,0.f,1.f);
            view(0).draw(ui.renderer(),page,Mat4::identity(),gt4r::race::LicenseTrophy::projection(),{},item,options);
            continue;
        }
        if(!box.name.starts_with("_EXT_CARICON"))continue;
        int i=0;
        std::from_chars(box.name.data()+12,box.name.data()+box.name.size(),i);
        if(i<1 || size_t(i)>rows.size())continue;
        const auto slot=displayed(i-1).bike;
        const auto& visual=*bikes.at(slot);
        const auto parts=visual.model.transforms();
        Items item;
        for(int part=0;part<BikeDetail::Count;++part)if(part!=Motorcycle::Brake && visual.pieces[part])
            item.push_back({visual.pieces[part].get(),parts[BikeDetail::parent(part)],0});
        const float h=std::clamp(box.h,26.f,36.f);
        const SDL_FRect rect{page.x+k*(box.x-h),page.y+k*(box.y-.5f*h),2*k*h,k*h};
        const Vec3 eye{5,.66f,-.25f};
        view(slot).draw(ui.renderer(),rect,look_at(eye,{0,0,0},{0,1,0}),perspective(.285f,2,.1f,36),eye,item,options);
    }
}

void Results::draw(Ui& ui,const std::vector<std::unique_ptr<BikeVisual>>& bikes,render::DrawOptions options) {
    if(table) {
        std::vector<Standing> list;
        for(const auto& row:rows)list.push_back({row.place,row.name,row.time,row.bike==0});
        next=draw_standings(ui,"Race results",course,list,{},ui.touch()?"Continue":"{Cross} Continue");
        return;
    }
    gt4r::game_area::set_width(ui.width());
    if(!player)return;
    if(school && test.grade<3)hud.draw_license_targets(ui,goals);
    hud.draw_movie(*movie,*player,nullptr,[&](std::span<const RaceHud::MovieExternal> ext){models(ui,ext,bikes,options);});
}
} // namespace tt::game
