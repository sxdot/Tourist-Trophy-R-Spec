#include "tt/rider_getup.h"
#include "tt/rider_clip.h"
#include "tt/rider_velocity.h"

namespace tt::fall {
using namespace posture;
namespace ee=gt3r::ee;

// 34AA18 and 385A70. The get-up package has two Mot1 streams.
// 3BB548 gives the motion player the first one, at file word 1.
RecoveryClip recovery_clip(gt3r::ByteSpan file) {
    if(file.size()<20)throw gt4r::FormatError("Short TT get-up package");
    const auto begin=gt3r::rd32(file,4),end=gt3r::rd32(file,8);
    if(begin<20 || end<=begin || end>file.size())throw gt4r::FormatError("Invalid TT get-up clip");
    auto motion=RecoveryClip::parse(file.subspan(begin,end-begin));
    if(motion.clips.empty() || !(motion.length()>0))throw gt4r::FormatError("Empty TT get-up clip");
    // TT_getup_test selects sequence 0, with one held entry at time zero.
    if(motion.sequences.empty() || motion.sequences[0].entries.size()!=1 ||
       !motion.sequences[0].entries[0].hold || motion.sequences[0].entries[0].start!=0 ||
       !(motion.sequences[0].entries[0].duration>0))
        throw gt4r::FormatError("Unsupported TT get-up sequence");
    return motion;
}

void GetUp::reset(const Skeleton& current) {
    time={};
    origin=current[kPelvis].pos;
    orientation=current[kPelvis].q;
}

Quat GetUp::alignment(const Skeleton& current,const Scene& scene) const {
    auto normal=scene.ground.normal;
    if(scene.lookup) {
        std::array<V3,3> points{current[kPelvis].pos,current[kRFoot].pos,current[kLFoot].pos};
        for(auto& p:points) {
            const auto plane=scene.lookup(p);
            const auto& n=plane.normal;
            if(n.y==F{})break;
            p.y=-((n.x*p.x+n.z*p.z)+plane.d)/n.y;
        }
        const V3 cross_product=cross(points[1]-points[0],points[2]-points[0]);
        const auto sq=dot(cross_product,cross_product);
        if(F::raw(0x3a83126e)<sq) {
            const auto up=cross_product*ee::rsqrt(f(1),sq);
            if(!(dot(up,axis_y())<F::raw(0x3f3504f3)))normal=up;
        }
    }
    auto direction=y_axis(orientation);
    direction.y=F{};
    // 452CB8 takes the cross product on the scalar unit. The VU
    // outer product used to fit the plane above has different rounding.
    const auto between_axes=[](V3 a,V3 b) {
        const auto d=dot(a,b);
        if(!(F{}<d+f(1)))return between(a,b);
        const V3 axis{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
        return axis_angle(normalized(axis),posture::acos(clamp(d,f(-1),f(1))));
    };
    const auto yaw=between_axes({F{},F{},f(-1)},normalized(direction));
    const auto tilt=between_axes(axis_y(),normal);
    // 452DE8 calls the scalar 4509C0. Its accumulation order
    // differs from the vector-unit multiply in the body solver.
    return writeback::normalized(quat_product(tilt,yaw));
}

// 3E4C78, 3E6650 -> 44DFA0. Axis order here differs from the
// riding-record Euler conversion. Translation comes from the saved
// pelvis. Joint lengths belong to the equipped rider.
void GetUp::pose(Skeleton& current,Quat alignment,const Rotations& turns) const {
    for(unsigned i=0;i<turns.size();++i) {
        const auto& m=turns[i].m;
        const auto x=posture::atan2(m[5],m[8]);
        const auto y=posture::asin(-m[2]);
        const auto z=posture::atan2(m[1],m[0]);
        current[i].q=mul(alignment,clip::euler(x,y,z));
    }
    writeback::place_skeleton(current,origin);
}

// 3E54B0 -> 3E1A68 and 44F728. The blended result becomes the
// skeleton imported into the next detached frame.
void GetUp::blend(Skeleton& current,const Skeleton& target,F weight) {
    const auto retain=f(1)-weight;
    for(int i=0;i<kNodes;++i) {
        auto& b=current[i];
        b.pos=b.pos*retain+target[i].pos*weight;
        b.q=writeback::normalized(slerp(b.q,target[i].q,weight));
    }
}
LaunchResult Detached::launch(const Skeleton& seated,const LaunchInput& input,const Scene& scene) {
    skeleton=seated;
    origin=input.origin;
    active=visible=true;
    rising={};
    return doll.initialize(skeleton,input,[&](const WallProbe& p){return scene.launch_wall(p);});
}

// 3BBE08. Test the state from the previous frame first. 3BB158
// advances the clip, but 3E54B0 uses the time from before that advance.
void Detached::advance(const Scene& scene,V3 motorcycle,const std::function<Rotations(F)>& sample,F hold_at) {
    if(!active)return;
    Skeleton target;
    F weight{};
    if(doll.state>=0 && sample) {
        if(rising.time==F{})rising.reset(skeleton);
        weight=rising.time*F::raw(0x3eaa7ef9);
        const auto turn=rising.alignment(skeleton,scene);
        // 3F1200 -> 3F0FA0 -> 3F18E8. Keep the sample just inside the
        // final entry. Exactly its end would wrap to the first pose.
        const F previous=rising.time;
        rising.time=previous+scene.rate.step;
        if(F{}<hold_at && hold_at<=rising.time)
            rising.time=hold_at-scene.rate.step*F::raw(0x3a83126e);
        target=skeleton;
        rising.pose(target,turn,sample(rising.time));
        if(f(1)<weight) {
            skeleton=target;
            return;
        }
        // 3BC0C0. Once the clip stops advancing, keep the preceding
        // joints, body and visibility until the motorcycle resets.
        if(ee::abs(previous-rising.time)<scene.rate.step*F::raw(0x3c23d70a))return;
    }
    doll.previous={motorcycle.x,motorcycle.z};
    doll.advance(skeleton,scene);
    origin=doll.body[0].position;
    if(f(5)<=dot(scene.ground.normal,origin)+scene.ground.d)visible=false;
    if(F{}<weight)GetUp::blend(skeleton,target,weight);
}
} // namespace tt::fall
