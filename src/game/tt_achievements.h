#pragma once

#include "achievements/client.h"

namespace gt4r {
struct DiscInfo;
namespace menu { struct GameState; }
namespace sim { struct Equipment; }
}

namespace tt {
namespace tour { class Events; struct Award; }
namespace race { class Session; }
namespace game {

struct RidePlan;

gt3r::ra::Client::Init tt_achievements(const gt4r::DiscInfo& disc);
void tt_menu(gt3r::ra::Memory& memory, const tour::Events& events, const gt4r::menu::GameState& game,
             std::string_view project);
void tt_grid(gt3r::ra::Memory& memory, const tour::Events& events, const gt4r::menu::GameState& game,
             const RidePlan& ride, std::string_view bike, int laps,
             const gt4r::sim::Equipment* equipped = nullptr);
void tt_entry(gt3r::ra::Memory& memory, size_t i, gt3r::u32 bike, int paint);
void tt_race(gt3r::ra::Memory& memory, const race::Session& session, int camera);
void tt_result(gt3r::ra::Memory& memory, const tour::Events& events, const gt4r::menu::GameState& game,
               const tour::Award& award);

} // namespace game
} // namespace tt
