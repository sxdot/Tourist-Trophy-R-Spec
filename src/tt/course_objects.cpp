#include "tt/course_objects.h"
#include "base/ee_math.h"
#include "gt4r/race/posture_math.h"
#include "tt/bike_traffic.h"
#include "sim/exact/sparks.h"
#include <algorithm>

namespace tt::race {
namespace {
using namespace gt3r::ee;
using Vec=gt3r::sim::exact::Vec3;
using Matrix=gt3r::sim::exact::Vu0Matrix;
using Body=CourseObjects::Body;
using Kind=CourseObjects::Gadgets::Kind;
using Point=gt4r::course::Vec3;
constexpr F zero{},one=F::raw(0x3f800000);
Vec read(Point p) { return {F(p.x),F(p.y),F(p.z)}; }
Vec read(const std::array<float,3>& p) { return {F(p[0]),F(p[1]),F(p[2])}; }
Point point(Vec p) { return {p.x.host(),p.y.host(),p.z.host()}; }
std::array<float,3> components(Vec v) {return {v.x.host(),v.y.host(),v.z.host()};}
Vec operator+(Vec a,Vec b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
Vec operator-(Vec a,Vec b) {return {a.x-b.x,a.y-b.y,a.z-b.z};}
Vec operator*(Vec v,F s) {return {v.x*s,v.y*s,v.z*s};}
F dot(Vec a,Vec b) {return (a.x*b.x+a.y*b.y)+a.z*b.z;}
Vec cross(Vec a,Vec b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
std::array<float,9> render_matrix(const Matrix& r) {
    const auto& a=r.c;
    return {a[0].x.host(),a[1].x.host(),a[2].x.host(),
            a[0].y.host(),a[1].y.host(),a[2].y.host(),
            a[0].z.host(),a[1].z.host(),a[2].z.host()};
}

// 2DE030. The three calls to sincosf and the order of multiplication
// matter when resting hull points straddle the road by one float step.
Matrix rotation(Vec a,std::array<float,4>* placement=nullptr) {
    F sa,ca,sb,cb,sc,cc;
    sincos(a.x,sa,ca);
    sincos(a.y,sb,cb);
    sincos(a.z,sc,cc);
    if(placement) {
        // 2E0488 and 2DE030 together reserve 0x50 bytes. The first
        // three sincosf results overlap the next query's plane Y,Z,D.
        (*placement)[1]=sa.host();
        (*placement)[2]=ca.host();
        (*placement)[3]=sb.host();
    }
    const F ss=sa*sc,cs=sa*cc;
    Matrix r{};
    r.c[0]={cb*cc-ss*sb,-ca*sc,sb*cc+ss*cb};
    r.c[1]={cb*sc+cs*sb,ca*cc,sb*sc-cs*cb};
    r.c[2]={-ca*sb,sa,ca*cb};
    return r;
}

// 2DDDA8 with the first vector fixed to the world vertical.
Matrix slope(Vec n) {
    n=n*rsqrt(one,dot(n,n));
    const Vec vertical{zero,one,zero};
    const F cosine=dot(vertical,n);
    const Vec axis=cross(vertical,n);
    const F s=sqrt(dot(axis,axis));
    if(s==zero) {
        // 2DDEE8 writes 1 to column 2's X component as well as Z.
        // Online 1F7FE0 and Retail 3E23A8 have the same flat-road
        // branch. With zero source angles this yields a -45 degree yaw.
        auto flat=Matrix::identity();
        flat.c[2].x=one;
        return flat;
    }
    const auto [x,y,z]=axis*(one/s);
    const auto element=[&](F ab,F identity,F turn){return (ab+cosine*(identity-ab))+s*turn;};
    Matrix r{};
    r.c[0]={element(x*x,one,zero),element(x*y,zero,z),element(x*z,zero,-y)};
    r.c[1]={element(x*y,zero,-z),element(y*y,one,zero),element(y*z,zero,x)};
    r.c[2]={element(x*z,zero,y),element(y*z,zero,-x),element(z*z,one,zero)};
    return r;
}

// 2DE140. A positive square root chooses the upright solution.
Vec angles(const Matrix& r) {
    const auto& a=r.c;
    const auto h=sqrt(one-a[2].y*a[2].y);
    namespace pose=gt4r::race::posture;
    return {pose::atan2(a[2].y,h),pose::atan2(-a[2].x/h,a[2].z/h),pose::atan2(-a[0].y/h,a[1].y/h)};
}

bool surface(Body& b,const CourseObjects::Ground& ground,int& hint) {
    gt4r::sim::GroundHit hit;
    b.on_road=ground.cast_down(b.pos,hit);
    hint=b.on_road?int((gt3r::u32(hit.cluster)<<16)|gt3r::u16(hit.triangle)):-1;
    if(b.on_road)b.plane={hit.normal.x,hit.normal.y,hit.normal.z,hit.plane_d};
    return b.on_road;
}

void place_object(Body& b,const Kind& k,const CourseObjects::Ground& ground,int& hint,
                  std::array<float,4>& scratch) {
    b.pos.y=(F(b.pos.y)+one).host();
    // 2DE538 reuses the stack at -0x54 through -0x48. 384380 leaves
    // those words alone on a miss. 2DE250 still aligns moving objects
    // to them. This puts one Deep Forest cone below the course.
    if(surface(b,ground,hint))scratch=b.plane;
    else b.plane=scratch;
    b.pos.y=(F(b.pos.y)-one).host();
    auto rot=rotation(read(b.angles));
    if(!(k.flags&2) && !k.hull.empty()) {
        // 2DE250 aligns to the road, extracts angles, then regenerates
        // the matrix before putting the first hull vertex on the plane.
        const auto& p=b.plane;
        auto r=slope({F(p[0]),F(p[1]),F(p[2])});
        const auto identity=Matrix::identity();
        for(auto& v:r.c)v=identity.point(v.x,v.y,v.z);
        for(auto& v:rot.c)v=r.point(v.x,v.y,v.z);
        const Vec a=angles(rot);
        b.angles=components(a);
        rot=rotation(a,&scratch);
        const Vec v=read(k.hull[0]);
        auto world=rot;
        world.c[3]=read(b.pos);
        const Vec q=world.point(v.x,v.y,v.z);
        const F height=-((q.x*F(p[0])+q.z*F(p[2]))+F(p[3]))/F(p[1]);
        b.pos.y=(F(b.pos.y)+(height-q.y)).host();
    }
    b.rot=render_matrix(rot);
}

// The object list is stepped from 33BD28 through RaceBasic::vf74.
// This literal is one float step below the host expression 1.f/60.
constexpr F dt=F::raw(0x3c888888);
constexpr F half=F::raw(0x3f000000);
Vec operator*(F s,Vec v) {return {s*v.x,s*v.y,s*v.z};}
Vec divide(Vec v,Vec by) {return {v.x/by.x,v.y/by.y,v.z/by.z};}

// 2DDD18 / 2DDD60 use three VU lanes, without the translation term.
Vec world(const Matrix& t,Vec v) {
    auto lane=[&](F Vec::*k) {return madd(madd(t.c[0].*k*v.x,t.c[1].*k,v.y),t.c[2].*k,v.z);};
    return {lane(&Vec::x),lane(&Vec::y),lane(&Vec::z)};
}
Vec local(const Matrix& t,Vec v) {
    return {dot(t.c[0],v),dot(t.c[1],v),dot(t.c[2],v)};
}
Vec normal(const std::array<F,4>& plane) {return {plane[0],plane[1],plane[2]};}
F distance(const std::array<F,4>& plane,Vec p) {return dot(normal(plane),p)+plane[3];}

void limit_rotation(Body& b) {
    // 2DED58 tests all three components before damping any of them.
    for(auto w:b.omega)if(abs(F(w))>F(20)) {
        b.omega=components(read(b.omega)*F::raw(0x3e4ccccc));
        return;
    }
}

// 2DE834..2DEC00. The middle stage reverses direction. Only a
// single revolution is removed on either side of the interval.
void advance(Body& b,const Kind& k) {
    constexpr F outer=F::raw(0x3f2cf45b),inner=F::raw(0xbe33d16c);
    constexpr F rate[]={F::raw(0x3facf45b),F::raw(0xbfd9e8b6),F::raw(0x3facf45b)};
    constexpr F turn=F::raw(0x40c90fda);
    auto a=read(b.angles),w=read(b.omega);
    const auto inertia=read(k.inertia);
    auto angle_step=[&](F coeff){
        F sa,ca,sc,cc;
        sincos(a.x,sa,ca);
        sincos(a.z,sc,cc);
        const F h=dt*coeff;
        const F q=(w.x*sc-w.y*cc)*(one/ca);
        a.y+=q*h;
        a.x+=-(w.x*cc+w.y*sc)*h;
        a.z+=-(q*sa+w.z)*h;
    };
    angle_step(outer);
    for(int j=0;j<3;++j) {
        const Vec moment={(inertia.y-inertia.z)*w.y*w.z,(inertia.z-inertia.x)*w.z*w.x,(inertia.x-inertia.y)*w.x*w.y};
        w=w+divide((Vec{}+moment)*(dt*rate[j]),inertia);
        angle_step(j==2?outer:inner);
    }
    const auto wrap=[&](F v){return v<zero?v+turn:v>=turn?v-turn:v;};
    b.angles=components({wrap(a.x),wrap(a.y),wrap(a.z)});
    b.omega=components(w);
    const Vec velocity=read(b.vel);
    b.pos=point(read(b.pos)+velocity*dt);
    const F mass=F(k.mass);
    const Vec force{zero,-mass*F::raw(0x411cf5c2),zero};
    b.vel=point(velocity+(force*(one/mass))*dt);
}

// The lever is in body space. 2DFA28 scales all three moments by
// 1.5 for a bike hit. 2DF380 uses the unscaled values for the road.
struct Contact {
    F inverse,denominator;
    Vec torque,velocity,inertia;
    Contact(const Body& b,const Kind& k,const Matrix& rot,Vec arm,Vec n,bool bike):
        inverse(one/F(k.mass)),torque(cross(arm,local(rot,n))),
        velocity(world(rot,cross(read(b.omega),arm))+read(b.vel)),
        inertia(bike?read(k.inertia)*F(1.5f):read(k.inertia)) {
        const Vec lever=world(rot,cross(divide(torque,inertia),arm));
        denominator=inverse+dot(n,lever);
    }
    F impulse(Vec n,F restitution) const {
        return (-(restitution+one)*dot(n,velocity))/denominator;
    }
};

void bounce(Body& b,const Kind& k,const Matrix& rot,size_t hit,Vec n) {
    const Vec arm=read(k.hull[hit]);
    const Contact c(b,k,rot,arm,n,false);
    const auto v=c.velocity;
    const F impulse=c.impulse(n,dot(v,v)<F::raw(0x3f4f5c28)?zero:F(.25f));
    if(impulse>=zero) {
        const F speed=impulse*c.inverse;
        const Vec tangent=v-dot(v,n)*n;
        const F friction=min(one,rsqrt(speed*half,dot(tangent,tangent)));
        b.hits=(F(b.hits)+impulse).host();
        b.vel=point(read(b.vel)+(n*speed-friction*tangent));
        const Vec moment=cross(arm,local(rot,tangent));
        b.omega=components(read(b.omega)+divide(impulse*c.torque-(friction*F(k.mass))*moment,c.inertia));
    }
}

// 34B6B8 / 385138 visit the wall list of the previous road triangle
// in file order. 2DE210 ignores subsequent callbacks after one hit.
void wall_hit(Body& b,const Kind& k,const Matrix& rot,std::span<const Vec> points,Vec previous,
              const CourseObjects::Walls& walls,int hint,std::vector<int>& candidates) {
    const Vec p=read(b.pos);
    candidates.clear();
    walls.each(hint,min(previous.x,p.x),min(previous.z,p.z),max(previous.x,p.x),max(previous.z,p.z),candidates);
    for(const auto i:candidates) {
        const auto& a=walls.points()[i];
        if(a.flags&2)continue;
        const auto& end=walls.points()[walls.next(i)];
        const F dx=end.x-a.x,dz=end.z-a.z,cx=p.x-a.x,cz=p.z-a.z;
        const F length2=dx*dx+dz*dz;
        const F t=(dx*cx+dz*cz)/length2;
        const F radius=F(k.radius),x=t*dx-cx,z=t*dz-cz;
        if(t>zero && t<one && x*x+z*z<radius*radius) {
            const F scale=rsqrt(radius,length2);
            b.pos.x=(p.x+(x+dz*scale)).host();
            b.pos.z=(p.z+(z-dx*scale)).host();
        } else {
            const F now=dx*cz-dz*cx;
            if(now<zero)continue;
            const F was=dx*(previous.z-a.z)-dz*(previous.x-a.x);
            if(was>zero)continue;
            const Vec move=p-previous;
            if(move.x*(a.z-p.z)-move.z*(a.x-p.x)<zero)continue;
            if(move.x*(end.z-p.z)-move.z*(end.x-p.x)>zero)continue;
            b.pos=point(p-(now/(now-was))*move);
        }
        // 2E0260 picks the most exposed point and stops the body
        // if this collision would increase its kinetic energy.
        const F scale=rsqrt(one,length2);
        const Vec n{dz*scale,zero,-dx*scale};
        size_t hit=points.size();
        F closest=F::raw(0x7fffffff);
        for(size_t j=0;j<points.size();++j) {
            const F d=dot(n,points[j]);
            if(d<closest){closest=d;hit=j;}
        }
        if(hit==points.size())return;
        const auto energy=[&] {
            const auto v=read(b.vel),w=read(b.omega),inertia=read(k.inertia);
            const F spin=(inertia.x*w.x*w.x+inertia.y*w.y*w.y)+inertia.z*w.z*w.z;
            return spin+F(k.mass)*dot(v,v);
        };
        const auto before=energy();
        bounce(b,k,rot,hit,n);
        if(energy()>before){b.vel={};b.omega={};}
        limit_rotation(b);
        return;
    }
}

void road_hit(Body& b,const Kind& k,const Matrix& rot,std::span<const Vec> points) {
    // 2DF288 increments every new deepest point found by the search.
    // The rest test on the following step only counts bytes equal to 2.
    const auto& p=b.plane;
    const Vec n{F(p[0]),F(p[1]),F(p[2])};
    F raise{};
    size_t hit=points.size();
    for(size_t i=0;i<points.size();++i) {
        const auto q=points[i];
        const F x=q.x*n.x,z=q.z*n.z;
        if(((x+q.y*n.y)+z)+F(p[3])<zero) {
            const F height=-((x+z)+F(p[3]))/n.y-q.y;
            if(height>raise) {
                raise=height;
                hit=i;
                ++b.contact[i];
            }
        } else b.contact[i]=0;
    }
    b.pos.y=(F(b.pos.y)+raise).host();
    if(hit<points.size())bounce(b,k,rot,hit,n);
    limit_rotation(b);
}

using Planes=CourseObjects::Planes;
using Bike=CourseObjects::Bike;
bool near_box(const Body& b,const Kind& k,const Planes& box) {
    for(const auto& plane:box)
        if(distance(plane,read(b.pos))>F(k.radius))return false;
    return true;
}

// 2DF788 stops at the first bike enclosing a hull point, and at the
// first such point. 2DFF10 chooses its closest face, preferring the
// earlier plane on an exact tie.
bool bike_hit(Body& b,const Kind& k,const Matrix& rot,std::span<const Vec> points,
              const Bike& bike,const Planes& box,F& impulse) {
    if(!near_box(b,k,box))return false;
    for(size_t i=0;i<points.size();++i) {
        const Vec v=points[i];
        F depth=F(100000);
        Vec n{};
        for(const auto& plane:box) {
            const F side=distance(plane,v);
            if(side>zero){depth=-one;break;}
            // 2DFF10 reverses the dot operands for the depth search.
            const F d=-(dot(v,normal(plane))+plane[3]);
            if(d<depth){depth=d;n=normal(plane);}
        }
        if(depth<zero)continue;
        const Vec vel{bike.cvx+(v.z+bike.cy)*bike.yaw_rate,bike.cvz,-bike.cvy-(v.x-bike.cx)*bike.yaw_rate};
        Contact c(b,k,rot,read(k.hull[i]),n,true);
        c.velocity=c.velocity-vel;
        b.pos=point(read(b.pos)+depth*n);
        impulse=c.impulse(n,F::raw(k.flags&1?0x3d4ccccc:0x3c23d70a));
        b.vel=point(read(b.vel)+(impulse*c.inverse)*n);
        b.omega=components(read(b.omega)+divide(impulse*c.torque,c.inertia));
        b.hits=(F(b.hits)+impulse).host();
        b.contact={};
        b.awake=true;
        if(k.flags&1)b.spent=1;
        return true;
    }
    return false;
}
} // namespace

void CourseObjects::reset(const Gadgets& g,const Ground& ground) {
    GadgetBodies::reset(g);
    hints_.assign(bodies_.size(),-1);
    std::array<float,4> scratch{0,1,0,0};
    for(size_t i=0;i<bodies_.size();++i) {
        auto& b=bodies_[i];
        if(!b.removed)place_object(b,g.kinds.at(b.kind),ground,hints_[i],scratch);
    }
    reports_.clear();
    contacts_.clear();
    impulses_.clear();
}

CourseObjects::Planes CourseObjects::planes(const Bike& b) {
    // 2E0C60 uses the committed body, converted from X,Y,Z to X,Z,-Y.
    // The first face is the front. The last is the horizontal roof.
    auto r=Matrix::identity();
    const F yaw=abs(b.heading)>F::raw(0x42c90fda)?zero:b.heading;
    r.rotate_y(yaw*F::raw(0x42652ee1));
    const F w=b.half_width,h=F(1.5f),s=F::raw(0x3e199999);
    const Vec corners[]={{w,zero,-b.front_len},{-w,zero,-b.front_len},
                         {-w,zero,b.rear_len},{w,zero,b.rear_len},{zero,h,zero}};
    const Vec normals[]={{zero,s,-one},{-one,s,zero},{zero,s,one},{one,s,zero},{zero,one,zero}};
    Planes out{};
    auto world=r;
    world.c[3]=Matrix::identity().point(b.cx,b.cz,-b.cy);
    for(unsigned i=0;i<out.size();++i) {
        const auto a=normals[i],c=corners[i];
        const auto n=r.point(a.x,a.y,a.z);
        out[i]={n.x,n.y,n.z,-dot(n,world.point(c.x,c.y,c.z))};
    }
    return out;
}

void CourseObjects::step(const Gadgets& g,const Ground& ground,const Walls& walls,std::span<const Bike* const> bikes) {
    if(bodies_.size()!=g.placements.size())reset(g,ground);
    std::array<Planes,motion::Pairs::kCars> boxes{};
    reports_.clear();
    contacts_.assign(bikes.size(),0);
    impulses_.assign(bikes.size(),0);
    for(size_t i=0;i<bikes.size();++i)if(bikes[i])boxes.at(i)=planes(*bikes[i]);
    // 2E0A88 pushes each new placement to the front of the active list.
    std::vector<int> candidates;
    for(size_t index=bodies_.size();index--;) {
        auto& b=bodies_[index];
        auto& hint=hints_[index];
        if(b.removed)continue;
        b.hits=0;
        if(b.spent && int_to_f(++b.spent)*dt>F::raw(0x3fd99999)) {
            b.removed=true;
            continue;
        }
        const auto& k=g.kinds.at(b.kind);
        if(k.flags&2)continue;
        const auto count=std::min(k.hull.size(),b.contact.size());
        const auto from=read(b.pos);
        b.awake=std::count(b.contact.begin(),b.contact.begin()+count,2)<3;
        if(b.awake) {
            moved_=true;
            advance(b,k);
        } else {
            // A sleeping object only needs its hull if a bike is near.
            size_t i=0;
            while(i<bikes.size() && (!bikes[i] || !near_box(b,k,boxes[i])))++i;
            if(i==bikes.size())continue;
        }
        const auto rot=rotation(read(b.angles));
        b.rot=render_matrix(rot);
        std::array<Vec,8> vertices{};
        const auto points=std::span(vertices).first(count);
        auto r=rot;
        r.c[3]=read(b.pos);
        for(size_t i=0;i<count;++i) {
            const auto v=read(k.hull[i]);
            points[i]=r.point(v.x,v.y,v.z);
        }
        if(b.awake) {
            wall_hit(b,k,rot,points,from,walls,hint,candidates);
            if(!surface(b,ground,hint)){b.removed=true;continue;}
            road_hit(b,k,rot,points);
        }
        if(b.spent)continue;
        for(size_t i=0;i<bikes.size();++i) {
            F impulse;
            if(!bikes[i] || !bike_hit(b,k,rot,points,*bikes[i],boxes[i],impulse))continue;
            reports_.push_back({unsigned(i),unsigned(index),impulse});
            ++contacts_[i];
            impulses_[i]=std::max(impulses_[i],abs(impulse).host());
            moved_=true;
            break;
        }
    }
}
} // namespace tt::race

