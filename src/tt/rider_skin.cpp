#include "tt/rider_skin.h"

#include "gt4r/formats/model/mdls.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>

namespace tt {
using namespace gt4r;
namespace gtm = gt3r::gtm1;
namespace {

// The GTM1 converter keeps the MDLS shape and packet numbers. The weight
// block starts just after the packet's VIF data, in units of 16 bytes.
mdls::SkinBlock source_packet(ByteSpan data, const mdls::Header& h, const gtm::PacketRecipe& recipe) {
    if (recipe.draw.chunk >= h.shapes) throw FormatError("Invalid rider shape");
    const size_t shape = rd32(data, h.shape_table + 4 * size_t(recipe.draw.chunk));
    const auto flags = rd16(data, shape + 8);
    if (!(flags & mdls::kShapeSkinned) || recipe.packet >= rd16(data, shape + 10))
        throw FormatError("Expected a skinned rider packet");
    const size_t entry = shape + 0x10 + 8 * size_t(recipe.packet);
    const size_t at = shape + rd32(data, entry) + 16 * size_t(rd16(data, entry + 4));
    return mdls::read_skin_block(data, at, (flags & mdls::kShapeSkinPacked) != 0);
}

// For the audit, ignore unused slots and the order in which bones appear.
std::map<u8, float> weights(const mdls::SkinVertex& vertex) {
    std::map<u8, float> result;
    for (size_t i = 0; i < vertex.weights.size(); ++i)
        if (vertex.weights[i]) result[vertex.bones[i]] += vertex.weights[i];
    return result;
}
} // namespace

RiderSkin::RiderSkin(ByteSpan set, int model, int lod) {
    std::vector<gtm::PacketRecipe> recipes;
    gtm::Options opt;
    opt.node = model;
    opt.run.lod = lod;
    opt.textures = false;
    opt.recipes = &recipes;
    auto meshes = mdls::build_model(set, opt, {}, "").meshes;
    if (meshes.size() != 1 || meshes.front().vertices.empty()) throw FormatError("Expected one rider mesh");
    mesh_ = std::move(meshes.front());
    bind(set,mesh_,recipes);
}

RiderSkin::RiderSkin(ByteSpan set, const gt3r::scene::Mesh& mesh, const std::vector<gtm::PacketRecipe>& recipes) {
    bind(set,mesh,recipes);
}
void RiderSkin::bind(ByteSpan set, const gt3r::scene::Mesh& mesh, const std::vector<gtm::PacketRecipe>& recipes) {
    const auto header = mdls::read_header(set);
    slots_ = header.bones;
    const auto table = mdls::SkinTable::of(set);
    binding_.reserve(mesh.vertices.size());
    for (const auto& recipe : recipes) {
        // Only a translation or identity occurs on the US riders. Preserve the
        // translation after the blend. Refuse unknown rotations or scales.
        const auto& m = recipe.draw.matrix;
        const auto identity = gt3r::render::Mat4::identity().m;
        if (!std::equal(m.begin(), m.begin() + 12, identity.begin()) || m[15] != 1)
            throw FormatError("Unsupported rider draw matrix");
        const auto source = source_packet(set, header, recipe);
        for (const auto& original : source.vertices) {
            const auto& v = mesh.vertices.at(binding_.size());
            for (size_t j = 0; j < 3; ++j)
                if (original.pos[j] + m[12 + j] != v.pos[j]) throw FormatError("Unexpected rider packet order");
            for (size_t i = 0; i < original.weights.size(); ++i)
                if (original.weights[i] && original.bones[i] >= header.bones) throw FormatError("Invalid rider bone");
            // Compare with GT4's lookup only for diagnostics. Never use it to choose the weights.
            const auto* match = table.find(v.pos, v.normal);
            if (!match) ++missed_;
            else if ((match->bones != original.bones || match->weights != original.weights) &&
                     weights(*match) != weights(original)) ++different_;
            Binding b{original, {m[12], m[13], m[14]}, {}, {}, {}};
            for (size_t i = 0; i < 3; ++i) {
                b.pos[i] = (original.packed ? float(original.ipos[i]) * original.scale : original.pos[i]);
                b.normal[i] = original.packed ? float(original.inormal[i]) : original.normal[i];
            }
            const float unit = std::bit_cast<float>(original.weight_unit);
            for (size_t i = 0; i < 4; ++i)
                b.weights[i] = original.packed ? float(original.iweight[i]) * unit : original.weights[i];
            binding_.push_back(std::move(b));
        }
    }
    if (binding_.size() != mesh.vertices.size()) throw FormatError("Incomplete rider packet list");
}

gt3r::scene::Mesh RiderSkin::pose(const mdls::Palette& palette) const {
    auto out = mesh_;
    apply(palette,out);
    return out;
}

void RiderSkin::apply(const mdls::Palette& palette, gt3r::scene::Mesh& out) const {
    if (palette.size() != slots_) throw FormatError("Incorrect rider palette size");
    if (out.vertices.size()!=binding_.size()) throw FormatError("Incorrect rider mesh size");
    for (size_t i = 0; i < binding_.size(); ++i) {
        auto& v = out.vertices[i];
        const auto& b = binding_[i];
        mdls::blend(b.vertex, palette, v.pos, v.normal);
        for (size_t j = 0; j < 3; ++j) {
            v.pos[j] += b.translation[j];
            if (!std::isfinite(v.pos[j])) throw FormatError("Non-finite posed vertex");
        }
    }
}

void RiderSkin::show(const mdls::Palette& palette, gt3r::scene::Mesh& out) const {
    if (palette.size() != slots_) throw FormatError("Incorrect rider palette size");
    if (out.vertices.size() != binding_.size()) throw FormatError("Incorrect rider mesh size");
    for (size_t i = 0; i < binding_.size(); ++i) {
        const auto& b = binding_[i];
        float pos[3]{}, normal[3]{};
        for (size_t k = 0; k < 4; ++k) {
            const float w = b.weights[k];
            if (w == 0 || b.vertex.bones[k] >= palette.size()) continue;
            const auto& m = palette[b.vertex.bones[k]];
            for (int r = 0; r < 3; ++r) {
                pos[r] += w * (m.at(r, 0) * b.pos[0] + m.at(r, 1) * b.pos[1] + m.at(r, 2) * b.pos[2] + m.at(r, 3));
                normal[r] += w * (m.at(r, 0) * b.normal[0] + m.at(r, 1) * b.normal[1] + m.at(r, 2) * b.normal[2]);
            }
        }
        const float size = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
        auto& v = out.vertices[i];
        for (int r = 0; r < 3; ++r) {
            v.pos[r] = pos[r] + b.translation[size_t(r)];
            v.normal[r] = size > 0 ? normal[r] / size : b.vertex.normal[r];
            if (!std::isfinite(v.pos[r])) throw FormatError("Non-finite posed vertex");
        }
    }
}

} // namespace tt
