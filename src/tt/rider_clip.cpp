#include "tt/rider_clip.h"

#include <bit>
#include <cstring>
#include <vector>

namespace tt::fall {

namespace ee = gt3r::ee;
using posture::F;
using posture::Quat;
using Motion = gt4r::menu::SkeletonMotion;

namespace clip {
namespace {

// The file's floats keep their bits. On the EE an exponent-0 value reads as zero.
F raw(float v) { return F::raw(std::bit_cast<gt4r::u32>(v)); }
const F kZero = F::raw(0), kOne = F::raw(0x3F800000), kHalf = F::raw(0x3F000000), kThree = F::raw(0x40400000);

// 3E6F48: floor by cvt.w.s. The integer returned is the converted float's.
gt4r::s32 floor_int(F x) {
    const F whole = ee::int_to_f(ee::to_int(x));
    const gt4r::s32 n = ee::to_int(whole);
    if (kZero < x) return n;
    return (x - whole) == kZero ? n : n - 1;
}

// 3F1AF0: the sequence's time modulo its length (f22 = 0 throughout).
F wrap(F t, F length) {
    const F d = t - kZero;
    if (length == kZero) return d + kZero;
    const F q = d / length;
    const F r = d - (length * ee::int_to_f(floor_int(q)));
    return r + kZero;
}

// 3F1BA8 / 3F1B58: the entry that holds t.
int entry_at(const Motion::Sequence& s, F t) {
    const int n = int(s.entries.size());
    if (t <= raw(s.entries[0].start)) return 0;
    if (raw(s.entries[size_t(n - 1)].start) <= t) return n - 1;
    int lo = 0, hi = n - 1;
    while (hi - lo >= 2) {
        const int mid = (lo + hi) >> 1;
        if (t < raw(s.entries[size_t(mid)].start)) hi = mid;
        else lo = mid;
    }
    return lo;
}

// The VU0 matrix stack (473050 / 4730A8 / 4751FC / 4755EC / 475440).
Mat4 identity() {
    Mat4 m{};
    m.m[0] = m.m[5] = m.m[10] = m.m[15] = kOne;
    return m;
}

// 4755EC: vf31 = vf28 x + vf29 y + vf30 z + vf31 (vmulax, vmadday, vmaddaz, vmaddw).
void translate(Mat4& c, F x, F y, F z) {
    for (int i = 0; i < 4; ++i) {
        F acc = c.m[i] * x;
        acc = ee::madd(acc, c.m[4 + i], y);
        acc = ee::madd(acc, c.m[8 + i], z);
        c.m[12 + i] = ee::madd(acc, c.m[12 + i], kOne);
    }
}

// 475440: current = m * current in row vectors. Rows 0..2 pass through
// vmulw by vf0w (1.0). Row 3 is the last accumulation.
void multiply(Mat4& c, const Mat4& m) {
    Mat4 out;
    for (int r = 0; r < 4; ++r)
        for (int i = 0; i < 4; ++i) {
            F acc = c.m[i] * m.m[4 * r];
            acc = ee::madd(acc, c.m[4 + i], m.m[4 * r + 1]);
            acc = ee::madd(acc, c.m[8 + i], m.m[4 * r + 2]);
            out.m[4 * r + i] = ee::madd(acc, c.m[12 + i], m.m[4 * r + 3]);
        }
    for (int k = 0; k < 12; ++k) out.m[k] = out.m[k] * kOne;
    c = out;
}

// 451270 (from 3F3FC8, translation 0): the rotation matrix of q.
Mat4 turn_matrix(Quat q) {
    const F z2 = q.z + q.z, y2 = q.y + q.y, x2 = q.x + q.x;
    const F zz = z2 * q.z, yy = y2 * q.y, xx = x2 * q.x, xw = x2 * q.w, zw = z2 * q.w, yw = y2 * q.w;
    const F xy = x2 * q.y, yz = y2 * q.z, xz = x2 * q.z;
    Mat4 m{};
    m.m[0] = (kOne - yy) - zz, m.m[1] = xy + zw, m.m[2] = xz - yw;
    m.m[4] = xy - zw, m.m[5] = (kOne - zz) - xx, m.m[6] = yz + xw;
    m.m[8] = xz + yw, m.m[9] = yz - xw, m.m[10] = (kOne - xx) - yy;
    m.m[15] = kOne;
    return m;
}

// 3E5B20: the slot of a node name (strcmp, the first of 5852A8's 20 names).
int slot(const std::string& name) {
    for (int i = 0; i < posture::kNodes; ++i)
        if (name == posture::kNodeNames[i]) return i;
    return -1;
}

} // namespace

Place place(const Motion& motion, int sequence, F time) {
    if (sequence < 0 || size_t(sequence) >= motion.sequences.size()) throw gt4r::FormatError("TT clip: no such sequence");
    const Motion::Sequence& s = motion.sequences[size_t(sequence)];
    if (s.entries.empty()) throw gt4r::FormatError("TT clip: empty sequence");
    Place p;
    p.wrapped = wrap(time, raw(s.length));
    p.entry = entry_at(s, p.wrapped);
    const Motion::Sequence::Entry& e = s.entries[size_t(p.entry)];
    if (e.clips.empty()) throw gt4r::FormatError("TT clip: entry without clips");
    // 3F39E8 with between = 0: the entry's first clip and no blend.
    const F start = raw(e.start);
    F t = p.wrapped;
    if (e.reversed) t = (start + (start + raw(e.duration))) - t;
    p.time = (t - start) + raw(e.offset);
    p.clip = e.clips[0];
    if (p.clip < 0 || size_t(p.clip) >= motion.clips.size()) throw gt4r::FormatError("TT clip: no such clip");
    return p;
}

F channel(const Motion::Channel& c, F t) {
    const size_t pieces = c.pieces.size();
    if (!pieces) throw gt4r::FormatError("TT clip: channel without pieces");
    const auto key_time = [&](size_t k) { return k ? raw(c.pieces[k - 1].end_time) : raw(c.start); };
    // 561648 with its cache on key 0 (3F52A0). Before key 0 it walks back
    // to key 0. Otherwise it moves forward to the first piece that ends at
    // or after t. Past the last key it keeps the last piece.
    size_t j = 0;
    if (!(t < key_time(0)) && key_time(1) < t) {
        j = 1;
        for (;;) {
            if (j + 1 > pieces) {
                j -= 1;
                break;
            }
            if (t <= key_time(j + 1)) break;
            ++j;
        }
    }
    // 5616F0.
    const Motion::Channel::Piece& p = c.pieces[j];
    const F t0 = key_time(j), v0 = j ? raw(c.pieces[j - 1].end_value) : raw(c.first);
    const F c1 = raw(p.c1), c2 = raw(p.c2), t1 = raw(p.end_time), v1 = raw(p.end_value);
    const F u = (t - t0) / (t1 - t0);
    const F d = (c1 - c2) * kThree, e = (v0 - c1) * kThree;
    F r = (v1 - v0) + d;
    const F b = e - d;
    r = r * u;
    r = r + b;
    r = r * u;
    r = r - e;
    r = r * u;
    return r + v0;
}

Quat euler(F x, F y, F z) {
    F sx, cx, sy, cy, sz, cz;
    ee::sincos(x * kHalf, sx, cx);
    ee::sincos(y * kHalf, sy, cy);
    ee::sincos(z * kHalf, sz, cz);
    const F a = sx * cy, b = cx * cy, c = sx * sy, d = cx * sy;
    return {(a * cz) - (d * sz), (d * cz) + (a * sz), (b * sz) - (c * cz), (b * cz) + (c * sz)};
}

Matrices matrices(const Motion& motion, F time, int sequence) {
    const Place p = place(motion, sequence, time);
    const Motion::Clip& clip = motion.clips[size_t(p.clip)];
    const auto value = [&](const Motion::Value& v) {
        if (v.channel < 0) return raw(v.constant);
        if (size_t(v.channel) >= clip.channels.size()) throw gt4r::FormatError("TT clip: no such channel");
        return channel(clip.channels[size_t(v.channel)], p.time);
    };
    Matrices out;
    out.fill(identity());
    Mat4 current = identity(); // 4751FC
    std::vector<Mat4> stack;
    for (const Motion::Op& op : motion.program) {
        switch (op.code) {
        case 2:
            stack.push_back(current);
            break;
        case 3:
            if (stack.empty()) throw gt4r::FormatError("TT clip: pop without push");
            current = stack.back();
            stack.pop_back();
            break;
        case 4: // 3F1CA8 -> 3F2010 -> 3BB128, then 4752F8.
            if (const int i = slot(op.name); i >= 0) out[size_t(i)] = current;
            break;
        case 5: {
            if (op.values.size() != 3) throw gt4r::FormatError("TT clip: translation without three values");
            const F x = value(op.values[0]), y = value(op.values[1]), z = value(op.values[2]);
            translate(current, x, y, z);
            break;
        }
        case 0x13: { // 452318, then 3F3FC8: 451270 and 475440.
            if (op.values.size() != 3) throw gt4r::FormatError("TT clip: turn without three values");
            const F x = value(op.values[0]), y = value(op.values[1]), z = value(op.values[2]);
            multiply(current, turn_matrix(euler(x, y, z)));
            break;
        }
        default:
            throw gt4r::FormatError("TT clip: scene operation outside the get-up subset");
        }
    }
    return out;
}

} // namespace clip

std::array<posture::Mat3, posture::kNodes> clip_rotations(const Motion& motion, F time) {
    const clip::Matrices m = clip::matrices(motion, time, 0);
    std::array<posture::Mat3, posture::kNodes> out;
    for (size_t n = 0; n < out.size(); ++n)
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) out[n].m[3 * r + c] = m[n].m[4 * r + c];
    return out;
}

} // namespace tt::fall
