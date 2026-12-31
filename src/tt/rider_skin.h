#pragma once

#include "gt4r/formats/model/mdls_skin.h"

namespace gt3r::gtm1 {struct PacketRecipe;}

namespace tt {

// One vertex as it is drawn: mdls::blend's work in the host's floats, in the
// same order, with everything the palette doesn't change multiplied up front.
// It agrees with mdls::blend to the last bits of a float, not bit for bit, so
// nothing that decides a ride may read the result.
struct DrawnVertex {
    struct Bone {
        gt4r::u32 slot;
        float weight, pos[3], normal[3];
    };
    std::array<Bone, 4> bones{};
    gt4r::u32 count = 0; // bones with a weight
    std::array<float, 3> bind_normal{}, translation{};

    DrawnVertex(const gt4r::mdls::SkinVertex& vertex, std::array<float, 3> translation);
    void blend(const gt4r::mdls::Palette& palette, float pos[3], float normal[3]) const;
};

// A skinned rider part at one detail level. Keep each drawn vertex tied to
// its own source packet, including coincident vertices with different weights.
class RiderSkin {
public:
    RiderSkin(gt4r::ByteSpan set, int model, int lod);
    RiderSkin(gt4r::ByteSpan set, const gt3r::scene::Mesh& mesh, const std::vector<gt3r::gtm1::PacketRecipe>& recipes);
    // Move the drawn vertices of `out`, the mesh this skin was bound to.
    void apply(const gt4r::mdls::Palette& palette, gt3r::scene::Mesh& out) const;
    size_t bound() const { return binding_.size(); }
    size_t missed_after_transform() const { return missed_; }
    size_t different_weights() const { return different_; }
    gt3r::scene::Mesh pose(const gt4r::mdls::Palette& palette) const;

private:
    void bind(gt4r::ByteSpan set, const gt3r::scene::Mesh& mesh, const std::vector<gt3r::gtm1::PacketRecipe>& recipes);
    gt3r::scene::Mesh mesh_;
    std::vector<DrawnVertex> binding_;
    size_t slots_ = 0;
    size_t missed_ = 0, different_ = 0;
};

} // namespace tt
