#include "tt/progress.h"
#include <algorithm>
#include <array>
#include <numeric>

namespace tt::tour {
using gt3r::FormatError;
using std::string;

u32 Result::unit(const Event& event) const {
    const u32 type=event.test()?(medal?1:0):event.challenge()?(place==1?3:0):place?2:0;
    const u32 best=!type?15:event.test()?12-medal:place-1;
    return type | best<<4 | u32(present)<<8 | u32(spot)<<12;
}

Gear Gear::from_items(const Events& book,const std::array<u32,6>& items) {
    auto model=[&](u32 id) {
        const auto it=book.equipment_ids.find(id);
        return it!=book.equipment_ids.end()?it->second:string{};
    };
    Gear g;
    if(auto suit=model(items[1]?items[1]:items[2]);!suit.empty())g.suit=suit;
    g.helmet=model(items[0]);
    g.pants=model(items[3]);
    g.gloves=model(items[4]);
    g.boots=model(items[5]);
    return g;
}

Progress Progress::fresh(const Release& release) {
    Progress p;
    p.region=release.region;
    p.selected="honda_forza_z_05";
    p.garage[p.selected][0]={};
    for(size_t i=0;i<p.forms.size();++i)
        p.forms[i]=riding::form(riding::preset(p.presets[i],p.height));
    p.gear.form=p.forms[p.style];
    return p;
}

// Boot.initRider fills four outfits from RIDER_SET, then adds the
// equipment in the regional boot list. A launcher-created rider skips Boot.
Progress Progress::fresh(const Events& book) {
    constexpr const char* defaults[]{"default_racing_a","default_racing_b","default_street_a","default_street_b"};
    auto p=fresh(book.release);
    for(size_t i=0;i<p.outfits.size();++i) {
        auto& g=p.outfits[i];
        g=Gear::from_items(book,book.rider_sets.at(defaults[i]));
        g.form=p.forms[p.style];
        for(const auto* part:{&g.suit,&g.helmet,&g.pants,&g.gloves,&g.boots})
            if(!part->empty())p.closet.insert(*part);
    }
    p.gear=p.outfits[p.fitting];
    p.closet.insert(book.starter_gear.begin(),book.starter_gear.end());
    return p;
}

size_t Progress::bike_count() const {
    size_t count=0;
    for(const auto& [label,colors]:garage)count+=colors.size();
    return count;
}
bool Progress::owns(const string& label,int paint) const {
    const auto entry=garage.find(label);
    return entry!=garage.end() && entry->second.contains(paint);
}

int Championship::points_for(int place,std::span<const int> scale) {
    // SCUS-97502 186440 -> 40F140. The selector is zero based.
    static constexpr int value[]{10,6,4,3,2,1};
    if(scale.empty())scale=value;
    return place>=1 && place<=int(scale.size())?scale[place-1]:0;
}

// In both a disc championship and a custom one, points belong to the
// entrant, even when the rider moves to another grid position next time.
void Championship::score(const Finish& f,std::span<const int> scale) {
    if(points.size()!=f.places.size())throw FormatError("Championship field has changed");
    for(size_t i=0;i<points.size();++i) {
        const auto finish=f.places[i];
        const int rank=f.failed?(i==0?0:finish-int(finish>f.places[0])):finish;
        points[i]+=points_for(rank,scale);
    }
}

// 3499E0 visits five opponent records, including unused zero slots.
// 349A18 uses a different comparison for the last-result unit.
int Championship::overall() const {
    const auto player=points.at(0);
    if(player<=0)return 6;
    return 1+int(std::count_if(points.begin()+1,points.end(),[&](int score){return score>=player;}));
}
int Championship::plate_place() const {
    const auto player=points.at(0);
    if(player<=0)return 0; // 1128D4 skips 10C970 entirely
    return 1+int(std::count_if(points.begin()+1,points.end(),[&](int score){return score>player;}));
}

Result Progress::result(const string& key) const {
    const auto i=records.find(key);
    return i!=records.end()?i->second:Result{};
}
int Progress::class_medal(int level) const {
    int earned=3;
    for(int i=1;i<=10;++i) earned=std::min(earned,result(license_key(region,level,i)).medal);
    return earned;
}
int Progress::license() const {
    int earned=0;
    while(earned<4 && class_medal(earned+1))++earned;
    return earned;
}
int Progress::cleared(const Events& events) const {
    int n=0;
    for(auto& key:events.licenses)n+=result(key).medal>0;
    for(auto& key:events.challenges)n+=result(key).place==1;
    for(auto& s:events.series) {
        for(auto& key:s.rounds)n+=result(key).place==1;
        if(!s.championship.empty()) n+=result(s.championship).place==1;
    }
    return n;
}

void Progress::enter(const Events& book,const string& series,const List& riders,std::vector<int> paints) {
    const auto& s=book.cup(series);
    if(s.championship.empty() || riders.empty() || riders.size()!=size_t(book.event(s.championship).data.grid))
        throw FormatError("Invalid championship grid");
    if(!cup.series.empty())throw FormatError("Finish or retire from the current series first");
    if(!garage.contains(riders[0]))throw FormatError("Choose an owned bike");
    for(const auto& id:riders)if(!book.bikes.contains(id))throw FormatError("Unknown bike in the grid");
    for(auto& k:s.rounds)if(!book.event(k).accepts(book.bikes.at(riders.front())))
        throw FormatError("Bike does not meet the entry requirements");
    if(paints.empty()) {
        paints.resize(riders.size());
        paints[0]=riders.front()==selected?selected_paint:garage.at(riders.front()).begin()->first;
    }
    if(paints.size()!=riders.size())throw FormatError("Invalid championship paint count");
    for(size_t i=0;i<riders.size();++i)
        if(paints[i]<0 || paints[i]>=book.bikes.at(riders[i]).paints)throw FormatError("Invalid championship paint");
    if(!owns(riders.front(),paints.front()))throw FormatError("Unowned championship bike color");
    selected=riders.front();
    selected_paint=paints.front();
    last_place=0;
    cup={series,riders,std::vector<int>(riders.size()),0,std::move(paints)};
    cup.plates[0]=riding().plate;
}
void Progress::note(const string& key,int place,u32 time,u32 lap,int medal) {
    auto& r=records[key];
    ++r.attempts;
    if(place && (!r.place || r.place>place)) r.place=place;
    if(time && (!r.best || r.best>time)) r.best=time;
    if(lap && (!r.lap || r.lap>lap))r.lap=lap;
    r.medal=std::max(r.medal,medal);
}
// PresentRoot's predicates take a one-based place or the lowest medal
// across a class. The caller chooses a pending or a saved result.
bool Reward::earned(int place,int level)const {
    return (condition=="license" && level>=1)
        || (condition=="all_silver" && level>=2)
        || (condition=="all_gold" && level>=3)
        || ((condition=="challenge" || condition=="win") && place==1)
        || (condition=="third" && place>0 && place<=3)
        || (condition=="finish" && place>0 && place<=6);
}
void Progress::prizes(const Events& book,const string& key,int paint,Award& win,Delivery delivery) {
    int id=-1;
    for(const auto& p:book.prizes) {
        ++id;
        const bool car=p.kind=="car" || p.kind=="specialcar";
        const bool repeatable=p.kind=="decken" || (car && p.condition!="all_gold");
        if(p.event!=key || (!repeatable && received.contains(id)))continue;
        const auto current=result(key).present;
        const auto place=current<8?current+1:0;
        const bool school=key.size()==3 && key.starts_with("lt");
        const int level=school?class_medal(key.back()-'0'):0;
        if(!p.earned(place,level))continue;
        if(car) {
            const auto& bike=book.bikes.at(p.item);
            const int color=p.condition=="challenge"?paint:p.paint;
            const bool missing=color<0?(!garage.contains(p.item) || garage.at(p.item).size()<size_t(bike.paints))
                                      :!owns(p.item,color);
            // Only the live script samples MRandom for an unspecified
            // color. The non-interactive collector uses the first paint.
            if(missing && delivery==Delivery::Menu)win.bikes.push_back(p.item);
            if(delivery==Delivery::Immediate && garage[p.item].try_emplace(std::max(0,color)).second) {
                win.bikes.push_back(p.item);
                ++prize_bikes;
                if(!book.arcade_start.contains(p.item))arcade_unlocks.insert(p.item);
                if(selected.empty()){selected=p.item;selected_paint=std::max(0,color);}
            }
        }
        if(!p.kit.empty()) {
            for(auto& item:p.kit)if(!closet.contains(item)) {
                win.gear.push_back(item);
                if(delivery==Delivery::Immediate){closet.insert(item);new_items.insert(item);}
            }
        } else if(p.kind=="movie") {
            // PresentRoot::get_movie grants the title item after the bike
            // and plate prompts. A pending podium can still be interrupted.
            win.unlocked_ending=true;
            if(delivery==Delivery::Immediate)ending=true;
        } else if(p.kind=="decken") {
            // PresentRoot::check_place is repeatable. Only SimplePane's
            // confirmation writes the garage. A declined offer is not a
            // permanent unlock and can be offered again in another series.
            if(last_place<1 || last_place>4 || !book.bikes.at(selected).variable_plate)continue;
            const int next=last_place+(p.item=="special"?100:0);
            if(riding().plate==next)continue;
            win.plate=next;
        }
        if(!p.mod)received.insert(id);
    }
}

Award Progress::finish(const Events& book,const Finish& f,bool championship,Delivery delivery) {
    const auto& event=book.event(f.key);
    if(f.places.empty() || f.places.size()!=size_t(event.data.grid) || !book.bikes.contains(f.bike))
        throw FormatError("Invalid race result");
    if(championship && (cup.series.empty() || cup.riders.size()!=f.places.size() ||
       cup.riders.front()!=f.bike || book.cup(cup.series).rounds.at(cup.round)!=f.key))
        throw FormatError("Wrong championship round");
    if(event.level>license())throw FormatError("License required");
    if(event.test() || event.challenge()) {
        if(event.grid.front().car!=f.bike)throw FormatError("Incorrect test bike");
        if(event.challenge() && (f.paint<0 || f.paint>=book.bikes.at(f.bike).paints))
            throw FormatError("Invalid Challenge paint");
    } else if(!garage.contains(f.bike) || !event.accepts(book.bikes.at(f.bike)))
        throw FormatError("Ineligible race entry");
    std::set<int> places;
    for(int i:f.places)if(i<1 || i>int(f.places.size()) || !places.insert(i).second)
        throw FormatError("Invalid finishing order");

    Award a;
    a.medal=f.failed?0:event.medal(f.elapsed);
    // 114BB4 tests R+88. The standings are sorted again after the
    // judgment, so a winning lead timer can leave the winner second.
    int place=f.places.front();
    if(f.failed)place=0;
    else if(event.challenge() && f.test_code!=-2)place=int(f.test_code>0);
    else if((event.timed() && !a.medal) || (event.challenge() && place!=1))place=0;
    a.win=place==1;
    ++starts;
    if(event.test() && f.elapsed && a.medal) {
        auto& top=rankings[f.key];
        auto it=std::find_if(top.begin(),top.end(),[&](auto& prev){return prev.ms>f.elapsed;});
        const auto now=std::time(nullptr);
        auto tm=std::localtime(&now);
        u32 date=tm?u32(tm->tm_year+1900)|(u32(tm->tm_mon+1)<<16)|(u32(tm->tm_mday)<<24):0;
        top.insert(it,LapTime{f.elapsed,date,a.medal});
        if(top.size()>10)top.pop_back();
    }
    if(a.win)++wins;
    note(f.key,place,place?f.elapsed:0,f.best,a.medal);
    auto& record=records.at(f.key);
    // 3F82E8 writes the supplied presentation result even if it isn't
    // a lifetime best. Its callers decide which attempts reach that write.
    if(event.test()) {
        // 10BD90 skips both this unit and the time ranking without a medal.
        if(a.medal) {
            record.present=12-a.medal;
            prizes(book,f.key.substr(2,3),f.paint,a,delivery);
        }
    } else if(event.challenge()) {
        // 114BB4..114BF8 writes a mission win only on success.
        if(a.win) {
            record.present=0;
            if(delivery==Delivery::Menu){challenge=f.key;challenge_paint=f.paint;}
            prizes(book,f.key,f.paint,a,delivery);
        }
    } else if(place && (championship || record.present==15 || !last_place || place<last_place)) {
        // 10F104 tests the best place in the current visit. A slower
        // second attempt must not throw away a pending first-place reward.
        record.present=place-1;
        if(!championship)last_place=place;
        prizes(book,f.key,f.paint,a,delivery);
    }
    if(championship) {
        cup.score(f);
        a.points=cup.points;
        const auto& s=book.cup(cup.series);
        if(++cup.round==s.rounds.size()) {
            a.overall=cup.overall();
            last_place=cup.plate_place();
            if(last_place) {
                note(s.championship,a.overall,0,0,0);
                records.at(s.championship).present=a.overall-1;
                prizes(book,s.championship,f.paint,a,delivery);
            }
            cup={};
        }
    }
    // 10EEB8 / 112340 / 112640. A ride writes a day even on
    // retirement. 11459C closes a license visit separately, while
    // Challenge (114BB4) writes neither a day nor a race tally.
    if(!event.test() && !event.challenge()) {
        const bool final=championship && cup.series.empty();
        const int tag=final && a.overall==1?0:championship && !final && f.failed?15:14;
        const auto lap=f.best && (!f.failed || final)?f.best:gt4r::menu::kNoTime;
        ++days;
        ++rank_counts.at(f.failed?0:f.places.front());
        last_day={3,gt3r::u8(f.failed?15:f.places.front()-1),gt3r::u8(tag),0,lap,
                  (gt3r::u64(0x23)<<32)|event.data.id};
        // 1128B0 also writes the round on retirement (-1, low nibble).
        if(final && f.failed)record.present=15;
    }
    return a;
}
} // namespace tt::tour
