#include "game/showroom.h"
#include "game/screens.h"
#include "game/ride_controls.h"
#include "gt4r/save/host_files.h"
#include "base/log.h"
#include <algorithm>
#include <cstdlib>

namespace tt::game {
using namespace gt3r::render;

std::string initial_language(App& app) {
    const auto& info = app.disc()->info();
    const auto* disc = release_for_product(info.key);
    if (!disc || disc->zone != "EU") return info.language;
    if (auto text = host::read_text(profile_dir(app) + "/gt4r-options.txt")) {
        menu::GameState game;
        game.options_from_text(*text);
        const auto saved = game.option_text("language");
        if (disc->supports(saved)) return saved;
    }
    if (const auto* code = std::getenv("TTR_LANGUAGE"); code && disc->supports(code)) return code;
    return info.language;
}

// Reading the catalog takes longer than any other part of opening a page. The
// app keeps it with the database it came from, so only the first page waits.
static std::shared_ptr<Catalog> shared_catalog(App& app, const std::string& language) {
    auto* db = app.db();
    auto* vfs = app.vfs();
    if (!db || !vfs) throw FormatError("Unable to load the TT database");
    auto& c = app.catalog();
    // Courses read again under an open page leave its bikes as they were. Read everything once the page has closed.
    if (c && c->courses_only && c.use_count() == 1) c.reset();
    if (!c) {
        c = std::make_shared<Catalog>(*db, *vfs);
        if (trace_ui()) LOG_INFO("TT catalog %s bikes=%zu tracks=%zu", c->events.language.c_str(), c->bikes.size(), c->tracks.size());
    } else if (language != c->events.language && c->events.release.supports(language)) {
        // The European boot script can change languages after mounting.
        // Menu and Card already refer to these two objects. Keep their
        // addresses stable and finish both loads before switching.
        db::SpecDb names([vfs](const std::string& p){return vfs->read(p);},
                         [vfs](const std::string& p){return vfs->list_dir(p);},db::names_language(language));
        Catalog localized(names,*vfs);
        *db = std::move(names);
        *c = std::move(localized);
        if (trace_ui()) LOG_INFO("TT language %s", c->events.language.c_str());
    }
    return c;
}

Library library(App& app, const std::string& language) { return shared_catalog(app, language); }

void rescan_courses(App& app) {
    // The lobby, bike picker and menu keep references to the same database and catalog.
    // A course package only adds course data. Keep both objects and the bike list in place.
    auto c = shared_catalog(app, {});
    auto* vfs = app.vfs();
    auto* db = app.db();
    app.course_ahead().forget();
    vfs->scan_mods(app.mods_dir(), &app.config());
    db::SpecDb updated([vfs](const std::string& p) { return vfs->read(p); },
                       [vfs](const std::string& p) { return vfs->list_dir(p); }, db->language());
    c->read_courses(updated, *vfs);
    c->courses_only = true;
    *db = std::move(updated);
}

void Showroom::advance(double dt) {
    time += dt;
    camera.update(gt3r::PadState{}, dt);
}

void Showroom::draw(App& app, Ui& ui, const Bike& bike, int color, SDL_FRect rect,bool overlay) {
    if (!app.gpu()) return;
    if (!view) view = std::make_unique<View3D>(*app.gpu());
    if ((bike.model != loaded || color != paint || per_pixel != app.per_pixel_reflections()) && (loaded.empty() || time > .075)) {
        time = 0;
        bool same = loaded == bike.model;
        loaded = bike.model;
        paint = color;
        per_pixel = app.per_pixel_reflections();
        error.clear();
        try {
            auto data = motorcycle(*app.vfs(), bike, paint, true, per_pixel).display();
            if (!same) {
                camera.frame(data.bounds_min, data.bounds_max);
                camera.yaw = 1.96f;
                camera.pitch = .18f;
                camera.distance *= .72f;
                camera.turntable_speed = .20f;
            }
            model = std::make_unique<GpuModel>(*app.gpu(), data, false, true);
        } catch (const std::exception& e) {
            error = e.what();
            model.reset();
            LOG_WARN("Showroom: %s: %s", loaded.c_str(), e.what());
        }
    }
    if (model) {
        DrawOptions options;
        options.light_dir = {.45f,.8f,-.3f};
        options.fill_count = 1;
        options.fill_dir[0][0] = -1;
        options.fill_dir[0][1] = .5f;
        for (int i = 0; i < 3; ++i) {
            options.clear[i] = .075f + .014f * i;
            options.fill_diffuse[0][i] = .54f;
            options.light_ambient[i] = .6f;
        }
        if(overlay)options.clear[3]=0;
        options.mod_shaders=DrawOptions::ShaderMods::MenuCar;
        const auto px=app.menu_model_size(rect);
        options.fixed_width=px.x;
        options.fixed_height=px.y;
        view->draw(ui.renderer(),rect,camera,{{model.get(),{},-2}},options);
    }
    if (!error.empty()) ui.text(rect.x+6, rect.y+6, Ui::elide(error, rect.w-12),colors::kBad);
}
} // namespace tt::game
