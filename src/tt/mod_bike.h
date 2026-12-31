#pragma once

#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/formats/db/specdb.h"
#include "scene/model.h"
#include "tt/mod_dash.h"
#include "vfs/vfs.h"

// Mod bikes (docs/BIKE_MODS.md). The game reads a bike as one CAR4 file, so a mod
// bike is its donor's file with the mod's rig and lamps written over it, followed by
// the mod's own body: the .glb, the bike's INI and a footer. Every reader of CAR4
// keeps working and the model readers look for the footer.
namespace tt::mods {
enum class Piece { Chassis, Bars, Fork, Swingarm, FrontWheel, RearWheel, Shadow, Count };

// A mod bike's own body, inside the bytes it was read from.
struct Body {
    gt3r::ByteSpan glb;
    gt4r::db::ModCarDef def;
    unsigned pieces = 0; // those with a mesh, a bit each
    bool has(Piece p) const { return pieces >> int(p) & 1; }
    // One part in the bike's frame (from the swingarm's pivot, facing -z).
    // `outline`: without its materials, so no picture is decoded for a shadow.
    gt3r::scene::Model model(Piece, unsigned paint, bool outline = false) const;

    // The instruments, if the bike has a [dash] section. Their objects belong to no piece.
    std::optional<Dash> dash;
    std::map<std::string, gt3r::ByteSpan> pictures; // the digits', by their path
    std::vector<std::string> missing;               // objects and pictures the section names that are not there
    gt3r::scene::Model needle(bool speed, unsigned paint) const;
    // The digits, bar and shift light on the chassis or on the bars, with Dash's numbers as nodes.
    gt3r::scene::Model lit(bool bars, unsigned paint) const;

private:
    gt3r::scene::Model object(int owner, unsigned paint, bool outline, bool reflections) const;
    int find(const std::string& name) const; // the owner number of one of the dash's objects, or -1
};
std::optional<Body> body(gt3r::ByteSpan file);

// `donor` with the mod's own values, and `glb` (empty: the donor's body is kept).
gt3r::Bytes compose(gt3r::ByteSpan donor, const std::string& ini, gt3r::ByteSpan glb,
                    const std::map<std::string, gt3r::Bytes>& pictures = {});

// Whether TT Mode has the bike's own challenge, on a course that is there.
bool challenge(gt4r::db::SpecDb&, const std::string& bike);

// The Vfs's recipes: the mod courses' (gt4r::course::mod_course_recipes) and the
// bikes' at car/open/<label>, car/menu/<label> and car/lod/<label>.
gt3r::Vfs::CourseRecipes recipes(const gt3r::Volume* disc, std::string language);
} // namespace tt::mods
