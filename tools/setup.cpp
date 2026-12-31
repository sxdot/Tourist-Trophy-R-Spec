// Disc-driven native setup, optional comparison with TT in an isolated EE,
// and a separate reconstruction of the player parameters from a live entry.
#include "tt/assets.h"
#include "tt/bike_parameters.h"
#include "tt/bike_engine.h"
#include "tt/bike_rig.h"
#include "tt_race.h"
#include "tt/tuning.h"
#include "gt4r/sim/quick_tune.h"
#include "gt4r/audio/car_sound.h"

#include "base/log.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>

namespace {
using namespace gt4r;
using gt3r::diff::Arg;
using gt3r::diff::Ee;
using E = sim::Equipment;
using Block = std::array<u8, tt::BikeParameters::size>;
using std::string;

void print(const string& key, const auto& value) { std::cout << key << '=' << value << '\n'; }

void rebuild(const char* path) {
    const auto ram = tt::read_snapshot(path);
    const auto race = tt::find_race(ram, tt::Race::free_run);
    const u32 c = race.conductor, p = race.params();
    const u32 entry = race.entry(ram);
    print("car_id", rd32(ram, entry + 0xfd8));
    // Stop immediately after the original point-clearance pass on player one.
    // Two different fills protect the comparison against stale captured fields.
    struct Done {};
    Ee ee;
    Block first;
    for (int fill : {0, 0xa5}) {
        tt::load_snapshot(ee, ram);
        std::memset(ee.host_ptr(p, first.size()), fill, first.size());
        unsigned specs = 0, converts = 0, limits = 0;
        ee.probe(0x3a0bf8, [&](Ee& e) { if (e.a(1) == entry + 0xfd8) ++specs; });
        ee.probe(0x3089f8, [&](Ee& e) { if (e.a(0) == p) ++converts; });
        ee.probe(0x2febe8, [&](Ee& e) { if (e.a(0) == p) ++limits; });
        ee.probe(0x2f1ecc, [&](Ee& e) {
            if (e.g32(18) != race.bike()) throw FormatError("Unexpected setup order");
            throw Done{};
        });
        try {
            ee.call(0x2f1878, {Arg::ptr(c), Arg::integer(ram[c+0x20a24])}, 50'000'000);
            throw FormatError("Player setup did not reach clearance");
        } catch (Done&) {}
        if (specs != 1 || converts != 1 || limits != 1) throw FormatError("Incomplete player setup");
        const auto data = ee.host_ptr(p, first.size());
        if (!fill) std::copy_n(data, first.size(), first.begin());
        else if (!std::equal(first.begin(), first.end(), data)) throw FormatError("Setup retained old data");
    }
    u32 changed = 0, largest = 0, where = 0;
    for (u32 off = 0; off < first.size(); off += 4) {
        const u32 a = rd32(first, off), b = rd32(ram, p + off);
        if (a == b) continue;
        ++changed;
        const u32 distance = a > b ? a - b : b - a;
        if (distance > largest) largest = distance, where = off;
    }
    print("fills_equal", 1);
    print("words", first.size()/4);
    print("changed_words", changed);
    print("largest_word_distance", largest);
    print("largest_word_offset", where);
}

struct Edit {
    string name;
    u32 at = 0, setter = 0, level = 0;
    bool pair = false;
    u32 reset = 0;
    tt::tour::ArcadeTune quick{};
    db::PartId selected=db::kNoPart,enemy=db::kNoPart;
    void apply(E& eq, const sim::Spec& stock) const {
        if (!at) return;
        eq.set_b(at, u8(level));
        if (pair) eq.set_b(at+1, u8(level));
        if (at == E::GearSlider) tt::generate_gear_ratios(eq, stock);
    }
};

struct Counts {
    size_t bikes = 0, computed = 0, scooters = 0, specs = 0, gear_words = 0;
    size_t compared = 0, stock_assigned = 0, assigned = 0, menus = 0, hidden = 0;
    size_t sound_paths = 0, sound_changes = 0;
    struct Sweep { size_t tests = 0, spec_changes = 0, param_changes = 0; };
    std::map<string, Sweep> sweep;
};

// Private interpreter workspace below the loaded program, separate from
// the capture's database, race, live vehicle heap and the interpreter stack.
struct Original {
    static constexpr u32 eq = 0x50010, spec = 0x51000, params = 0x52000;
    static constexpr u32 info = 0x54000, points = info+0x100, rig = 0x55000, rules = 0x56000;
    Ee ee;
    u32 manager=0,scene=0,player=0;
    static constexpr u32 work=0x57000, parts=0x58000, graph=0x69000;
    u32 parts_size = 0;
    u64 parts_code = 0;
    std::vector<std::string> sound_paths;
    std::array<u8, E::kSize> initial{};

    explicit Original(const char* path) {
        auto ram = tt::read_snapshot(path);
        const auto race = tt::find_race(ram, tt::Race::free_run);
        tt::load_snapshot(ee, ram);
        // The database lock asks for the current EE thread.
        ee.hle(0x4fa710,[](Ee& e){e.set_v0(0);});
        // 411ED0 requests the CARS list through disc I/O. The capture has no
        // running IOP, so supply only the exact requested bytes and let TT's
        // 412108 and 40E4A0 select and fit both parts.
        ee.hle(0x47db20,[this](Ee& e) {
            std::ostringstream want;
            want << "CARS/" << std::uppercase << std::hex << std::setfill('0') << std::setw(16) << parts_code;
            const auto file=reinterpret_cast<const char*>(e.host_ptr(e.a(1),128));
            if (!parts_size || !std::memchr(file,0,128) || !std::string_view(file).ends_with(want.str()))
                throw FormatError("Unexpected TT setup file request: "+std::string(file,std::find(file,file+128,'\0')));
            const u32 result=e.a(0);
            e.w32(result,0);
            e.w32(result+8,parts_size);
            e.w32(result+0x10,parts);
            e.set_v0(result);
        });
        // Temporary 30BF98 engine graph on the menu, overwritten per bike.
        ee.hle(0x4a45f8,[](Ee& e) {
            if(e.a(0)!=0x1868)throw FormatError("Unexpected TT setup allocation");
            std::memset(e.host_ptr(graph,0x1868),0,0x1868);
            e.set_v0(graph);
        });
        ee.hle(0x4a45d0,[](Ee& e) {
            if (e.a(0) && e.a(0)!=parts && e.a(0)!=graph) throw FormatError("Unexpected TT setup free");
        });
        // Capture both names at the file submission boundary, after the
        // original part readers, variant lookup and path formatting.
        ee.hle(0x42f240,[this](Ee& e) {
            const auto file=reinterpret_cast<const char*>(e.host_ptr(e.a(0),32));
            if(!std::memchr(file,0,32))throw FormatError("Unterminated TT sound path");
            sound_paths.emplace_back(file);
            e.set_v0(0);
        });
        manager=rd32(ram,race.conductor);
        scene=rd32(ram,manager+0x84);
        player=race.entry(ram)+0xfd8;
        ee.call(0x3061f8, {Arg::ptr(race.conductor)});
        std::memset(ee.host_ptr(eq-16, 0x6100), 0, 0x6100);
    }

    void prepare_parts(u64 code, ByteSpan bytes) {
        if (bytes.empty() || bytes.size()>0x10000) throw FormatError("Invalid TT CARS file size");
        parts_code=code;
        parts_size=u32(bytes.size());
        ee.write_bytes(parts,bytes);
    }

    void prepare(u32 id, ByteSpan car) {
        const u32 start = rd32(car, 0x10), end = rd32(car, 0x14);
        const auto block = tt::BikeRig::block(car);
        const u32 at = rd32(car, start + 0x34), n = rd32(car, start + 0x30);
        if (at > end || n > (end-at)/16 || n > (rig-points)/16)
            throw FormatError("Invalid bike point list");
        ee.write_bytes(info, car.subspan(start, 0x64));
        ee.write_bytes(points, car.subspan(at, 16*n));
        ee.write_bytes(rig, block);
        ee.w32(info + 0x34, points);
        ee.w32(info + 0x60, rig);
        std::memset(ee.host_ptr(eq, initial.size()), 0, initial.size());
        if (!ee.call(0x40bed0, {Arg::ptr(eq), Arg::integer(id)}, 50'000'000).v0_s32() ||
            ee.r32(eq) != id) throw FormatError("TT could not load bike from the captured database");
        ee.read_bytes(eq, initial.data(), initial.size());
    }

    void menu(u32 fn,int power,int kg,sim::GearSliderRange gear,int tire,Counts& out) {
        const u32 game=ee.r32(0x5857dc), entry=player-0xfd8;
        ee.w32(ee.r32(manager+0x60),1);
        ee.w16(entry+0x117c,0);
        ee.w32(game+0x1c8,tire);
        ee.write_bytes(player,initial);
        std::memset(ee.host_ptr(work,0x500),0,0x500);
        ee.call(fn,{Arg::ptr(work),Arg::ptr(scene)},50'000'000);
        const auto expect=[&](const char* field,int actual,int value) {
            if(actual!=value)throw FormatError("Quick menu "+std::string(field)+
                " TT "+std::to_string(actual)+" native "+std::to_string(value));
        };
        expect("power",ee.r32(work+0x364),power);
        expect("weight",ee.r32(work+0x37c),kg);
        expect("tire",ee.r32(work+0x394),tire);
        expect("front",ee.r32(work+0x3b8),tire);
        expect("rear",ee.r32(work+0x3bc),tire);
        expect("speed",ee.r8(work+0x3b4),gear.value);
        expect("min",ee.r8(work+0x3b5),gear.min);
        expect("max",ee.r8(work+0x3b6),gear.max);
        expect("dry",ee.r32(work+0x490),1);
        ++out.menus;
        out.hidden+=power==0;
    }

    void sound(const gt3r::Volume& volume,const audio::CarSoundFiles& files,Counts& out) {
        const u32 entry=player-0xfd8;
        std::copy_n(ee.host_ptr(eq,E::kSize),E::kSize,ee.host_ptr(player,E::kSize));
        ee.w32(entry+0x48bc,0);
        sound_paths.clear();
        const auto heap=ee.r32(0x585f28);
        ee.call(0x36aca8,{Arg::ptr(entry)});
        ee.w32(0x585f28,heap);
        if(sound_paths!=std::vector<std::string>{"moto"+files.engine,"moto"+files.exhaust})
            throw FormatError("TT engine or exhaust sound selection differs");
        for(const auto& path:sound_paths)
            if(!volume.find(path))throw FormatError("Missing TT bank "+path);
        out.sound_paths+=sound_paths.size();
    }

    Block check(const Edit& edit, const E& native, const sim::Spec& s, const tt::BikeParameters& p, Counts& out) {
        ee.write_bytes(eq, initial);
        if(edit.enemy!=db::kNoPart) {
            std::memset(ee.host_ptr(eq,E::kSize),0,E::kSize);
            if(!ee.call(0x40be90,{Arg::ptr(eq),Arg::integer(edit.enemy)}).v0_s32())
                throw FormatError("TT could not load event equipment");
        } else if(edit.reset) {
            // The Quick Tune setters consume MQuickWork and the original
            // entry. Then slot 94 looks up this bike's tires on its own.
            const auto& q=edit.quick;
            ee.write_bytes(player,initial);
            if(edit.reset==0x33ff28) {
                ee.w8(player+0x160,q.other);
                ee.w8(player+0x161,q.other);
                ee.w8(player+0x165,1);
            } else {
                std::memset(ee.host_ptr(work,0x500),0,0x500);
                ee.w32(work+0x3ac,q.weight);
                ee.w32(work+0x3b0,q.power);
                ee.w8(work+0x3b4,q.speed);
                ee.w32(work+0x3b8,q.front);
                ee.w32(work+0x3bc,q.rear);
                ee.w32(work+0x3c8,1);
                ee.w32(work+0x48c,1);
                ee.call(edit.reset==0x339588?0x10d398:0x10e1d0,{Arg::ptr(work),Arg::ptr(scene)});
            }
            ee.w32(ee.r32(manager+0x60),1);
            ee.call(edit.reset,{Arg::ptr(scene)});
            std::copy_n(ee.host_ptr(player,E::kSize),E::kSize,ee.host_ptr(eq,E::kSize));
        } else if(edit.selected!=db::kNoPart) {
            ee.call(0x40e4a0,{Arg::ptr(eq),Arg::integer(edit.selected)});
        } else if (edit.setter) {
            // TT setting sheets start at object+8. Select sheet zero.
            ee.w32(eq - 8 + 0x4d8, 0);
            ee.call(edit.setter, {Arg::ptr(eq-8), Arg::integer(edit.level)});
            if (edit.pair) ee.call(edit.setter + 0x28, {Arg::ptr(eq-8), Arg::integer(edit.level)});
        } else if (edit.at == E::GearSlider) {
            ee.w8(eq + E::GearSlider, u8(edit.level));
            ee.call(0x40ac98, {Arg::ptr(eq)});
        }
        const auto fail = [&](const char* phase, u32 off, unsigned original, unsigned prediction) {
            std::ostringstream msg;
            msg << phase << " mismatch at +0x" << std::hex << off << ", TT 0x" << original
                << ", native 0x" << prediction << " for " << edit.name << ' ' << std::dec << edit.level;
            throw FormatError(msg.str());
        };
        for (u32 i = 0; i < E::kSize; ++i) {
            // 40AC98 copies twelve words from the stack. Only reverse plus n
            // are generated. 408D48 replaces all remaining slots with -1.
            if (i >= E::GearRatios + 2*(s.gears()+1) && i < E::FinalDrive) continue;
            if (ee.r8(eq+i) != native.b(i)) fail("equipment", i, ee.r8(eq+i), native.b(i));
        }
        out.gear_words += 1 + s.gears();
        ee.call(0x3a0bf8, {Arg::ptr(spec), Arg::ptr(eq), Arg::integer(0), Arg::integer(0),
                           Arg::integer(0), Arg::ptr(0x5f2ff0), Arg::ptr(rig)});
        for (u32 i = 0; i < s.bytes.size(); ++i)
            if (ee.r8(spec+i) != s.b(i)) fail("spec", i, ee.r8(spec+i), s.b(i));
        ++out.specs;
        // The captured road setup clears ASM and retains TCS. Fresh engine,
        // paved road, human control, no cap, no computer grip adjustment.
        ee.call(0x39eed0, {Arg::ptr(spec)});
        ee.call(0x2fe6e8, {Arg::integer(0), Arg::ptr(rig)});
        std::memset(ee.host_ptr(params, p.size), 0, p.size);
        ee.call(0x3089f8, {Arg::ptr(params), Arg::ptr(spec), Arg::integer(0), Arg::integer(0),
                           Arg::ptr(rules), Arg::integer(0)});
        ee.call(0x2febe8, {Arg::ptr(params), Arg::ptr(info)});
        Block actual;
        ee.read_bytes(params, actual.data(), actual.size());
        const Block predicted = p.relocated(params);
        for (u32 i = 0; i < actual.size(); ++i) {
            out.assigned += p.written[i];
            if (actual[i] != predicted[i]) fail("parameter", i, actual[i], predicted[i]);
            ++out.compared;
        }
        return actual;
    }
};

void inspect(const gt3r::Volume& volume, db::SpecDb& db, const db::CarEntry& bike,
             const std::map<u32,db::Opponent>& entrants,Original* original, bool sweep, bool arcade, bool garage, bool detail, Counts& out) {
    const auto car = tt::require(volume, "car/open/" + bike.model);
    const auto stock = tt::stock_bike(db, bike.label);
    const auto s = tt::bike_spec(db, stock);
    const auto p = tt::bike_parameters(s, car);
    const auto g = db::part_row(db, stock.part(E::Gear));
    ++out.bikes;
    out.computed += g[0x25] != 0;
    out.scooters += s.b(0x158) == 7;
    out.stock_assigned += p.written.count();
    if (detail) {
        print("model", bike.model);
        print("bike_kg", s.weight_kg());
        print("mass_kg", p.f(0x48).host());
        print("sprung_kg", p.f(0x4c).host());
        print("wheelbase_m", p.f(0x18).host());
        print("trail_m", p.f(0x1134).host());
        print("lean_rad", p.f(0x113c).host());
        print("front_rate", p.f(0x328).host());
        print("rear_rate", p.f(0x39c).host());
        print("front_spring", int(s.b(0x58)));
        print("rear_spring", int(s.b(0x70)));
        print("auto_speed", int(stock.b(E::GearSlider)));
        print("roller", int(s.b(0x159)));
        print("pointers", p.pointers.count());
        print("rev_limit_rpm", p.h(0x20c));
        print("speed_estimate_mps", p.f(0x101c).host());
        print("gearbox", s.b(0x158) == 7 ? "cvt" : g[0x25] ? "generated" : "fixed");
        for (int k = 1; k <= s.gears(); ++k) {
            const auto key = "gear." + std::to_string(k);
            print(key + ".word", s.h(0x138 + 2*k));
            print(key + ".value", p.f(0x280 + 4*k).host());
        }
    }
    if (!original) return;
    original->prepare(bike.id, car);
    const Block baseline = original->check({}, stock, s, p, out);
    const auto compare=[&](const string& key,const Edit& edit,const E& eq) {
        const auto spec=tt::bike_spec(db,eq);
        const auto params=tt::bike_parameters(spec,car);
        const auto actual=original->check(edit,eq,spec,params,out);
        auto& counts=out.sweep[key];
        ++counts.tests;
        counts.spec_changes+=spec.bytes!=s.bytes;
        counts.param_changes+=actual!=baseline;
    };
    for(const auto& [id,row]:entrants)if(row.car_id==bike.id) {
        Edit edit;
        edit.name="ENEMY_CARS";
        edit.level=id;
        edit.enemy=db::part_id(38,id);
        compare("entrant",edit,tt::entered_bike(db,row));
    }
    if(garage) {
        const auto parts=db.car_file(stock.part(E::Car));
        if(!parts || parts->size()<8 || gt3r::read_le<u64>(*parts,0)>(parts->size()-8)/16)
            throw FormatError("Invalid TT parts list");
        const auto base=audio::car_sound_files(db,stock);
        original->sound(volume,base,out);
        const auto count=gt3r::read_le<u64>(*parts,0);
        for(size_t i=0;i<count;++i) {
            const auto id=gt3r::read_le<u64>(*parts,8+16*i);
            const auto table=id>>32;
            if(table!=20 && table!=25 && table!=26)continue;
            const auto slot=table==20?E::Muffler:table==25?E::FrontTire:E::RearTire;
            auto sheet=stock;
            sheet.set_part(slot,id);
            const auto tune=tt::tour::changes(db,stock,sheet);
            const auto eq=tt::tour::fitted_bike(db,bike.label,tune);
            Edit edit{table==20?"exhaust":table==25?"front_tire":"rear_tire"};
            edit.selected=id;
            edit.level=u32(id);
            compare(edit.name,edit,eq);
            if(table==20) {
                const auto files=audio::car_sound_files(db,eq);
                original->sound(volume,files,out);
                out.sound_changes+=files.exhaust!=base.exhaust;
            }
        }
    }
    if(arcade) {
        const auto parts=db.car_file(stock.part(E::Car));
        if (!parts) throw FormatError("Missing TT CARS file");
        original->prepare_parts(stock.part(E::Car),*parts);
        const auto range=sim::quick_tune_gears(db,stock);
        const auto power=tt::arcade_power(db,stock,s);
        original->menu(0x10d108,power,s.weight_kg(),range,1,out);
        original->menu(0x10df48,power,s.weight_kg(),range,4,out);
        const auto test=[&](const char* name,u32 reset,tt::tour::ArcadeTune quick) {
            Edit edit{name,0,0,u32(quick.front),false,reset,quick};
            auto eq=stock;
            quick.fit(db,eq,reset!=0x33ff28);
            compare(name,edit,eq);
        };
        for(int kind=0;kind<5;++kind) {
            test("arcade",0x339588,{kind,kind});
            test("time_trial",0x36df90,{kind,kind});
            test("battle",0x33ff28,{-1,-1,kind});
        }
        test("quick",0x339588,{0,1,-1,10,-7,range.min});
        test("quick",0x36df90,{1,0,-1,-5,6,range.max});
        test("quick",0x339588,{2,4,-1,12,-5,range.max});
        test("quick",0x36df90,{4,2,-1,-10,7,range.min});
    }
    if (!sweep) return;
    const auto test = [&](const string& name, u32 offset, u32 setter, int min, int max, bool pair = false) {
        for (int i = min; i <= max; ++i) {
            Edit edit{name, offset, setter, u32(i), pair};
            auto eq = stock;
            edit.apply(eq, s);
            compare(name, edit, eq);
        }
    };
    const auto row = db::part_row(db, stock.part(E::Suspension));
    test("front_preload", tt::PreloadFront, 0x405e78, 1, row[0x71]);
    test("rear_preload", tt::PreloadRear, 0x405ea0, 1, row[0x72]);
    test("front_spring", tt::SpringLevelFront, 0x405e28, 1, row[0x6f]);
    test("rear_spring", tt::SpringLevelRear, 0x405e50, 1, row[0x70]);
    test("front_compression", E::Dampers, 0x405a80, 1, row[0x48], true);
    test("front_rebound", E::Dampers+2, 0x405b18, 1, row[0x4f], true);
    test("rear_compression", E::Dampers+4, 0x405bb0, 1, row[0x56], true);
    test("rear_rebound", E::Dampers+6, 0x405c48, 1, row[0x5d], true);
    if (g[0x25]) test("auto_speed", E::GearSlider, 0, g[0x26], g[0x27]);
    if (s.b(0x158) == 7) test("roller", tt::Roller, 0x405858, 1, g[0x2d]);
}

int usage() {
    std::cerr << "usage: ttsetup <TT.iso> [--model ttap0002] [--compare race.ram [--sweep] [--arcade] [--garage] [--entrants]]\n"
                 "       ttsetup --rebuild race.ram\n";
    return 2;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc < 2) return usage();
    std::cout << std::setprecision(10);
    if (string(argv[1]) == "--rebuild") {
        if (argc != 3) return usage();
        rebuild(argv[2]);
        return 0;
    }
    string model;
    const char* path = nullptr;
    bool sweep = false,arcade=false,garage=false,events=false;
    for (int i = 2; i < argc; ++i) {
        const string arg(argv[i]);
        if (arg == "--model" && model.empty() && i+1 < argc) model = argv[++i];
        else if (arg == "--compare" && !path && i+1 < argc) path = argv[++i];
        else if (arg == "--sweep" && !sweep) sweep = true;
        else if (arg == "--arcade" && !arcade) arcade = true;
        else if (arg == "--entrants" && !events) events=true;
        else if (arg == "--garage" && !garage) garage = true;
        else return usage();
    }
    if ((sweep || arcade || garage || events) && !path) return usage();
    gt3r::log_set_level(gt3r::LogLevel::Warn);
    auto file = gt3r::File::open(argv[1]);
    if (!file) throw FormatError("Cannot open TT image");
    auto image = tt::mount(*file, nullptr, path ? tt::DiscUse::USReference : tt::DiscUse::Assets);
    gt3r::Volume volume(image, 0, image.size(), "TT.VOL");
    auto db = tt::database(volume);
    std::unique_ptr<Original> original;
    if (path) original = std::make_unique<Original>(path);
    Counts out;
    std::map<u32,db::Opponent> entrants;
    if(events) {
        db::RaceEvents source(db,[&](const string& key)->std::optional<Bytes>{
            if(!volume.find(key))return {};
            return tt::require(volume,key);
        });
        for(const auto& key:source.labels())if(auto row=source.event(key))for(auto e:source.pool(*row)) {
            e.paint=0; // 40F058 applies the pool paint after 40BE90
            entrants.emplace(e.enemy_id,e);
        }
    }
    for (const auto& bike : db.cars()) {
        if (!model.empty() && model != bike.model) continue;
        try {
            inspect(volume, db, bike, entrants,original.get(), sweep, arcade, garage, !model.empty(), out);
        } catch (const std::exception& e) {
            throw FormatError(bike.model + ": " + e.what());
        }
    }
    if (!out.bikes) throw FormatError("No matching TT bike");
    print("bikes", out.bikes);
    print("generated", out.computed);
    print("scooters", out.scooters);
    print("stock_parameter_bytes", out.stock_assigned);
    if(garage) {
        print("sound_paths",out.sound_paths);
        print("sound_changes",out.sound_changes);
    }
    if(arcade) {
        print("menu_compared",out.menus);
        print("menu_hidden",out.hidden);
    }
    print("specs_compared", out.specs);
    print("gear_words_compared", out.gear_words);
    print("parameter_bytes_assigned", out.assigned);
    print("parameter_bytes_compared", out.compared);
    for (const auto& [name, counts] : out.sweep) {
        print(name + ".trials", counts.tests);
        print(name + ".spec_changes", counts.spec_changes);
        print(name + ".param_changes", counts.param_changes);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ttsetup: " << e.what() << '\n';
    return 1;
}
