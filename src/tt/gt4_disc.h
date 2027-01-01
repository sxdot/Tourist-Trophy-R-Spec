#pragma once

// The player's own Gran Turismo 4 disc, beside Tourist Trophy's, for course mods
// that take parts of that game's courses (docs/COURSE_MODS.md). Optional, and only
// its courses are read. A GT4 course TT has too is always TT's own: Vfs::read.
#include "gt4r/base/types.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gt3r {
class IniDocument;
// Vfs::read's last resort for crs/<label> and crs/<label>.ad (the overlay's vfs.cpp).
extern std::function<std::optional<Bytes>(const std::string& path)> borrowed_course;
// Whether it would give that file, for Vfs::exists.
extern std::function<bool(const std::string& path)> borrows_course;
} // namespace gt3r

namespace tt::gt4 {
// config.ini [game] gt4_disc. The image is opened when a course first needs it.
std::string disc_path(const gt3r::IniDocument& config);
void use(const std::string& path);

// The name for the menus of a GT4 disc image, or nothing for any other file.
std::optional<std::string> describe(const std::string& path);
// Why the chosen image cannot be read, or empty.
std::string problem();

// A course's row of GT4's COURSE table, laid out as TT's. Empty: not on the disc, or no disc.
gt4r::Bytes course_row(const std::string& label);
// The courses it has that can be ridden: a road, drivers' lines and a row, without the
// photo locations (ss_), the rally stages on dirt and snow, and the second copies of the
// Test Course (testcourse_). TT's own version of a course is not taken out here.
std::vector<std::string> courses();
// The course a reverse or a 24-hour one is a version of, else itself.
std::string plain(const std::string& label);
// What a player reads when a mod names a course neither disc gives.
std::string missing(const std::string& label);
} // namespace tt::gt4
