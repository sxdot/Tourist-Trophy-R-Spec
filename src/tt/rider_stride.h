#pragma once

// The seated rider's stride: ground support under the boots while the bike
// stands or walks, US TT 3D14B8 (with its phase helper 3D13C0) and its one
// call from the primary seat producer 3B0F80 at 3B5F00..3B5FB8, including
// the height-dependent spread at 3B5F68..3B5FB8. See
// docs/specs/rider-stride.md.
//
// Offsets use J = B+A10 for the seat and R = J+310, as in rider_velocity.h.
// 3D14B8 reaches J through the frame's handle at frame+128 (word J+40) and R
// through frame+120, so its accessor offsets are +40 from the J offsets
// given here. Every operation is one EE float operation in the program's
// order.

#include "tt/rider_contacts.h"

#include <array>
#include <cstdint>
#include <functional>

namespace gt4r::sim {class RoadGround;}

namespace tt::stride {
namespace posture = gt4r::race::posture;
using posture::F;
using posture::V3;
using Plane = fall::Plane;

// 34B590 -> 34B5B0. The argument is the world point as 3D14B8 has it; the
// query itself lifts it by 1 m. A miss gives {(0, 1, 0), 0}. The hint word
// 34B5B0 writes (and 3D14B8 seeds with J+C4C) is never read, so it is not
// modelled. fall::Scene::lookup has the same contract.
using Ground = std::function<Plane(V3 world)>;
Plane cast_down(const gt4r::sim::RoadGround& road, V3 world, std::int32_t* hint=nullptr);
Ground road_ground(const gt4r::sim::RoadGround& road); // keeps a reference

// 3D1668..3D16F8: stride length L (f21) and lift H (f22) from |J+6C|.
struct Shape {
    F length = F::raw(0x3eb33333); // 0.35
    F lift = F::raw(0x3dcccccc);   // 0.1
};
Shape shape(V3 velocity);

// 3D13C0(out, side, distance, L, H). side 0 is shifted by half a period.
// x is always +0. The return value (2L t) is unused by 3D14B8.
V3 step_offset(F distance, F length, F lift, int side);

// 3D1748..3D179C: d - trunc(d / 2L) 2L, after both steps are taken.
F wrap(F distance, F length);

// Values 3B0F80 passes to 3D14B8 at 3B5F0C..3B5F44.
struct Input {
    F speed{};                       // B+6E4 (F+5E0, signed), through frame+0
    F dt = F::raw(0x3c888888);       // frame+100 (1/60)
    V3 velocity{};                   // J+6C/70/74 (3ACE08/18/28)
    V3 origin{};                     // R+14/18/1C (3AC860/870/880)
    V3 angles{};                     // R+20/24/28 (3AC890/8A0/8B0), from_euler input
    V3 seat{};                       // a2 = sp+470/474/478: x and y for the turn, z for both boots
    std::array<V3, 2> pegs{};        // a3 = sp+480/484/488, t0 = sp+490/494/498
    std::array<bool, 2> support{};   // t1 = [sp+890]^1, t2 = [sp+894]^1
};

struct Result {
    bool ran = false;                // false: neither support flag; nothing written
    F turn{};                        // f0: the clamped plan angle seat -> boot 0 (0 when !ran)
    std::array<V3, 2> boots{};       // J+120/124/128 and J+12C/130/134 (3AD0D8..3AD128) when ran
    // Diagnostics, valid when ran.
    Shape shape{};
    std::array<V3, 2> steps{};       // sp+50, sp+60
    std::array<Plane, 2> planes{};   // sp+D0, sp+E0
};

// 3D14B8. distance is J+268 (3AD5F8): advanced by the capped speed, then
// wrapped. Both boots are written when ran, whichever flag is set; a
// supported boot 2.5 m or more from its peg is put back on the peg.
Result advance(F& distance, const Input& in, const Ground& ground);

// Words of J the call reads back on the next tick.
struct Seat {
    F distance{};                    // J+268. 3B5E18 zeroes it when sp+9DC != 0; 3B1B04 sets it on launch
    std::array<V3, 2> boots{};       // J+120..128, J+12C..134 (also rewritten from 3B61B0 on)
};

// 3B5F00..3B5FB8.
struct Call {
    bool standing = false;           // sp+9D8 != 0 (set at 3B26C8 from 2FE518)
    bool spread = false;             // sp+9CC != 0 (3AD848 of the geometry at 3B2634)
    F height{};                      // sp+9F4 (clamped at 3B2980..3B298C)
    Input input{};
};
struct CallResult {
    bool called = false;             // standing
    Result stride{};
    F hip_turn{};                    // sp+A24 = turn * 0.5 (when called)
    // sp+A20 is set to 0 when called.
};

// (1 - h) 0.025 + h 0.08 (3B5F68..3B5FA0).
F spread(F height);

// The whole call site. When standing, runs 3D14B8, copies its boots into
// seat.boots when it ran, then (if call.spread) moves boot 0 in x by
// -spread and boot 1 by +spread in place, even when 3D14B8 wrote nothing.
CallResult seat_stride(Seat& seat, const Call& call, const Ground& ground);

} // namespace tt::stride
