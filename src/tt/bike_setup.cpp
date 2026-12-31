#include "tt/tuning.h"

#include "base/ee_float.h"
#include "gt4r/sim/quick_tune.h"
#include "gt4r/sim/ai/entrant.h"
#include "gt4r/sim/race_tires.h"

#include <algorithm>
#include <set>

namespace tt {
namespace {
using namespace gt4r;
using E = sim::Equipment;
using gt3r::ee::F;
using gt3r::ee::int_to_f;

ByteSpan part(db::SpecDb& db, const E& eq, E::Slot slot, size_t size) {
    const auto row = db::part_row(db, eq.part(slot));
    if (row.size() != size) throw FormatError("Unexpected TT bike part at slot " + std::to_string(slot));
    return row;
}

// The spec builder resolves the levels again, even when the equipment still
// holds a previous value in GT4's legacy ride or spring fields.
void resolve_levels(E& eq, ByteSpan row) {
    for (u32 a = 0; a < 2; ++a) {
        const u32 r = 6 * a, k = 0x34 + 3 * a;
        const int h = level_value(gt3r::read_le<s16>(row, r), gt3r::read_le<s16>(row, r + 2),
                                  row[0x71 + a], eq.b(PreloadFront + a));
        const int spring = level_value(row[k], row[k + 1], row[0x6f + a], eq.b(SpringLevelFront + a));
        eq.set_h(E::RideFront + 2 * a, u16(h));
        eq.set_b(E::SpringFront + a, u8(spring));
    }
}
} // namespace

int level_value(int low, int high, int levels, int index) {
    // 40CDE8 divides signed integers before adding the lower endpoint.
    if (levels <= 1) return low;
    if (index < 1 || index > levels || levels > 255 || low < -32768 || high > 32767 || low > high)
        throw FormatError("Invalid TT setting range or level");
    return low + (high - low) * (index - 1) / (levels - 1);
}

// MCarGarage.updateCurrentStatus passes no model to 3A0BF8. 2FE840
// therefore loads the chassis radii and subtracts the tire deflection.
F garage_radius(const sim::Spec& s) {
    return F::raw(rd32(s.bytes,0x134))-int_to_f(20)*F::raw(0x38d1b715);
}

void generate_gear_ratios(E& eq, const sim::Spec& s) {
    // 2F8C40. The European Z1000 S1 and GS1000R use the five-speed
    // row of the shared gearbox table. Keep TT's radius and final drive.
    const int gears = s.gears();
    const int speed = 10 * eq.b(E::GearSlider);
    const F radius=garage_radius(s);
    if ((gears != 5 && gears != 6) || s.b(2) != 1 || speed <= 0 || s.sh(0x150) <= 0 ||
        (s.b(0x154) == 1 && s.sh(0x152) <= 0) || !(radius > F{}) || !s.b(0xbd))
        throw FormatError("Invalid TT generated gearbox");
    const F t = int_to_f(speed - 150) / int_to_f(250);
    const auto step = [t](int a, int b) {
        const F lo = int_to_f(200) / int_to_f(b);
        return lo + t * (int_to_f(200) / int_to_f(a) - lo);
    };
    F gap = gears == 5 ? step(155, 165) : step(165, 175);
    const F growth = gears == 5 ? step(188, 190) : step(190, 192);
    const F first = step(190, 200);
    const F milli = F::raw(0x3a83126e);
    F drive = int_to_f(s.sh(0x150)) * milli;
    if (s.b(0x154) == 1) drive = drive * (int_to_f(s.sh(0x152)) * milli);
    const F omega = int_to_f(100 * s.b(0xbd)) * F::raw(0x3dd6774e);
    F ratio = ((omega * radius) / (int_to_f(speed) * F::raw(0x3e8e38e3))) / drive;
    for (int i = gears; i; --i) {
        if (i == 1) ratio = ratio * first;
        eq.set_h(E::GearRatios + 2 * i, u16(gt3r::ee::to_int(ratio * int_to_f(1000))));
        ratio = ratio * gap;
        gap = gap * growth;
    }
    const int rev = 3 * int(s16(eq.h(E::GearRatios + 2))) + int(s16(eq.h(E::GearRatios + 4)));
    eq.set_h(E::GearRatios, u16(rev / 4));
}

// 134408. The menu saves the final drive, then copies forward gears 1..n.
// 40AC98 also writes reverse when a gearbox is first installed.
void garage_auto(db::SpecDb& db,E& eq) {
    eq.set_h(E::FinalDrive2,eq.h(E::FinalDrive));
    const auto reverse=eq.h(E::GearRatios);
    generate_gear_ratios(eq,bike_spec(db,eq));
    eq.set_h(E::GearRatios,reverse);
}

// MCarGarage.getGearRange, 133670 -> 2F9050 -> 2F8F28. Changing Final
// after Auto leaves these bounds unchanged until the next Auto edit.
std::array<int,23> garage_gear_range(db::SpecDb& db,const E& eq) {
    const auto row=part(db,eq,E::Gear,49);
    const int n=row[0x24];
    std::array<int,23> out{rd16(row,0x18),rd16(row,0x1a),row[0x26],row[0x27],n};
    if(row[0x26]>=row[0x27])return out;
    E generated=eq;
    generated.set_h(E::FinalDrive,eq.h(E::FinalDrive2));
    generate_gear_ratios(generated,bike_spec(db,generated));
    const auto ratio=[&](int i){return int(s16(generated.h(E::GearRatios+2*i)));};
    out[7]=ratio(0)*7/8;
    out[8]=ratio(0)*9/8;
    out[6]=out[10]=ratio(1)*9/8;
    for(int i=1;i<n;++i) {
        out[7+2*i]=(2*ratio(i)+ratio(i+1))/3;
        out[8+2*(i+1)]=(ratio(i)+2*ratio(i+1))/3;
    }
    out[5]=out[7+2*n]=ratio(n)*7/8;
    return out;
}

static E finish_bike(db::SpecDb& db, E eq, bool settings=false) {
    const auto suspension = part(db, eq, E::Suspension, 115);
    const auto gear = part(db, eq, E::Gear, 49);
    eq.set_b(NumberPlate, 0xff);
    eq.set_b(Roller, gear[0x30]);
    for (u32 a = 0; a < 2; ++a) {
        eq.set_b(PreloadFront + a, suspension[4 + 6 * a]);
        eq.set_b(SpringLevelFront + a, suspension[0x36 + 3 * a] / 10);
    }
    // 40C2B0 overrides the sheet heights and spring values last.
    // 4094A0 still resolves the one-based TT levels in the live spec.
    if(!settings)resolve_levels(eq, suspension);
    if (gear[0x25]) generate_gear_ratios(eq, bike_spec(db, eq));
    return eq;
}

E stock_bike(db::SpecDb& db, const std::string& label) {
    E eq;
    if (!sim::stock_equipment(db, label, eq)) throw FormatError("Missing TT bike " + label);
    return finish_bike(db,eq);
}

E entered_bike(db::SpecDb& db,const db::Opponent& row) {
    // 40BE90 dispatches table 38 to 40C0E0 (Online 303FE8).
    // Use GT4R's parts and DEFAULT_PARAM loader. A default Program
    // defers the computed ratios to the motorcycle generator above.
    E eq;
    if(!sim::ai::opponent_equipment(db,{},row,eq))
        throw FormatError("Missing TT race equipment for "+row.car);
    return finish_bike(db,eq,row.param_id!=0xffffffffu);
}

sim::Spec bike_spec(db::SpecDb& db, const E& input) {
    E eq = input;
    resolve_levels(eq, part(db, eq, E::Suspension, 115));
    const auto car = part(db, eq, E::Car, 27);
    const auto chassis = part(db, eq, E::Chassis, 117);
    const auto gear = part(db, eq, E::Gear, 49);
    if (chassis[0x6f] != 1) throw FormatError("Expected a two-wheel chassis");
    sim::Spec s;
    sim::build_spec(db, sim::Program{}, eq, 0, s);
    // 4094A0 and 4091E0. Both mass fields come from the same halfword.
    s.set_b(1, car[0x15]);
    s.set_b(2, chassis[0x6f]);
    s.set_b(4, car[0x16]);
    // 40DDA0 follows Online 305BD0, with the kind byte moved two
    // places. 40E3C8 returns -1 for an absent muffler.
    int kind=0;
    switch(car[0x13]) {
        case 1: kind=3; break;
        case 2: kind=2; break;
        case 0:
        case 3: kind=eq.part(E::Muffler)!=db::kNoPart && part(db,eq,E::Muffler,7)[6]>0; break;
    }
    s.set_b(0x120,kind);
    s.set_h(0x10, rd16(chassis, 0x50));
    s.set_h(0x1a, rd16(chassis, 0x54));
    s.set_h(0x20, rd16(chassis, 0x56));
    s.set_h(0x3a, rd16(chassis, 0x56));
    s.set_b(0x22, chassis[0x6c]);
    s.set_b(0x27, chassis[0x6e]);
    for (u32 a = 0; a < 2; ++a) {
        s.set_b(0x2a + a, chassis[0x5e + 2 * a] + 124);
        s.set_b(0x38 + a, chassis[0x72 + a] + eq.b(E::GripAdd));
    }
    std::copy_n(chassis.begin() + 0x62, 8, s.bytes.begin() + 0x30);
    std::copy_n(chassis.begin() + 0x48, 4, s.bytes.begin() + 0x134);
    // 3A0BF8 finalizes the bike spec. The scooter fallback tests the
    // combined little-endian kind and roller bytes, not just the kind.
    s.set_b(0x159, level_value(gear[0x2e], gear[0x2f], gear[0x2d], eq.b(Roller)));
    if (s.h(0x158) == 7) s.set_b(0x159, 80);
    if (s.sh(0x40) == 20000) s.set_h(0x40, 7000);
    s.set_b(0x24, chassis[0x6d] * 10);
    s.set_b(0x25, s.b(0x24) * 40 / 100);
    s.set_b(0x26, s.b(0x24) * 13 / 100);
    if (!s.b(0x11c)) s.set_b(0x11c, 20);
    if (!s.b(0x112)) s.set_b(0x112, 200);
    // 3A1020. The shared builder supplies the car's default (140).
    // Stock TT brakes leave this byte unset and layout 1 defaults to 120.
    s.set_b(0x1aa, 120);
    return s;
}
} // namespace tt

namespace tt::tour {
std::vector<Adjustment> adjustments(gt4r::db::SpecDb& db,const gt4r::sim::Equipment& eq) {
    std::vector<Adjustment> options;
    const auto s=part(db,eq,E::Suspension,115);
    const auto g=part(db,eq,E::Gear,49);
    const auto brakes=part(db,eq,E::BrakeController,11);
    auto setting=[&](const char* name,int Tune::*member,int byte,int end,bool pair=false,int begin=1) {
        if(begin<end)options.push_back({name,member,begin,end,eq.b(byte),byte,pair});
    };
    setting("Front spring",&Tune::front_spring,SpringLevelFront,s[0x6f]);
    setting("Rear spring",&Tune::rear_spring,SpringLevelRear,s[0x70]);
    setting("Front preload",&Tune::front_preload,PreloadFront,s[0x71]);
    setting("Rear preload",&Tune::rear_preload,PreloadRear,s[0x72]);
    setting("Front compression",&Tune::front_compression,E::Dampers,s[0x48],true);
    // 405B18/405B40 write both values, although 409A78/409A94 read
    // compression again when constructing the front rebound coefficients.
    setting("Front rebound",&Tune::front_rebound,E::Dampers+2,s[0x4f],true);
    setting("Front brake",&Tune::front_brake,E::BrakeFront,brakes[3]);
    setting("Rear brake",&Tune::rear_brake,E::BrakeRear,brakes[7]);
    setting("Rear compression",&Tune::rear_compression,E::Dampers+4,s[0x56],true);
    setting("Rear rebound",&Tune::rear_rebound,E::Dampers+6,s[0x5d],true);
    if(g[0x25])setting("Top speed",&Tune::gear,E::GearSlider,g[0x27],false,g[0x26]);
    setting("Roller weight",&Tune::roller,Roller,g[0x2d]);
    return options;
}

namespace {
struct Selection {
    E::Slot slot;
    int table,category;
    int Tune::*value;
};
constexpr Selection choices[]={{E::FrontTire,25,0x3a,&Tune::front_tire},
                                {E::RearTire,26,0x38,&Tune::rear_tire},
                                {E::Muffler,20,6,&Tune::exhaust}};

// Use the bike's own CARS list, including its tire dimensions. A
// category can point to different parts on different motorcycles.
auto parts_for(db::SpecDb& db,const E& eq) {
    auto file=db.car_file(eq.part(E::Car));
    if(!file || file->size()<8)throw FormatError("Missing TT parts list");
    if(gt3r::read_le<u64>(*file,0)>(file->size()-8)/16)throw FormatError("Incomplete TT parts list");
    return file;
}
void fit(db::SpecDb& db,E& eq,const Tune& t) {
    if(!t.front_tire && !t.rear_tire && !t.exhaust)return;
    const auto file=parts_for(db,eq);
    const auto n=gt3r::read_le<u64>(*file,0);
    for(auto [slot,table,offset,field]:choices) {
        const auto cat=t.*field-1;
        if(cat<0)continue;
        if(slot==E::Muffler && !cat) {
            eq.set_part(slot,db::kNoPart);
            continue;
        }
        bool found=false;
        for(size_t i=0;i<n;++i) {
            auto id=gt3r::read_le<u64>(*file,8+16*i);
            if((id>>32)!=u32(table) || (*file)[16+16*i]!=cat)continue;
            auto r=db::part_row(db,id);
            if(r.size()<=size_t(offset) || r[offset]!=cat)throw FormatError("Wrong TT part category");
            eq.set_part(slot,id);
            found=true;
            break;
        }
        if(!found)throw FormatError("Part unavailable for bike");
    }
}
} // namespace

std::array<const char*,2> fitted_tires(db::SpecDb& db,const E& eq) {
    constexpr const char* names[]{"Street","Performance","Hard","Medium","Soft"};
    std::array<const char*,2> out{"",""};
    for(size_t wheel=0;wheel<out.size();++wheel) {
        const auto& tire=choices[wheel];
        const auto row=db::part_row(db,eq.part(tire.slot));
        if(row.size()>size_t(tire.category) && row[tire.category]<std::size(names))
            out[wheel]=names[row[tire.category]];
    }
    return out;
}

std::array<PartChoices,3> part_choices(db::SpecDb& db,const E& stock) {
    const auto file=parts_for(db,stock);
    const auto n=gt3r::read_le<u64>(*file,0);
    std::array<PartChoices,3> out{};
    for(size_t index=0;index<std::size(choices);++index) {
        const auto [slot,table,offset,field]=choices[index];
        auto& c=out[index];
        c.setting=field;
        const auto installed=stock.part(slot);
        if(installed!=db::kNoPart) {
            const auto row=db::part_row(db,installed);
            if(row.size()<=size_t(offset))throw FormatError("Invalid stock part");
            c.stock=row[offset];
        }
        std::set<int> types{c.stock};
        for(size_t i=0;i<n;++i) {
            const auto id=gt3r::read_le<u64>(*file,8+16*i);
            if((id>>32)==u32(table))types.insert((*file)[16+16*i]);
        }
        c.categories.assign(types.begin(),types.end());
    }
    return out;
}

Tune changes(db::SpecDb& db,const E& stock,const E& eq) {
    if(stock.part(E::Car)!=eq.part(E::Car))throw FormatError("Wrong bike on setup sheet");
    Tune t;
    for(const auto& f:adjustments(db,stock)) {
        int v=eq.b(f.offset);
        if(v!=f.stock)t.*f.setting=v;
    }
    for(auto [slot,table,offset,field]:choices) {
        auto id=eq.part(slot);
        if(id==stock.part(slot))continue;
        if(id==db::kNoPart && slot==E::Muffler)t.*field=1;
        else {
            const auto row=db::part_row(db,id);
            if(u32(u64(id)>>32)!=u32(table) || row.size()<=size_t(offset))throw FormatError("Incorrect part in garage");
            t.*field=1+row[offset];
        }
    }
    const auto g=part(db,stock,E::Gear,49);
    if(g[0x25]) {
        if(eq.h(E::FinalDrive)!=stock.h(E::FinalDrive))t.final=eq.h(E::FinalDrive);
        if(eq.h(E::FinalDrive2)!=stock.h(E::FinalDrive2))t.last_final=eq.h(E::FinalDrive2);
        // Keep hand-edited ratios independent of the Auto slider. The last
        // final is the one used for the calculation before any final edit.
        E base=stock;
        if(t.last_final || t.gear) {
            base=eq;
            base.set_h(E::FinalDrive,eq.h(E::FinalDrive2));
            garage_auto(db,base);
        }
        for(u32 i=0;i<g[0x24] && i<t.ratios.size();++i) {
            u32 at=E::GearRatios+2*(i+1);
            if(eq.h(at)!=base.h(at))t.ratios[i]=eq.h(at);
        }
    }
    return t;
}

E apply(db::SpecDb& db,const E& stock,const Tune& tune) {
    E eq=stock;
    if(tune==Tune{})return eq;
    fit(db,eq,tune);
    for(const auto& item:adjustments(db,eq)) {
        if(!(tune.*item.setting))continue;
        const auto v=gt3r::u8(item.value(tune));
        eq.set_b(item.offset,v);
        if(item.pair)eq.set_b(item.offset+1,v);
    }
    const auto g=part(db,eq,E::Gear,49);
    if(g[0x25]) {
        const int low=rd16(g,0x18),high=rd16(g,0x1a);
        auto final=[&](int n){return u16(n && low>0 && low<=high?std::clamp(n,low,high):stock.h(E::FinalDrive));};
        if(tune.gear || tune.last_final) {
            eq.set_h(E::FinalDrive,final(tune.last_final));
            garage_auto(db,eq);
        }
        eq.set_h(E::FinalDrive,final(tune.final));
        for(u32 i=0;i<g[0x24] && i<tune.ratios.size();++i)if(tune.ratios[i])
            eq.set_h(E::GearRatios+2*(i+1),u16(tune.ratios[i]));
    }
    // 405E78 / 405EA0 change the level byte on the selected sheet.
    // Keep the old height here. 4094A0 resolves it when building a spec.
    return eq;
}

void ArcadeTune::fit(db::SpecDb& db,E& eq,bool player)const {
    // 10D398 / 10E1D0 apply these three sliders only to the player.
    // Keep TT's secondary reduction and motorcycle wheel radius.
    if(player && (power || weight || speed)) {
        if(!valid_levels())throw FormatError("Invalid Quick Tune levels");
        eq.set_b(E::PowerPct,u8(100+power));
        eq.set_b(E::WeightPct,u8(100+weight));
        if(speed) {
            const auto range=sim::quick_tune_gears(db,eq);
            if(speed<range.min || speed>range.max)throw FormatError("Invalid Quick Tune gearing");
            eq.set_b(E::GearSlider,u8(speed));
            generate_gear_ratios(eq,bike_spec(db,eq));
        }
    }
    const auto a=player?front:other,b=player?rear:other;
    if(a<0 && b<0)return;
    // 339588 / 33FF28 / 36DF90. Use the same available parts and
    // per-axle fallback as Online. All US TT course types are paved.
    eq.set_b(0x160,u8(a));
    eq.set_b(0x161,u8(b));
    eq.set_b(0x165,0);
    sim::fit_race_tires(db,[&](const std::string&){return db.car_file(eq.part(E::Car));},eq,0,a,b);
}

sim::Equipment fitted_bike(db::SpecDb& db,const std::string& label,const Tune& tune,ArcadeTune arcade,bool player) {
    auto eq=stock_bike(db,label);
    if(player)eq=apply(db,eq,tune);
    arcade.fit(db,eq,player);
    return eq;
}

sim::Spec prepared(db::SpecDb& db,const std::string& label,const Tune& tune,ArcadeTune arcade,bool player) {
    return bike_spec(db,fitted_bike(db,label,tune,arcade,player));
}
} // namespace tt::tour
