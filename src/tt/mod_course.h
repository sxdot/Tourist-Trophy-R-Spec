#pragma once

#include "formats/tex1.h"
#include "gt4r/base/types.h"
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace gt4r::db { class SpecDb; }
namespace gt4r::menu { class Project; class Runtime; }
namespace gt4r::script { class Vm; }

// Mod courses on the disc's own pages (docs/COURSE_MODS.md). The engine loads
// a mod course and gives it a COURSE row. Tourist Trophy's Arcade and TT Mode
// pages list courses from their scripts' CourseData and draw them from the
// pages' picture packs, which only know the disc's: this adds both.
namespace tt::mods {
using Image = gt3r::Tex1::Image;
using Reader = std::function<std::optional<gt3r::Bytes>(const std::string&)>;

// Whether `label` is a course a mod brought, loaded and usable.
bool mod_course(gt4r::db::SpecDb&, const std::string& label);

// Whether it is for one rider on their own: GT4's Gymkhana areas, and its drag strip,
// which has no lap to race.
bool solo_course(gt4r::db::SpecDb&, const std::string& label);
// A mod course's driver file (crs/<label>.ad) for motorcycles. GT4's settings start
// the field far back and close together, and corner at a car's speed. A file that
// has TT's own settings is given back as it is, and so is any course of TT's disc.
// `length`: the road's lap in meters.
gt3r::Bytes rider_lines(gt4r::db::SpecDb&, const std::string& label, float length, gt3r::Bytes file);

// A mod course's picture by the path a page or the race names it with
// ("image/course/icon/<label>.png", "piece/crs_logo/<label>.img"): the mod's
// own PNG, else one made from what the course has. None for any other path.
std::optional<Image> course_picture(gt4r::db::SpecDb&, const Reader&, std::string_view path);
// What a page shows in place of a mod course's movie.
std::optional<Image> course_photo(gt4r::db::SpecDb&, const Reader&, const std::string& label);
// course_picture for a running menu, kept by its project.
const Image* course_picture(gt4r::menu::Runtime&, gt4r::menu::Project&, const std::string& path);

// The mods' courses on every CourseData the scripts have loaded, once each.
void add_courses(gt4r::menu::Runtime&, gt4r::db::SpecDb&);
// Their names and descriptions. `name`: as the menus' fonts can show it.
void add_course_texts(gt4r::menu::Runtime&, gt4r::db::SpecDb&, const std::string& label, const std::string& name);
} // namespace tt::mods
