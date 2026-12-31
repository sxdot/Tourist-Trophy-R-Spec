#include "tt/rider_contacts.h"

namespace tt::fall {
using namespace posture;
namespace ee = gt3r::ee;

namespace {
F distance(const Plane& plane, V3 point) { return dot(plane.normal, point) + plane.d; }
// rotate(q, r) + center: the corner and contact points in world space.
V3 world_point(const Body& body, V3 local) { return rotate(body.rotation, local) + body.position; }
// The conjugate turn of a world displacement from the segment's center.
V3 local_point(const Body& body, V3 world) {
    return rotate(conjugate(body.rotation), world - body.position);
}
V3 local_direction(const Body& body, V3 world) { return rotate(conjugate(body.rotation), world); }
// 3C5A78: the number of non-zero `touching` words.
unsigned touching_count(const CornerFlags& flags) {
    unsigned count = 0;
    for (const bool flag : flags.touching) count += flag ? 1u : 0u;
    return count;
}
} // namespace

namespace contacts {
bool detect_corners(const Body& body, CornerFlags& flags, const Plane& plane) {
    int deepest = -1;
    // The bound starts at 3C23D70A (0.01). The first qualifying corner is
    // taken unconditionally (3340C8 → 3340E0) and later ones only when
    // strictly deeper (3340D0), so ties keep the lower index.
    auto bound = F::raw(0x3c23d70a);
    for (unsigned i = 0; i < 8; ++i) {
        const auto corner = body.corner(i);
        const auto depth = distance(plane, world_point(body, corner));
        const auto speed = ee::abs(dot(rotate(body.rotation, body.point_velocity(corner)), plane.normal));
        const auto push = dot(rotate(body.rotation, body.point_acceleration(corner)), plane.normal);
        if (!(depth <= F{}) || !(push < F{}) || flags.touching[i]) continue;
        if (speed < f(1)) flags.touching[i] = true;
        if (deepest < 0 || depth < bound) {
            deepest = static_cast<int>(i);
            bound = depth;
        }
    }
    if (deepest < 0) return false;
    flags.deepest[static_cast<unsigned>(deepest)] = true;
    return true;
}

bool detect_head(const Body& shoulder, Head& head, const Plane& plane) {
    const auto point = head.center(shoulder) - plane.normal * head.radius;
    if (!(distance(plane, point) <= F::raw(0x3a83126e))) return false; // 0.001
    head.contact = point;
    const auto local = local_point(shoulder, point);
    const auto speed = dot(rotate(shoulder.rotation, shoulder.point_velocity(local)), plane.normal);
    if (ee::abs(speed) < F::raw(0x3dcccccc)) { // 0.1
        head.resting = true;
        return true;
    }
    if (speed < F{}) {
        head.impact = true;
        return true;
    }
    return false;
}

void respond_corners(std::array<Body, nodes.size()>& body, unsigned index,
                     const CornerFlags& flags, const Plane& plane, Surface surface) {
    auto& segment = body.at(index);
    auto& pelvis = body[0];
    // Decided once from the entry velocity: 3D9E0650 < |v|².
    const bool share = index != 0 && F::raw(0x3d9e0650) < dot(segment.velocity, segment.velocity);
    const auto inverse_mass = f(1) / segment.mass;
    const auto normal = local_direction(segment, plane.normal);
    const auto count = touching_count(flags);
    const auto part = count ? f(1) / f(static_cast<float>(count)) : F{};

    for (unsigned i = 0; i < 8; ++i) {
        if (!flags.deepest[i]) continue;
        const auto corner = segment.corner(i);
        segment.impact(corner, normal, inverse_mass, surface.friction, surface.restitution);
        if (!share) continue;
        const auto pelvis_inverse_mass = f(1) / pelvis.mass;
        const auto pelvis_normal = local_direction(pelvis, plane.normal);
        const auto at = local_point(pelvis, world_point(segment, corner));
        pelvis.impact(at, pelvis_normal, pelvis_inverse_mass, surface.friction, surface.restitution);
    }
    for (unsigned i = 0; i < 8; ++i) {
        if (!flags.touching[i]) continue;
        segment.contact_force(segment.corner(i), normal, segment.mass * part, surface.friction, f(1));
    }
}

void respond_head(std::array<Body, nodes.size()>& body, const Head& head,
                  const Plane& plane, Surface surface) {
    auto& shoulder = body[2];
    auto& pelvis = body[0];
    const auto normal = local_direction(shoulder, plane.normal);
    if (head.resting)
        shoulder.contact_force(local_point(shoulder, head.contact), normal, shoulder.mass,
                               surface.friction, f(1));
    if (!head.impact) return;
    const auto inverse_mass = f(1) / shoulder.mass;
    shoulder.impact(local_point(shoulder, head.contact), normal, inverse_mass,
                    surface.friction, surface.restitution);
    const auto pelvis_inverse_mass = f(1) / pelvis.mass;
    pelvis.impact(local_point(pelvis, head.contact), local_direction(pelvis, plane.normal),
                  pelvis_inverse_mass, surface.friction, surface.restitution);
}
} // namespace contacts

ContactHits ground_contacts(std::array<Body, nodes.size()>& body,
                            std::array<CornerFlags, nodes.size()>& flags, Head& head,
                            const std::array<Plane, nodes.size()>& planes, Surface surface) {
    ContactHits hits{};
    for (unsigned i = 0; i < nodes.size(); ++i)
        hits[i] = contacts::detect_corners(body[i], flags[i], planes[i]);
    hits[nodes.size()] = contacts::detect_head(body[2], head, planes[2]);
    for (unsigned i = 0; i < nodes.size(); ++i)
        contacts::respond_corners(body, i, flags[i], planes[i], surface);
    contacts::respond_head(body, head, planes[2], surface);
    return hits;
}

void wall_contacts(std::array<Body, nodes.size()>& body,
                   std::array<CornerFlags, nodes.size()>& flags, Head& head,
                   const std::array<Plane, nodes.size() + 1>& planes,
                   const std::array<bool, nodes.size() + 1>& enabled, Surface surface,
                   ContactHits& hits) {
    for (unsigned i = 0; i < nodes.size(); ++i) {
        if (!enabled[i]) continue;
        hits[i] = contacts::detect_corners(body[i], flags[i], planes[i]);
        contacts::respond_corners(body, i, flags[i], planes[i], surface);
        flags[i].clear();
    }
    const auto last = nodes.size();
    if (!enabled[last]) return;
    hits[last] = contacts::detect_head(body[2], head, planes[last]);
    contacts::respond_head(body, head, planes[last], surface);
    head.clear();
}
} // namespace tt::fall
