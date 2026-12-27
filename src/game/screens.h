#pragma once
#include "game/catalog.h"
#include "gt4r/app/app.h"
#include "gt4r/app/page.h"
#include "gt4r/app/screen_saves.h"

namespace tt::game {
using namespace gt4r;
using ScreenPtr = std::unique_ptr<Screen>;
using Library = std::shared_ptr<const Catalog>;
std::string initial_language(App& app);
Library library(App& app, const std::string& language = {});
void rescan_courses(App& app);
void restore_selection(App&,const Catalog&,Ride&);
void online_settings(App&, PageRows&);
bool trace_ui();
ScreenPtr setup(App& app, Ride offer, bool custom = false);
ScreenPtr quick_ride(App& app, const Bike& bike, int paint);
// A race is built once for the course's scenic shots and reused on Start.
class TrackScreen : public Screen {
public:
    virtual void scenic_step() = 0;
    virtual void scenic_draw(Ui&, SDL_FRect) = 0;
    virtual void preload_ghost(std::shared_ptr<const RideLog>) = 0;
    virtual void prepare_run(const Ride&) = 0;
};
std::unique_ptr<TrackScreen> ride(App& app, Ride offer);
ScreenPtr top(App& app);
// Whether the title was left for the R-Spec Menu, with this disc: its green sign goes back there (top).
bool left_game(App& app);
ScreenPtr career(App& app);
ScreenPtr new_rider(App& app);
ScreenPtr theater(App& app);
} // namespace tt::game
