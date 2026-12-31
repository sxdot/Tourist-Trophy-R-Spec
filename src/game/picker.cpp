// TT's catalog and live motorcycle preview for the shared race picker.
#include "gt4r/app/catalog_picker.h"
#include "gt4r/audio/app_sound.h"
#include "gt4r/formats/db/car_parts.h"
#include "app/ui_font.h"
#include "game/screens.h"
#include "game/showroom.h"
#include "game/ride_controls.h"
#include "tt/ride_options.h"

namespace gt4r {
bool can_show(std::string_view s) { return gt3r::ui_font::can_draw(s); }

struct CarCatalog::Impl {};
CarCatalog::~CarCatalog() = default;

std::shared_ptr<CarCatalog> CarCatalog::of(App& app) {
    auto* db = app.db();
    if (!db) throw FormatError("Bike database unavailable");
    std::shared_ptr<CarCatalog> c(new CarCatalog);
    auto groups = db->table("CAR_VARIATION_"+db->language());
    auto paints = db->table("VARIATION"+db->language());
    auto words = db->strings(db->language()+"_StrDB");
    for (const auto& b : db->cars()) {
        if (!app.vfs()->exists("car/open/" + b.model)) continue;
        const auto key = b.label.substr(0, b.label.find('_'));
        auto maker = key;
        if (maker == "bmw") maker = "BMW Motorrad";
        else if (maker == "mvagusta") maker = "MV Agusta";
        else if (!maker.empty()) maker.front() = char(std::toupper(static_cast<unsigned char>(maker.front())));
        c->cars_.push_back({b.label, tt::game::compact_name(b.name), maker, key});
        auto& colors = c->paints_.emplace_back(std::max(1u, b.paints));
        auto group = groups ? groups->row(b.id) : ByteSpan{};
        if (paints && group.size() >= 4) {
            size_t first = 0;
            const auto count = paints->rows(rd32(group, 0), first);
            for (size_t i = 0; i < count; ++i) {
                auto row = paints->row_at(first + i);
                if (row.size() < 0x27) continue;
                const auto index = rd32(row, 4);
                size_t slot = index && index <= count ? index - 1 : i;
                if (slot >= colors.size()) continue;
                colors[slot] = {words ? words->at(rd32(row, 12)) : std::string(), {row[36], row[37], row[38]}};
            }
        }
        for (size_t i = 0; i < colors.size(); ++i) {
            colors[i].pick = int(i);
            if (colors[i].name.empty() || !can_show(colors[i].name))
                colors[i].name = colors.size() == 1 ? "Factory" : "Color " + std::to_string(i + 1);
        }
    }
    return c;
}

const CarCatalog::Car* CarCatalog::find(const std::string& label) const {
    for (const auto& bike : cars_)
        if (bike.label == label) return &bike;
    return nullptr;
}

std::string CarCatalog::name(const std::string& label) const {
    const auto* bike = find(label);
    return bike ? bike->name : label;
}

const std::vector<CarCatalog::Paint>& CarCatalog::paints(const std::string& label) {
    static const std::vector<Paint> one{{"Factory", {}}};
    const auto* bike = find(label);
    return bike ? paints_.at(size_t(bike - cars_.data())) : one;
}

// TT lists every factory color in variation order. There are no hidden
// finishes between the picker positions and the bike's paint numbers.
int CarCatalog::pick(const std::string&, int place) { return place; }

int CarCatalog::place(const std::string& label, int pick) {
    return pick >= 0 && size_t(pick) < paints(label).size() ? pick : -1;
}

// The engine's car lobby asks for this. TT's own picker has BikeSide::stock.
gt3r::PickerStats CarCatalog::stock(const std::string&) const { return {}; }

namespace {
class BikeSide final : public gt3r::PickerSide {
public:
    BikeSide(App& app, std::shared_ptr<CarCatalog> catalog)
        : app_(app), catalog_(std::move(catalog)), db_(tt::game::library(app)),
          unit_(tt::game::pad_options(app)->state()->power_unit()) {}

    SDL_Renderer* renderer() override { return app_.renderer(); }
    const gt3r::MenuInput& menu() override { return app_.menu(); }
    void sound(const char* name) override {
        if (auto* audio = app_.sound()) audio->menu().play(name);
    }
    std::string maker_title(const std::string& name) override { return name; }
    std::vector<gt3r::PaintInfo> paints(const gt3r::PickerCar& c) override {
        std::vector<gt3r::PaintInfo> out;
        for (const auto& p : catalog_->paints(c.label))
            out.push_back({u32(p.rgb[0]) | u32(p.rgb[1]) << 8 | u32(p.rgb[2]) << 16, p.name});
        return out;
    }
    bool car_icon(const gt3r::PickerCar&, const SDL_FRect&, float, float) override { return false; }
    bool draw_car(Ui& ui, const SDL_FRect& box, const gt3r::PickerCar& c, int paint) override {
        if (!app_.gpu()) return false;
        scene_.advance(app_.menu().dt());
        scene_.draw(app_, ui, bike(c), paint, box, true);
        return true;
    }
    gt3r::PickerStats stock(const gt3r::PickerCar& c) override {
        const auto& b = bike(c);
        gt3r::PickerStats s;
        s.category("Type", b.racing ? "Racing" : "Street");
        s.category("Gearbox", b.gearbox());
        auto& database = *app_.db();
        if (const auto parts = db::car_parts(database, b.label)) {
            // TT's displacement column moves country to +10 (docs/specs/awards.md).
            static constexpr const char* countries[] = {"", "", "Japan", "USA", "UK", "Germany", "", "Italy"};
            const auto country = parts->car_row[0x10];
            if (country < std::size(countries)) s.category("Country", countries[country]);
            s.year = s16(rd16(parts->car_row, 0x0c));
            const auto engine = db::part_row(database, parts->part(db::PartTable::Engine));
            if (const auto* words = database.strings("UnistrDB"); words && engine.size() >= 8)
                s.category("Engine", words->at(rd32(engine, 4)));
        }
        s.cc = b.cc;
        s.power = b.engine.rpm.empty() ? 0 : b.display_power(unit_);
        s.unit = unit_.name;
        s.weight = b.weight;
        s.details.emplace_back("Power", s.power ? b.power_label(unit_) : "Unlisted");
        if (s.weight) s.details.emplace_back("Weight", std::to_string(s.weight) + " kg");
        if (s.cc) s.details.emplace_back("Capacity", std::to_string(s.cc) + " cc");
        if (s.year > 0) s.details.emplace_back("Year", std::to_string(s.year));
        return s;
    }
    std::vector<std::pair<std::string, std::string>> specs(const gt3r::PickerCar& c) override {
        const auto& b = bike(c);
        return {{"Engine", std::to_string(b.cc) + " cc"}, {"Gearbox", b.gearbox()},
                {"Power", b.power_label(unit_)}, {"Weight", std::to_string(b.weight) + " kg"}};
    }
private:
    const tt::game::Bike& bike(const gt3r::PickerCar& c) const { return db_->bikes[db_->bike(c.label)]; }
    App& app_;
    std::shared_ptr<CarCatalog> catalog_;
    tt::game::Library db_;
    menu::GameState::Unit unit_;
    tt::game::Showroom scene_;
};
} // namespace

std::unique_ptr<Screen> make_car_picker(App& app, std::shared_ptr<CarCatalog> catalog, CarPickerOptions options,
                                        std::function<void(const PickedCar&)> chosen) {
    return std::make_unique<CatalogPicker>(std::make_unique<BikeSide>(app, catalog), *catalog, std::move(options), std::move(chosen), true);
}
} // namespace gt4r
