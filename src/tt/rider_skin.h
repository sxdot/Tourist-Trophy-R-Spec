#pragma once

#include "gt4r/formats/model/mdls_skin.h"

namespace gt3r::gtm1 {struct PacketRecipe;}

namespace tt {

// A skinned rider part at one detail level. Keep each drawn vertex tied to
// its own source packet, including coincident vertices with different weights.
class RiderSkin {
public:
    RiderSkin(gt4r::ByteSpan set, int model, int lod);
    RiderSkin(gt4r::ByteSpan set, const gt3r::scene::Mesh& mesh, const std::vector<gt3r::gtm1::PacketRecipe>& recipes);
    void apply(const gt4r::mdls::Palette& palette, gt3r::scene::Mesh& out) const;
    // The same pose in the host's arithmetic, for the picture: a small fraction of apply's time.
    void show(const gt4r::mdls::Palette& palette, gt3r::scene::Mesh& out) const;
    size_t bound() const { return binding_.size(); }
    size_t missed_after_transform() const { return missed_; }
    size_t different_weights() const { return different_; }
    gt3r::scene::Mesh pose(const gt4r::mdls::Palette& palette) const;

private:
    void bind(gt4r::ByteSpan set, const gt3r::scene::Mesh& mesh, const std::vector<gt3r::gtm1::PacketRecipe>& recipes);
    struct Binding {
        gt4r::mdls::SkinVertex vertex;
        std::array<float, 3> translation;
        std::array<float, 3> pos, normal; // what the blend starts from, as floats
        std::array<float, 4> weights;
    };
    gt3r::scene::Mesh mesh_;
    std::vector<Binding> binding_;
    size_t slots_ = 0;
    size_t missed_ = 0, different_ = 0;
};

} // namespace tt
