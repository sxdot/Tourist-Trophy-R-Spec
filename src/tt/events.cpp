#include "tt/events.h"

#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/menu/text_table.h"
#include "gt4r/script/adc.h"
#include <algorithm>
#include <charconv>

namespace tt::tour {
using namespace gt4r;
namespace {
using Tables=std::map<std::string,List>;
using script::Op;
using menu::TextTable;
using std::string;

// Only take the literal strings of the named static array. Do not execute
// project natives, branch through script code or parse a disassembly.
Tables arrays(ByteSpan adc) {
    const auto project=script::Script::parse(adc);
    Tables lists;
    string key;
    List elements;
    for(const auto& op:project.code.instructions) {
        switch(op.op) {
        case Op::StaticDefine:
            key=op.text.empty()&&!op.symbols.empty()?op.symbols.back():op.text;
            elements.clear();
            break;
        case Op::VariablePush:
            // Japan only has the first list. US and Europe append a
            // second assignment that includes the two-stroke series.
            if(!op.symbols.empty() && op.symbols.front()=="AllEvents") {
                key="AllEvents";
                elements.clear();
            }
            break;
        case Op::StringConst:
            if(!key.empty())elements.push_back(op.text);
            break;
        case Op::ArrayPush:
            if(!key.empty() && elements.size()==op.value) lists.insert_or_assign(key,std::move(elements));
            key.clear();
            break;
        case Op::Assign:
        case Op::Jump:
        case Op::FunctionDefine: key.clear(); break;
        default: break;
        }
    }
    return lists;
}
string text(const TextTable& src, const string& page,const string& key,const string& fallback={}) {
    auto* s=src.find(page,key);
    auto v=s?*s:fallback;
    for(auto& c:v) if(c=='\n' || c=='\r' || c=='\t') c=' ';
    while(!v.empty() && v.back()==' ')v.pop_back();
    return v;
}
}

bool Event::accepts(const Vehicle& bike) const {
    if(data.need_car_type==1 && bike.racing) return false;
    if(data.need_car_type==2 && !bike.racing) return false;
    if(bike.cc<min_cc || (max_cc>0 && bike.cc>max_cc)) return false;
    return allowed.empty() || std::find(allowed.begin(),allowed.end(),bike.label)!=allowed.end();
}
int Event::medal(u32 ms) const {
    if(ms) for(int i=0;i<3;++i)if(ms<=data.target_ms[i]) return 3-i;
    return 0;
}
const Event& Events::event(const string& key) const {
    const auto i=data_.find(key);
    if(i==data_.end())throw FormatError("Unknown TT event "+key);
    return i->second;
}
const Series& Events::cup(const string& id) const {
    for(const auto& a:series) if(a.id==id)return a;
    throw FormatError("Unknown TT series "+id);
}
const Event* Events::arcade(const string& label) const {
    auto it=data_.find("tt_a_"+label);
    return it!=data_.end()?&it->second:nullptr;
}
string license_key(const string& region,int level,int number) {
    return region+"lt"+std::to_string(level*10000+number);
}

int license_number(std::string_view key) {
    if(key.size()!=9 || key.substr(2,2)!="lt" || key[4]<'1' || key[4]>'4')return -1;
    for(const auto& disc:releases)if(key.substr(0,2)==disc.region) {
        int n=0;
        const auto [end,ec]=std::from_chars(key.data()+5,key.data()+9,n);
        if(ec==std::errc{} && end==key.data()+9 && n>=1 && n<=10)return n;
    }
    return -1;
}

Events::Events(db::SpecDb& db,const db::SpecDb::Reader& read)
    :release(release_for_database(db)),language(menu_language(db)) {
    auto contents=[&](const string& name) {
        auto d=read("projects-tt/"+name);
        if(!d) throw FormatError("Missing TT project "+name);
        return std::move(*d);
    };
    const auto lists=arrays(contents("ttmode/"+release.branch()+"_carlist.adc"));
    const auto groups=arrays(contents("ttmode/ttmode.adc"));
    const auto menu=TextTable::parse(contents("ttmode/"+language+"/rtext.rt2"));
    const auto school=TextTable::parse(contents("quick-license/"+language+"/rtext.rt2"));
    auto list=[&](const string& label)->const List&{
        const auto it=lists.find(label+"_carlist");
        if(it==lists.end()) throw FormatError("Missing TT table "+label);
        return it->second;
    };
    const auto* generic=db.table("GENERIC_CAR");
    const auto* names=db.labels("GENERIC_CAR");
    const auto* allow=db.table("ALLOW_ENTRY");
    const auto* eq=db.table("RIDER_EQUIPMENT"+db.language());
    const auto* strings=db.strings(db.language()+"_StrDB");
    const auto* races=db.table("RACE");
    if(!generic || !names || !allow || !eq || !strings || !races)throw FormatError("Incomplete TT event database");
    // 40FE90 returns a short string from the universal pool. The
    // second digit supplies C+20A39, consumed by 435280 and 435490.
    const auto* courses=db.table("COURSE");
    const auto* universal=db.strings("UnistrDB");
    if(!courses || !universal)throw FormatError("Missing TT course settings");
    for(const auto& c:db.courses()) {
        course_ids.emplace(c.label,c.id);
        const auto row=courses->row(c.id);
        if(row.size()<12)throw FormatError("Short TT course row");
        const auto& digits=universal->at(rd32(row,8));
        if(digits.size()<2 || digits[1]=='0')no_experience.insert(c.label);
    }
    for(const auto& b:db.cars()) {
        const auto r=generic->row(b.id);
        if(r.size()<0x1b) throw FormatError("Short TT bike row");
        bikes.emplace(b.label,Vehicle{b.label,b.model,rd16(r,0xe),std::max(1,int(b.paints)),r[0x13]%100==1,false,r[0x13]>=100,
                                     db.mod_cars().def(b.label)!=nullptr});
    }
    const auto boot=arrays(contents("boot/"+release.zone+"_carlist.adc"));
    auto initial=[&](const string& array) {
        const auto it=boot.find(array);
        if(it==boot.end() || it->second.empty())throw FormatError("Missing TT boot array "+array);
        std::set<string> labels;
        for(const auto& label:it->second) {
            if(!bikes.contains(label))throw FormatError("Unknown TT boot bike "+label);
            labels.insert(label);
        }
        return labels;
    };
    arcade_start=initial("car_carlist");
    // Nothing in the game awards a mod bike. Arcade Mode has it from the start.
    for(const auto& [label,bike]:bikes)if(bike.mod)arcade_start.insert(label);
    starters=initial("garage_carlist");
    starter_gear=boot.at("equipments_carlist");
    // TTmode.isDeckenVariable excludes both special machines and
    // the separate no_decken list from the racing category.
    for(auto& [label,bike]:bikes)bike.variable_plate=bike.racing;
    for(auto table:{"code","no_decken"})
        for(const auto& label:list(table))bikes.at(label).variable_plate=false;
    for(auto id:eq->ids()) {
        const auto r=eq->row(id);
        if(r.size()<16) throw FormatError("Short TT equipment row");
        const string key=strings->at(rd32(r,4));
        if(key.empty())continue;
        gear.emplace(key,Equipment{key,strings->at(rd32(r,0)),int(rd32(r,8)),int(rd32(r,12)),id});
        equipment_ids[id]=key;
    }
    const auto* suits=db.table("RIDER_SET");
    const auto* sets=db.labels("RIDER_SET");
    const auto* assign=db.table("RIDER_SET_ASSIGN");
    if(!suits || !sets || !assign)throw FormatError("Missing TT rider data");
    for(auto id:suits->ids()) {
        auto label=sets->label(id);
        if(!label)continue;
        auto row=suits->row(id);
        if(row.size()<28)throw FormatError("Short rider set "+*label);
        auto& kit=rider_sets[*label];
        for(size_t i=0;i<kit.size();++i)kit[i]=rd32(row,4+i*4);
    }
    for(auto id:assign->ids()) {
        auto bike=names->label(id);
        if(!bike)continue;
        auto row=assign->row(id);
        // 412D60 counts only the leading run of nonzero, non-(-1)
        // identifiers. The order controls 10C6F8's modulo draw.
        for(size_t i=0;i+4<=row.size() && i<24;i+=4) {
            const auto key=rd32(row,i);
            if(!key || key==u32(-1))break;
            if(auto label=sets->label(key))rider_assignment[*bike].push_back(*label);
        }
    }

    db::RaceEvents source(db,read);
    size_t unit=0;
    for(auto id:races->ids()) {
        const size_t index=unit++;
        auto race=source.event(id);
        if(!race || race->bytes.size()<154)continue;
        if(race->label=="photo_drive") {
            photo_drive=std::move(*race);
            continue;
        }
        if(race->label=="freerun") {
            free_run=std::move(*race);
            continue;
        }
        if(race->label=="sample_entry_1") {
            time_trial=std::move(*race);
            continue;
        }
        if(race->course.empty())continue;
        Event e;
        e.mod=race->label.starts_with("ttc01_") && db.mod_cars().def(race->label.substr(6));
        e.unit=e.mod?size_t(-1):index;
        e.data=std::move(*race);
        const auto& d=e.data;
        const ByteSpan r=d.bytes;
        e.level=d.need_license;
        e.course_experience=!no_experience.contains(d.course);
        e.speed=r[0x42];
        e.approach=std::clamp(-int64_t(gt3r::read_le<gt3r::s32>(r,0x14)),int64_t(0),int64_t(1000));
        e.section=r[0x89]==255?-1:int(r[0x89]);
        e.min_cc=r[0x98]*10;
        e.max_cc=r[0x99]*10;
        e.grid=source.pool(d);
        if(e.test()) {
            const string test=d.label.substr(2);
            e.name=text(menu,"TTLicenseName",test,test);
            e.briefing=text(school,"TTQuickLicenseProject::LicenseRoot",test+"_info",
                            text(menu,"TTmodeProject::LicenseDetailRoot",test+"_info"));
        }
        if(auto key=rd32(r,8);key!=0xffffffffu) {
            const auto a=allow->row(key);
            for(size_t i=0;i+8<=a.size();i+=8) {
                if(rd32(a,i)==0xffffffffu)continue;
                if(const auto* label=names->label(rd32(a,i))) e.allowed.push_back(*label);
            }
            if(e.allowed.empty())throw FormatError("Invalid entry list for "+d.label);
        }
        const auto key=d.label;
        data_.emplace(key,std::move(e));
    }
    for(int level=1;level<=4;++level) {
        const auto level_code=test(level,0).substr(2);
        classes[level-1]=text(menu,"TTLicenseName",level_code,level_code);
        for(int n=1;n<=10;++n) {
            auto id=test(level,n);
            if(event(id).grid.empty() || !event(id).timed())throw FormatError("Incomplete license test "+id);
            licenses.push_back(id);
        }
    }
    const auto& added=db.mod_cars();
    for(int level=0;level<=4;++level) {
        const auto& models=list("level0"+std::to_string(level));
        for(auto& model:models) {
            auto id="ttc01_"+model;
            if(!contains(id) || event(id).grid.empty()) throw FormatError("Incomplete challenge "+id);
            data_.at(id).level=level;
            challenges.push_back(id);
        }
        // The mods' own, on the page of the challenge each is a copy of.
        for(const auto& label:added.labels()) {
            const auto* def=added.def(label);
            const auto id="ttc01_"+label;
            if(!def || !contains(id) || event(id).grid.empty() || event(id).grid.front().car!=label)continue;
            const auto& from=def->challenge_of.empty()?def->donor:def->challenge_of;
            if(std::find(models.begin(),models.end(),from)==models.end())continue;
            data_.at(id).level=level;
            challenges.push_back(id);
        }
    }
    // Script order is the order of the series selector. The xx00 row
    // describes the overall championship, the following rows its rounds.
    auto order=groups.find("AllEvents");
    if(order==groups.end())throw FormatError("Missing TT series list");
    for(const auto& key:order->second) {
        if(key=="RaceEvents") continue;
        auto i=groups.find(key);
        if(i==groups.end() || i->second.size()<2)continue;
        Series s;
        for(const auto& id:i->second) {
            if(!id.starts_with("tt_")) continue;
            if(!contains(id))throw FormatError("Missing TT event "+id);
            if(s.id.empty()) {
                s.id=id.substr(0,id.rfind('_'));
                s.title=text(menu,"TTEventName",s.id,i->second.front());
            }
            if(id.ends_with("00"))s.championship=id;
            else s.rounds.push_back(id);
        }
        if(!s.rounds.empty())series.emplace_back(std::move(s));
    }
    if(series.empty())throw FormatError("No TT race series");
    const auto& condition=list("condition");
    for(auto key:{"detail","type","content","content2"})if(list(key).size()!=condition.size())
        throw FormatError("TT prize columns do not match");
    for(size_t i=0;i<condition.size();++i) {
        Reward p;
        p.condition=condition[i]; p.event=list("detail")[i];
        p.kind=list("type")[i]; p.item=list("content")[i];
        if(p.kind=="equip")p.kit=list(p.item);
        // get_special_car also grants the optional per-model rider
        // equipment list. Four of the five special machines have one.
        if(p.kind=="specialcar" && lists.contains(p.item+"_carlist"))p.kit=list(p.item);
        const auto& color=list("content2")[i];
        int paint=0;
        if(std::from_chars(color.data(),color.data()+color.size(),paint).ec==std::errc{})
            p.paint=std::max(0,paint-1);
        prizes.emplace_back(std::move(p));
    }
    for(const auto& key:challenges)if(event(key).mod) {
        Reward p;
        p.condition="challenge"; p.event=key;
        p.kind="car"; p.item=key.substr(6);
        p.mod=true;
        prizes.emplace_back(std::move(p));
    }
}
} // namespace tt::tour
