#include "tt/menu_api.h"
#include "tt/menu_style.h"
#include "gt4r/menu/runtime.h"
#include <algorithm>
#include <cmath>

namespace tt::tour {
using namespace gt4r;
using namespace gt4r::menu;
using namespace gt4r::script;
using std::string;
using riding::form;
using riding::limits;
using riding::preset;
using riding::read_style;
using riding::sliders;
namespace {
constexpr const char* parts[]{"helmetID","suitID","jacketID","pantsID","glovesID","bootsID"};
size_t slot(int i){return std::clamp(i,0,3);}
int get(const Object& o,const char* key){return int(o.number(key));}
Value id(u32 i){return i?Value::integer(i):Value{};}
}

Value Menu::style(const Style& style) {
    auto o=std::make_shared<Object>("MRidingForm");
    auto assign=[](Object& o,const Style& f){
        o.set("form",Value::integer(f.type));
        o.set("riderHeight",Value::integer(f.height));
        for(size_t i=0;i<f.values.size();++i)o.set(sliders[i].label,Value::integer(f.values[i]));
    };
    assign(*o,style);
    o->method("setPresetValues",[p=o.get(),assign](Vm&,const Value&,Args a){
        assign(*p,preset(int(slot(arg_int(a,0))),get(*p,"riderHeight")));
        return Value{};
    });
    o->method("getForm",[p=o.get()](Vm&,const Value&,Args){return p->get("form");});
    return object_value(o);
}
const Equipment* Menu::item(u32 i) const {
    if(auto it=book.equipment_ids.find(i);it!=book.equipment_ids.end())return &book.gear.at(it->second);
    return nullptr;
}
Menu::Kit Menu::equipment(const Gear& gear)const {
    Kit k{};
    for(auto* name:{&gear.suit,&gear.helmet,&gear.gloves,&gear.boots,&gear.pants}){
        const auto it=book.gear.find(*name);
        if(it!=book.gear.end() && it->second.kind>=1 && it->second.kind<=6)k[it->second.kind-1]=it->second.id;
    }
    return k;
}
Gear Menu::outfit(const Kit& k,const Style& style)const {
    auto out=Gear::from_items(book,k);
    out.form=form(style);
    out.height=style.height;
    return out;
}
Value Menu::rider(const Rider& kit)const {
    auto o=std::make_shared<Object>("MRider");
    auto put=[](Object& o,const Kit& k){
        for(size_t i=0;i<k.size();++i)o.set(parts[i],id(k[i]));
    };
    put(*o,kit.items);
    o->set("riderSetID",kit.set.empty()?Value{}:Value::string(kit.set));
    o->method("getRiderSet",[this,p=o.get(),put](Vm&,const Value&,Args a){
        auto it=book.rider_sets.find(arg_text(a,0));
        if(it==book.rider_sets.end())return Value::integer(0);
        put(*p,it->second);
        p->set("riderSetID",Value::string(it->first));
        return Value::integer(1);
    });
    o->method("clearRiderSetID",[p=o.get()](Vm&,const Value&,Args){p->set("riderSetID",{});return Value{};});
    return object_value(o);
}
Menu::Rider Menu::read_rider(const Value& v){
    Rider result{};
    if(auto p=v.as<Object>()) {
        for(size_t i=0;i<result.items.size();++i)result.items[i]=get(*p,parts[i]);
        result.set=p->get("riderSetID").as_string();
    }
    return result;
}
Gear Menu::gear(size_t i) const {
    return outfit(grid.at(i).items,riding.at(i));
}
// 10C6F8. Resolve the script's rider against the actual vehicle after
// grid selection. Only the copy going into the race changes. In particular
// the closet and the independently selected riding form survive a redraw.
Gear Menu::race_gear(size_t index,const string& bike,const std::function<u32()>& draw) const {
    const auto& rider=grid.at(index);
    const auto it=book.rider_assignment.find(bike);
    if(rider.set.empty() || it==book.rider_assignment.end())return gear(index);
    const auto& names=it->second;
    if(names.empty() || std::find(names.begin(),names.end(),rider.set)!=names.end())return gear(index);
    const auto& selected=names[draw()%names.size()];
    return outfit(book.rider_sets.at(selected),riding.at(index));
}
Gear Menu::fitted() const {
    return outfit(closets[slot(get(*game,"current_rider"))].items,
                  profiles[slot(get(*game,"current_riding_form"))]);
}
void Menu::grant(const string& key) {
    if(auto it=book.gear.find(key);it!=book.gear.end())closet.try_emplace(it->second.id,2);
}
void Menu::load(const Progress& p) {
    // Boot equips a new rider before checking the card. A loaded slot
    // replaces that inventory, including the new-item marks.
    closet.clear();
    game->set("current_rider",Value::integer(p.fitting));
    game->set("current_riding_form",Value::integer(p.style));
    for(size_t i=0;i<4;++i) {
        closets[i]={equipment(p.outfits[i]),{}};
        auto& f=profiles[i];
        f=preset(p.presets[i],p.height);
        for(size_t j=0;j<f.values.size();++j){
            auto s=limits(j,f.type);
            if(s.member)f.values[j]=std::clamp(int(std::lround(p.forms[i].*s.member*s.scale)),s.min,s.max);
        }
    }
    closets.at(p.fitting)={equipment(p.gear),{}};
    grid[0]=closets.at(p.fitting);
    riding[0]=profiles.at(p.style);
    for(auto& name:p.closet)if(auto i=book.gear.find(name);i!=book.gear.end())closet[i->second.id]=p.new_items.contains(name)?2:1;
}
void Menu::save(Progress& p) const {
    p.fitting=int(slot(get(*game,"current_rider")));
    p.style=int(slot(get(*game,"current_riding_form")));
    for(size_t i=0;i<4;++i){
        p.outfits[i]=Gear::from_items(book,closets[i].items);
        p.forms[i]=form(profiles[i]);
        p.presets[i]=profiles[i].type;
    }
    p.height=profiles[0].height;
    p.gear=fitted();
    p.new_items.clear();
    for(auto [key,status]:closet)if(auto e=item(key)) {
        p.closet.insert(e->model);
        if(status>1)p.new_items.insert(e->model);
    }
}

Menu::Menu(Runtime& rt,const Events& events):book(events) {
    auto ns=rt.vm().lookup("menu").as<Module>();
    game=rt.vm().lookup("game").as<Object>();
    if(!ns || !game)throw gt3r::FormatError("TT script world is missing");
    auto define=[&](const string& name){
        auto cls=std::make_shared<Module>();
        cls->name=name;
        cls->is_class=true;
        ns->define(name,Value::of(Kind::Module,cls));
        return cls;
    };
    auto r=define("MRider");
    r->construct=[this](Vm&,Args){return rider({});};
    r->define("getEquipmentIDByModelCode",Vm::native("getEquipmentIDByModelCode",[this](Vm&,const Value&,Args a){
        auto it=book.gear.find(arg_text(a,0));
        return it!=book.gear.end()?id(it->second.id):Value{};
    }));
    for(auto name:{"getEquipmentTypeID","getEquipmentName","getEquipmentModelCode"}) {
        r->define(name,Vm::native(name,[this,key=string(name)](Vm&,const Value&,Args a){
            auto e=item(arg_int(a,0));
            if(!e)return Value{};
            if(key=="getEquipmentTypeID")return Value::integer(e->kind);
            return Value::string(key=="getEquipmentName"?e->name:e->model);
        }));
    }
    r->define("getRiderSetListByCar",Vm::native("getRiderSetListByCar",[this](Vm&,const Value&,Args a){
        std::vector<Value> result;
        if(auto it=book.rider_assignment.find(arg_text(a,0));it!=book.rider_assignment.end())
            for(auto& name:it->second)result.push_back(Value::string(name));
        return Value::array(std::move(result));
    }));
    auto f=define("MRidingForm");
    f->construct=[](Vm&,Args){return style(preset(1));};
    f->define("getFormID",Vm::native("getFormID",[](Vm&,const Value&,Args a){
        auto type=arg_text(a,0);
        int index=0;
        for(auto name:{"IN","WITH","OUT","DIRT"}) {
            if(type==name)return Value::integer(index);
            ++index;
        }
        return Value{};
    }));
    for(size_t i=0;i<std::size(sliders);++i) {
        const string key=string("get")+sliders[i].label+"Slider";
        f->define(key,Vm::native(key,[i](Vm&,const Value&,Args a){
            auto s=limits(i,arg_int(a,0));
            return Value::array({Value::integer(s.min),Value::integer(s.max),Value::integer(s.precision)});
        }));
    }
    for(size_t i=0;i<4;++i) {
        riding[i]=preset(1);
        profiles[i]=preset(std::array{1,0,2,3}[i]);
    }
    game->set("current_rider",Value::integer(0));
    game->set("current_riding_form",Value::integer(0));
    auto bind=[this](const string& name,auto& store,auto read,auto write){
        game->method("get"+name,[&store,read](Vm&,const Value&,Args a){
            return read(store[slot(arg_int(a,0))]);
        });
        game->method("set"+name,[&store,write](Vm&,const Value&,Args a){
            if(a.size()>=2)store[slot(arg_int(a,0))]=write(a[1]);
            return Value{};
        });
    };
    auto make=[this](const Rider& k){return rider(k);};
    bind("Rider",grid,make,read_rider);
    bind("ClosetRider",closets,make,read_rider);
    bind("RidingForm",riding,style,read_style);
    bind("RidingFormProfile",profiles,style,read_style);
    game->method("addCloset",[this](Vm&,const Value&,Args a){
        const int i=arg_int(a,0);
        return Value::integer(item(i) && closet.try_emplace(i,2).second);
    });
    game->method("findCloset",[this](Vm&,const Value&,Args a){
        auto it=closet.find(arg_int(a,0));
        return Value::integer(it==closet.end()?0:it->second);
    });
    game->method("listCloset",[this](Vm&,const Value&,Args){
        std::vector<Value> list;
        for(auto [i,status]:closet)list.push_back(id(i));
        return Value::array(std::move(list));
    });
    game->method("clearNewCloset",[this](Vm&,const Value&,Args a){
        for(auto& [i,status]:closet)if(a.empty() || i==u32(arg_int(a,0)))status=1;
        return Value{};
    });
}
} // namespace tt::tour
