#include "tt/rider_card.h"
#include "tt/tuning.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

namespace tt::tour {
namespace {
using namespace gt3r;
using std::string;
using gt4r::menu::GameState;
constexpr u32 no_time=359999999;

void require(bool test,const char* message) {
    if(!test)throw FormatError(message);
}

// Event results are stored by position in the game's own RACE table. The
// tables of the US and European games share their row numbers, except for
// each game's 40 School tests and two rows only Europe has. Rebuild the
// other game's order from this disc's rows (docs/specs/awards.md).
constexpr u32 us_tests=4572,eu_tests=4618;
constexpr u32 only_europe[]{4558,4563};
std::map<size_t,size_t> other_units(const Events& book,gt4r::db::SpecDb& db) {
    const bool us=book.release.zone=="US";
    const u32 own=us?us_tests:eu_tests,other=us?eu_tests:us_tests;
    std::vector<u32> rows;
    std::set<u32> order;
    for(const auto id:db.table("RACE")->ids()) {
        rows.push_back(u32(id));
        if(id<own || id>=own+40)order.insert(u32(id));
    }
    for(u32 id:only_europe) {
        if(us)order.insert(id);
        else order.erase(id);
    }
    for(u32 i=0;i<40;++i)order.insert(other+i);
    std::map<u32,size_t> position;
    for(u32 id:order)position.emplace(id,position.size());
    std::map<size_t,size_t> units;
    for(size_t i=0;i<book.licenses.size();++i) {
        const auto unit=book.event(book.licenses[i]).unit;
        require(i<40 && rows.at(unit)==own+i,"Unexpected School order on this disc");
        units[unit]=position.at(other+u32(i));
    }
    for(size_t unit=0;unit<rows.size();++unit)
        if(const auto at=position.find(rows[unit]);at!=position.end())units.emplace(unit,at->second);
    return units;
}

struct Profile {
    ByteSpan data;
    const Events& book;
    gt4r::db::SpecDb& db;
    Progress p;
    // A save of the other game. It can hold a few bikes and items this
    // disc does not have, which stay behind.
    bool foreign=false;
    std::map<size_t,size_t> units;
    bool known(u32 id) const {
        const auto* table=db.labels("GENERIC_CAR");
        const auto* label=table?table->label(id):nullptr;
        return label && book.bikes.contains(*label);
    }
    bool skips(u32 id) const {return foreign && !known(id);}
    u32 word(size_t offset) const {return rd32(data,offset);}
    u64 wide(size_t offset) const {return rd64(data,offset);}
    string bike(u32 id) const {
        const auto* table=db.labels("GENERIC_CAR");
        const auto* label=table?table->label(id):nullptr;
        require(label && book.bikes.contains(*label),"Unknown TT motorcycle in TT save");
        return *label;
    }
    void header() {
        const auto name=data.subspan(8,32);
        auto end=std::find(name.begin(),name.end(),0);
        require(end!=name.begin() && end!=name.end(),"Invalid rider name in TT save");
        p.name=string(name.begin(),end);
        // getTotalPrizeCars, getTotalRankCount and the two distance getters.
        p.prize_bikes=word(0x50);
        for(size_t i=0;i<p.rank_counts.size();++i)p.rank_counts[i]=word(0x54+4*i);
        p.aspec_distance=read_le<s64>(data,0x70);
        p.bspec_distance=read_le<s64>(data,0x78);
        const u32 date=word(0x1dd0c);
        require(date>=GameState::kFirstDay,"Invalid TT calendar date");
        p.days=date-GameState::kFirstDay;
        if(p.days) {
            const auto day=data.subspan(0x1dd28,16);
            auto& d=p.last_day;
            d.type=day[0];d.b1=day[1];d.b2=day[2];d.b3=day[3];
            d.word=rd32(day,4);d.code=rd64(day,8);
        }
    }
    void result(const string& key) {
        const auto& e=book.event(key);
        auto unit=e.unit;
        if(foreign) {
            const auto at=units.find(unit);
            if(at==units.end())return;
            unit=at->second;
        }
        require(unit<768,"Unexpected TT race result index");
        const u32 bits=word(0x84a4+4*unit);
        const unsigned type=bits&15,best=bits>>4&15;
        if(!type)return;
        require(type==(e.test()?1u:e.challenge()?3u:2u),"Wrong TT event type in TT save");
        auto& row=p.records[key];
        row.present=int(bits>>8&15);
        row.spot=int(bits>>12&15);
        if(e.test()) {
            require(best>=9 && best<=11,"Unknown School medal in TT save");
            row.medal=12-int(best);
            row.place=1;
        } else if(best<4)row.place=1+int(best);
    }
    void results() {
        require(book.licenses.size()==40,"Unrecognized TT School");
        for(size_t i=0;i<book.licenses.size();++i) {
            const auto& key=book.licenses[i];
            result(key);
            const auto at=0x1dd5c+i*gt4r::menu::kLicenseUnit;
            for(size_t j=0;j<10;++j) {
                const auto row=at+44*j;
                const auto ms=word(row);
                if(ms==no_time)break;
                const auto medal=data[row+8];
                require(ms && ms<no_time && medal>=9 && medal<=11,"Invalid School ranking in TT save");
                auto& times=p.rankings[key];
                require(times.empty() || times.back().ms<=ms,"Unsorted School times");
                times.push_back({ms,word(row+4),12-int(medal)});
                if(!j)p.records[key].best=ms;
            }
        }
        for(const auto& key:book.challenges)if(!book.event(key).mod)result(key);
        for(const auto& series:book.series) {
            for(const auto& key:series.rounds)result(key);
            if(!series.championship.empty())result(series.championship);
        }
        // The two games number their prizes differently. Each one is
        // handed out right after the ride that earns it, so the results
        // tell which prizes the rider has seen.
        for(size_t i=0;i<book.prizes.size();++i) {
            const auto& prize=book.prizes[i];
            if(prize.mod)continue;
            const bool school=prize.event.size()==3 && prize.event.starts_with("lt");
            const bool shown=foreign
                ?prize.earned(p.result(prize.event).place,school?p.class_medal(prize.event.back()-'0'):0)
                :(word(0x1dbdc+4*(i/32)) & (1u<<(i%32)))!=0;
            if(shown)p.displayed.insert(int(i));
        }
        // TT stores presentation flags. These rows are known to have
        // qualified already. Never infer delivery from the medal alone.
        p.received=p.displayed;
    }
    void outfits() {
        // 402148, 4021A8 and 4021E8..402218. Each profile set has
        // four independent entries and a separate selected index.
        require(word(0x23400)==4 && word(0x23f84)==4 && word(0x23404)<4 && word(0x23f88)<4,
                "Invalid rider preset in TT save");
        p.fitting=int(word(0x23404));
        p.style=int(word(0x23f88));
        for(size_t i=0;i<4;++i) {
            const auto style=0x23f8c+0x34*i;
            const auto raw=riding::read_indices(data.subspan(style+4));
            require(raw.type<=3,"Invalid riding form in TT save");
            p.forms[i]=riding::form(raw);
            p.presets[i]=raw.type;
            if(int(i)==p.style)p.height=data[style+0x24];
        }
        require(p.height>=160 && p.height<=190,"Invalid TT rider height");
        for(size_t i=0;i<4;++i) {
            const auto outfit=0x23408+0x54*i;
            std::array<u32,6> parts{};
            for(size_t j=0;j<parts.size();++j) {
                const auto id=word(outfit+0x38+4*j);
                if(!id || id==0xffffffff)continue;
                const auto it=book.equipment_ids.find(id);
                if(foreign && it==book.equipment_ids.end())continue;
                require(it!=book.equipment_ids.end() && book.gear.at(it->second).kind==int(j+1),
                        "Unrecognized TT outfit in TT save");
                parts[j]=id;
            }
            // Without its suit an outfit keeps the new rider's clothes.
            if(foreign && !parts[1] && !parts[2])continue;
            require((!parts[1])!=(!parts[2]),"Missing TT suit or jacket");
            auto& g=p.outfits[i];
            g=Gear::from_items(book,parts);
            g.height=p.height;
            g.form=p.forms[p.style];
        }
        p.gear=p.outfits[p.fitting];
        auto items=[&](size_t offset,std::set<string>& out) {
            auto n=word(offset+16);
            require(n<=320,"Invalid TT equipment list");
            for(size_t i=0;i<n;++i) {
                const auto item=book.equipment_ids.find(word(offset+20+4*i));
                if(foreign && item==book.equipment_ids.end())continue;
                require(item!=book.equipment_ids.end() && out.insert(item->second).second,
                        "Invalid TT closet item");
            }
        };
        items(0x23558,p.closet);
        items(0x23a6c,p.new_items);
        for(const auto& item:p.new_items)require(p.closet.contains(item),"Missing new TT closet item");
    }
    void garage(const ps2::Rider& card) {
        const u32 riding=word(0x260+0x8210);
        require(riding<1000,"Select a motorcycle in TT Mode before importing");
        // 3FB288, 3FB678 and 3FBC08. Retrieve identity and history from
        // the 1,000 in-memory summaries without following any storage links.
        for(unsigned i=0;i<1000;++i) {
            const auto entry=0x268+32*i;
            const u32 flags=word(entry+8);
            if(!(flags&1) || skips(word(entry)))continue;
            const auto label=bike(word(entry));
            const int paint=int((flags>>2)&127);
            require(paint<book.bikes.at(label).paints && !p.owns(label,paint),"Unexpected TT garage color");
            auto& b=p.garage[label][paint];
            b.place=int(i);
            b.acquired=GameState::kFirstDay+(word(entry+16)&0xffffff);
            b.km=word(entry+20);
            const u32 rank=word(entry+24);
            b.ride_rank=int(rank&1023);
            const int plate=int(rank>>10&127);
            if(plate<=104)b.plate=plate;
            // 3FB8B8 retains one complete CarGarage in the profile.
            // The card stores other machines separately by garage slot.
            Bytes stored;
            ByteSpan record;
            if(i==riding) {
                p.selected=label;
                p.selected_paint=paint;
                record=data.subspan(0x7f70,ps2::record_size);
            } else if(flags&2) {
                // 3FBAC0 builds a never-ridden machine from the summary
                // on demand. Read a slot only when TT marked it stored.
                stored=card.stored_bike(i);
                record=stored;
            } else continue;
            require(rd32(record,0x4d0)<3,"Invalid TT setup sheet");
            b.slot=int(rd32(record,0x4d0));
            auto stock=stock_bike(db,label);
            for(int slot=0;slot<3;++slot) {
                gt4r::sim::Equipment eq;
                const size_t at=slot*0x190;
                require(rd32(record,at)==word(entry),"TT garage setup belongs to a different motorcycle");
                require(record[at+0x18]==paint,"TT garage paint does not match its setup");
                std::copy_n(record.begin()+at,eq.bytes.size(),eq.bytes.begin());
                b.setups[slot]=changes(db,stock,eq);
                if(slot==b.slot) {
                    const auto number=eq.bytes[NumberPlate];
                    b.plate=number<=104?int(number):-1;
                }
            }
        }
        if(foreign && p.selected.empty() && !p.garage.empty()) {
            p.selected=p.garage.begin()->first;
            p.selected_paint=p.garage.begin()->second.begin()->first;
        }
        require(!p.selected.empty(),"No selected TT Mode motorcycle");
        for(size_t i=0;i<1024;++i) {
            const auto at=0x1b5b0+i*8;
            if(wide(at)==~u64(0) || skips(word(at)))continue;
            auto label=bike(word(at));
            if(!book.arcade_start.contains(label))p.arcade_unlocks.insert(label);
        }
    }
    string course(u64 code) const {
        for(const auto& [label,id]:book.course_ids)
            if(code==((u64(0x22)<<32)|id))return label;
        throw FormatError("Unknown TT course in TT save");
    }
    void records() {
        for(size_t i=0;i<128;++i) {
            const auto unit=0x90b8+i*gt4r::menu::kCourseUnit;
            if(wide(unit)==~u64(0) || word(unit+8)==no_time)continue;
            auto& top=p.course_times[course(wide(unit))];
            require(top.empty(),"Duplicate course in TT save");
            for(size_t j=0;j<10;++j) {
                const auto at=unit+8+j*0x30;
                const auto ms=word(at);
                if(ms==no_time)break;
                require(ms && ms<no_time && (top.empty() || ms>=top.back().ms),"Invalid TT lap time");
                if(!skips(word(at+8)))top.push_back({ms,word(at+4),bike(word(at+8))});
            }
            if(top.empty())p.course_times.erase(course(wide(unit)));
        }
        for(size_t offset:{0x1d9b8,0x1dac8}) {
            const auto n=word(offset+12);
            require(n<=30,"Invalid TT favorites list");
            for(unsigned j=0;j<n;++j) {
                const auto at=offset+16+8*j;
                if(word(at+4)==0x22)p.favorite_courses.push_back(course(wide(at)));
                else if(!skips(word(at)))p.favorite_bikes.push_back(bike(word(at)));
            }
        }
    }
    Progress read(const ps2::Rider& card) {
        p.region=book.release.region;
        p.ending=card.ending;
        header();
        results();
        outfits();
        garage(card);
        // A series whose rivals or bike this disc lacks cannot continue.
        const auto before=p;
        try {
            ps2::restore_championship(data.subspan(0x1dc50,0x90),p,book,db);
        } catch(const FormatError&) {
            if(!foreign)throw;
            p=before;
        }
        records();
        const auto bytes=p.encode();
        auto result=Progress::decode(book,bytes);
        require(result.encode()==bytes,"The imported rider cannot be saved without changing its values");
        return result;
    }
};
} // namespace

void ps2::restore_championship(ByteSpan data,Progress& p,const Events& book,gt4r::db::SpecDb& db) {
    require(data.size()==0x90,"Invalid TT championship record");
    // 111DC8 tests a single byte. 112290 clears it on retire,
    // leaving the previous round, name and field intact.
    const auto active=data[0x28];
    if(!active)return;
    require(active==1,"Invalid TT championship status");
    const auto name=data.subspan(8,32);
    const auto end=std::find(name.begin(),name.end(),0);
    require(end!=name.begin() && end!=name.end(),"Missing TT championship name");
    const string key(name.begin(),end);
    const auto series=std::find_if(book.series.begin(),book.series.end(),
        [&](const auto& row){return row.championship==key;});
    require(series!=book.series.end(),"Unknown TT championship");
    // 3497E8 keeps a zero-based current and final index. 349AC8
    // constructs the next race name using current + 1.
    const size_t round=data[0x29],last=data[0x2a];
    require(round<=last && last+1==series->rounds.size(),"Invalid TT championship round");
    const auto& race=book.event(series->rounds.at(round));
    const auto seats=book.event(key).data.grid;
    require(seats>0 && seats<=4 && race.data.grid==seats,"Invalid TT championship field");
    // 112240 writes six 10h records. Only active riders enter
    // the next grid. 112130 restores rivals via 40BE90 and the
    // player via the current garage sheet (111E50).
    List riders;
    std::vector<int> paints,points;
    for(int i=0;i<seats;++i) {
        const auto row=0x30+i*16;
        const auto id=rd32(data,row),table=rd32(data,row+4);
        const auto paint=rd32(data,row+8),score=rd32(data,row+12);
        if(!i) {
            const auto* table_ids=db.labels("GENERIC_CAR");
            require(table==0 && table_ids && table_ids->id(p.selected)==id && paint==u32(p.selected_paint),
                    "Championship rider does not match the selected bike");
            riders.push_back(p.selected);
        } else {
            const auto rival=std::find_if(race.grid.begin(),race.grid.end(),
                [&](const auto& entry){return entry.enemy_id==id;});
            require(table==38 && rival!=race.grid.end(),"Unknown TT championship opponent");
            riders.push_back(rival->car);
        }
        require(paint<u32(book.bikes.at(riders.back()).paints),"Invalid TT championship paint");
        require(score<=round*Championship::points_for(1),"Invalid TT championship points");
        paints.push_back(int(paint));
        points.push_back(int(score));
    }
    p.enter(book,series->id,riders,std::move(paints));
    p.cup.round=round;
    p.cup.points=std::move(points);
}

Progress import_card_rider(const string& path,const Events& book,gt4r::db::SpecDb& db) {
    return import_card_rider(ps2::read(path,book.release),book,db);
}

Progress import_card_rider(const ps2::Rider& card,const Events& book,gt4r::db::SpecDb& db) {
    const auto* other=ps2::counterpart(book.release);
    const bool foreign=other && card.product==other->key;
    require((foreign || card.product==book.release.key) && release_for_database(db).key==book.release.key,
            "Open the matching Tourist Trophy disc for this memory card.");
    require(card.profile.size()==ps2::profile_size,"Incomplete TT rider profile");
    Profile view{card.profile,book,db,{},foreign,foreign?other_units(book,db):std::map<size_t,size_t>{}};
    return view.read(card);
}
} // namespace tt::tour
