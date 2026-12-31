#include "tt/storage.h"
#include "tt/rider_edit.h"
#include "base/file.h"
#include "platform/user_files.h"

#include <algorithm>
#include <cmath>
#include <cerrno>
#include <cstdio>
#include <filesystem>

namespace tt::tour {
namespace storage {
string setup(const Tune& t) {
    auto text=pack(t.front_spring,t.rear_spring,t.front_preload,t.rear_preload,t.front_compression,
        t.rear_compression,t.rear_rebound,t.gear,t.roller);
    return text+" / "+pack(t.front_rebound,t.front_brake,t.rear_brake,t.front_tire,t.rear_tire,t.exhaust,
        t.ratios[0],t.ratios[1],t.ratios[2],t.ratios[3],t.ratios[4],t.ratios[5],t.final,t.last_final);
}
Tune setup(const string& text) {
    Tune t;
    // Early rider slots and replays hold just the first nine settings.
    auto end=text.find('/');
    unpack(text.substr(0,end),t.front_spring,t.rear_spring,t.front_preload,t.rear_preload,t.front_compression,
        t.rear_compression,t.rear_rebound,t.gear,t.roller);
    if(end!=string::npos)
        unpack(text.substr(end+1),t.front_rebound,t.front_brake,t.rear_brake,t.front_tire,t.rear_tire,t.exhaust,
            t.ratios[0],t.ratios[1],t.ratios[2],t.ratios[3],t.ratios[4],t.ratios[5],t.final,t.last_final);
    for(int x:{t.front_spring,t.rear_spring,t.front_preload,t.rear_preload,t.front_compression,
        t.rear_compression,t.rear_rebound,t.gear,t.roller,t.front_rebound,t.front_brake,t.rear_brake})
        if(x<0 || x>255)throw FormatError("Invalid bike setting");
    if(t.front_tire<0 || t.front_tire>5 || t.rear_tire<0 || t.rear_tire>5 || t.exhaust<0 || t.exhaust>2)
        throw FormatError("Invalid motorcycle part");
    for(int x:{t.ratios[0],t.ratios[1],t.ratios[2],t.ratios[3],t.ratios[4],t.ratios[5],t.final,t.last_final})
        if(x<0 || x>32767)throw FormatError("Invalid ratio");
    return t;
}
string style(const Form& f) {
    return pack(f.knee,f.elbow,f.seat,f.level,f.head,f.lean,f.low,f.high,f.vertical,f.hang,f.twist,f.head_yaw);
}
Form style(const string& text) {
    Form f;
    // Older rider cards and films ended the profile at twist.
    std::istringstream row(text);
    row.imbue(std::locale::classic());
    if(!(row>>f.knee>>f.elbow>>f.seat>>f.level>>f.head>>f.lean>>f.low>>f.high>>f.vertical>>f.hang>>f.twist))
        throw FormatError("Incomplete riding form");
    row>>std::ws;
    if(!row.eof()) {
        if(!(row>>f.head_yaw) || !std::isfinite(f.head_yaw) || f.head_yaw<0 || f.head_yaw>1)
            throw FormatError("Invalid head turn");
        row>>std::ws;
        if(!row.eof())throw FormatError("Unexpected riding form data");
    }
    for(float n:{f.knee,f.elbow,f.seat,f.level,f.head,f.lean,f.low,f.high,f.vertical,f.hang,f.twist})
        if(!std::isfinite(n) || std::abs(n)>90)throw FormatError("Invalid riding form");
    if(f.hang<0 || f.hang>.5f || std::abs(f.seat)>.3f || std::abs(f.vertical)>.3f ||
       std::abs(f.knee)>2 || std::abs(f.elbow)>2 || std::abs(f.level)>2)
        throw FormatError("Riding form out of range");
    return f;
}
void outfit(IniDocument& d,const string& page,const Gear& g) {
    d.set(page,"suit",g.suit); d.set(page,"helmet",g.helmet);
    d.set(page,"gloves",g.gloves); d.set(page,"boots",g.boots);
    d.set(page,"style",style(g.form));
    d.set(page,"riding_type",pack(g.form.type));
    d.set(page,"pants",g.pants);
    d.set(page,"height",pack(g.height));
}
Gear outfit(const IniDocument& d,const string& page,const Events& events) {
    auto part=[&](const string& name,int kind) {
        auto k=d.get(page,name).value_or("");
        if(k.empty() && kind!=2)return k;
        const auto i=events.gear.find(k);
        if(i==events.gear.end() || (i->second.kind!=kind && !(kind==2 && i->second.kind==3)))
            throw FormatError("Unknown rider "+name);
        return k;
    };
    Gear g{part("suit",2),part("helmet",1),part("gloves",5),part("boots",6),style(d.get(page,"style").value_or("")),part("pants",4)};
    if(auto type=d.get(page,"riding_type"))unpack(*type,g.form.type);
    if(g.form.type<0 || g.form.type>3)throw FormatError("Invalid riding type");
    if(auto height=d.get(page,"height"))unpack(*height,g.height);
    if(g.height<120 || g.height>220)throw FormatError("Invalid rider height");
    if(events.gear.at(g.suit).kind==3 && g.pants.empty()) throw FormatError("Missing riding pants");
    return g;
}
void save_file(const string& path,gt3r::ByteSpan bytes) {
    auto temporary=path+".tmp";
    if(!gt3r::write_host_file(temporary,bytes) || !gt3r::host_rename(temporary,path)) {
        gt3r::host_remove(temporary);
        throw WriteError("Unable to write "+path);
    }
}
static gt3r::ByteSpan view(const string& text) {
    return {reinterpret_cast<const gt3r::u8*>(text.data()),text.size()};
}
string import_extension(const string& path) {
    // Android providers can return just a document number. Classify the
    // display name while keeping the original URI for File::open.
    const auto name=gt3r::platform::picked_file_name(path);
    const auto dot=name.rfind('.');
    return dot==string::npos || dot==0 ? string{} : gt3r::to_lower(name.substr(dot));
}
string text_file(const string& path) {
    const auto file=gt3r::File::open(path);
    if(!file || !file->size() || file->size()>2*1024*1024)throw FormatError("Invalid rider file size");
    const auto bytes=file->read_at(0,file->size());
    return string(bytes.begin(),bytes.end());
}
// Both new slots and backups must be new files, even if a second
// process has chosen the same name since the directory was scanned.
bool create_file(const string& dest,gt3r::ByteSpan bytes) {
#ifdef _WIN32
    auto* f=_wfopen(std::filesystem::path(dest).c_str(),L"wbx");
#else
    auto* f=std::fopen(dest.c_str(),"wbx");
#endif
    if(!f) {
        if(errno==EEXIST)return false;
        throw WriteError("Could not create "+dest);
    }
    const bool ok=std::fwrite(bytes.data(),1,bytes.size(),f)==bytes.size();
    if(std::fclose(f) || !ok) {
        gt3r::host_remove(dest);
        throw WriteError("Incomplete write to "+dest);
    }
    const auto actual=gt3r::File::open(dest);
    if(!actual || actual->size()!=bytes.size())throw WriteError("Could not verify "+dest);
    for(size_t pos=0;pos<bytes.size();) {
        const auto n=std::min<size_t>(bytes.size()-pos,1024*1024);
        const auto chunk=actual->read_at(pos,n);
        if(chunk.size()!=n || !std::equal(chunk.begin(),chunk.end(),bytes.begin()+pos))
            throw WriteError("Could not verify "+dest);
        pos+=n;
    }
    return true;
}
bool create_file(const string& dest,const string& bytes) {
    return create_file(dest,view(bytes));
}
}
using namespace storage;
string Progress::encode() const {
    IniDocument d;
    d.set("tt","version","1");
    if(region!="us")d.set("tt","region",region);
    d.set("tt","rider",name);
    d.set("tt","bike",selected);
    if(selected_paint)d.set("tt","paint",pack(selected_paint));
    if(!challenge.empty())d.set("tt","challenge",pack(challenge,challenge_paint));
    d.set("tt","options",pack(height,number,style,manual,auto_tuck,separate,ending));
    d.set("tt","races",pack(starts,wins));
    d.set("tt","prize_bikes",pack(prize_bikes));
    const auto& n=rank_counts;
    d.set("tt","rank_counts",pack(n[0],n[1],n[2],n[3],n[4],n[5],n[6]));
    d.set("tt","days",pack(days));
    d.set("tt","distance",pack(aspec_distance,bspec_distance));
    if(days)d.set("tt","day_event",pack(int(last_day.type),int(last_day.b1),int(last_day.b2),int(last_day.b3),
                                          last_day.word,last_day.code));
    for(const auto& bike:arcade_unlocks)d.set("arcade_unlocks",bike,"1");
    for(auto id:displayed)d.set("displayed",pack(id),"1");
    for(size_t i=0;i<favorite_bikes.size();++i)d.set("favorite_bikes",pack(i),favorite_bikes[i]);
    for(size_t i=0;i<favorite_courses.size();++i)d.set("favorite_courses",pack(i),favorite_courses[i]);
    auto times=course_times;
    for(const auto& [key,rows]:absent_times) {
        auto& top=times[key];
        top.insert(top.end(),rows.begin(),rows.end());
        std::stable_sort(top.begin(),top.end(),[](const auto& a,const auto& b){return a.ms<b.ms;});
        if(top.size()>10)top.resize(10);
    }
    for(const auto& [key,top]:times)for(size_t i=0;i<top.size();++i)
        d.set("course_times",key+"_"+pack(i),pack(top[i].ms,top[i].date,top[i].bike));
    for(const auto& [key,top]:rankings)for(size_t i=0;i<top.size();++i)
        d.set("ranks",key+"_"+pack(i),pack(top[i].ms,top[i].date,top[i].medal));
    outfit(d,"gear",gear);
    d.set("tt","fitting",pack(fitting,presets[0],presets[1],presets[2],presets[3]));
    for(size_t i=0;i<outfits.size();++i)outfit(d,"outfit"+pack(i),outfits[i]);
    for(size_t i=0;i<forms.size();++i)d.set("forms",std::to_string(i),storage::style(forms[i]));
    for(const auto& [label,colors]:garage)for(const auto& [paint,b]:colors) {
        // Keep old single-color slot keys readable. Additional colors use
        // the same key on every sheet and plate line.
        auto id=paint==colors.begin()->first?label:label+"@"+pack(paint);
        d.set("bikes",id,pack(paint,b.favorite,b.km,setup(b.setups[0])));
        if(b.place>=0)d.set("garage_order",id,pack(b.place,b.ride_rank,b.acquired));
        if(b.slot)d.set("active_set",id,pack(b.slot));
        if(b.plate>=0)d.set("plates",id,pack(b.plate));
        if(b.setups[1]!=Tune{})d.set("set_b",id,setup(b.setups[1]));
        if(b.setups[2]!=Tune{})d.set("set_c",id,setup(b.setups[2]));
    }
    for(const auto& [section,key,value]:absent)if(!d.get(section,key))d.set(section,key,value);
    if(last_place)d.set("tt","last_place",pack(last_place));
    for(const auto& [id,r]:records) {
        d.set("results",id,pack(r.place,r.medal,r.best,r.lap,r.attempts));
        if(r.present!=15 || r.spot!=15)d.set("presentations",id,pack(r.present,r.spot));
    }
    for(const auto& [id,r]:records_by_course)d.set("times",id,pack(r));
    for(const auto& k:closet)d.set("closet",k,new_items.contains(k)?"2":"1");
    for(auto id:numbers)d.set("numbers",pack(id),"1");
    for(auto id:received)d.set("rewards",pack(id),"1");
    if(!cup.series.empty()) {
        d.set("series","id",cup.series);
        d.set("series","round",pack(cup.round));
        for(size_t i=0;i<cup.riders.size();++i){
            d.set("series",pack(i),pack(cup.riders[i],cup.points.at(i)));
            d.set("series","paint"+pack(i),pack(cup.paints.at(i)));
        }
    }
    d.set("end","complete","1");
    return d.serialize();
}

Progress Progress::decode(const Events& book,std::string_view text) {
    auto require=[](bool valid){if(!valid)throw FormatError("Damaged TT rider file or wrong version");};
    require(!text.empty() && text.size()<=2*1024*1024 && text.find('\0')==string::npos);
    const auto d=IniDocument::parse(text);
    auto get=[&](const string& key,const string& section="tt"){return d.get(section,key).value_or("");};
    require(get("version")=="1" && get("complete","end")=="1");
    Progress p;
    p.region=d.get("tt","region").value_or("us");
    if(p.region!=book.release.region)throw FormatError("This rider belongs to a different Tourist Trophy release.");
    p.name=get("rider");
    require(!p.name.empty() && p.name.size()<=96);
    p.selected=get("bike");
    unpack(get("options"),p.height,p.number,p.style,p.manual,p.auto_tuck,p.separate,p.ending);
    require(p.height>=120 && p.height<=220 && p.number>=0 && p.number<=999 &&
        p.style>=0 && p.style<int(p.forms.size()));
    unpack(get("races"),p.starts,p.wins);
    require(p.wins<=p.starts);
    if(auto ranks=get("rank_counts");!ranks.empty()) {
        auto& n=p.rank_counts;
        unpack(ranks,n[0],n[1],n[2],n[3],n[4],n[5],n[6]);
    }
    if(auto last=get("last_place");!last.empty())unpack(last,p.last_place);
    require(p.last_place>=0 && p.last_place<=4);
    if(auto days=get("days");!days.empty())unpack(days,p.days);
    else p.days=p.starts;
    require(p.days<100000000);
    if(auto text=get("distance");!text.empty()) {
        unpack(text,p.aspec_distance,p.bspec_distance);
        constexpr auto maximum=gt3r::s64(100000000)*0xffffffffu;
        require(p.aspec_distance>=0 && p.bspec_distance>=0 && p.aspec_distance<=maximum && p.bspec_distance<=maximum);
    }
    if(auto text=get("day_event");!text.empty()) {
        unsigned type,b1,b2,b3;
        auto& e=p.last_day;
        unpack(text,type,b1,b2,b3,e.word,e.code);
        require(p.days && type<=8 && b1<=255 && b2<=255 && b3<=255);
        e.type=type;e.b1=b1;e.b2=b2;e.b3=b3;
    }
    for(int i=0;i<30;++i) {
        if(auto label=get(pack(i),"favorite_bikes");!label.empty() && book.bikes.contains(label))p.favorite_bikes.push_back(label);
        if(auto label=get(pack(i),"favorite_courses");!label.empty() && label.size()<128)p.favorite_courses.push_back(label);
    }
    for(auto& label:book.licenses)for(int i=0;i<10;++i) {
        auto rank=get(label+"_"+pack(i),"ranks");
        if(rank.empty())break;
        auto& top=p.rankings[label];
        LapTime t;
        unpack(rank,t.ms,t.date,t.medal);
        require(t.medal>=0 && t.medal<=3 && t.ms>0 && (top.empty() || top.back().ms<=t.ms));
        top.push_back(t);
    }
    // A bike this copy lacks belongs to a mod that is off or removed.
    const auto bike_label=[](const string& s) {
        return !s.empty() && s.size()<=40 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")==string::npos;
    };
    for(const auto& [label,id]:book.course_ids)for(u32 i=0,last=0;i<10;++i) {
        auto rank=get(label+"_"+pack(i),"course_times");
        if(rank.empty())break;
        CourseTime t;
        unpack(rank,t.ms,t.date,t.bike);
        require(t.ms>0 && t.ms<359999999 && t.ms>=last && bike_label(t.bike));
        last=t.ms;
        (book.bikes.contains(t.bike)?p.course_times:p.absent_times)[label].push_back(std::move(t));
    }
    p.gear=outfit(d,"gear",book);
    if(!d.get("gear","height"))p.gear.height=p.height;
    require(!p.gear.suit.empty());
    if(!get("fitting").empty()){
        auto& a=p.presets;
        unpack(get("fitting"),p.fitting,a[0],a[1],a[2],a[3]);
        require(p.fitting>=0 && p.fitting<4);
        for(size_t i=0;i<a.size();++i) {
            require(a[i]>=0 && a[i]<4);
            p.outfits[i]=outfit(d,"outfit"+pack(i),book);
        }
    }else p.outfits[0]=p.gear;
    for(size_t i=0;i<p.forms.size();++i) {
        p.forms[i]=storage::style(get(pack(i),"forms"));
        p.forms[i].type=p.presets[i];
    }
    if(!d.get("gear","riding_type"))p.gear.form.type=p.presets[p.style];
    std::set<int> places;
    std::vector<Owned*> returned; // mod bikes: another may have taken the place meanwhile
    for(const auto& s:d.sections())for(const auto& [k,v]:s.entries) {
        if(s.name=="bikes") {
            const auto label=k.substr(0,k.find('@'));
            require(bike_label(label));
            const auto known=book.bikes.find(label);
            const bool mod=known==book.bikes.end() || known->second.mod;
            int paint=0;
            Owned b;
            auto i=v.find(' '),j=v.find(' ',i+1),z=v.find(' ',j+1);
            require(z!=string::npos);
            unpack(v.substr(0,z),paint,b.favorite,b.km);
            require(paint>=0 && (mod || paint<known->second.paints));
            if(known==book.bikes.end() || paint>=known->second.paints) {
                setup(v.substr(z+1));
                p.absent.push_back({s.name,k,v});
                for(const auto* section:{"garage_order","active_set","plates","set_b","set_c"})
                    if(auto line=d.get(section,k))p.absent.push_back({section,k,*line});
                continue;
            }
            require(k==label || k==label+"@"+pack(paint));
            b.setups[0]=setup(v.substr(z+1));
            if(auto order=d.get("garage_order",k)) {
                unpack(*order,b.place,b.ride_rank,b.acquired);
                using State=gt4r::menu::GameState;
                require(b.place>=0 && size_t(b.place)<State::kGarageSize && (mod || places.insert(b.place).second));
                require(b.ride_rank>=0 && b.ride_rank<=0x3ff);
                require(b.acquired>=State::kFirstDay && b.acquired-State::kFirstDay<=0xffffff);
            }
            if(auto plate=d.get("plates",k)) {
                unpack(*plate,b.plate);
                require(b.plate>=0 && b.plate<=104);
            }
            if(auto slot=d.get("active_set",k))unpack(*slot,b.slot);
            require(b.slot>=0 && b.slot<int(b.setups.size()));
            if(auto tune=d.get("set_b",k))b.setups[1]=setup(*tune);
            if(auto tune=d.get("set_c",k))b.setups[2]=setup(*tune);
            const auto added=p.garage[label].emplace(paint,b);
            require(added.second);
            if(mod && b.place>=0)returned.push_back(&added.first->second);
        }else if(s.name=="closet") {
            require(k.size()<=48);
            p.closet.insert(k);
            if(v=="2")p.new_items.insert(k);
        }else if(s.name=="results" && k.starts_with("ttc01_") && bike_label(k.substr(6)) && !book.contains(k)) {
            p.absent.push_back({s.name,k,v}); // the challenge of a mod bike this copy lacks
            if(auto line=d.get("presentations",k))p.absent.push_back({"presentations",k,*line});
        }else if(s.name=="results") {
            require(book.contains(k));
            auto& r=p.records[k];
            unpack(v,r.place,r.medal,r.best,r.lap,r.attempts);
            require(r.place>=0 && r.place<=4 && r.medal>=0 && r.medal<=3);
            if(auto values=d.get("presentations",k)) {
                unpack(*values,r.present,r.spot);
                require(r.present>=0 && r.present<=15 && r.spot>=0 && r.spot<=15);
            }
        }else if(s.name=="arcade_unlocks") {
            require(bike_label(k) && v=="1");
            if(!book.bikes.contains(k))p.absent.push_back({s.name,k,v});
            else if(!book.bikes.at(k).mod) {
                require(!book.arcade_start.contains(k));
                p.arcade_unlocks.insert(k);
            }
        }else if(s.name=="displayed") {
            int id=0;
            unpack(k,id);
            require(id>=0 && id<int(book.prizes.size()));
            p.displayed.insert(id);
        }else if(s.name=="times") {
            require(k.size()<=128);
            unpack(v,p.records_by_course[k]);
        }else if(s.name=="numbers" || s.name=="rewards") {
            int n=0;
            unpack(k,n);
            bool number=s.name=="numbers";
            require(n>=0 && n<(number?1000:int(book.prizes.size())));
            (number?p.numbers:p.received).insert(n);
        }
    }
    for(auto* b:returned)if(!places.insert(b->place).second) {
        b->place=0;
        while(!places.insert(b->place).second)++b->place;
    }
    const auto riding=[&](const string& label,int paint) {
        const auto lines=[&](const string& key) {
            return std::any_of(p.absent.begin(),p.absent.end(),[&](const auto& row){return row[0]=="bikes" && row[1]==key;});
        };
        return lines(label) || lines(label+"@"+pack(paint));
    };
    int paint=0;
    if(auto line=d.get("tt","paint"))unpack(*line,paint);
    if(!p.selected.empty() && !p.owns(p.selected,paint) && riding(p.selected,paint)) {
        // The bike ridden last left with its mod. Take the first other one.
        p.selected=p.garage.empty()?string{}:p.garage.begin()->first;
        if(!p.selected.empty())p.selected_paint=p.garage.at(p.selected).begin()->first;
    } else if(!p.selected.empty()) {
        require(p.garage.contains(p.selected));
        if(auto paint=d.get("tt","paint"))unpack(*paint,p.selected_paint);
        else p.selected_paint=p.garage.at(p.selected).begin()->first;
        require(p.owns(p.selected,p.selected_paint));
    }
    if(auto count=d.get("tt","prize_bikes")) {
        unpack(*count,p.prize_bikes);
    } else {
        // Older files counted garage additions. Slot zero was the
        // starter. With no slot data, only infer a starter's unlock
        // from a second paint or an already presented prize.
        p.prize_bikes=p.garage.empty()?0:u32(p.bike_count()-1);
        for(const auto& [label,paints]:p.garage) {
            if(book.arcade_start.contains(label))continue;
            if(!book.starters.contains(label) || paints.size()>1 || paints.begin()->second.place>0)
                p.arcade_unlocks.insert(label);
        }
        for(int id:p.displayed) {
            const auto& award=book.prizes.at(id);
            if((award.kind=="car" || award.kind=="specialcar") && !book.arcade_start.contains(award.item))
                p.arcade_unlocks.insert(award.item);
        }
    }
    if(auto challenge=d.get("tt","challenge")) {
        unpack(*challenge,p.challenge,p.challenge_paint);
        require(p.challenge_paint>=0);
        if(p.challenge.starts_with("ttc01_") && bike_label(p.challenge.substr(6)) && !book.contains(p.challenge)) {
            // A mod bike won but not collected: its prize waits for the mod.
            p.absent.push_back({"tt","challenge",*challenge});
            p.challenge.clear();
            p.challenge_paint=0;
        } else {
            require(book.contains(p.challenge));
            const auto& event=book.event(p.challenge);
            require(event.challenge() && !event.grid.empty() && p.result(p.challenge).present==0);
            const int paints=book.bikes.at(event.grid.front().car).paints;
            if(event.mod && p.challenge_paint>=paints)p.challenge_paint=0;
            require(p.challenge_paint<paints);
        }
    }
    if(auto key=get("id","series");!key.empty()) {
        const auto& series=book.cup(key);
        List entries;
        std::vector<int> points,paints;
        for(int i=0;i<book.event(series.championship).data.grid;++i) {
            unpack(get(pack(i),"series"),entries.emplace_back(),points.emplace_back());
            require(points.back()>=0 && points.back()<=1000);
            const string color=get("paint"+pack(i),"series");
            if(!color.empty())unpack(color,paints.emplace_back());
        }
        const bool missing=std::any_of(entries.begin(),entries.end(),[&](const string& label) {
            return bike_label(label) && !book.bikes.contains(label);
        });
        if(missing)return p; // a series cannot go on without its bike
        p.enter(book,key,entries,std::move(paints));
        p.cup.points=points;
        if(const auto plates=get("plates","series");!plates.empty()) {
            // Earlier native files stored temporary grid numbers.
            // Validate the line, but resume using only the garage plate.
            std::array<int,4> saved{};
            unpack(plates,saved[0],saved[1],saved[2],saved[3]);
            for(int plate:saved)require(plate>=-1 && plate<=104);
        }
        unpack(get("round","series"),p.cup.round);
        require(p.cup.round<series.rounds.size());
    }
    return p;
}

namespace {
bool slot_name(const string& s) {
    if(!s.starts_with("rider-") || !s.ends_with(".ttr") || s.size()<=10 || s.size()>24)return false;
    return std::all_of(s.begin()+6,s.end()-4,[](char c){return c>='0' && c<='9';});
}
// Like GT4R's SaveLibrary, respect a selected file even if its contents
// are damaged. The launcher can identify it without loading another rider.
string marked_slot(const string& folder) {
    if(!gt3r::host_file_mtime(folder+"active"))return {};
    try {
        auto file=text_file(folder+"active");
        if(file.ends_with('\n'))file.pop_back();
        if(file.ends_with('\r'))file.pop_back();
        if(slot_name(file) && gt3r::host_file_mtime(folder+file))return file;
    }catch(const FormatError&) {} // Missing or truncated selection, not the save itself.
    return {};
}
}
Saves::Saves(string dir,const Events& events):folder(std::move(dir)),book(events) {
    if(folder.empty())throw FormatError("No TT data directory");
    if(folder.back()!='/')folder+='/';
    archive=folder+"backups/";
    folder+="riders/";
}
string Saves::path(const string& file) const {
    if(!slot_name(file))throw FormatError("Invalid rider slot");
    return folder+file;
}
string Saves::next() const {
    std::set<string> names;
    for(auto& e:gt3r::host_dir_entries(folder))names.insert(e.name);
    for(unsigned n=1;n<100000;++n) {
        auto name="rider-"+pack(n)+".ttr";
        if(!names.contains(name))return name;
    }
    throw FormatError("No free rider slots");
}
string Saves::current() const {
    if(auto file=marked_slot(folder);!file.empty())return file;
    for(auto& s:list())if(s.active)return s.file;
    return {};
}
static bool backup_name(const string& s) {
    return s.starts_with("rider-") && s.ends_with(".ttr") && s.size()>10 && s.size()<=64 &&
        s.find_first_not_of("0123456789-",6)==s.size()-4;
}

// Newest first, by file with equal times. Reads the folder but no rider.
std::vector<Slot> Saves::files(bool backups) const {
    std::vector<Slot> out;
    for(auto& e:gt3r::host_dir_entries(backups?archive:folder)) {
        if(e.dir || !(backups?backup_name(e.name):slot_name(e.name)))continue;
        auto& s=out.emplace_back();
        s.file=e.name;s.when=std::time_t(e.mtime);
    }
    std::sort(out.begin(),out.end(),[](const Slot& a,const Slot& b){
        return a.when!=b.when?a.when>b.when:a.file<b.file;
    });
    return out;
}
std::vector<Slot> Saves::scan(bool backups) const {
    const auto active=backups?string{}:marked_slot(folder);
    auto out=files(backups);
    for(auto& s:out) {
        s.active=s.file==active;
        try {
            const auto p=backups?Progress::decode(book,text_file(archive+s.file)):load(s.file);
            s.name=p.name;s.bikes=int(p.bike_count());s.level=p.license();s.good=true;
        }catch(const std::exception&) {s.name=s.file;}
    }
    if(!backups && active.empty())for(auto& s:out)if(s.good){s.active=true;break;}
    return out;
}
std::optional<Progress> Saves::active_rider() const {
    const auto marked=marked_slot(folder);
    for(const auto& s:files(false)) {
        if(!marked.empty() && s.file!=marked)continue;
        try {return load(s.file);}
        catch(const std::exception&) {}
    }
    return {};
}
void Saves::select(const string& file) {
    load(file);
    save_file(folder+"active",view(file));
}
Progress Saves::load(const string& file) const {return Progress::decode(book,text_file(path(file)));}
void Saves::write(const string& file,const Progress& p) const {
    auto bytes=p.encode();
    Progress::decode(book,bytes);
    if(!gt3r::host_make_dir(folder))throw WriteError("Unable to create the TT profile directory");
    save_file(path(file),view(bytes));
}
string Saves::add(const Progress& p) {
    auto file=next();
    write(file,p);
    select(file);
    return file;
}
void Saves::remove(const string& file) {
    const bool selected=marked_slot(folder)==file;
    if(!gt3r::host_remove(path(file)))throw FormatError("Could not delete rider slot");
    if(selected)gt3r::host_remove(folder+"active");
}
bool Saves::rider_path(const string& path) {
    return import_extension(path)==".ttr";
}
static string imported_rider(const string& path) {
    if(!Saves::rider_path(path))throw FormatError("Choose a TT rider, PS2 card or extracted PS2 save.");
    return text_file(path);
}
string Saves::import_game(const string& from) {
    return copy(imported_rider(from));
}
void Saves::pin_selection() {
    // Editing an older rider or adding a new one changes the order by
    // date. Pin an implicit selection before it can move to another file.
    if(marked_slot(folder).empty())
        if(auto previous=current();!previous.empty())select(previous);
}
string Saves::copy(const string& bytes) {
    Progress::decode(book,bytes);
    pin_selection();
    if(!gt3r::host_make_dir(folder))throw WriteError("Unable to create the TT profile directory");
    const auto file=next();
    if(!create_file(path(file),bytes))throw WriteError("Rider slot in use. Try saving again.");
    return file;
}
void Saves::export_game(const string& file,const string& to) const {
    auto data=load(file).encode();
    if(!gt3r::write_host_file(to,view(data)))throw FormatError("Could not export rider");
}

string Saves::backup(const string& name,const string& bytes) const {
    if(!slot_name(name))throw FormatError("Invalid rider slot");
    if(!gt3r::host_make_dir(archive))throw WriteError("Could not create the rider backup folder");
    const auto stem=name.substr(0,name.size()-4)+"-"+std::to_string(std::time(nullptr))+"-";
    for(int i=1;i<=1000;++i) {
        const auto file=stem+std::to_string(i)+".ttr";
        if(create_file(archive+file,bytes))return file;
    }
    throw WriteError("No free backup name");
}

RiderEdit::RiderEdit(Saves& saves,const string& name,Source source):library(saves) {
    if(source==Source::Slot && name.empty())rider=Progress::fresh(events());
    else {
        if(source==Source::Backup && !backup_name(name))throw FormatError("Invalid backup name");
        if(source==Source::Slot)file=name;
        const auto path=source==Source::Slot?library.path(file):
                        source==Source::Backup?library.archive+name:name;
        original=source==Source::Import?imported_rider(path):text_file(path);
        rider=Progress::decode(events(),original);
    }
    baseline=rider.encode();
}

RiderEdit::RiderEdit(Saves& saves,Progress imported)
    :library(saves),rider(std::move(imported)) {
    baseline=rider.encode();
}

string RiderEdit::save(bool copy) {
    const auto bytes=rider.encode();
    if(!copy && !file.empty() && bytes==baseline)return {};
    const auto checked=Progress::decode(events(),bytes);
    if(checked.encode()!=bytes)throw FormatError("An edited field cannot be saved without changing its value");
    string saved;
    if(file.empty() || copy) {
        // An untouched backup may predate a format addition. A restore
        // should preserve the original bytes, including optional fields.
        const auto& source=bytes==baseline && !original.empty()?original:bytes;
        file=library.copy(source);
        original=source;
    } else {
        const auto path=library.path(file);
        auto verify=[&] {
            if(text_file(path)!=original)throw WriteError("This rider changed on disk. Reopen it or save a copy.");
        };
        verify();
        saved=library.backup(file,original);
        library.pin_selection();
        verify();
        library.write(file,checked);
        original=bytes;
    }
    baseline=bytes;
    return saved;
}
} // namespace tt::tour
