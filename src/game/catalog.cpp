#include "game/catalog.h"
#include "tt/bike_engine.h"
#include "tt/race_session.h"
#include "gt4r/menu/text_table.h"
#include <algorithm>
#include <cmath>

namespace tt::game {
using namespace gt4r;

Bytes required(gt3r::Vfs& vfs, const std::string& path) {
    auto data = vfs.read(path);
    if (!data) throw FormatError("Missing " + path);
    return std::move(*data);
}

Motorcycle painted_bike(gt3r::Vfs& vfs,ByteSpan file,ByteSpan colors,int paint,int lod,int number,bool frame_alpha) {
    return std::move(painted_levels(vfs,file,colors,paint,lod,1,number,frame_alpha).front());
}

std::vector<Motorcycle> painted_levels(gt3r::Vfs& vfs,ByteSpan file,ByteSpan colors,int paint,int first,int count,int number,bool frame_alpha) {
    auto path=Motorcycle::plate(file,number);
    const auto plate=path.empty()?Bytes{}:required(vfs,path);
    return Motorcycle::levels(file,colors,unsigned(std::max(0,paint)),first,count,plate,frame_alpha);
}

Motorcycle motorcycle(gt3r::Vfs& vfs, const Bike& b, int paint, bool showroom, bool frame_alpha) {
    const std::string name = (showroom ? "car/menu/" : "car/open/") + b.model;
    auto file = required(vfs, name);
    auto pat = vfs.read(name + ".pat");
    return painted_bike(vfs,file,pat?ByteSpan(*pat):ByteSpan{},paint,0,-1,frame_alpha);
}

std::string compact_name(std::string name) {
    if (auto i = name.find("RacingModified"); i != std::string::npos) name.replace(i, 14, "RM");
    return name;
}

// MUnit rounds the menu rating to a whole unit. The replay card truncates.
static int menu_rating(gt3r::ee::F value, menu::GameState::Unit unit) {
    using gt3r::ee::F;
    return gt3r::ee::to_int(value * F(unit.factor) + F(.5f));
}

int Bike::display_power(menu::GameState::Unit unit) const { return menu_rating(engine.ps, unit); }

std::string Bike::power_label(menu::GameState::Unit unit) const {
    return !engine.rpm.empty() ? std::to_string(display_power(unit)) + " " + unit.name : "Power N/A";
}

std::string Bike::torque_label(menu::GameState::Unit unit) const {
    return std::to_string(menu_rating(engine.kgfm, unit)) + " " + unit.name;
}

Catalog::Catalog(db::SpecDb& db, gt3r::Vfs& vfs)
    : events(db,[&](const std::string& path){return vfs.read(path);}) {
    const auto* table=db.table("ENEMY_CARS");
    const auto* labels=db.labels("ENEMY_CARS");
    const auto* bikes_by_id=db.labels("GENERIC_CAR");
    if(table && labels && bikes_by_id)for(auto id:table->ids()) {
        const auto row=table->row(id);
        if(const auto* from=labels->label(id);from && row.size()>=4)
            if(const auto* to=bikes_by_id->label(rd32(row,0)))enemy_bikes[*from]=*to;
    }
    for (auto& entry : db.cars()) {
        if (!vfs.exists("car/open/" + entry.model)) continue;
        Bike b;
        static_cast<CarEntry&>(b) = std::move(entry);
        if (b.name.empty()) b.name = b.label;
        b.short_name = compact_name(b.name);
        b.paints = std::max(1u, b.paints);
        const auto equipment = stock_bike(db, b.label);
        const auto spec = bike_spec(db, equipment);
        b.weight = spec.weight_kg();
        b.gears = spec.b(0x158) == 7 ? 0 : spec.gears(); // scooters have two reductions and a CVT
        b.ps = sim::spec_figures(spec).ps;
        b.power = int(b.ps * gt4r::menu::power_unit_of("HP").factor);
        try {
            if (!hides_engine_figures(db, equipment)) b.engine = bike_figures(spec);
        } catch (const FormatError&) {
            // A mod with an invalid curve should not block the entire library.
        }
        b.racing=events.bikes.at(b.label).racing;
        b.cc=events.bikes.at(b.label).cc;
        bikes.push_back(std::move(b));
    }
    // Mod bikes last: the online lists leave them out and count on the disc's places.
    std::stable_partition(bikes.begin(), bikes.end(), [&](const Bike& b) { return !events.bikes.at(b.label).mod; });
    if (bikes.empty()) throw FormatError("No TT bikes");
    read_courses(db, vfs);
}

void Catalog::read_courses(db::SpecDb& db, gt3r::Vfs& vfs) {
    const auto words = menu::TextTable::parse(required(vfs, "rtext/TTcourse" + events.language + ".rt2"));
    std::vector<CourseEntry> list;
    std::vector<size_t> races;
    const auto& mods = db.mod_courses();
    for (auto& t : db.courses()) {
        const bool mod = std::ranges::any_of(mods, [&](const auto& m) { return m.id && m.id == t.id && m.label == t.label; });
        if ((!mod && !t.label.starts_with("tt_")) || !vfs.exists("crs/" + t.label)) continue;
        if (!mod) {
            auto* text = words.find("CourseNameTitle", t.label);
            if (!text) text = words.find("CourseNameTitle", t.label.substr(3));
            t.name = text ? *text : t.label.substr(3);
            if (t.label.ends_with("_signal")) t.name += " / Signal";
            if (t.label.ends_with("_signal5")) t.name += " / Signal 5";
            if (t.label.ends_with("_slalom")) t.name += " / Slalom";
        }
        if (!tt::race::Rules{}.training(t.label)) races.push_back(list.size());
        list.push_back(std::move(t));
    }
    if (list.empty()) throw FormatError("No TT courses");
    tracks = std::move(list);
    circuits = std::move(races);
}

size_t Catalog::bike(const std::string& name) const {
    auto alias=enemy_bikes.find(name);
    const auto& key=alias==enemy_bikes.end()?name:alias->second;
    for (size_t i = 0; i < bikes.size(); ++i)
        if (bikes[i].model == key || bikes[i].label == key) return i;
    throw FormatError("Unknown bike " + name);
}

size_t Catalog::track(const std::string& name) const {
    for (size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i].label == name) return i;
    throw FormatError("Unknown circuit " + name);
}

std::vector<size_t> Catalog::opponents(size_t player, int count) const {
    // Prefer the disc's TT arcade pool. It contains road duels as
    // well as four-rider races. Fill any custom slots by performance.
    std::vector<size_t> result;
    if(const auto* e=events.arcade(bikes.at(player).label)) {
        for(const auto& rival:e->grid) {
            if(int(result.size())>=count)break;
            result.push_back(bike(rival.car));
        }
        if(int(result.size())>=count)return result;
    }
    const auto& b = bikes.at(player);
    std::vector<size_t> list;
    for (size_t i = 0; i < bikes.size(); ++i)
        if (i != player && std::find(result.begin(),result.end(),i)==result.end()) list.push_back(i);
    auto score = [&](const Bike& a) {
        return std::abs(float(a.power) / (a.weight + 70) - float(b.power) / (b.weight + 70)) +
               std::abs(a.power - b.power) * .001f + (a.racing == b.racing ? 0.f : 2.f);
    };
    std::stable_sort(list.begin(), list.end(), [&](auto i, auto j) { return score(bikes[i]) < score(bikes[j]); });
    for(auto i:list)if(int(result.size())<count)result.push_back(i);
    return result;
}
} // namespace tt::game
