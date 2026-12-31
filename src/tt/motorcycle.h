#pragma once

#include "tt/bike_rig.h"
#include "tt/mod_dash.h"
#include "scene/model.h"
#include "gt4r/formats/model/model_script.h"
#include <vector>

namespace tt {
namespace motion {struct BikeJoints;}
// TT's callback matrices are independent of the car engine's four suspension links.
// Local +Y is up, -Z is the direction of motion. Units are metres and radians.
struct Motorcycle {
    enum Part { Chassis, Bars, Slider, Arm, Front, Rear, Gauge0, Gauge1, Tail, Brake, Count };
    using Mat4 = gt3r::render::Mat4;
    using Model = gt3r::scene::Model;
    BikeRig rig;
    std::array<Model, Count> parts;
    std::array<size_t,2> tire_meshes{}; // first rim mesh in each combined wheel
    // Some dial faces are attached to the fork, some to the chassis.
    // They need independent parents even on one bike (e.g. the VMAX).
    struct Gauge {
        Part parent=Chassis;
        int cell=-1;
        Mat4 pivot, inverse, transform;
        float degrees=0;
    };
    std::array<Gauge,2> gauges;
    gt4r::mdls::Script script;
    gt4r::mdls::ScriptState script_state;
    // A mod's own dash. Its needles are the two gauges.
    std::optional<mods::Dash> dash;
    std::array<Model,2> lit; // on the chassis, on the bars
    void instruments(float rpm, float speed, float brake, bool reset=false);
    static std::string plate(gt3r::ByteSpan file,int number=-1);
    static Motorcycle read(gt3r::ByteSpan file, gt3r::ByteSpan paint, unsigned color, int lod = 0,
                           gt3r::ByteSpan plate_texture = {}, bool frame_alpha = false);
    // Detail levels first..first+count-1. They draw the same converted model
    // sets, so reading them together costs little more than reading one.
    static std::vector<Motorcycle> levels(gt3r::ByteSpan file, gt3r::ByteSpan paint, unsigned color, int first, int count,
                                          gt3r::ByteSpan plate_texture = {}, bool frame_alpha = false);
    std::array<Mat4, Count> transforms(const motion::BikeJoints&) const;
    std::array<Mat4, Count> transforms(float steer = 0) const;
    struct Stand {
        float rise=0, shift=0, pitch=0, lean=0, steer=0;
        Mat4 matrix() const;
    } stand;
    static Stand parked(const BikeRig&, gt3r::ByteSpan block);
    Model display() &&;
};
} // namespace tt
