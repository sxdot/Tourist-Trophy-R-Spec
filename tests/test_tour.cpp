// Disc data and career rules. Uses synthetic finish orders so failures
// here are independent of driving skill, graphics and the physics loop.
#include "tt/assets.h"
#include "release_counts.h"
#include "supersport.h"
#include "tt/progress.h"
#include "tt/mod_bike.h"
#include "tt/mod_dash.h"
#include "tt/gt4_disc.h"
#include "gt4r/net/course_package.h"
#include "tt/rider_edit.h"
#include "tt/rider_card.h"
#include "tt/storage.h"
#include "formats/ps2/memcard.h"
#include <filesystem>
#include "tt/race_grid.h"
#include "base/file.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <numeric>

namespace {
using namespace tt::tour;
using std::string;
using gt3r::FormatError;
void check(bool b,const string& why){if(!b)throw FormatError(why);}
template<class F> void rejects(F test) {
    try {test();}catch(const FormatError&){return;}
    throw FormatError("Expected failure");
}
// The [dash] section of a mod bike: what it takes, what it refuses, what it shows.
void mod_dash() {
    using tt::mods::Dash;
    using Text=tt::mods::DashText;
    auto read=[](const Text& text,std::optional<float> top=std::nullopt) {
        string why;
        auto d=tt::mods::read_dash(text,top,&why);
        check(d.has_value(),why);
        return *d;
    };
    auto refuses=[](const Text& text,const string& part) {
        string why;
        check(!tt::mods::read_dash(text,std::nullopt,&why) && why.starts_with("[dash] ") && why.find(part)!=string::npos,
              "Dash error about "+part+": "+why);
    };
    auto near=[](float a,float b) {return std::abs(a-b)<.01f;};
    const Text needle{{"tach_pivot","0.05 0.98 0.52"},{"tach_axis","0 0.42 -0.91"},{"tach_sweep_deg","-240"}};
    auto with=[](Text t,const Text& more) {
        for(const auto& [k,v]:more)t[k]=v;
        return t;
    };
    auto d=read(needle,12000.f);
    check(!d.tach.bars && d.speed.points.empty() && !d.lit() && d.objects()==std::vector<string>{"tach_needle"},"Dash needle");
    check(near(d.tach_degrees({.rpm=6000}),-120) && near(d.tach_degrees({.rpm=13000}),-240),"Dash sweep");
    d=read(with(needle,{{"tach_max","16000"},{"parent","bars"}}),12000.f);
    check(d.tach.bars && near(d.tach_degrees({.rpm=8000}),-120),"Dash dial maximum and parent");
    check(!read(with(needle,{{"parent","bars"},{"tach_parent","chassis"}}),12000.f).tach.bars,"Dash needle parent");
    d=read({{"speed_pivot","0 1 0"},{"speed_axis","0 0 -2"},{"speed_points","0:120 100:0 300:-120"},{"speed_units","mph"}});
    check(near(d.speed.axis[2],-1) && near(d.speed_degrees({}),120) && near(d.speed_degrees({.speed=44.704f}),0) &&
          near(d.speed_degrees({.speed=89.408f}),-60),"Dash points in mph");

    d=read({{"digits","pictures/digits.png"},{"speed_digits","S1 s2 s3"},{"gear_digit","gear"},{"gear_parent","bars"},
            {"tach_bar","b1 b2 b3"},{"tach_bar_range","2000 4000"},{"shift_light","shift"},{"shift_rpm","5000"},{"shift_blink","yes"}});
    Dash::Shown shown;
    using Ids=std::vector<std::uint16_t>;
    auto id=[](int n) {return std::uint16_t(n);};
    d.show({},shown);
    check(shown.chassis==Ids{id(Dash::digit(2,0))} && shown.bars==Ids{id(Dash::digit(3,Dash::kNeutral))},"Dash at rest");
    d.show({.rpm=3000,.kmh=87,.mph=54,.gear=3},shown);
    check(shown.chassis==Ids{id(Dash::digit(1,8)),id(Dash::digit(2,7)),id(d.segment(0)),id(d.segment(1))} &&
          shown.bars==Ids{id(Dash::digit(3,3))},"Dash while riding");
    d.show({.rpm=5000,.kmh=1200},shown);
    check(shown.chassis.size()==7 && shown.chassis[0]==Dash::digit(0,9) && shown.chassis.back()==d.light(),"Dash shift light");
    d.show({.rpm=5000,.picture=6},shown);
    check(shown.chassis.back()==d.segment(2),"Dash blinking");
    d.units=Dash::Units::Player;
    d.leading_zeros=true;
    d.show({.kmh=87,.mph=54,.player_mph=true},shown);
    check(shown.chassis==Ids{id(Dash::digit(0,0)),id(Dash::digit(1,5)),id(Dash::digit(2,4))},"Dash in the player's units");

    refuses(needle,"tach_max");
    refuses({{"tach_axis","0 0 -1"},{"tach_sweep_deg","-240"}},"tach_pivot");
    refuses(with(needle,{{"tach_axis","0 0 0"},{"tach_max","9000"}}),"tach_axis");
    refuses(with(needle,{{"tach_points","0:0 9000:-240"}}),"not both");
    refuses({{"speed_pivot","0 1 0"},{"speed_axis","0 0 -1"},{"speed_points","0:0 90:-20 80:-30"}},"must rise");
    refuses({{"parent","fork"}},"chassis or bars");
    refuses({{"speed_digits","a b c"}},"picture");
    refuses({{"digits","d.png"},{"speed_digits","a b c d"}},"1 to 3");
    refuses({{"digits","d.png"},{"speed_digits","a a"}},"named twice");
    refuses({{"digits","d.png"},{"gear_digit","bars"}},"part of the bike");
    refuses({{"tach_bar","a b"}},"tach_bar_range");
    refuses({{"shift_light","a"}},"shift_rpm");
    for(const auto* key:{"parent","tach_points","shift_blink"})check(tt::mods::dash_key(key),"Dash key");
    check(!tt::mods::dash_key("tach"),"Unknown dash key");
}
void releases() {
    mod_dash();
    auto disc=[](const string& serial,const string& version,const string& video)->const tt::Release& {
        return tt::identify(gt3r::IniDocument::parse("BOOT2 = cdrom0:\\"+serial+";1\r\nVER = "+version+
                                                     "\r\nVMODE = "+video+"\r\n"));
    };
    const auto& us=disc("SCUS_975.02","1.00","NTSC");
    const auto& eu=disc("SCES_533.72","1.00","PAL");
    const auto& jp=disc("SCPS_151.05","1.02","NTSC");
    check(us.region=="us" && us.language=="US" && !us.supports("GB"),"US language");
    check(jp.region=="jp" && jp.language=="JP" && !jp.supports("US"),"Japanese language");
    check(eu.region=="uk" && eu.language=="GB" && eu.movies()=="tt_pal" &&
          !eu.supports("US") && !eu.supports("JP"),"European defaults");
    for(auto code:{"GB","FR","DE","IT","ES"})check(eu.supports(code),"European menu language");
    // Measurements from fresh cards. These checks run without a disc or a private save.
    auto card=[](const tt::Release& release,const string& name,size_t bytes,unsigned zone) {
        const auto format=ps2::layout(release);
        check(ps2::folder(release)==name && ps2::save_path(name),"Regional PS2 save name");
        check(format.file_size()==bytes && format.game_zone==zone,"Regional PS2 layout");
    };
    card(us,"BASCUS-97502GAMEDATA",153344,2);
    card(eu,"BESCES-53372GAMEDATA",153344,4);
    card(jp,"BISCPS-15105GAMEDATA",153280,1);
    for(auto p:{&us,&eu,&jp}) {
        check(tt::release_for_product(p->key)==p,"Product key");
        check(license_number(license_key(p->region,4,10))==10,"Regional license key");
    }
    check(Saves::rider_path("rider.TtR") && !Saves::rider_path("rider.ttr.bin") &&
          !Saves::rider_path("state.p2s"),"Native rider import path types");
    check(ps2::save_path("card.Ps2") && ps2::save_path("card.MCD") &&
          !ps2::save_path("state.p2s") && !ps2::save_path("garage"),"PS2 import path types");
    check(Saves::rider_path("content://example/document/primary%3AGames%2FRider.TtR") &&
          ps2::save_path("content://example/document/primary%3AGames%2FCard.McD") &&
          !Saves::rider_path("folder.ttr/archive.p2s"),"Classify the picked file by its own name");
    for(auto key:{"eult10001","uslt50001","uklt10011","jplt10000","jplt1000x","uslt10001x"})
        check(license_number(key)<0,"Invalid lesson ID");
    rejects([&]{disc("SCES_533.72","1.00","NTSC");});
    rejects([&]{disc("SCPS_151.05","1.00","NTSC");});
    rejects([&]{disc("SCUS_973.28","1.00","NTSC");});
    rejects([&]{tt::identify(gt3r::IniDocument{});});
}
Finish victory(const Event& e,const string& bike={}) {
    Finish f;
    f.key=e.data.label;
    f.bike=bike.empty()?e.grid.at(0).car:bike;
    f.places.resize(size_t(e.data.grid));
    std::iota(f.places.begin(),f.places.end(),1);
    f.elapsed=e.timed()?e.data.target_ms[0]:160000;
    f.best=79000;
    return f;
}
void roundtrip(Progress& p,const Events& book) {
    const auto before=p.encode();
    p=Progress::decode(book,before);
    check(before==p.encode(),"Save did not round trip");
}
void starting_grids(gt4r::db::SpecDb& db,const Events& book) {
    using gt4r::sim::ai::RaceRandom;
    // Disc-only checks for the draw cases compared in ttsession --boundary event-grid.
    RaceRandom rng(RaceRandom::kStart,true);
    constexpr auto bike="suzuki_gsxr400_rm_84";
    const auto grid=tt::race::draw_grid(db,book.event("tt_a_"+string(bike)),{bike,0},3,rng);
    check(grid[1].car=="yamaha_fzr400_rm_86" && grid[2].car=="honda_vfr400r_rm_89" &&
          grid[3].car=="kawasaki_gpz400r_rm_85" && grid[1].plate==80 &&
          grid[2].plate==96 && grid[3].plate==65 && rng.state()==0x5a8b1fce,"Tsukuba Arcade draw");

    rng=RaceRandom(RaceRandom::kStart,true);
    const auto cup=tt::race::draw_grid(db,book.event("tt_tmax_0301"),{"yamaha_tmax_rm_05",0},3,rng);
    check(cup[1].paint==1 && cup[2].paint==2 && cup[3].paint==3 &&
          cup[1].plate==31 && cup[2].plate==84 && cup[3].plate==40 && rng.state()==0xcc0d1687,
          "One-make draw with all candidates initially marked used");

    rng=RaceRandom(RaceRandom::kStart,true);
    const auto mixed=tt::race::draw_grid(db,book.event("tt_2sto_0301"),{"yamaha_tzr250spr_rm_95",0,80},3,rng);
    check(mixed[1].car=="honda_nsr250r_se_rm_93" && mixed[2].car=="yamaha_rz250_rm_80" &&
          mixed[3].car=="honda_ns250r_rm_84" && mixed[1].plate==96 && mixed[2].plate==65,
          "Skip the player's model and redraw a reserved number");
    const auto state=rng.state();
    std::array<int,3> sizes{};
    for(const auto& key:book.challenges) {
        const auto& event=book.event(key);
        const auto& player=event.grid.front().car;
        const int paint=book.bikes.at(player).paints-1;
        const auto fixed=tt::race::draw_grid(db,event,{player,paint},event.data.grid-1,rng);
        ++sizes.at(fixed.size()-1);
        check(fixed.front().paint==paint && fixed.front().plate==0,"Challenge selection");
        for(size_t i=1;i<fixed.size();++i)
            check(fixed[i].car==event.grid.at(i).car && fixed[i].paint==std::max(0,event.grid[i].paint) &&
                  fixed[i].plate==-1,"Challenge opponent");
    }
    check(rng.state()==state && sizes==tt::test::counts(book.release).grids,"Fixed Challenge grids consumed a draw");
}

void editor_sheets(gt4r::db::SpecDb& db,const Events& book) {
    // Start from each model's own CARS equipment. Every selectable
    // setting must survive the same conversion the real garage uses.
    size_t selected=0,parts=0;
    for(const auto& [label,bike]:book.bikes) {
        auto stock=tt::stock_bike(db,label);
        const auto fields=sheet_controls(db,label,{});
        for(const auto& item:fields) {
            const auto where=label+" "+item.name;
            check(item.low<=item.value && item.value<=item.high,"Invalid setting default "+where);
            rejects([&]{item.change(item.high+1);});
            rejects([&]{item.change(item.low-1);});
            for(int n=item.low;n<=item.high;++n) {
                if(item.unit==SheetControl::Unit::Ratio && n!=item.low && n!=item.high)continue;
                auto tune=item.change(n);
                auto eq=tt::tour::apply(db,stock,tune);
                check(tt::tour::apply(db,stock,changes(db,stock,eq)).bytes==eq.bytes,"Lost sheet "+where);
                auto again=sheet_controls(db,label,tune);
                const auto row=std::find_if(again.begin(),again.end(),[&](auto& r){return r.name==item.name;});
                check(row!=again.end() && row->value==n,"Setting did not stick "+where+" "+std::to_string(n));
                ++selected;
                if(item.unit==SheetControl::Unit::Part)++parts;
            }
        }
    }
    // The five-lap Supersport regression follows this exact sequence
    // of changes to the CBR600RR. Auto records the first final drive.
    Tune b;
    auto set=[&](const string& name,int value){
        auto fields=sheet_controls(db,"honda_cbr600rr_rm_05",b);
        auto it=std::find_if(fields.begin(),fields.end(),[&](auto& r){return r.name==name;});
        check(it!=fields.end(),"Missing "+name);
        b=it->change(value);
    };
    set("Front tire",2);
    set("Rear tire",0);
    set("Front spring",5);
    set("Rear preload",7);
    set("Front brake",4);
    set("Front compression",6);
    set("Final drive",2560);
    set("Top speed",28);
    set("Final drive",2680);
    set("Gear 4",1800);
    check(b==tt::test::supersport(),"Editor Supersport sheet");
    std::cout<<"Garage editor settings="<<selected<<" parts="<<parts<<"\n";
}

// Build an unpacked PS2 rider from each regional catalog. Exercise custom gear,
// a second color, tied laps and partially completed licenses without a card image.
void test_card_profile(gt4r::db::SpecDb& db,const Events& book) {
    using namespace gt3r;
    constexpr u32 first=gt4r::menu::GameState::kFirstDay;
    tt::tour::ps2::Rider card;
    card.product=book.release.key;
    card.ending=true;
    auto read=[&]{return import_card_rider(card,book,db);};
    rejects(read);
    auto& data=card.profile;
    data.resize(tt::tour::ps2::profile_size);
    auto put=[&](size_t offset,u32 value){write_le(data,offset,value);};
    auto wide=[&](size_t offset,u64 value){write_le(data,offset,value);};
    put(8,'T'|('T'<<8));
    put(0x50,2);put(0x54,1);put(0x58,3);
    wide(0x70,0x100000002ull);wide(0x78,500);
    put(0x1dd0c,first+17);
    put(0x1dd28,4);put(0x1dd2c,27123);wide(0x1dd30,0x2300000011ull);
    for(int i=0;i<40;++i)put(0x1dd5c+0x1f8*i,359999999);
    auto set_result=[&](const string& key,u32 value){put(0x84a4+book.event(key).unit*4,value);};
    const auto& n1=book.licenses.front();
    const auto& race=book.series.front().rounds.front();
    const auto& chase=book.challenges.front();
    set_result(n1,0xfb91);set_result(chase,0xf003);set_result(race,0x1222);
    put(0x1dd5c,27123);put(0x1dd60,0x060507ea);put(0x1dd64,9);
    put(0x1dd88,27123);put(0x1dd8c,0x070507ea);put(0x1dd90,9);
    put(0x1ddb4,359999999);
    put(0x1dbe0,0x20);
    put(0x23400,4);put(0x23404,2);
    put(0x23f84,4);put(0x23f88,1);
    std::set<u32> owned;
    for(size_t j=0;j<4;++j) {
        const auto form=0x23f8c+j*0x34;
        const auto s=tt::riding::preset(int(j));
        data[form+4]=u8(j);
        for(int k=0;k<5;++k)data[form+5+k]=u8(s.values[k]);
        for(int k=5;k<12;++k)write_le<s16>(data,form+10+2*(k-5),s16(s.values[k]));
        put(form+0x24,184);
        const auto outfit=0x23408+j*0x54;
        const auto& items=book.rider_sets.at(j==2?"default_street_b":"default_racing_a");
        for(size_t k=0;k<6;++k) {
            put(outfit+0x38+4*k,items[k]);
            if(items[k] && items[k]!=0xffffffff)owned.insert(items[k]);
        }
    }
    for(const size_t at:{0x23558,0x23a6c}) {
        put(at+12,320);
        u32 count=0;
        for(u32 id:owned) {
            put(at+20+4*count++,id);
            if(at==0x23a6c)break;
        }
        put(at+16,count);
    }
    const string model="honda_forza_z_05";
    const auto stock=tt::stock_bike(db,model);
    const auto id=rd32(stock.bytes,0);
    put(0x8470,3);
    for(size_t slot:{3,27}) {
        const auto at=0x268+32*slot;
        put(at,id);put(at+8,slot==3?7:1);put(at+16,13);put(at+24,slot==3?0x1fc00:0x1fc01);
    }
    put(0x8440,1);
    for(int sheet=0;sheet<3;++sheet) {
        auto eq=stock;
        if(sheet==1)eq.bytes[tt::PreloadRear]=7;
        eq.bytes[0x18]=1;
        eq.bytes[tt::NumberPlate]=0xff;
        std::copy(eq.bytes.begin(),eq.bytes.end(),data.begin()+0x7f70+sheet*0x190);
    }
    for(int i=0;i<1024;++i)wide(0x1b5b0+i*8,~u64(0));
    const auto& other=*std::find_if(book.bikes.begin(),book.bikes.end(),
        [&](const auto& pair){return !book.arcade_start.contains(pair.first);});
    put(0x1b5b0,db.labels("GENERIC_CAR")->id(other.first).value());
    const auto course=book.course_ids.at("tt_tsukuba");
    const auto code=(u64(0x22)<<32)|course;
    for(int i=0;i<128;++i)wide(0x90b8+i*0x238,~u64(0));
    wide(0x90b8,code);put(0x90c0,71800);put(0x90c8,id);put(0x90f0,359999999);
    for(size_t at:{0x1d9b8,0x1dac8}) {
        put(at+8,30);put(at+12,1);
        wide(at+16,at==0x1d9b8?id:code);
    }
    const auto p=read();
    check(p.name=="TT" && p.ending && p.height==184 && p.days==17 && p.last_day.code==0x2300000011ull &&
          p.rank_counts[0]==1 && p.rank_counts[1]==3 && p.prize_bikes==2 &&
          p.aspec_distance==0x100000002ll && p.bspec_distance==500,"Loaded profile counters");
    check(p.result(n1).medal==3 && p.result(n1).present==11 && p.result(n1).best==27123 &&
          p.rankings.at(n1).at(1).date==0x070507ea && p.result(chase).place==1 &&
          p.result(race).place==3 && p.displayed.contains(37),"Loaded TT records");
    check(p.selected==model && p.selected_paint==1 && p.bike_count()==2 && p.riding().place==3 &&
          p.riding().acquired==first+13 && p.riding().slot==1 && p.riding().active().rear_preload==7 &&
          p.garage.at(model).at(0).ride_rank==1 && p.arcade_unlocks.contains(other.first),"Loaded garage");
    check(p.closet.size()==owned.size() && p.new_items.size()==1 && p.fitting==2 && p.style==1 &&
          !p.gear.pants.empty() && p.forms[3]==tt::riding::form(tt::riding::preset(3)),"Loaded rider presets");
    check(p.course_times.at("tt_tsukuba").front().ms==71800 && p.favorite_courses.at(0)=="tt_tsukuba" &&
          p.favorite_bikes.at(0)==model,"Loaded lap rankings and favorites");
    // The US and European games open each other's saves. Their School
    // results sit eight rows apart, and prizes follow from the results.
    // Bikes and gear the disc does not have stay behind.
    if(const auto* sibling=tt::tour::ps2::counterpart(book.release)) {
        const bool us=book.release.zone=="US";
        auto away=card;
        away.product=sibling->key;
        auto change=[&](size_t offset,u32 value){write_le(away.profile,offset,value);};
        const u32 unknown=60000;
        change(0x84a4+4*book.event(n1).unit,0);
        for(u32 i=0;i<10;++i) {
            change(0x84a4+4*((us?329:321)+i),0xfb91);
            for(u32 at=0;at<2;++at)change(0x1dd5c+0x1f8*i+44*at,at?359999999:27123);
            change(0x1dd64+0x1f8*i,9);
        }
        change(0x268+32*40,unknown);change(0x270+32*40,1);
        write_le<u64>(away.profile,0x1b5b8,unknown);
        const auto count=rd32(away.profile,0x23568);
        change(0x2356c+4*count,unknown);change(0x23568,count+1);
        const auto q=import_card_rider(away,book,db);
        check(q.region==book.release.region && q.name==p.name && q.class_medal(1)==3 && q.license()==1 &&
              q.result(chase).place==1 && q.result(race).place==3,"Results from the other region");
        for(size_t i=0;i<book.prizes.size();++i) {
            const auto& prize=book.prizes[i];
            if(prize.event=="lt1" || prize.event==chase)
                check(q.displayed.contains(int(i)),"Prize from the other region would come twice");
            else if(prize.event.starts_with("lt"))check(!q.displayed.contains(int(i)),"Unearned prize marked as seen");
        }
        check(q.bike_count()==p.bike_count() && q.riding().setups==p.riding().setups && q.closet==p.closet && q.arcade_unlocks==p.arcade_unlocks &&
              q.course_times.at("tt_tsukuba").front().ms==71800,"Garage from the other region");
        auto lost=away;
        write_le<u32>(lost.profile,0x268+32*3,unknown);
        const auto spare=import_card_rider(lost,book,db);
        check(spare.selected==model && spare.selected_paint==0,"Ride another bike when the last one is missing");
    }
    for(const auto& stranger:tt::releases) {
        const auto* sibling=tt::tour::ps2::counterpart(book.release);
        if(stranger.key==book.release.key || (sibling && stranger.key==sibling->key))continue;
        auto away=card;
        away.product=stranger.key;
        rejects([&]{import_card_rider(away,book,db);});
    }
    for(auto [offset,bad]:std::map<u32,u32>{{8,0},{0x7f70+0x18,0},{0x1dd88,1},{0x1dc78,1},{0x8440,3},
                                          {0x8470,1000},{0x23568,321},{0x23404,4},{0x23f88,4}}) {
        auto good=rd32(data,offset);
        put(offset,bad);
        rejects(read);
        put(offset,good);
    }
    // 112290 clears only the low byte on retirement. The previous
    // indices and entries must not keep a retired series alive.
    put(0x1dc78,0x020100);
    check(read().cup.series.empty(),"Stale championship data after retirement");
    const auto& series=book.cup("tt_tmax");
    std::copy(series.championship.begin(),series.championship.end(),data.begin()+0x1dc58);
    const auto& rival=book.event(series.rounds.front()).grid.front();
    const auto racer=tt::stock_bike(db,rival.car);
    const auto garage=0x268+32*3;
    put(garage,rival.car_id);
    put(garage+8,3);
    for(int sheet=0;sheet<3;++sheet) {
        auto equipment=racer;
        equipment.bytes[0x18]=0;
        equipment.bytes[tt::NumberPlate]=31;
        std::copy(equipment.bytes.begin(),equipment.bytes.end(),data.begin()+0x7f70+sheet*0x190);
    }
    put(0x1dc78,0x020101);
    const std::vector<int> points{6,10,3,4};
    for(unsigned i=0;i<4;++i) {
        const auto at=0x1dc80+16*i;
        wide(at,i?(u64(38)<<32)|rival.enemy_id:rival.car_id);
        put(at+8,i);
        put(at+12,points[i]);
    }
    auto resumed=read();
    check(resumed.cup.series==series.id && resumed.cup.round==1 &&
          resumed.cup.riders==List(4,rival.car) && resumed.cup.paints==std::vector<int>({0,1,2,3}) &&
          resumed.cup.points==points && resumed.cup.plates[0]==31 && resumed.cup.plates[1]==-1,
          "TT championship did not retain its field and points");
    for(auto [offset,bad]:std::map<u32,u32>{{0x1dc58,0},{0x1dc78,0x020301},{0x1dc80,id},
                                          {0x1dc88,1},{0x1dc90,0xffffffff},{0x1dc94,0},
                                          {0x1dc98,1024},{0x1dc9c,11}}) {
        const auto valid=rd32(data,offset);
        put(offset,bad);
        rejects(read);
        put(offset,valid);
    }
    const auto award=resumed.finish(book,{series.rounds[1],rival.car,0,{1,4,3,2}},true,Delivery::Menu);
    check(award.points==std::vector<int>({16,13,7,10}) && resumed.cup.round==2,
          "First round after importing the championship");
    std::cout<<"PS2 rider, garage, rankings, courses, forms and rewards verified\n";
}

// The launcher asks for one rider. It must be the list's active row,
// or nothing when that row cannot be read.
void same_active(const Saves& store) {
    const auto rows=store.list();
    const auto row=std::find_if(rows.begin(),rows.end(),[](const Slot& s){return s.active;});
    const auto rider=store.active_rider();
    if(row==rows.end() || !row->good)check(!rider,"Active rider without a readable row");
    else check(rider && rider->name==row->name && rider->encode()==store.load(row->file).encode(),
               "Active rider differs from the list");
}
void editor_prizes(Saves& store,const Events& book) {
    RiderEdit editor(store);
    auto& p=editor.rider;
    auto row=[&](const string& key) {
        for(const auto& offer:editor.prizes())if(offer.key==key)return offer;
        return PrizeOffer{};
    };
    check(editor.prizes().empty(),"Unplayed rider has earned prizes");
    rejects([&]{editor.offer("lt1");});
    editor.open_school(true);
    check(editor.prizes().size()==3 && !row("lt1").waiting && row("lt1").rows.size()==2,
          "Novice certificate and bronze gear");
    const auto items=p.closet;
    editor.offer("lt1");
    check(row("lt1").waiting && !p.displayed.contains(0) && !p.received.contains(4) &&
          p.displayed.contains(1) && p.received.contains(5) && items==p.closet,
          "Reopen one class without changing the closet or other licenses");
    rejects([&]{editor.offer("lt1");});
    editor.promote(2,1);
    check(row("lt1").rows.size()==3 && row("lt1").bike.empty(),"All-silver kit");
    editor.promote(3,1);
    check(row("lt1").rows.size()==5 && !row("lt1").bike.empty(),"All-gold prize motorcycle");

    const auto first=book.challenges.front(),second=book.challenges.at(1);
    for(const auto& key:book.challenges)editor.race(key,1);
    const auto offers=editor.prizes();
    int challenges=0;
    for(const auto& o:offers)if(o.challenge) {
        check(o.bike==book.event(o.key).grid.front().car && o.rows.size()==1,
              "Challenge prize must match the player motorcycle");
        ++challenges;
    }
    check(size_t(challenges)==book.challenges.size(),"Only listed Challenge victories qualify");
    const auto bike=row(first).bike;
    const int paint=book.bikes.at(bike).paints-1;
    rejects([&]{editor.offer(first,-1);});
    rejects([&]{editor.offer(first,paint+1);});
    editor.grant(row(second).bike,0);
    rejects([&]{editor.offer(second,0);});
    const auto count=p.garage.size();
    editor.offer(first,paint);
    check(p.challenge==first && p.challenge_paint==paint && row(first).waiting &&
          p.result(first).present==0 && p.garage.size()==count,"Queue exact Challenge color");
    rejects([&]{editor.offer(book.challenges.at(2),0);});
    rejects([&]{editor.race(first,0);});
    check(p.challenge==first && p.challenge_paint==paint,"Preserve a pending Challenge");
    roundtrip(p,book);

    const string street="tt_street_1_0001",cup="tt_tmax_0300",world="tt_world_0700";
    editor.race(street,2);
    rejects([&]{editor.offer(street);});
    editor.race(street,1);
    check(!row(street).bike.empty(),"Win the fixed paint");
    rejects([&]{editor.offer(street,0);});
    editor.offer(street);
    check(p.result(street).present==0 && p.result(street).spot==15,"Event offer keeps spot record");
    editor.race(cup,4);
    check(row(cup).rows.empty(),"Number-only result cannot recover a plate");
    editor.race(cup,3);
    check(row(cup).rows.size()==1 && row(cup).gear && row(cup).bike.empty(),"Third earns clothing");
    p.last_place=1;
    editor.offer(cup);
    check(!p.last_place && p.result(cup).present==2,"Podium does not prompt an old number");
    editor.race(world,1);
    p.last_place=2;
    rejects([&]{editor.offer(world);});
    check(p.last_place==2 && p.result(world).present==15,"Keep the real pending classification");
    p.last_place=0;
    editor.offer(world);
    check(row(world).ending && !row(world).bike.empty() && !p.ending,"Leave the ending to the project");
    check(!p.days && !p.starts && !p.wins && !p.prize_bikes && p.garage.size()==count,
          "Waiting prizes changed career history");
    roundtrip(p,book);
}

void test(const Events& book,const string& dir) {
    Progress p=Progress::fresh(book.release);
    check(p.forms[0]==tt::Form{} && p.forms[1].lean==-2 && p.forms[1].hang==.17f &&
          p.forms[2].lean==23 && p.forms[2].twist==-25 && p.forms[3].seat==-.05f &&
          p.forms[3].hang==.05f && p.forms[3].head==-1.2f,"Initial WITH, IN, OUT and DIRT forms");
    for(size_t i=0;i<p.forms.size();++i)check(p.forms[i].type==p.presets[i],"Wrong preset type");
    auto dirt=p;
    dirt.style=3;
    dirt.gear.form=dirt.forms[3];
    dirt.outfits[2].form=dirt.forms[2];
    roundtrip(dirt,book);
    check(dirt.gear.form.type==3 && dirt.outfits[2].form.type==2,"Preserve preset units in each outfit");
    auto legacy=dirt.encode();
    size_t where=legacy.find("riding_type");
    check(where!=string::npos,"Expected saved riding type");
    while(where!=string::npos) {
        legacy.erase(where,legacy.find('\n',where)-where+1);
        where=legacy.find("riding_type");
    }
    check(Progress::decode(book,legacy).gear.form==dirt.forms[3],"Restore old slots from the active preset");
    dirt.gear.form.type=4;
    rejects([&]{Progress::decode(book,dirt.encode());});
    const auto counts=tt::test::counts(book.release);
    check(book.licenses.size()==40 && book.challenges.size()==counts.challenges() && book.series.size()==counts.series &&
          book.prizes.size()==counts.prizes && book.bikes.size()==counts.bikes && book.gear.size()==counts.gear &&
          book.arcade_start.size()==counts.starters && book.starters.size()==6,"Unexpected TT event catalog");
    auto other=p;
    other.region=book.release.region=="us"?"uk":"us";
    rejects([&]{Progress::decode(book,other.encode());});
    roundtrip(p,book);
    rejects([&]{p.finish(book,victory(book.event(book.test(2,1))));});
    rejects([&]{p.finish(book,victory(book.event(book.challenges.back())));});
    const auto first=book.event(book.licenses.front());
    auto trial=victory(first);
    trial.elapsed=first.data.target_ms[2]+1;
    check(!p.finish(book,trial).medal && !p.rankings.contains(trial.key) && p.result(trial.key).present==15,"Late pass");
    trial.elapsed--;
    check(p.finish(book,trial).medal==1,"Bronze");
    trial.failed=true;
    trial.elapsed=1;
    check(p.finish(book,trial).medal==0 && p.result(trial.key).best==first.data.target_ms[2] &&
          p.result(trial.key).present==11 && p.rankings.at(trial.key).size()==1,"Invalid record");
    {
        auto colors=Progress::fresh(book.release);
        auto ride=victory(book.event("ttc01_honda_forza_z_05"));
        const auto& model=book.bikes.at(ride.bike);
        for(int i=0;i<model.paints;++i) {
            ride.paint=i;
            check(colors.finish(book,ride).bikes.size()==size_t(i!=0),"Challenge paint ownership");
            auto& copy=colors.garage.at(ride.bike).at(i);
            copy.slot=i%3;
            copy.active().front_preload=i+1;
            copy.plate=12+i;
            copy.place=999-2*i;
            copy.acquired=gt4r::menu::GameState::kFirstDay+i;
            copy.ride_rank=i==1?0x3ff:4-i;
            colors.selected_paint=i;
            roundtrip(colors,book);
        }
        const auto saved=Progress::decode(book,colors.encode());
        check(saved.bike_count()==5 && saved.riding().plate==16 && saved.riding().active().front_preload==5,
              "Garage lost the selected paint or sheet");
        check(saved.garage.at(ride.bike).at(0).active().front_preload==1,"Paint overwrote original bike");
        check(saved.riding().place==991 && saved.riding().ride_rank==0 &&
              saved.riding().acquired==gt4r::menu::GameState::kFirstDay+4 &&
              saved.garage.at(ride.bike).at(1).ride_rank==0x3ff,"Garage history lost paint identity");
        auto bad=saved;
        auto& changed=bad.garage.at(ride.bike).at(2);
        changed.place=999;
        rejects([&]{Progress::decode(book,bad.encode());});
        changed.place=1000;
        rejects([&]{Progress::decode(book,bad.encode());});
        changed.place=3;
        changed.ride_rank=1024;
        rejects([&]{Progress::decode(book,bad.encode());});
        changed.ride_rank=1;
        changed.acquired=0;
        rejects([&]{Progress::decode(book,bad.encode());});
        ++ride.paint;
        rejects([&]{colors.finish(book,ride);});
    }
    {
        auto marks=Progress::fresh(book.release);
        auto f=victory(book.event("ttc01_honda_ftr223_tri_05"));
        f.test_code=0;
        check(!marks.finish(book,f).win && !marks.garage.contains(f.bike),"Miss awarded by place");
        f.test_code=2;
        std::swap(f.places[0],f.places[1]);
        check(marks.finish(book,f).win && marks.garage.contains(f.bike),"Lead win lost in final sorting");
    }
    for(int level=0;level<=4;++level) {
        check(p.license()==level,"Wrong class");
        for(auto& id:book.challenges) {
            const auto& e=book.event(id);
            if(e.level!=level)continue;
            auto f=victory(e);
            if(e.timed()) {
                f.elapsed=e.data.target_ms[2]+1;
                check(!p.finish(book,f).win,"Challenge time overrun");
                --f.elapsed;
            }else {
                std::swap(f.places[0],f.places[1]);
                check(!p.finish(book,f).win,"Challenge loss");
                std::swap(f.places[0],f.places[1]);
            }
            check(p.finish(book,f).win && p.garage.contains(f.bike),"Missing bike "+f.bike);
            check(p.finish(book,f).bikes.empty(),"Duplicate reward");
        }
        if(level==4)break;
        for(int tier=2;tier>=0;--tier) {
            for(int i=1;i<=10;++i) {
                const auto& e=book.event(book.test(level+1,i));
                check(!e.name.empty() && !e.briefing.empty(),"Missing test text "+e.data.label);
                auto f=victory(e);
                f.elapsed=e.data.target_ms[tier];
                check(p.finish(book,f).medal==3-tier,"Medal boundary "+e.data.label);
            }
            check(p.class_medal(level+1)==3-tier,"License reward");
        }
        roundtrip(p,book);
    }
    std::cout<<book.challenges.size()<<" challenges / "<<book.licenses.size()<<" licenses, "<<p.garage.size()<<" bikes\n";
    check(!p.days && p.rank_counts==std::array<u32,7>{},"Attempts do not close a license visit or count as races");
    size_t rounds=0,cups=0;
    std::set<int> offered;
    for(auto& s:book.series) {
        const auto& first=book.event(s.rounds.front());
        for(auto& id:s.rounds) {
            const auto& e=book.event(id);
            check(!e.grid.empty() && e.data.grid==(s.id.starts_with("tt_street_")?2:4),"Bad grid "+id);
        }
        auto pick=[&](const Event& e){
            for(auto& [id,o]:p.garage) if(e.accepts(book.bikes.at(id)))return id;
            throw FormatError("Unreachable "+e.data.label);
        };
        const bool series=!s.championship.empty();
        if(series) {
            List ids{pick(first)};
            for(int i=1;i<first.data.grid;++i)ids.push_back(first.grid[(i-1)%first.grid.size()].car);
            std::vector<int> paints;
            for(auto& id:ids)paints.push_back(book.bikes.at(id).paints-1);
            paints[0]=p.garage.at(ids[0]).begin()->first;
            p.enter(book,s.id,ids,paints);
            const auto number=p.riding().plate;
            p.cup.plates={number,31,84,40};
            auto file=p.encode();
            check(file.find("\nplates = ")==string::npos && p.cup.plates[2]==84,"Live grid number leaked to file");
            const auto first_save=Progress::decode(book,file);
            const std::array resumed{number,-1,-1,-1};
            auto legacy=[&](const string& line){
                auto old=file;
                old.insert(old.find("[series]\n")+9,"plates = "+line+"\n");
                return Progress::decode(book,old);
            };
            check(legacy("13 31 84 40").cup.plates==resumed,"Earlier series numbers superseded the garage");
            rejects([&]{legacy("-1 105 84 40");});
            check(first_save.cup.paints==paints && first_save.cup.riders==ids &&
                  first_save.cup.plates==resumed && !first_save.cup.round,
                  "Resuming a series before the first start");
            auto retired=first_save;
            auto dnf=victory(first,ids[0]);
            dnf.failed=true;
            const auto scored=retired.finish(book,dnf,true);
            check(scored.points==std::vector<int>{0,10,6,4} && !scored.win,"Retirement points");
            auto suspended=Progress::decode(book,retired.encode());
            check(suspended.cup.round==1 && suspended.cup.points==scored.points &&
                  suspended.cup.paints==paints && suspended.cup.riders==ids && suspended.cup.plates==resumed,
                  "Series lost after retirement");
            const auto wrong=suspended;
            rejects([&]{suspended.finish(book,dnf,true);});
            check(suspended.encode()==wrong.encode(),"A stale round changed the series");
            auto bad=first_save;
            bad.cup.paints[1]=-1;
            rejects([&]{Progress::decode(book,bad.encode());});
            ++cups;
        }
        for(auto& id:s.rounds) {
            auto& e=book.event(id);
            auto f=victory(e,series?p.cup.riders.front():pick(e));
            const auto a=p.finish(book,f,series);
            if(a.plate)offered.insert(a.plate);
            check(a.win && p.result(id).place==1,"Race win "+id);
            if(series) {
                roundtrip(p,book);
                auto n=size_t(std::find(s.rounds.begin(),s.rounds.end(),id)-s.rounds.begin())+1;
                check(a.points[0]==int(10*n) && a.points[3]==int(3*n),"Wrong total");
                check(a.overall==(n==s.rounds.size()),"Championship did not award winner");
            }
            ++rounds;
        }
        check(p.cup.series.empty(),"Still entered");
    }
    check(p.ending,"World series did not unlock the ending");
    check(p.closet.size()==counts.earned_gear && p.closet.contains("shei0018") && p.closet.contains("shei0028") &&
          p.closet.contains("arai0062") && p.closet.contains("arai0047"),"Special machine equipment");
    {
        auto retry=p;
        auto f=victory(book.event("tt_street_1_0001"),"honda_forza_z_05");
        retry.last_place=0;
        retry.finish(book,f);
        check(retry.last_day.type==3 && !retry.last_day.b1 && retry.last_day.b2==14 &&
              retry.last_day.word==79000 && retry.days==p.days+1,"Event uses best lap and zero-based rank");
        std::swap(f.places[0],f.places[1]);
        retry.finish(book,f);
        check(retry.result(f.key).present==0 && retry.last_place==1,"Slower retry lost a win");
        check(retry.last_day.b1==1 && retry.days==p.days+2 && retry.rank_counts[2]==p.rank_counts[2]+1,
              "Event retry must record its actual place");
        auto retired=f;
        retired.failed=true;
        retry.finish(book,retired);
        check(retry.days==p.days+3 && retry.last_day.b1==15 && retry.last_day.b2==14 &&
              retry.last_day.word==gt4r::menu::kNoTime && retry.rank_counts[0]==p.rank_counts[0]+1,
              "Event retirement day");
        retry.last_place=0;
        retry.finish(book,f);
        check(retry.result(f.key).place==1 && retry.result(f.key).present==1 && retry.last_place==2,
              "Next visit must not reuse a previous win");
    }
    for(auto& [k,b]:book.bikes)if(!p.garage.contains(k))std::cout<<"missing "<<k<<"\n";
    std::cout<<rounds<<" rounds, "<<cups<<" championships, "<<p.cleared(book)<<" results, "
             <<p.garage.size()<<" bikes, "<<p.closet.size()<<" gear, "<<p.received.size()<<" prizes\n";
    std::vector<size_t> unearned;
    for(size_t i=0;i<book.prizes.size();++i)if(!p.received.contains(int(i)))unearned.push_back(i);
    check(unearned==std::vector<size_t>{counts.unused_prize} && p.cleared(book)==counts.results,"Unexpected unearned prize count");
    const auto& orphan=book.prizes[unearned.front()];
    check(orphan.condition=="challenge" && orphan.event==(book.release.region=="uk"?"ttc01_honda_cb1300_sf_eu_05":"ttc01_honda_cb1300_sf_05") &&
          std::find(book.challenges.begin(),book.challenges.end(),orphan.event)==book.challenges.end(),
          "The remaining prize should reference the unlisted CB1300 challenge");
    const auto repeated=p.finish(book,victory(book.event(book.test(1,1))));
    check(repeated.bikes.empty() && repeated.gear.empty(),"Repeated completion granted a duplicate prize");
    check(offered==std::set<int>{1,101} && p.numbers.empty(),"Number changes require the rider's choice");
    check(!book.bikes.at("honda_rc162_61").variable_plate && !book.bikes.at("honda_7honda_05").variable_plate,
          "Excluded racing numbers");
    Championship tied;
    tied.points={30,30,20,0};
    check(tied.overall()==2 && tied.plate_place()==1,"Tied points have separate result and plate ranks");
    tied.points={10,10,10,10};
    check(tied.overall()==4 && tied.plate_place()==1,"Four-way points tie");
    tied.points={0,30,18,12};
    check(tied.overall()==6 && !tied.plate_place(),"Zero-point result and unused slots");
    const auto decken=std::find_if(book.prizes.begin(),book.prizes.end(),[](const Reward& reward) {
        return reward.kind=="decken" && reward.condition=="finish" && reward.item!="special";
    });
    check(decken!=book.prizes.end(),"Missing normal decken award");
    auto podium=p;
    const auto cup=std::find_if(book.series.begin(),book.series.end(),[&](const Series& series) {
        return series.championship==decken->event;
    });
    check(cup!=book.series.end(),"Deckens award has no championship");
    const auto& opening=book.event(cup->rounds.front());
    check(opening.data.grid>=3 && cup->rounds.size()>1,
          "Decken championship cannot distinguish the final race place from the overall place");
    const auto bike=std::find_if(p.garage.begin(),p.garage.end(),[&](const auto& owned) {
        return std::all_of(cup->rounds.begin(),cup->rounds.end(),[&](const string& key) {
            return book.event(key).accepts(book.bikes.at(owned.first));
        });
    });
    check(bike!=p.garage.end(),"No owned bike for decken championship");
    List riders{bike->first};
    for(size_t i=1;i<size_t(opening.data.grid);++i)riders.push_back(opening.grid[(i-1)%opening.grid.size()].car);
    podium.enter(book,cup->id,riders);
    for(size_t n=0;n<cup->rounds.size();++n) {
        const auto& key=cup->rounds[n];
        const auto& e=book.event(key);
        auto f=victory(e,riders.front());
        const bool final=n+1==cup->rounds.size();
        f.places[0]=final?3:1;
        for(size_t i=1;i<f.places.size();++i)
            f.places[i]=int(final?(i<=2?i:i+1):(i+1));
        const auto award=podium.finish(book,f,true);
        if(final)check(award.overall==1 && award.plate==1 && podium.last_place==1,
                       "Overall winner receives number 1 despite finishing third in the final round");
        else check(!podium.last_place && !award.plate,"Premature plate offer");
    }
    // Keep the historical win and repeat the cup. The current result
    // should still control both eligibility and the plate dialog.
    auto finish_cup=[&](std::vector<int> before,bool retire,int old=-1) {
        podium.garage.at(riders.front()).at(podium.selected_paint).plate=old;
        podium.enter(book,cup->id,riders);
        podium.cup.round=cup->rounds.size()-1;
        podium.cup.points=std::move(before);
        auto f=victory(book.event(cup->rounds.back()),riders.front());
        f.failed=retire;
        return podium.finish(book,f,true);
    };
    auto draw=finish_cup({10,14,4,3},false);
    check(draw.points==std::vector<int>{20,20,8,6} && draw.overall==2 && draw.plate==1,
          "Second place in standings, number 1 in a tie");
    auto historical=podium.result(cup->championship);
    check(historical.place==1 && historical.present==1,"Prior win masked the current result");
    check(podium.last_day.b2==14,"Points tie is not a championship win");
    auto retired=finish_cup({18,10,10,4},true);
    check(podium.last_day.b1==15 && podium.last_day.b2==14 && podium.last_day.word==79000,
          "Final retirement retains a lap");
    check(retired.overall==2 && retired.plate==2 && podium.last_place==2,"Final retirement keeps accumulated points");
    check(!finish_cup({18,10,10,4},true,2).plate,"Same plate should suppress the offer");
    const auto saved=podium.result(cup->championship);
    auto nothing=finish_cup({0,20,12,8},true);
    check(!nothing.plate && !podium.last_place && podium.result(cup->championship).attempts==saved.attempts,
          "No points must leave the previous record untouched");
    podium.enter(book,cup->id,riders);
    auto dnf=victory(book.event(cup->rounds.front()),riders.front());
    dnf.failed=true;
    podium.finish(book,dnf,true);
    check(podium.last_day.b1==15 && podium.last_day.b2==15 && podium.last_day.word==gt4r::menu::kNoTime,
          "Non-final championship retirement");
    check(p.garage.size()==book.bikes.size(),"Incomplete garage");
    p.garage.at(p.selected).at(p.selected_paint).active().front_spring=4;
    p.forms[2].lean=15.5f;
    roundtrip(p,book);
    auto data=p.encode();
    rejects([&]{Progress::decode(book,data.substr(0,data.size()/2));});
    if(dir.empty())return;
    Saves store(dir,book);
    check(store.list().empty(),"Use an empty temporary directory");
    same_active(store);
    const auto slot=store.add(p);
    check(store.load(slot).encode()==data,"Load game");
    auto second=store.add(Progress::fresh(book.release));
    check(store.current()==second && store.list().size()==2,"Multiple saves");
    same_active(store);
    store.select(slot);
    string tmp=dir+"/export.ttr";
    store.export_game(slot,tmp);
    // Even a valid profile cannot be imported under an unrelated extension
    // through either page's "All files" picker.
    for(const auto* name:{"state.p2s","memory.bin"}) {
        const auto path=dir+"/"+name;
        store.export_game(slot,path);
        rejects([&]{store.import_game(path);});
        rejects([&]{RiderEdit document(store,path,RiderEdit::Source::Import);});
    }
    check(store.current()==slot && store.list().size()==2,"Rejected import changed rider slots");
    auto third=store.import_game(tmp);
    check(store.current()==slot && store.load(third).encode()==data && store.list().size()==3,"Backup");
    rejects([&]{store.load("../slot");});
    p.style=-100;
    rejects([&]{store.write(slot,p);});
    check(store.load(slot).encode()==data,"Failed write replaced the game");
    store.remove(second);
    check(store.list().size()==2 && store.current()==slot,"Remove an inactive rider");
    store.remove(slot);
    check(store.current()==third,"Use the remaining save after deleting the active rider");
    same_active(store);
    auto reused=store.import_game(tmp);
    check(reused==slot && store.current()==third,"Import into deleted slot changed active rider");
    auto replace=[&](const string& name,const string& value) {
        check(gt3r::write_host_file(dir+"/riders/"+name,
              {reinterpret_cast<const gt3r::u8*>(value.data()),value.size()}),"Write test fixture");
    };
    replace("active",third+"\r\n");
    check(store.current()==third,"Marker written by a text editor");
    same_active(store);
    replace("active","");
    auto entries=store.list();
    check(entries.size()==2 && entries.front().active && !entries.back().active &&
          store.current()==entries.front().file,"Recover from an empty marker");
    namespace fs=std::filesystem;
    const string low=std::min(third,reused),high=std::max(third,reused);
    const auto when=fs::last_write_time(dir+"/riders/"+high);
    fs::last_write_time(dir+"/riders/"+low,when);
    entries=store.list();
    check(entries.front().when==entries.back().when && entries.front().file==low,"Sort equal save times by file");
    fs::last_write_time(dir+"/riders/"+low,when-std::chrono::seconds(10));
    entries=store.list();
    check(entries.front().when>entries.back().when && entries.front().file==high,"Sort newer saves first");
    same_active(store);
    replace("active","../export.ttr");
    replace(reused,"truncated");
    check(store.current()==third,"Ignore invalid marker and skip damaged fallback");
    same_active(store);
    rejects([&]{store.select(reused);});
    // Skip a damaged newest rider, as the list does.
    std::filesystem::last_write_time(dir+"/riders/"+reused,
        std::filesystem::last_write_time(dir+"/riders/"+third)+std::chrono::seconds(5));
    check(store.list().front().file==reused,"Newest rider first");
    same_active(store);
    replace("active",reused);
    check(store.current()==reused,"Do not silently switch riders for a broken active save");
    same_active(store);
    store.remove(third);
    store.remove(reused);
    check(store.current().empty() && store.list().empty(),"Empty library");
    same_active(store);
    check(store.import_game(tmp)==slot && store.current()==slot,"Import into an empty library");
    editor_prizes(store,book);
    // Save Editor. Exercise the same document behind the launcher and
    // Saved Games. Keep a different slot current throughout the edits.
    RiderEdit start(store);
    auto& fresh=start.rider;
    check(fresh.closet.size()==21 && fresh.gear.suit=="kush0005" && fresh.gear.helmet=="arai0014" &&
          fresh.outfits[1].suit=="kush0006" && fresh.outfits[2].pants=="kush0010" &&
          fresh.outfits[3].suit=="rstc0020" && fresh.new_items.empty(),"Boot closet for a new rider");
    start.promote(2,1);
    start.open_school(true);
    check(fresh.displayed==std::set<int>{1,2,5,6} && fresh.received==fresh.displayed &&
          fresh.closet.size()>21 && fresh.rankings.empty() && fresh.class_medal(1)==2 &&
          !fresh.starts && !fresh.prize_bikes && !fresh.result(book.test(4,10)).medal,
          "Only settle newly opened classes and preserve pending awards");
    const auto before_open=fresh.encode();
    start.open_school(true);
    check(before_open==fresh.encode(),"Do not repeat open-test grants");
    for(auto& [label,bike]:book.bikes) {
        if(fresh.favorite_bikes.size()<gt4r::menu::GameState::kFavoriteLimit) {
            start.favorite(label,true);
            start.favorite(label,true);
            check(start.favorite(label),"Set a favorite");
        } else {
            rejects([&]{start.favorite(label,true);});
            break;
        }
    }
    auto favorite=fresh.favorite_bikes.front();
    start.favorite(favorite,false);
    check(!start.favorite(favorite) && fresh.favorite_bikes.size()==29,"Remove one favorite");
    RiderEdit edit(store);
    auto& profile=edit.rider;
    profile.name="Test rider";
    edit.height(182);
    edit.lesson(book.test(1,1),3);
    edit.open_school(false);
    const string course="tt_laguna";
    profile.course_times[course]={{79000,184,profile.selected},{81000,185,profile.selected}};
    profile.records_by_course[course]=78000;
    rejects([&]{edit.remove_time(course,2);});
    edit.remove_time(course,0);
    check(profile.course_times.at(course)==std::vector<CourseTime>{{81000,185,profile.selected}},
          "Remove one row from a course ranking");
    edit.remove_time(course,0);
    check(profile.course_times.empty() && profile.records_by_course.at(course)==78000,
          "Course rankings are independent of career bests");
    const auto graduation=book.test(4,10);
    check(profile.license()==3 && !profile.result(graduation).medal &&
          profile.result(book.test(1,1)).medal==3 && !profile.starts &&
          profile.rankings.empty() && profile.received.empty() && !profile.result(graduation).attempts,
          "Open all tests without writing attempts, demoting medals or finishing the last test");
    edit.promote(2,4);
    check(profile.license()==4 && profile.class_medal(4)==2,"Class medals");
    const auto target=book.event(graduation).data.target_ms[0];
    edit.license_time(graduation,target);
    check(profile.rankings.at(graduation).front().ms==target && profile.result(graduation).medal==3,
          "Class time and medal");
    rejects([&]{edit.license_time(graduation,359999999);});
    rejects([&]{edit.lesson(graduation,4);});
    edit.race(book.challenges.front(),1);
    check(profile.result(book.challenges.front()).place==1 && profile.received.empty() &&
          profile.result(book.challenges.front()).present==15,"Challenge flag without a pending prize");
    const auto starter=profile.selected;
    profile.garage.at(starter).at(0).setups[1].front_brake=4;
    edit.grant(starter,1);
    edit.select(starter,1);
    edit.fill_garage();
    check(profile.garage.size()==book.bikes.size() && profile.selected_paint==1 &&
          profile.garage.at(starter).at(0).setups[1].front_brake==4 && !profile.prize_bikes,
          "Grant missing models once and retain existing colors, sheets and prize counts");
    rejects([&]{edit.remove(starter,1);});
    rejects([&]{edit.grant(starter,book.bikes.at(starter).paints);});
    edit.select(starter,0);
    edit.remove(starter,1);
    check(!profile.owns(starter,1) && profile.owns(starter,0),"Remove only the specified paint");
    for(const auto& [label,b]:book.bikes)edit.arcade(label,true);
    check(profile.arcade_unlocks.size()+book.arcade_start.size()==book.bikes.size(),"Arcade availability");
    auto kit=profile.closet;
    for(const auto& [id,gear]:book.gear)if(gear.kind>=1 && gear.kind<=6)kit.insert(id);
    check(kit.size()>profile.closet.size(),"Riding gear left to grant");
    edit.kit();
    check(profile.closet==kit && profile.new_items.empty(),"Grant riding gear");
    rejects([&]{edit.clothing(profile.gear.suit,false);});
    check(edit.save().empty() && !edit.changed() && !edit.slot().empty(),"New rider");
    const auto name=edit.slot();
    check(store.current()==slot && store.backups().empty(),"New editor save selected itself");
    auto before=profile.encode();
    check(store.load(name).encode()==before,"Reopen edited rider");
    check(edit.save().empty() && store.backups().empty(),"No-op save must not create backups");
    RiderEdit stale(store,name);
    profile.name="Second name";
    const auto backup=edit.save();
    check(!backup.empty() && store.current()==slot && !edit.changed(),"Edit retained active rider");
    stale.rider.name="Older draft";
    rejects([&]{stale.save();});
    check(store.load(name).name=="Second name" && store.backups().size()==1,"Reject stale editor");
    stale.save(true);
    check(stale.slot()!=name && store.load(stale.slot()).name=="Older draft","Save conflicted edits separately");
    profile.name="Third name";
    check(edit.save()!=backup && store.backups().size()==2,"Never reuse a backup file");
    RiderEdit rollback(store,backup,RiderEdit::Source::Backup);
    check(rollback.rider.encode()==before,"Load original backup");
    rollback.save();
    check(rollback.slot()!=name && store.load(rollback.slot()).encode()==before &&
          store.current()==slot && store.load(name).name=="Third name","Recover to another slot");
    rejects([&]{RiderEdit bad(store,"../export.ttr",RiderEdit::Source::Backup);});
    edit.rider.name="";
    rejects([&]{edit.save();});
    check(store.load(name).name=="Third name" && store.backups().size()==2,"Reject invalid edits before writing");
    std::cout<<"Rider editor verified "<<profile.garage.size()<<" models and "<<profile.closet.size()<<" gear items\n";
}
// The user supplies the original read-only image. All extraction and
// damage tests take place in a new subdirectory of the scratch folder.
void extracted_save(const ps2::Rider& input,const Events& book,gt4r::db::SpecDb& db,const string& root) {
    namespace fs=std::filesystem;
    const string name=book.release.card+"GAMEDATA";
    const auto where=fs::path(root)/"extracted",folder=where/name;
    check(fs::create_directories(folder),"Expected empty test directory");
    gt3r::Bytes game;
    for(const auto& d:gt3r::ps2::read_card(input.image))if(d.name==name)
        for(const auto& f:d.files)if(f.name==name)game=f.data;
    check(game.size()==(book.release.zone=="JP"?0x256c0:0x25700) &&
          storage::create_file((folder/name).string(),game),"Extract TT game data");
    auto read=[&](const fs::path& p) {return import_card_rider(p.string(),book,db).encode();};
    rejects([&]{read(folder);});
    const auto path=(folder/"garage").string();
    check(storage::create_file(path,input.garage),"Extract TT garage");
    const auto expected=import_card_rider(input,book,db).encode();
    for(const auto& p:{folder/name,folder,where})check(read(p)==expected,"Folder import differs from card");
    for(const auto& other:tt::releases)if(other.key!=book.release.key) {
        const auto* sibling=ps2::counterpart(other);
        for(const auto& p:{folder/name,where}) {
            if(sibling && sibling->key==book.release.key) {
                const auto away=ps2::read(p.string(),other);
                check(away.product==book.release.key && away.image.empty(),"Folder of the other region");
            } else rejects([&]{ps2::read(p.string(),other);});
        }
    }
    const auto folder_only=ps2::read(folder.string(),book.release);
    check(folder_only.image.empty(),"Extracted folder unexpectedly has a memory card");
    rejects([&]{ps2::save_copy(folder_only,import_card_rider(input,book,db),book,db,root);});
    gt3r::Bytes unrelated(input.garage.size());
    storage::save_file(path,unrelated);
    rejects([&]{read(folder);});
    storage::save_file(path,input.garage);
    fs::resize_file(path,input.garage.size()-1);
    rejects([&]{read(folder);});
    storage::save_file(path,input.garage);
    storage::save_file((folder/name).string(),gt3r::Bytes(game.size()));
    rejects([&]{read(folder);});
    storage::save_file((folder/name).string(),game);
    check(read(folder)==expected,"Restore valid pair");
}

void preserved_files(const ps2::Rider& original,const ps2::Rider& edited,const tt::Release& release) {
    // The only editable option is the ending unlock. Include the
    // release-specific tail with the language, game zone and controls.
    check(original.payload.size()==edited.payload.size() &&
          std::equal(original.payload.begin()+0x23f20,original.payload.begin()+0x25088,edited.payload.begin()+0x23f20) &&
          std::equal(original.payload.begin()+0x2508c,original.payload.end(),edited.payload.begin()+0x2508c),
          "PS2 options changed");
    const auto before=gt3r::ps2::read_card(original.image);
    const auto after=gt3r::ps2::read_card(edited.image);
    check(before.size()==after.size(),"Card directory count");
    const string name=release.card+"GAMEDATA";
    for(size_t i=0;i<before.size();++i) {
        const auto& a=before[i];
        const auto& b=after[i];
        check(a.name==b.name && a.time==b.time && a.files.size()==b.files.size(),"Card directory changed");
        for(size_t j=0;j<a.files.size();++j) {
            const auto& f=a.files[j];
            const auto& g=b.files[j];
            check(f.name==g.name && f.data.size()==g.data.size(),"Card file changed size or name");
            if(a.name!=name || (f.name!=name && f.name!="garage"))
                check(f.data==g.data,"Unrelated card file changed");
        }
    }
}

// A different release can have exactly the same file sizes and even a
// matching garage. Neither the directory order nor a renamed save may
// cause us to read or update that release's rider.
void mixed_card(const ps2::Rider& input,const Events& book,gt4r::db::SpecDb& db,const string& output) {
    const string name=book.release.card+"GAMEDATA";
    std::vector<gt3r::ps2::McDir> dirs;
    for(auto& d:gt3r::ps2::read_card(input.image))if(d.name==name)dirs.push_back(std::move(d));
    check(dirs.size()==1,"Expected one matching TT save");
    for(const auto& other:tt::releases)if(other.key!=book.release.key) {
        auto d=dirs.back();
        d.name=other.card+"GAMEDATA";
        for(auto& file:d.files)if(file.name==name)file.name=d.name;
        const auto renamed=gt3r::ps2::make_card({d});
        rejects([&]{ps2::parse_image(renamed,other);});
        rejects([&]{ps2::parse_image(renamed,book.release);});
        dirs.insert(dirs.begin(),std::move(d));
    }
    auto bytes=gt3r::ps2::make_card(dirs);
    auto mixed=ps2::parse_image(bytes,book.release);
    mixed.image=std::move(bytes);
    auto rider=import_card_rider(mixed,book,db);
    rider.ending=!rider.ending;
    const auto where=std::filesystem::path(output)/"mixed";
    const auto saved=ps2::save_copy(mixed,rider,book,db,where.string());
    const auto result=ps2::read((where/saved).string(),book.release);
    preserved_files(mixed,result,book.release);
    check(import_card_rider(result,book,db).ending==rider.ending,"Edited the wrong save");
    mixed.product.clear();
    rejects([&]{import_card_rider(mixed,book,db);});
    rejects([&]{ps2::save_copy(mixed,rider,book,db,where.string());});
}

void card_edits(const string& image,const string& output,const Events& book,gt4r::db::SpecDb& db) {
    const auto input=ps2::read(image,book.release);
    const auto imported=import_card_rider(input,book,db);
    check(imported.region==book.release.region && input.product==book.release.key,"Imported rider release");
    Saves slots(output,book);
    check(slots.list().empty() && !input.image.empty(),"Use a card image and an empty test directory");
    extracted_save(input,book,db,output);
    mixed_card(input,book,db,output);
    RiderEdit draft(slots,imported);
    auto copy=[&] {
        const auto name=ps2::save_copy(input,draft.rider,book,db,output);
        return (std::filesystem::path(output)/name).string();
    };
    const auto first=copy();
    check(ps2::read(first,book.release).image==input.image,"Unchanged card was rewritten");
    const auto renamed=first+".bin";
    check(!ps2::save_path(renamed) && storage::create_file(renamed,input.image) && ps2::save_path(renamed) &&
          ps2::read(renamed,book.release).image==input.image,"A card with another name");
    if(const auto* sibling=ps2::counterpart(book.release)) {
        const auto away=ps2::read(first,*sibling);
        check(away.product==book.release.key && away.image.empty(),"Card of the other region");
    }
    draft.open_school(true);
    const auto practice=copy();
    auto read=import_card_rider(practice,book,db);
    check(practice!=first && read.license()>=3 && read.result(book.test(4,9)).medal &&
          read.result(book.test(4,10)).medal==imported.result(book.test(4,10)).medal &&
          read.rankings==imported.rankings && read.days==imported.days,"School copy changed times or days");
    draft.promote(3);
    draft.license_time(book.test(1,1),book.event(book.test(1,1)).data.target_ms[0]);
    draft.height(177);
    draft.rider.name="TT Rider";
    draft.rider.ending=true;
    const auto edited=copy();
    read=import_card_rider(edited,book,db);
    check(read.name=="TT Rider" && read.height==177 && read.ending && read.rankings==draft.rider.rankings &&
          read.class_medal(4)==3,"PS2 copy lost edits");
    // Switch to a newly added color, edit a parked bike too, and
    // preserve the original paint and settings behind the switch.
    auto& p=draft.rider;
    p.cup={};
    const string bike="yamaha_tmax_rm_05",parked="aprilia_rsv1000r_factory_rm_05";
    draft.grant(bike,3);
    draft.select(bike,3);
    draft.favorite(bike,true);
    draft.favorite(parked,true);
    draft.fill_garage();
    for(const auto& [model,vehicle]:book.bikes)draft.arcade(model,true);
    auto settings=[&](const string& model,Owned& b) {
        b.plate=37;
        b.slot=1;
        for(int i=0;i<3;++i) {
            auto& sheet=b.setups[i];
            auto controls=sheet_controls(db,model,sheet);
            int k=0;
            for(const auto& c:controls)if(c.low<c.high && k++==i) {
                sheet=c.change(c.value==c.high?c.low:c.high);
                break;
            }
            check(sheet!=Tune{},"No setting to change on "+model);
        }
    };
    settings(bike,p.garage.at(bike).at(3));
    settings(parked,p.garage.at(parked).at(0));
    draft.kit();
    draft.race(book.challenges.front(),1);
    draft.race(book.series.front().rounds.front(),2);
    p.rank_counts[2]+=1;
    p.prize_bikes+=2;
    p.aspec_distance+=10003;
    p.bspec_distance+=9004;
    p.days+=3;
    for(const auto& [name,top]:imported.course_times)draft.remove_time(name,top.size()-1);
    const auto full=copy();
    const auto full_card=ps2::read(full,book.release);
    check(gt3r::rd32(full_card.payload,0x270)==1,"PS2 calendar did not advance");
    preserved_files(input,full_card,book.release);
    read=import_card_rider(full_card,book,db);
    check(read.garage.size()==book.bikes.size() && read.riding().ride_rank==0 &&
          read.riding().plate==37 && read.riding().slot==1 &&
          read.riding().setups==p.riding().setups && read.favorite_bikes==p.favorite_bikes &&
          read.arcade_unlocks==p.arcade_unlocks && read.cup.series.empty(),"PS2 garage expansion");
    auto parked_slot=read.garage.at(parked).at(0).place;
    check(read.garage.at(parked).at(0).setups==p.garage.at(parked).at(0).setups &&
          full_card.stored_bike(parked_slot).size()==ps2::record_size,"Stored PS2 garage bike");
    check(read.garage.at(imported.selected).at(imported.selected_paint).setups==imported.riding().setups,
          "Existing motorcycle lost settings after switch");
    RiderEdit shrink(slots,read);
    shrink.select(parked,0);
    shrink.rider.days=0;
    shrink.rider.last_day={};
    shrink.favorite(bike,false);
    shrink.remove(bike,3);
    for(const auto& model:read.arcade_unlocks)shrink.arcade(model,false);
    const auto reduced=ps2::save_copy(full_card,shrink.rider,book,db,output);
    const auto reduced_card=ps2::read((std::filesystem::path(output)/reduced).string(),book.release);
    check(!gt3r::rd32(reduced_card.payload,0x270),"PS2 calendar did not reset");
    preserved_files(input,reduced_card,book.release);
    const auto switched=import_card_rider(reduced_card,book,db);
    check(switched.riding().place==parked_slot && switched.riding().ride_rank==0 &&
          !switched.owns(bike,3) && switched.arcade_unlocks.empty() &&
          !std::count(switched.favorite_bikes.begin(),switched.favorite_bikes.end(),bike) &&
          switched.riding().setups==p.garage.at(parked).at(0).setups,"PS2 garage switch and removal");
    auto broken=full_card;
    constexpr auto stride=gt4r::save::slot_size(ps2::record_size);
    std::fill_n(broken.garage.begin()+64+stride*parked_slot,stride,0);
    rejects([&]{import_card_rider(broken,book,db);});
    check(ps2::read(first,book.release).image==input.image && ps2::read(image,book.release).image==input.image,"Input card changed");
    check(slots.list().empty(),"PS2 copy created a native slot");
    std::cout<<"practice="<<practice<<" edited="<<edited<<'\n';
}
}
// A mod bike's own challenge in TT Mode: copied from the donor's, won, put in
// the garage, and kept while the mod is away.
void mod_challenge(const gt3r::Volume& v,const Events& plain,const string& dir) {
    const string label="honda_test_challenge_05",key="ttc01_"+label;
    const auto folder=dir+"/bikes";
    std::filesystem::create_directories(folder);
    const auto file=folder+"/"+label+".ini";
    const auto add=[&](const string& career) {
        const string ini="[bike]\nlabel = "+label+"\nname = Test Challenge\nmaker = honda\ndonor = honda_cbr600rr_05\n"+career;
        gt3r::write_host_file(file,gt3r::Bytes(ini.begin(),ini.end()));
        return gt4r::db::SpecDb([&v,file](const string& path)->std::optional<gt3r::Bytes> {
            if(path=="mods/.cars") {
                const auto line="tt_test\t"+file+"\n";
                return gt3r::Bytes(line.begin(),line.end());
            }
            if(auto* e=v.find(path))return v.read(*e);
            return {};
        },[&v](const string& path){return v.list_dir(path);},gt4r::db::names_language(tt::release_for_volume(v).language));
    };
    const auto read=[&](const string& path)->std::optional<gt3r::Bytes> {
        if(auto* e=v.find(path))return v.read(*e);
        return {};
    };
    auto db=add("[career]\ncourse = tt_mini\nlaps = 4\n");
    Events book(db,read);
    const auto& from=plain.event("ttc01_honda_cbr600rr_05");
    const auto& own=book.event(key);
    check(tt::mods::challenge(db,label) && !tt::mods::challenge(db,"honda_nothing"),"Mod challenge lookup");
    check(own.mod && own.challenge() && own.level==from.level && own.grid.size()==from.grid.size(),"Mod challenge copies the donor's");
    check(own.grid.front().car==label && own.grid.back().car==from.grid.back().car,"Mod challenge riders");
    check(own.data.course=="tt_mini" && own.data.laps==4,"Mod challenge course and laps");
    check(!book.event("ttc01_honda_cbr600rr_05").mod && book.event("ttc01_honda_cbr600rr_05").unit==from.unit,"Disc challenge unchanged");
    const auto* arcade=db.labels("ARCADEINFO_NORMAL");
    const auto arcade_id=arcade?arcade->id(label):std::nullopt;
    const auto entries=arcade_id?db.table("ARCADEINFO_NORMAL")->row(*arcade_id):gt3r::ByteSpan{};
    check(entries.size()>=32 && db.labels("RACE")->id(key)==gt3r::rd32(entries,24),"Challenge page opens the mod's own race");
    check(book.challenges.size()==plain.challenges.size()+1 && book.prizes.size()==plain.prizes.size()+1,"Mod challenge lists");
    check(book.licenses==plain.licenses && !book.prizes[plain.prizes.size()-1].mod && book.prizes.back().mod,"Disc prizes keep their numbers");

    auto p=Progress::fresh(book);
    for(const auto& test:book.licenses) {
        auto& r=p.records[test];
        r.place=r.medal=1;
    }
    const auto received=p.received;
    p.finish(book,victory(own));
    check(p.result(key).place==1 && p.owns(label,0) && p.received==received,"Mod challenge win");
    const auto text=p.encode();
    check(Progress::decode(book,text).encode()==text,"Mod challenge in the rider file");
    const auto away=Progress::decode(plain,text);
    check(!away.garage.contains(label) && away.encode().find(key)!=string::npos,"Rider without the mod");
    const auto back=Progress::decode(book,away.encode());
    check(back.owns(label,0) && back.result(key).place==1,"Mod bike back with its challenge");

    auto none=add("[career]\nchallenge = no\n");
    check(!Events(none,read).contains(key),"Mod bike without a challenge");
    auto lost=add("[career]\ncourse = no_such_course\n");
    check(!tt::mods::challenge(lost,label) && !Events(lost,read).contains(key),"Challenge on a missing course");
    std::filesystem::remove_all(folder);
}

// A GT4 course mod's names for courses: TT's own version, and nothing in place of one it lacks.
void gt4_courses(gt3r::Volume& v) {
    const gt3r::Vfs files(&v);
    for(const string ext:{"",".ad"}) {
        const auto own=files.read("crs/tt_autumn"+ext);
        check(own && files.read("crs/autumn"+ext)==own,"Autumn Ring by its GT4 name");
        check(!files.read("crs/sarthe"+ext),"A course only GT4 has");
    }
    check(files.source_of("crs/autumn")=="disc" && files.source_of("crs/sarthe").empty(),"Course sources");
}

// With a GT4 disc beside TT's: its own courses by their names, no photo location and no second version of TT's.
void gt4_disc(gt3r::Volume& v,const string& iso) {
    tt::gt4::use(iso);
    check(tt::gt4::problem().empty(),tt::gt4::problem());
    const gt3r::Vfs files(&v);
    gt4r::db::SpecDb db([&](const string& path){return files.read(path);},[&](const string& dir){return files.list_dir(dir);},
                        gt4r::db::names_language(tt::release_for_volume(v).language));
    size_t n=0;
    for(const auto& c:db.mod_courses()) {
        check(c.id && c.error.empty() && !c.label.starts_with("ss_") && c.name!=c.label,"GT4 course "+c.label);
        check(!db.labels("COURSE")->id("tt_"+c.label),c.label+" twice");
        check(files.exists("crs/"+c.label) && files.source_of("crs/"+c.label).empty(),c.label+" on the GT4 disc");
        ++n;
    }
    check(n>=40 && db.mod_course("sarthe") && db.mod_course("r_autumn"),"GT4's courses: "+std::to_string(n));
    for(auto label:{"grandcanyon","icerace","r_yosemite_dirt","testcourse_100m"})check(!db.mod_course(label),string(label)+" is no road course");
    const auto& format=gt4r::net::gt4_course_format();
    const auto one=gt3r::game::build_course_package(files,format,"sarthe");
    check(one.blob.size()<400 && one.blob==gt3r::game::build_course_package(files,format,"sarthe").blob,"Only a check of a GT4 course is sent");
    std::cout<<n<<" courses from the GT4 disc\n";
    tt::gt4::use("");
    check(!files.exists("crs/sarthe"),"Forgotten GT4 disc");
}

int main(int argc,char** argv)try {
    if(argc==2 && string(argv[1])=="--releases") {
        releases();
        return 0;
    }
    const bool import_card=argc==5 && string(argv[2])=="--import-card";
    const bool card=argc==5 && string(argv[2])=="--card";
    const bool gt4=argc==4 && string(argv[2])=="--gt4";
    if(!import_card && !card && !gt4 && (argc<2 || argc>3))
        throw FormatError("usage: tt_tour_test DISC [--import-card PS2_SAVE | --card PS2_CARD] [empty temporary directory]");
    auto file=gt3r::File::open(argv[1]);
    auto image=tt::mount(*file);
    gt3r::Volume v(image,0,image.size(),"TT.VOL");
    auto db=tt::database(v);
    gt4_courses(v);
    if(gt4) {
        gt4_disc(v,argv[3]);
        return 0;
    }
    tt::tour::Events book(db,tt::volume_reader(v));
    if(card) {
        card_edits(argv[3],argv[4],book,db);
        return 0;
    }
    if(import_card) {
        Saves slots(argv[4],book);
        check(slots.list().empty(),"Expected empty test directory");
        RiderEdit editor(slots,import_card_rider(argv[3],book,db));
        check(!editor.changed() && editor.slot().empty() && slots.list().empty(),"Import wrote a rider");
        check(editor.save().empty() && !editor.slot().empty(),"Save PS2 rider as a new slot");
        auto restored=slots.load(editor.slot());
        check(restored.encode()==editor.rider.encode(),"PS2 import changed on save");
        std::cout<<"days="<<restored.days<<" bike="<<restored.selected<<" paint="<<restored.selected_paint
                 <<" garage="<<restored.bike_count()<<" closet="<<restored.closet.size()
                 <<" rankings="<<restored.rankings.size()<<" license="<<restored.license()<<'\n';
        return 0;
    }
    test_card_profile(db,book);
    starting_grids(db,book);
    editor_sheets(db,book);
    if(argc==3)mod_challenge(v,book,argv[2]);
    test(book,argc==3?argv[2]:"");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
