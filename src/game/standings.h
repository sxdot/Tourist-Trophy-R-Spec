#pragma once
#include "app/ui.h"
#include <string>
#include <vector>

namespace tt::game {
// The disc's result page has six rows. A larger field gets a table of its
// own, in two columns, so that every rider is on it at once.
struct Standing {
    int place;
    std::string name, time;
    bool ours = false;
};
constexpr size_t kResultRows = 6;
// Returns the button's place, empty with no button.
gt3r::UiRect draw_standings(gt3r::Ui&, const std::string& title, const std::string& course, const std::vector<Standing>&,
                            const std::string& note, const std::string& button);
} // namespace tt::game
