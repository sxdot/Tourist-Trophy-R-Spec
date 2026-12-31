// Compare the pinned GT4 car readers with TT's stock motorcycles and static geometry.
#include "tt/assets.h"
#include "tt/bike_physics.h"

#include "base/log.h"
#include "gt4r/script/adc.h"
#include "gt4r/sim/car_spec.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {
using namespace gt4r;
using std::string;
using E = sim::Equipment;
constexpr double degrees = 180 / std::numbers::pi;

void print(const string& key, const auto& value) {
    std::cout << key << '=' << value << '\n';
}

// A single model prints individual measurements. The catalog gives distributions.
struct Report {
    bool detail;
    std::map<string, size_t> count;
    std::map<string, std::vector<std::pair<double, string>>> samples;
    std::set<Bytes> brakes, steering;

    void field(const string& key, const auto& value) const {
        if (detail) print(key, value);
    }

    void sample(const string& key, double value, const string& model) {
        if (!std::isfinite(value)) throw FormatError("Invalid " + key + " for " + model);
        if (detail) print(key, value);
        else samples[key].emplace_back(value, model);
    }

    void finish() {
        print("brake.distinct_rows", brakes.size());
        print("steer.distinct_rows", steering.size());
        for (const auto& [key, n] : count) print(key, n);
        for (auto& [key, v] : samples) {
            std::sort(v.begin(), v.end());
            print(key + ".min", v.front().first);
            print(key + ".median", (v[(v.size() - 1) / 2].first + v[v.size() / 2].first) / 2);
            print(key + ".max", v.back().first);
            print(key + ".max_model", v.back().second);
        }
    }
};

// Inspect call sites in the settings script without invoking any native methods.
// Different embedded copies of _tmp_setting.ad can contain the same accessor.
void settings(const gt3r::Volume& volume) {
    using script::Op;
    const auto file = script::Script::parse(tt::require(volume, "projects-tt/setting/setting.adc"));
    std::map<string, std::vector<u32>> slots;
    const auto visit = [&](auto&& self, const script::Code& code) -> void {
        for (const auto& fn : code.instructions) {
            if (!fn.body) continue;
            const auto& ins = fn.body->instructions;
            std::vector<u32> indices;
            for (size_t i = 0; i + 2 < ins.size(); ++i) {
                if (ins[i].op != Op::AttributeEval || ins[i + 1].op != Op::IntConst) continue;
                const bool get = ins[i].text == "getSuspensionSetting" && ins[i + 2].op == Op::Call &&
                                 ins[i + 2].value == 1;
                const bool set = ins[i].text == "setSuspensionSetting" && i + 3 < ins.size() &&
                                 ins[i + 2].op == Op::VariableEval && ins[i + 3].op == Op::Call &&
                                 ins[i + 3].value == 2;
                if (get || set) indices.push_back(ins[i + 1].value);
            }
            if (!indices.empty()) {
                auto [it, added] = slots.emplace(fn.text, indices);
                if (!added && it->second != indices) throw FormatError("Conflicting slots for " + fn.text);
            }
            self(self, *fn.body);
        }
    };
    visit(visit, file.code);
    for (const auto& [name, indices] : slots) {
        string list;
        for (auto index : indices) list += (list.empty() ? "" : ",") + std::to_string(index);
        print("settings." + name, list);
    }
}

void compounds(Report& out, db::SpecDb& db) {
    const auto* table = db.table("TIRECOMPOUND");
    const auto* labels = db.labels("TIRECOMPOUND");
    if (!table || !labels || table->row_size() != 90) throw FormatError("Invalid tire compounds");
    std::set<Bytes> tails;
    for (auto id : table->ids()) {
        const auto* label = labels->label(id);
        if (!label || !label->starts_with("tt_")) continue;
        auto row = table->row(id);
        tails.emplace(row.begin() + 2, row.end());
        ++out.count["tire.tt_compounds"];
        if (!out.detail) {
            print("tire." + *label + ".byte0", int(row[0]));
            print("tire." + *label + ".byte1", int(row[1]));
        }
    }
    print("tire.distinct_tails", tails.size());
}

void suspension(Report& out, ByteSpan row, const sim::Spec& gt4) {
    for (int i : {0, 1}) {
        const string key = i ? "rear." : "front.";
        const int low = gt3r::read_le<s16>(row, i * 6), high = gt3r::read_le<s16>(row, i * 6 + 2);
        const int index = rd16(row, i * 6 + 4), levels = row[0x71 + i];
        const int ride = gt4.sh(0x9a + 2 * i);
        out.field(key + "range_min", low);
        out.field(key + "range_max", high);
        out.field(key + "level", index);
        out.field(key + "levels", levels);
        out.field(key + "gt4_ride", ride);
        out.count[key + "gt4_at_max"] += ride == high && ride != index;
        // Test the one-based, linearly spaced preload hypothesis in integer arithmetic.
        out.count[key + "level_6_at_zero"] += levels == 10 && index == 6 && low < 0 && high > 0 &&
            low * (levels - 1) + (high - low) * (index - 1) == 0;
        const auto spring = row.subspan(0x34 + 3 * i, 3);
        out.count[key + "fixed_spring"] += spring[0] == spring[1];
        out.count[key + "spring_third_outside"] += spring[2] < spring[0] || spring[2] > spring[1];
        out.field(key + "spring_min", int(spring[0]));
        out.field(key + "spring_max", int(spring[1]));
        out.field(key + "spring_third", int(spring[2]));
        out.field(key + "spring_levels", int(row[0x6f + i]));
    }
}

void geometry(Report& out, const string& model, const tt::BikeRig& rig, ByteSpan block,
              const sim::SpecFigures& figures) {
    const auto value = [&](size_t offset) { return double(gt3r::read_le<float>(block, offset)); };
    const auto axis = rig.steering_axis;
    out.sample("rake_deg", degrees * std::atan2(double(axis.z), double(axis.y)), model);
    out.sample("trail_mm", 1000 * (rig.front_radius * double(axis.z) - value(0x1c)) / axis.y, model);
    out.sample("steer.limit_deg", degrees * value(0x30), model);
    out.count["steer.symmetric"] += value(0x2c) == -value(0x30);

    const double f = rig.front_radius, r = rig.rear_radius;
    const double gf = figures.tire_radius[0], gr = figures.tire_radius[1];
    const double df = 1000 * std::abs(f - gf), dr = 1000 * std::abs(r - gr);
    out.field("front.rig_radius_mm", 1000 * f);
    out.field("rear.rig_radius_mm", 1000 * r);
    out.field("front.gt4_radius_mm", 1000 * gf);
    out.field("rear.gt4_radius_mm", 1000 * gr);
    out.sample("front.radius_delta_mm", df, model);
    out.sample("rear.radius_delta_mm", dr, model);
    out.count["front.radius_match"] += df < 0.01;
    out.count["rear.radius_match"] += dr < 0.01;
    if (df >= 0.01 || dr >= 0.01) {
        ++out.count["tire.disagreements"];
        const double dy = double(rig.front_axle.y) - rig.rear_axle.y;
        const double a = 1000 * std::abs(dy - f + r), b = 1000 * std::abs(dy - gf + gr);
        out.sample("disagreement.rig_height_gap_mm", a, model);
        out.sample("disagreement.gt4_height_gap_mm", b, model);
        out.count["disagreement.rig_closer"] += a < b;
        out.count["disagreement.gt4_closer"] += b < a;
    }

    // The two tire profiles have identical upright radii. Compare the lower foot
    // target at the same roll after solving the pitch for both wheel contacts.
    for (int angle : {25, 35, 45}) {
        const double roll = angle / degrees;
        const string key = "lean" + std::to_string(angle) + ".";
        const auto thin = tt::support_plane(rig, roll, 0, 0);
        const auto round = tt::support_plane(rig, roll, value(0x50), value(0x5c));
        const double gap = tt::peg_clearance(rig, thin);
        const double rounded = tt::peg_clearance(rig, round);
        out.sample(key + "thin_peg_mm", 1000 * gap, model);
        out.sample(key + "round_peg_mm", 1000 * rounded, model);
        out.sample(key + "profile_delta_mm", 1000 * (rounded - gap), model);
    }
}

void powertrain(Report& out, const string& model, ByteSpan engine, ByteSpan gear,
                const sim::SpecFigures& figures, double rear_radius) {
    const auto e = db::Engine::read(engine);
    const auto g = db::Gear::read(gear);
    if (!e || !g || e->points != engine[0x54] || !e->points || e->output_pct != 100 ||
        !g->final_drive || g->gears < 1 || g->gears > int(g->ratio.size()))
        throw FormatError("Invalid stock powertrain for " + model);

    // All stock curves have a sample at exactly 6000 rpm.
    std::optional<double> torque;
    for (int i = 0; i < e->points; ++i) {
        if (i && e->rpm[i] <= e->rpm[i - 1]) throw FormatError("Unordered torque curve");
        if (e->rpm[i] == 60) torque = e->torque[i] * 0.01 * 9.80665;
    }
    if (!torque) throw FormatError("Missing 6000 rpm sample");
    out.count["engine.points"] += e->points;
    out.field("engine.torque_6000_nm", *torque);
    out.field("engine.gt4_ps", figures.ps);
    out.field("engine.gt4_kgfm", figures.kgfm);
    out.sample("engine.limit_rpm", figures.rev_limit_rpm, model);
    if (e->catalog_ps && e->catalog_torque) {
        out.field("engine.catalog_ps", e->catalog_ps);
        out.field("engine.catalog_kgfm", e->catalog_torque * 0.01);
        ++out.count["engine.published"];
        const double error = std::abs(figures.ps - e->catalog_ps);
        out.sample("engine.error_ps", error, model);
        out.count["engine.within_1_ps"] += error <= 1;
        out.count["engine.within_0.1_kgfm"] += std::abs(figures.kgfm - e->catalog_torque * 0.01) <= 0.10001;
    }
    const auto second = rd16(gear, 0x1e);
    if (gear[0x29] > 1 || (gear[0x29] == 1) != (second != 0))
        throw FormatError("Unknown second reduction");
    const double final = g->final_drive * 0.001, multiplier = second ? second * 0.001 : 1;
    out.count["gear.second_reduction"] += second != 0;
    out.field("gear.final", final);
    out.field("gear.second_multiplier", multiplier);
    const bool scooter = g->kind == 7 && g->gears == 2 && !g->computed;
    if (!scooter && g->kind != 0) throw FormatError("Unknown gearbox kind");
    if (scooter != (rd32(gear, 0x2d) != 0)) throw FormatError("Unexpected gearbox extension");
    const string layout = scooter ? "scooter" : g->computed ? "slider" : "fixed";
    ++out.count["gear." + layout];
    out.field("gear.layout", layout);
    if (g->computed) {
        if ((g->gears != 5 && g->gears != 6) || std::any_of(g->ratio.begin(), g->ratio.begin() + g->gears, [](auto x) { return x != 0; }))
            throw FormatError("Unexpected computed ratios");
        out.field("gear.slider_default", int(g->slider));
        return;
    }
    for (int i = 0; i < g->gears; ++i) {
        if (!g->ratio[i]) throw FormatError("Missing ratio");
        const string key = "gear." + std::to_string(i + 1) + ".";
        const double ratio = g->ratio[i] * 0.001;
        out.field(key + "ratio", ratio);
        if (scooter) continue; // Two values do not establish two discrete gears.
        ++out.count["gear.fixed_ratios"];
        const tt::RollingGear rig{ratio * final * multiplier, rear_radius};
        const tt::RollingGear tire{rig.reduction, figures.tire_radius[1]};
        out.field(key + "reduction", rig.reduction);
        out.field(key + "rig_kmh_6000", rig.speed_kmh(6000));
        out.field(key + "gt4_kmh_6000", tire.speed_kmh(6000));
        out.field(key + "rig_kmh_limit", rig.speed_kmh(figures.rev_limit_rpm));
        out.field(key + "rig_thrust_n_6000", rig.thrust_n(*torque));
    }
}

void inspect(Report& out, const gt3r::Volume& volume, db::SpecDb& db, const db::CarEntry& bike) {
    E eq;
    if (!sim::stock_equipment(db, bike.label, eq)) throw FormatError("Missing parts for " + bike.model);
    const auto part = [&](E::Slot slot, size_t size) {
        auto row = db::part_row(db, eq.part(slot));
        if (row.size() != size) throw FormatError("Unexpected stock part size for " + bike.model);
        return row;
    };
    const auto chassis = part(E::Chassis, 117);
    const auto car = tt::require(volume, "car/open/" + bike.model);
    const auto block = tt::BikeRig::block(car);
    if (!tt::BikeRig::matches_chassis(block, chassis)) throw FormatError("Rig and chassis disagree");
    const auto rig = tt::BikeRig::parse(block);
    const auto c = db::Chassis::read(chassis.subspan(0x50));
    if (!c || !c->weight_kg) throw FormatError("Invalid bike chassis");

    // Layout control only. Program-dependent GT4 defaults are zero.
    sim::Spec gt4;
    sim::build_spec(db, sim::Program{}, eq, 0, gt4);
    const auto figures = sim::spec_figures(gt4);
    ++out.count["bikes"];
    out.field("model", bike.model);
    out.field("label", bike.label);
    out.count["gt4.zero_mass_and_wheelbase"] += !gt4.weight_kg() && !gt4.h(0x1a);
    out.sample("chassis.mass_kg", c->weight_kg, bike.model);
    out.field("chassis.second_mass_kg", rd16(chassis, 0x5c));
    out.count["chassis.duplicate_mass_matches"] += c->weight_kg == rd16(chassis, 0x5c);
    out.count["chassis.wheelbase_missing"] += !c->wheelbase_mm;
    out.field("chassis.wheelbase_mm", c->wheelbase_mm);
    out.field("chassis.front_pct", int(c->front_weight_pct));
    const auto brake = part(E::Brake, 6), steer = part(E::Steer, 38);
    out.brakes.emplace(brake.begin(), brake.end());
    out.steering.emplace(steer.begin(), steer.end());
    const auto front = part(E::FrontTire, 59), rear = part(E::RearTire, 57);
    for (int i : {0, 1}) {
        const auto tire = i ? rear : front;
        const auto size = db::TireSize::read(db::part_row(db, db::PartTable::TireSize, rd32(tire, 0)));
        if (!size || !(figures.tire_radius[i] > 0)) throw FormatError("Invalid tire size");
        const double section = gt3r::read_le<float>(block, i ? 0x5c : 0x50);
        const string key = i ? "rear." : "front.";
        out.field(key + "section_mm", 1000 * section);
        out.count[key + "width_match"] += std::abs(2000 * section - size->width_mm) < 0.01;
    }
    if (rd32(front, 8) != rd32(rear, 8)) throw FormatError("Mixed stock compounds");
    ++out.count["tire.stock_id_" + std::to_string(rd32(front, 8))];
    suspension(out, part(E::Suspension, 115), gt4);
    geometry(out, bike.model, rig, block, figures);
    powertrain(out, bike.model, part(E::Engine, 113), part(E::Gear, 49), figures, rig.rear_radius);
}

void check(const gt3r::Volume& volume, const string& model) {
    auto db = tt::database(volume);
    Report out{};
    out.detail = !model.empty();
    const auto bikes = db.cars();
    if (bikes.empty() || (out.detail && std::ranges::none_of(bikes, [&](const auto& b) { return b.model == model; })))
        throw FormatError("No matching bike model: " + model);
    if (!out.detail) settings(volume);
    compounds(out, db);
    for (const auto& bike : bikes)
        if (!out.detail || bike.model == model) inspect(out, volume, db, bike);
    out.finish();
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: ttphysics <Tourist Trophy.iso> [bike model]\n";
        return 2;
    }
    try {
        gt3r::log_set_level(gt3r::LogLevel::Warn);
        auto file = gt3r::File::open(argv[1]);
        if (!file) throw FormatError("Cannot open TT image");
        auto image = tt::mount(*file);
        gt3r::Volume volume(image, 0, image.size(), "TT.VOL");
        std::cout << std::fixed << std::setprecision(5);
        check(volume, argc == 3 ? argv[2] : "");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Physics check failed: " << e.what() << '\n';
        return 1;
    }
}
