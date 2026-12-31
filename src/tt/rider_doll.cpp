#include "tt/rider_doll.h"
#include "tt/rider_stride.h"

namespace tt::fall {
namespace ee=gt3r::ee;
using namespace posture;

namespace {
walls::Point xz(V3 p) {return {p.x,p.z};}

void positions(const Doll& doll,std::array<walls::Point,walls::kProbes>& out) {
    for(unsigned i=0;i<nodes.size();++i)out[i]=xz(doll.body[i].position);
    out.back()=xz(doll.head.center(doll.body[2]));
}

// 335E50. The interpolation uses elapsed time before the first substep.
void free_hands(Skeleton& pose,F time) {
    if(!(time<f(.5f)))return;
    const auto weight=time+time;
    pose[kLHand].q=slerp(pose[kLHand].q,pose[kLForearm].q,weight);
    pose[kRHand].q=slerp(pose[kRHand].q,pose[kRForearm].q,weight);
    for(auto i:{kLClavicle,kRClavicle})pose[i].q=slerp(pose[i].q,pose[kScapula].q,weight);
}
} // namespace

using stride::cast_down;
void Scene::locate(const gt4r::sim::RoadGround& road,V3 position) {
    ground=cast_down(road,position,&hint);
}

// 3ADAE8 -> 34B558 -> 34B5B0. The triangle hint belongs to the
// wall detector. Each floor query independently casts down from y+1.
void Scene::road(const gt4r::sim::RoadGround& road,const gt4r::sim::collide::Walls& boundary) {
    edges=walls::runway_edges(boundary);
    lookup=[&road](V3 position) {return cast_down(road,position);};
}

// 3B1F5C. Only the first of the twelve detector entries is live.
bool Scene::launch_wall(const WallProbe& probe) const {
    if(!edges)return false;
    walls::Detector detector;
    detector.hint=hint;
    detector.radius[0]=f(.5f);
    detector.from[0]={probe.from_x,probe.from_z};
    detector.to[0]={probe.to_x,probe.to_z};
    detector.detect(1,edges);
    return detector.hit[0];
}

LaunchResult Doll::initialize(const Skeleton& seated,const LaunchInput& input,const WallQuery& wall) {
    const auto out=launch(body,head,seated,input,wall);
    joints.reset();
    clock={out.state.time,out.state.word_10ec,out.state.settle,out.state.descriptor};
    substeps=out.state.substeps;
    state=out.state.state;
    state_time=out.state.state_time;
    previous=xz(body[0].position);
    return out;
}

// 336288..3363B4. Evaluate both planes at the pelvis, even for a
// candidate plane found under a different body part.
Doll::Planes Doll::ground_planes(const Scene& scene) const {
    Planes planes;
    auto plane_at_pelvis=[&](const Plane& p){return dot(p.normal,body[0].position)+p.d;};
    const auto base=plane_at_pelvis(scene.ground);
    for(unsigned i=0;i<nodes.size();++i) {
        auto plane=scene.lookup?scene.lookup(body[i].position):scene.ground;
        if(f(1.5f)<ee::abs(base-plane_at_pelvis(plane)))plane=scene.ground;
        planes[i]=plane;
    }
    return planes;
}

// 336544..33671C. Only the first three bodies participate in the
// settling gate. Check the local Z axis of the pelvis against world up.
F Doll::settling(const ContactHits& hits,bool detail) {
    const auto slow=F::raw(0x3ccccccc);
    if(state==-1 && f(.75f)<state_time) {
        int supports=0;
        for(unsigned i=0;i<3;++i) {
            const auto& v=body[i].velocity;
            if(hits[i] && v.x*v.x+v.z*v.z<f(1.5625f))++supports;
        }
        if(supports>=2 && F::raw(0x3f3504f3)<dot(z_axis(body[0].rotation),axis_y())) {
            state=0;
            state_time=F{};
        }
    } else if(state==0) {
        const auto factor=ee::min(ee::max(F::raw(0xbff99999)*state_time+f(1),slow),f(1));
        if(f(.5f)<=state_time) {
            state_time=F{};
            state=detail?1:2;
        }
        return factor;
    } else if(state==1)return slow;
    return f(1);
}

void Doll::probes(walls::Detector& detector) const {
    // 3C7418 returns the diagonal of the box, including both halves.
    for(unsigned i=0;i<nodes.size();++i) {
        const auto h=body[i].half_size;
        const auto d=ee::sqrt(dot(h,h));
        detector.radius[i]=(d+d)+F::raw(0x3c23d70a);
    }
    detector.radius.back()=head.radius;
}

void Doll::integrate(const Scene& scene,const Planes& planes,walls::Detector& detector) {
    auto rate=scene.rate;
    rate.step=rate.step/ee::int_to_f(int(substeps));
    const bool test_walls=scene.detail && bool(scene.edges);
    if(test_walls)positions(*this,detector.from);
    // 336410..33653C. A pull from the preceding substep contributes
    // to the acceleration used to select supporting corners.
    for(auto& b:body) {
        b.acceleration=b.acceleration+V3{F{},F::raw(0xc11ccccc),F{}};
        b.resolve();
    }
    auto hits=ground_contacts(body,joints.corners,head,planes,scene.surface);
    const auto factor=settling(hits,scene.detail);
    constrain_joints(body,joints,planes[0].normal,rate.step);
    if(state>=0) {
        rate.drag=ee::max(rate.drag,f(5));
        rate.spin_drag=f(5);
    }
    for(unsigned i=0;i<nodes.size();++i) {
        auto& b=body[i];
        if(state>=0)b.spin=b.spin*factor;
        b.resolve();
        b.advance(rate);
        b.acceleration=b.angular_acceleration={};
        joints.corners[i].clear();
    }
    head.clear();
    correct_after_integration(body,clock,hits,planes[0].normal,rate.step);
    if(test_walls) {
        positions(*this,detector.to);
        detector.detect(walls::kProbes,scene.edges);
        wall_contacts(body,joints.corners,head,detector.plane,detector.hit,scene.barrier,hits);
        detector.clear();
    }
    state_time=state_time+rate.step;
    clock.tick(rate.step);
}

namespace {
F head_depth(const Doll& doll,const Plane& plane) {
    return (dot(plane.normal,doll.head.center(doll.body[2]))+plane.d)-doll.head.radius;
}
void shift(Skeleton& pose,const Plane& plane,F amount) {
    const V3 delta=plane.normal*amount;
    for(auto& bone:pose.bone)bone.pos=bone.pos+delta;
}

// 336AD0..336F78. The detailed sweep uses the positions on opposite
// sides of the skeleton solve. The coarse probe spans the whole frame.
void correct_walls(Doll& doll,Skeleton& pose,const Scene& scene,walls::Detector& detector) {
    auto& body=doll.body;
    if(scene.detail) {
        positions(doll,detector.to);
        detector.detect(walls::kProbes,scene.edges);
        const auto margin=F::raw(0x3ba3d70a);
        if(detector.hit.back()) {
            const auto& wall=detector.plane.back();
            const F depth=head_depth(doll,wall);
            if(depth<F{}) {
                shift(pose,wall,margin-depth);
                import_pose(body,doll.head,pose,false);
            }
        }
        for(unsigned i=0;i<nodes.size();++i) {
            if(!detector.hit[i])continue;
            const auto& wall=detector.plane[i];
            auto& b=body[i];
            const F depth=b.penetration(wall.normal,wall.d);
            if(!(depth<F{}))continue;
            shift(pose,wall,margin-depth);
            const auto approach=dot(wall.normal,b.velocity);
            if(approach<F{})
                b.velocity=b.velocity-(wall.normal*approach)*(scene.barrier.restitution+f(1));
            for(unsigned j=i+1;j<nodes.size();++j) {
                const auto& bone=pose[nodes[j]];
                body[j].place(bone.pos,bone.q);
            }
        }
    } else {
        detector.to[0]=xz(body[0].position);
        detector.detect(1,scene.edges);
        if(detector.hit[0]) {
            const auto& wall=detector.plane[0];
            F depth{};
            for(auto& b:body) {
                const F approach=dot(b.velocity,wall.normal);
                b.velocity=(b.velocity-wall.normal*(approach+approach))*f(.25f);
                depth=ee::min(depth,b.penetration(wall.normal,wall.d));
            }
            shift(pose,wall,-(depth-F::raw(0x3d4ccccc)));
        }
    }
    detector.clear();
    import_pose(body,doll.head,pose,false);
}

// 336F80..337334. Blend the measured frame rotation with the integrated
// spin. Keep the pelvis velocity intact. These velocities feed the
// following step, even though the displayed bones no longer overlap.
void carry_motion(Doll::Bodies& body,const std::array<Quat,nodes.size()>& before,Rate rate) {
    const auto inverse=f(1)/rate.step;
    for(unsigned i=1;i<nodes.size();++i) {
        auto& b=body[i];
        const auto turn=mul(b.rotation,conjugate(before[i]));
        const auto angular=writeback::rotation_vector(turn)*inverse;
        b.spin=(b.spin*F::raw(0x3eb33333)+angular*F::raw(0x3f266666))*F::raw(0x3f7ae147);
        const F sq=dot(b.spin,b.spin);
        if(rate.max_spin*rate.max_spin<sq)
            b.spin=(b.spin*ee::rsqrt(f(1),sq))*rate.max_spin;
        b.velocity=body[0].velocity*F::raw(0x3d4ccccc)+b.velocity*F::raw(0x3f733333);
    }
}

// 337338..33754C. These last corrections translate the output
// skeleton only. Its new pose will be imported on the next call.
void separate(Doll& doll,Skeleton& pose,const Scene& scene,walls::Detector& detector,
              const Doll::Planes& planes,bool first) {
    if(first && scene.edges) {
        detector.from[0]=doll.previous;
        detector.to[0]=xz(doll.body[0].position);
        detector.detect(1,scene.edges);
        if(detector.hit[0]) {
            const Plane& wall=detector.plane[0];
            F depth{};
            for(const auto& b:doll.body)depth=ee::min(depth,b.penetration(wall.normal,wall.d));
            depth=ee::min(depth,head_depth(doll,wall));
            if(depth<F{})shift(pose,wall,-depth);
        }
    }
    F depth{};
    unsigned deepest=0;
    for(unsigned i=0;i<nodes.size();++i) {
        const auto d=doll.body[i].penetration(planes[i].normal,planes[i].d);
        if(d<depth){depth=d;deepest=i;}
    }
    const F head=head_depth(doll,planes[2]);
    doll.joints.spine_twist=head<depth;
    if(doll.joints.spine_twist){depth=head;deepest=2;}
    if(depth<F{})shift(pose,planes[deepest],-depth);
}
} // namespace

void Doll::advance(Skeleton& skeleton,const Scene& scene) {
    if(!substeps || state>=2)return;
    import_pose(body,head,skeleton,true);
    const bool first=clock.time==F{};
    free_hands(skeleton,clock.time);
    const auto before=relative_pose(skeleton);
    std::array<Quat,nodes.size()> rotations;
    for(unsigned i=0;i<nodes.size();++i)rotations[i]=body[i].rotation;
    walls::Detector detector;
    detector.hint=scene.hint;
    if(scene.edges) {
        if(scene.detail)probes(detector);
        else {
            detector.from[0]=xz(body[0].position);
            detector.radius[0]=f(1.5f);
        }
    }
    Planes planes;
    for(unsigned i=0;i<substeps;++i) {
        planes=ground_planes(scene);
        integrate(scene,planes,detector);
    }
    if(scene.detail && scene.edges)positions(*this,detector.from);
    write_skeleton(skeleton,body,before,clock,scene.rate.max_spin,scene.rate.step);
    import_pose(body,head,skeleton,false);
    if(scene.edges)correct_walls(*this,skeleton,scene,detector);
    carry_motion(body,rotations,scene.rate);
    separate(*this,skeleton,scene,detector,planes,first);
}
} // namespace tt::fall
