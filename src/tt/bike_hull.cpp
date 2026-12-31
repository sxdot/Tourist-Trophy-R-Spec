#include "tt/bike_hull.h"

#include "base/ee_math.h"

namespace tt::motion {
using namespace gt4r::race::posture;
namespace ee=gt3r::ee;
namespace {
constexpr F zero{},one=F::raw(0x3f800000);
using Box=std::array<V3,2>;
using gt4r::course::Runway;
V3 vector(Record r,u32 o) {return {r(o),r(o+4),r(o+8)};}
V3 vec(gt4r::course::Vec3 v) {return {F(v.x),F(v.y),F(v.z)};}
F& at(V3& p,unsigned k) {return k==0?p.x:k==1?p.y:p.z;}

// 384490 uses the full 3D segment. 3858D8 clips one endpoint
// at a time, giving z priority, then y, then x.
bool clip(Box box,V3& a,V3& b) {
    const auto region=[&](V3 v) {
        unsigned code=0;
        for (unsigned k=0;k<3;++k)
            code=4*code+(at(v,k)<at(box[0],k)?1:at(v,k)>at(box[1],k)?2:0);
        return code;
    };
    for (unsigned i=0;i<16;++i) {
        auto x=region(a),y=region(b);
        if (x&y) return false;
        if (!x && !y) return true;
        unsigned side=x?x:y,k=2;
        while (!(side&3)) {side>>=2; --k;}
        const F bound=at(box[(side&3)-1],k);
        const F inv=one/(at(b,k)-at(a,k));
        const F t=(bound-at(a,k))*inv,u=(at(b,k)-bound)*inv;
        V3& p=x?a:b;
        p=a*u+b*t;
        at(p,k)=bound;
    }
    return false;
}

// Use separate multiplies for 3848F8. Its scalar cross product
// differs from the VU cross used for angular impulses.
V3 plane_cross(V3 a,V3 b) {
    return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
Plane leaf(const Runway& r,unsigned index,V3 a,V3 b) {
    Plane out{};
    if (index>=r.clusters.size()) return out;
    const V3 line=b-a;
    F best=F::raw(0x7fffffff);
    for (auto i:r.clusters[index].triangles) {
        const auto& t=r.triangles.at(i);
        const V3 u=vec(r.vertices.at(t.v[0]).pos),v=vec(r.vertices.at(t.v[1]).pos),w=vec(r.vertices.at(t.v[2]).pos);
        const V3 side=plane_cross(line,u-a);
        if (dot(v-a,side)>zero || dot(w-a,side)<zero || dot(line,plane_cross(v-a,w-a))>zero) continue;
        V3 n=plane_cross(v-u,w-u);
        const F den=dot(n,line),num=dot(n,u-a);
        F t0{};
        if (den!=zero) {
            if (num>zero || num<den) continue;
            t0=num/den;
        }
        if (t0<best) {
            best=t0;
            n=n*ee::rsqrt(one,dot(n,n));
            out={n,-dot(n,u),t0,int(i)};
        }
    }
    return out;
}

Plane walk(const Runway& r,u32 node,int depth,u32 cluster,Box box,V3 a,V3 b) {
    if (depth<0) return leaf(r,cluster,a,b);
    if (node>=r.tree.size()) return {};
    const auto code=r.tree[node];
    const unsigned k=code>>6;
    if (k>2) return {};
    const F fraction=(ee::int_to_f(code&63)+F(.5f))*F(.015625f);
    const F split=at(box[0],k)*(one-fraction)+at(box[1],k)*fraction;
    const F left=at(a,k)-split,right=at(b,k)-split;
    auto child=[&](bool high,V3 from,V3 to) {
        Box branch=box;
        at(branch[high?0:1],k)=split;
        return walk(r,node+(high?(1u<<depth):1u),depth-1,2*cluster+high,branch,from,to);
    };
    const bool high=left>=zero;
    if (left*right>=zero) return child(high,a,b);
    const F inv=one/(at(b,k)-at(a,k));
    const F t=(split-at(a,k))*inv,u=right*inv;
    V3 mid{u*a.x+t*b.x,u*a.y+t*b.y,u*a.z+t*b.z};
    at(mid,k)=split;
    const auto first=child(high,a,mid);
    return first.triangle>=0?first:child(!high,mid,b);
}
} // namespace

Plane segment(const Runway& road,V3 a,V3 b) {
    const Box box{vec(road.min),vec(road.max)};
    if (!clip(box,a,b)) return {};
    if (road.tree_depth>16) throw gt3r::FormatError("Invalid TT ground subdivision");
    return walk(road,0,int(road.tree_depth)-1,0,box,a,b);
}

namespace {
// 42A9C0. Angular velocity and the arm are body-relative. The
// trajectory, the normal and linear velocity are in course axes.
F resolve(Hull& h,Record p,V3 arm,V3 n) {
    const auto m=h.orientation,inv=transposed(m);
    const auto inertia=[&](V3 v) {return V3{v.x/p(0x11c),v.y/p(0x118),v.z/p(0x120)};};
    const F mass=p(0x48);
    const V3 moment=cross(arm,transform(inv,n));
    const V3 rotational=transform(m,cross(inertia(moment),arm));
    const F inverse_mass=one/mass+dot(n,rotational);
    const V3 velocity=transform(m,cross(h.spin,arm))+h.velocity;
    const F normal=dot(n,velocity);
    const F impulse=(normal*F::raw(0xbf8ccccc))/inverse_mass;
    if (impulse<zero) return zero;
    const F change=impulse/mass;
    const V3 tangential=velocity-n*normal;
    F factor=ee::rsqrt(change*F(.5f),dot(tangential,tangential));
    if (factor>one) factor=one;
    h.velocity=h.velocity+(n*change-tangential*factor);
    const V3 friction=cross(arm,transform(inv,tangential))*(factor*mass);
    h.spin=h.spin+inertia(moment*impulse-friction);
    return impulse;
}

void sweep(Hull& h,const Input& b,Record prev,Record model,const gt4r::sim::RoadGround& road) {
    Mat3 old{};
    for (u32 i=0;i<9;++i) old.m[i]=prev(0x20+4*i);
    const V3 origin=vector(prev,0x10);
    F depth(-1),rise{},fraction{};
    V3 arm{},normal{},travel{};
    const int count=gt3r::s8(model.byte(0));
    for (int i=0;i<count;++i) {
        ++h.sweeps;
        const auto p=vector(model,4+24*i)+V3{F{},b.params(0x54),b.params(0x50)};
        const auto start=transform(old,p)+origin,end=transform(h.orientation,p)+h.position;
        const auto hit=segment(road.road(),start,end);
        if (hit.triangle>=0) {
            ++h.crossings;
            const F d=-(dot(hit.normal,end)+hit.d);
            const F y=hit.normal.y;
            const F lift=y!=zero?end.y+(d-y*end.y)/y:zero;
            if (d>depth) {
                depth=d;
                arm=p;
                normal=hit.normal;
                fraction=hit.fraction;
                travel=end-start;
            }
            if (lift>rise) rise=lift;
        } else {
            ++h.downward;
            const F high=end.y+one;
            const F point[]{end.x,high,end.z};
            gt4r::sim::GroundHit below;
            if (road.query(point,below)) {
                const F lift=(F(below.point.y)-high)+one;
                if (lift>rise) rise=lift;
            }
        }
    }
    if (depth>=zero) {
        h.impulse=resolve(h,b.params,arm,normal);
        const V3 correction=normal*((-dot(travel,normal)*(one-fraction))*F::raw(0x3f8147ae));
        h.position=h.position+correction;
        if (correction.y<rise) h.position.y+=rise-correction.y;
        h.touching=true;
    } else {
        if (rise>zero) h.position.y+=rise;
        h.touching=rise>zero?prev.word(0x50)!=0:false;
    }
}
} // namespace

Hull hull_step(const Input& b,Record pose,Record previous,Record model,const gt4r::sim::RoadGround& ground) {
    Hull h{};
    h.position={pose(0),pose(8),-pose(4)};
    h.velocity={pose(12),pose(20),-pose(16)};
    const V3 angles{pose(24),pose(32),-pose(28)};
    const V3 rates{pose(36),pose(44),-pose(40)};
    h.orientation=matrix(from_euler(angles.x,angles.y,angles.z));
    F sx,cx,sz,cz;
    ee::sincos(-angles.x,sx,cx);
    ee::sincos(-angles.z,sz,cz);
    h.spin={cz*rates.x-(cx*sz)*rates.y,sz*rates.x+(cx*cz)*rates.y,sx*rates.y+rates.z};
    h.touching=true;
    if (previous.word(0x54) && b.state.half(0x69e)>=2) sweep(h,b,previous,model,ground);
    const F v=(h.spin.x*sz-h.spin.y*cz)/cx;
    h.rates={h.spin.x*cz+h.spin.y*sz,-(v*sx+h.spin.z),-v};
    return h;
}
} // namespace tt::motion
