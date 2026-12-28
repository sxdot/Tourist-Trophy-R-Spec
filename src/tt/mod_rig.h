#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A mod bike's [rig] section (docs/BIKE_MODS.md): where its steering head, axles,
// seats, grips and pegs are. CAR4 keeps these in the rig block and CHASSIS repeats
// 20 of them, so both are written by the same rules.
namespace tt::mods {
using Rig = std::map<std::string, std::vector<float>>;

// The rig block's offsets in the order of a CHASSIS row's first 20 floats.
inline constexpr size_t kChassisRig[] = {0x00, 0x04, 0x38, 0x3c, 0x08, 0x0c, 0x14, 0x18, 0x1c, 0x20,
                                         0x24, 0x28, 0x2c, 0x30, 0x40, 0x44, 0x4c, 0x50, 0x58, 0x5c};

// How many numbers a key takes, or 0 for an unknown key.
size_t rig_values(std::string_view key);
// What is wrong with a complete section, or an empty string.
std::string rig_problem(const Rig&);
// Write the section over a donor's values. A field the target lacks is ignored by `set`.
void write_rig(const Rig&, const std::function<float(size_t)>& get, const std::function<void(size_t, float)>& set);
} // namespace tt::mods
