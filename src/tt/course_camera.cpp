#include "tt/course_camera.h"
#include "base/ee_math.h"
#include "tt/bike_sample.h"

#include <algorithm>

namespace tt::view {
namespace {
namespace ee=gt3r::ee;
using gt3r::u32;
using gt4r::ProgramRandom;
using gt4r::race::ReplayCurve;
const F one=F(1.f),half=F(.5f),hz=F(60.f),turn=F(360.f);
const F pi=F::raw(0x40490fda),degrees=F::raw(0x42652ee0);
F draw(ProgramRandom& stream) { return F::raw(stream.next01_bits()); }
F unit(F n) { return ee::min(one,ee::max(F{},n)); }

// 479D60. The designer uses the vector unit's octant reduction and
// polynomial. Its last two accumulate cycles straddle the pi/4 term.
F direction(F y,F x) {
    const F quarter=F::raw(0x3fc90fda);
    if(y==F{})return x<F{}?pi:F{};
    if(x==F{})return y<F{}?-quarter:quarter;
    const F a=ee::abs(x),b=ee::abs(y);
    const unsigned octant=(y<F{}?4:0)|(x<F{}?2:0)|(a<b?1:0);
    const F z=(ee::min(a,b)-ee::max(a,b))/(a+b),square=z*z;
    F power=square*z,angle=z*F::raw(0x3f7ffff5);
    for(u32 coeff:{0xbeaaa61cu,0x3e4c40a6u,0xbe0e6c63u,0x3dc577dfu,0xbd6501c4u,0x3cb31652u}) {
        angle=ee::madd(angle,power,F::raw(coeff));
        power=power*square;
    }
    angle=ee::madd(angle,one,F::raw(0x3f490fdb));
    angle=ee::madd(angle,power,F::raw(0xbb84d7e7));
    const F origin[]={F{},quarter,pi,quarter,F{},-quarter,-pi,-quarter};
    if(octant==1 || octant==2 || octant==4 || octant==7)angle=-angle;
    return origin[octant]+angle;
}
F difference(F a,F b) {
    F d=a-b;
    if(F(180.f)<d)d=d-turn;
    if(d<F(-180.f))d=d+turn;
    return d;
}
F wrap(F a) {
    if(turn<=a)a=a-ee::int_to_f(ee::to_int(a/turn))*turn;
    if(a<F{})a=turn-(-a-ee::int_to_f(ee::to_int(-a/turn))*turn);
    return a;
}

// 37C160. REP4 stores time and value separately on the disc. Keep
// the subtraction and multiplication before the division on each axis.
F sample(const ReplayCurve& curve,F t,F empty=one) {
    const auto& keys=curve.keys;
    if(keys.empty())return empty;
    if(keys.size()==1)return F(keys[0][1]);
    auto u=std::upper_bound(keys.begin(),keys.end(),t.host(),[](float x,const auto& k){return x<k[0];});
    u=std::clamp(u,keys.begin()+1,keys.end()-1);
    const auto& a=u[-1];
    const auto& b=u[0];
    if(a[0]==b[0])return F(b[1]);
    return (F(b[1])-F(a[1]))*(t-F(a[0]))/(F(b[0])-F(a[0]))+F(a[1]);
}
Vec3 vector(const std::array<ReplayCurve,3>& curves,F t) {
    return {sample(curves[0],t),sample(curves[1],t),sample(curves[2],t)};
}

// 3A8C68. The search chooses a variant using the crossing count, but
// interpolation takes the equivalent station nearest this shot.
F station(F d,F start,F end,F lap) {
    if((start<=d && d<=end) || !(F{}<lap) || !(start<end))return d;
    for(int i=0;i<256 && d<start;++i)d=d+lap;
    for(int i=0;i<256 && end<d && start<=d-lap;++i)d=d-lap;
    if(end<d && start-(d-lap)<d-end)return d-lap;
    return d;
}

// 3A86D0 / 41A2B8. The same model points used for contact are in
// local space. The eye looks at the subject, focus uses the closest
// point on the interpolated bike in the final camera frame.
F nearest(Vu0Matrix m,Record s,Record points) {
    // 475440 loads the view by multiplying it into identity. Even
    // 1 * component can change a low bit on the EE multiplier.
    for(auto& c:m.c)c={one*c.x,one*c.y,one*c.z};
    const motion::BikeSample sample{s};
    const auto blend=[&](u32 now,u32 prev){return sample.interpolate(now,prev,F{});};
    m.translate(blend(0x7f0,0x80c),blend(0x7f4,0x810),blend(0x7f8,0x814));
    m.rotate_y(blend(0x590,0x82c)*degrees);
    m.rotate_x(blend(0x588,0x824)*degrees);
    m.rotate_z(-(blend(0x58c,0x828)*degrees));
    if(points.data.empty())return -m.c[3].z;
    const int n=gt3r::s8(points.byte(0));
    F z{};
    for(int i=0;i<n;++i) {
        const auto o=u32(4+24*i);
        const F p=m.point(points(o),points(o+4),points(o+8)).z;
        z=i?ee::max(p,z):p;
    }
    return n>0?-z:-m.c[3].z;
}
F limit_focus(F f) {
    if(f<=F(2.f))return F(16.f);
    if(f<F(15.f))return (F(15.f)-f)*F(12.f)/F(13.f)+F(4.f);
    if(f<F(30.f))return (F(30.f)-f)*F(3.f)/F(15.f)+one;
    if(f<F(90.f))return ee::max(F::raw(0x3dcccccc),one-(f-F(30.f))*F::raw(0x3f666666)/hz);
    return F::raw(0x3dcccccc);
}
} // namespace

void CourseCamera::Spring::reset(F value) {
    position=want=value;
    rate=F{};
}
F CourseCamera::Spring::step(F target) {
    const F limit=F(slew)/hz,d=target-want;
    if(slew>0 && limit<ee::abs(d))want=F{}<d?want+limit:want-limit;
    else want=target;
    rate=rate+(F(k)*(want-position)+F(damping)*rate)/hz;
    rate=ee::max(F(-down),ee::min(F(up),rate));
    position=position+rate/hz;
    return position;
}
void CourseCamera::Aim::reset(F target,ProgramRandom& stream) {
    *this=Aim{};
    angle=target;
    noise=want=draw(stream)*F(256.f);
}

// 32E388 / 32E0E8. Each axis takes a draw even on a locked shot.
// The five-frame lead is relative to the previous source angle.
F CourseCamera::Aim::step(F target,F follow,ProgramRandom& stream) {
    const F delta=moving?difference(target,last):F{};
    moving=true;
    last=target;
    const F r=draw(stream);
    if(++clock==3) {
        clock=0;
        if(F::raw(0xbe2147b0)*one+F::raw(0x3f7e4b17)<r)want=draw(stream)*F(256.f);
    }
    if(one<follow)want=F(256.f);
    velocity=velocity+((want-noise)*hz+velocity*F(-10.f))/hz;
    noise=noise+velocity/hz;
    const F lead=(target+delta*F(5.f))-target;
    const F error=difference(target,angle)+lead;
    const F gain=one<follow?one:F::raw(0x3f333333)+(noise*F(1.f/256))*F::raw(0x3f4ccccc);
    rate=rate+((F(600.f)*gain)*error*unit(follow)+F(-60.f)*rate)/hz;
    angle=wrap(angle+rate/hz);
    return angle;
}

// 31F8B0 / 325180 / 3253B8.
bool CourseCamera::step(const gt4r::race::ReplayScript& script,Record s,Record points,
                        int crossings,float length,ProgramRandom& random,float zoom) {
    const motion::BikeSample bike_sample{s};
    const int variants=script.variant_count();
    const int laps=crossings>0?1+(crossings-1)%variants:0;
    // 34AFB0 uses the runway for lap offsets, while 37C438 counts
    // variants using the REP4 length. Laguna Seca differs by two ulps.
    const F lap(length);
    const F v=lap*ee::int_to_f(laps)+bike_sample.station(F{});
    auto progress=[&] {
        const F start(current->start),end(current->end);
        if(current->on_time())return ee::int_to_f(frame)/(end*hz);
        return (station(v,start,end,lap)-start)/(end-start);
    };
    dissolve=0;
    fresh=!current || ended;
    if(fresh) {
        if(current)dissolve=current->dissolve;
        if(requested>=0 && size_t(requested)<script.records.size()) {
            current=&script.records[size_t(requested)];
            if(current->car_frame() || progress()<F{} || one<progress())current=nullptr;
        } else current=nullptr;
        requested=-1;
        if(!current)current=script.choose(v.host());
        if(!current)return false;
        frame=0;
        scale=draw(random);
        if(current->full_roll())scale=one;
    }
    const auto& r=*current;
    // 325B68 ends the shot after presenting its clamped final frame.
    const F raw=progress(),t=unit(raw);
    ended=raw<F{} || one<raw;
    if(fresh)late=half<t;
    ++frame;
    const F fy=late?one:sample(r.follow[0],t),fx=late?one:sample(r.follow[1],t);
    const F ox=sample(r.offset[0],t),oy=sample(r.offset[1],t);
    if(fresh) {
        track_y.reset(fy);
        track_x.reset(fx);
        across.reset(ox);
        up.reset(oy);
    }
    const F follow_y=track_y.step(fy),follow_x=track_x.step(fx);
    const F dx=across.step(ox),dy=up.step(oy);
    const bool bike=r.looks_at_car();
    const F magnification=bike?F(zoom):one;
    const Vec3 target=bike?Vec3{bike_sample.position(0,F{}),bike_sample.position(4,F{})+F::raw(0x3ecccccc),
                                 bike_sample.position(8,F{})}:vector(r.look,t);
    eye=vector(r.eye,t);
    const F x=target.x-eye.x,y=target.y-eye.y,z=target.z-eye.z;
    F p=-direction(y,ee::sqrt(x*x+z*z))*degrees;
    F a=(pi-direction(x,z))*degrees;
    const F bank_target=sample(r.roll,t,F{});
    F width=sample(r.lens,t);
    if(r.lens_is_width()) {
        const F distance=ee::sqrt((F{}+x*x)+y*y+z*z);
        const F angle=ee::atan(one/((distance+distance)/width));
        width=(angle+angle)/F::raw(0x3c8efa34);
    }
    width=ee::min(F(r.fov_max),ee::max(F(r.fov_min),width));
    const F image=ee::max(one,width/magnification);
    a=a-dx*image*half;
    if(bike)p=p-ee::cos(p*pi/F(180.f))*(image*half)*F::raw(0x3dcccccc);
    p=p+dy*image*half;
    if(fresh) {
        tilt.reset(p,random);
        pan.reset(a,random);
        bank.reset(bank_target);
        field.reset(width);
        // A cut still makes the draws that seed TT's pull spring. The
        // rendered focus does not use that spring, but the draws affect both views.
        if(draw(random)<F::raw(0x3d8f5c28))(void)draw(random);
    }
    const F damped_p=tilt.step(p,follow_y,random),damped_a=pan.step(a,follow_x,random);
    const F banked=bank.step(bank_target);
    const F f=field.step(width);
    pitch=bike?damped_p:p;
    yaw=bike?damped_a:a;
    roll=(bike?banked:bank_target)*scale;
    lens=f/magnification;
    matrix=Vu0Matrix::identity();
    matrix.rotate_z(roll);
    matrix.rotate_x(pitch);
    matrix.rotate_y(yaw);
    matrix.translate(-eye.x,-eye.y,-eye.z);
    focus=ee::max(nearest(matrix,s,points)+F::raw(0x3f333333),limit_focus(f));
    return true;
}

bool CourseCamera::recovery(OnBoard& mounted,unsigned player,const gt4r::race::ReplayScript& script,
                            Record state,Record points,int crossings,float length) {
    // 3A8A98 -> 2FE598. Negative values are the grace period after a
    // remount. The on-board camera does not advance during the fall.
    const bool was_active=current!=nullptr;
    if(state.half(0x69e)>0) {
        auto stream=mounted.random;
        if(!player)stream.step();
        if(step(script,state,points,crossings,length,stream)) {
            mounted.random=stream;
            return true;
        }
    }
    if(was_active) {
        mounted.filters.at(player)={};
        reset();
    }
    return false;
}

gt4r::race::ViewPose CourseCamera::pose() const {
    if(!current)return {};
    Camera projection{};
    projection.matrix=matrix;
    projection.lens=lens;
    projection.scaled=true;
    auto out=projection.pose(false);
    out.focus=focus.host();
    out.f_number=current->aperture;
    out.haze=current->haze;
    out.depth_of_field=current->depth_of_field;
    return out;
}
} // namespace tt::view

