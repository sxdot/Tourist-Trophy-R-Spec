// TT US riders, 4313B8 and helpers. The original car driver in
// gt4r/sim/ai/drivers.cpp is the baseline for shared rules. The bike
// works directly on its pair of wheels and the previous traffic pass.
#include "tt/bike_driver.h"
#include "tt/bike_tire.h"
#include "base/ee_math.h"
#include "gt4r/sim/ai/ee_math.h"
#include "gt4r/sim/ground.h"

#include <algorithm>
namespace tt::motion {
namespace ee=gt3r::ee;
namespace ai=gt4r::sim::ai;

bool line_start(const ai::CourseLines& lines,F station,ai::CourseLines::StartPlace& out) {
    out={};
    constexpr int main=ai::CourseLines::kMain;
    if(!lines.start_place(main,station,false,out))return false;
    if(out.hint!=-1)return true;

    // GT4R already tried h and h+1. 4379A0 allows three retries,
    // each one metre higher. Recover the original AD height since
    // start_place returns a height of zero for a miss. 34B3E0 adds
    // the usual two metres to every query, including each retry.
    const int k=lines.resolve(main);
    const auto& points=lines.line(k);
    const F lap(lines.lap());
    while(station<F{})station+=lap;
    while(station>=lap)station-=lap;
    size_t i=0;
    while(i+1<points.size() && F(points[i].dist)<station)++i;
    F x,y,h;
    if(!lines.place(k,int(i),station,x,y,h))return false;
    h+=F(1);
    for(int retry=2;retry<=3;++retry) {
        h+=F(1);
        const F from[]{x,h+F(2),-y};
        gt4r::sim::GroundHit hit;
        if(!lines.ground()->query(from,hit))continue;
        out.h=F(hit.point.y);
        out.hint=gt3r::s32((gt3r::u32(hit.cluster)<<16)|gt3r::u16(hit.triangle));
        break;
    }
    return true;
}
namespace {
using gt3r::s8;
using gt3r::s16;
using gt3r::u16;
using ee::int_to_f;
constexpr F zero{},one=F::raw(0x3f800000),half=F::raw(0x3f000000);
constexpr F k1=F::raw(0x3e8e38e3),k2=F::raw(0x3f0e38e3),k3=F::raw(0x3f555554),k5=F::raw(0x3fb1c71b);
constexpr F k10=F::raw(0x4031c71b),k20=F::raw(0x40b1c71b),k25=F::raw(0x40de38e2),k30=F::raw(0x41055554),k50=F::raw(0x415e38e2);
constexpr F d10=F::raw(0x3e32b8c1),d20=F::raw(0x3eb2b8c1),d30=F::raw(0x3f060a90),d40=F::raw(0x3f32b8c1),d45=F::raw(0x3f490fd9);
constexpr F d50=F::raw(0x3f5f66f1),d60=F::raw(0x3f860a90),d80=F::raw(0x3fb2b8c1);
constexpr F g=F::raw(0x411ccccc);
F limit(F f,F lo,F hi) {return f<lo?lo:f>hi?hi:f;}
F approach(F x,F goal,F step) {
    // Preserve the rounded step, including the sign of zero, on a tie.
    if (x<goal) return goal<x+step?goal:x+step;
    if (goal<x) return x-step<goal?goal:x-step;
    return x;
}
F distance(F x,F y) {return ee::sqrt(x*x+y*y);}
F angle(F a,F b) {return wrap(wrap(a)-wrap(b));}
u32 tire(Record p,u32 wheel,int surface) {
    if (surface<0 || surface>=24) throw gt3r::FormatError("Invalid AI surface");
    const auto index=p.byte(0xfdc+wheel*24+surface);
    if (index>=6) throw gt3r::FormatError("Invalid AI tire");
    return 0x454+0x1ec*index;
}
} // namespace

// 4332C0, 433898, 433B58. The bit mask in a course set expands to
// eight separate enables and four aggregate channel enables.
DriverSetup driver_setup(Record set, Record previous, Record p, Record settings, Record event, bool apply_event) {
    const unsigned cls=p.byte(0x31);
    if (cls>=4 || p.byte(0x30)!=1) throw gt3r::FormatError("Invalid TT rider class");
    DriverSetup z{{previous.data.begin(),previous.data.end()},one,one,one};
    auto& out=z.profile;
    if (out.size()!=0xe0) throw gt3r::FormatError("Invalid TT driver profile");
    auto put=[&](u32 off,F value){gt3r::wr32(out,off,value.bits);};
    auto num=[&](u32 src){return int_to_f(set.byte(src));};
    auto pct=[](int n){return int_to_f(n)*F::raw(0x3c23d70a);};
    auto ratio=[](int n){return !n||n==100?one:int_to_f(n)/F(100);};
    constexpr F degrees=F::raw(0x3c8efa34),tenth=F::raw(0x3dcccccc);
    put(0,pct(set.byte(0))*settings(0x649c));
    put(4,pct(set.byte(1))*pct(settings.byte(0x32f2)));
    put(8,int_to_f(int(set.byte(2))-100)*k1);
    put(0xc,pct(5*set.byte(3)));
    put(0x10,pct(set.byte(4)));put(0x14,pct(set.byte(5)));
    put(0x18,one/(int_to_f(2*set.byte(6))*k1));
    put(0x1c,num(7));put(0x20,num(8));
    const auto mask=set.byte(0x13);
    for (u32 group=0;group<2;++group) {
        const u32 a=0x24+group*16;
        for (u32 j=0;j<3;++j)
            put(a+4*j,pct(set.byte(group?0x15+j:j==2?0x14:9+j)));
        for (u32 j=0;j<4;++j)
            out[a+12+j]=(mask>>(4*group+j))&1;
        for (u32 j=0;j<2;++j)
            out[0x54+2*group+j]=((mask>>(4*group+2*j))&3) && gt3r::rd32(out,a+8*j);
    }
    put(0x44,num(13)*tenth);put(0x48,num(11)*tenth);
    put(0x4c,pct(set.byte(12)));
    const auto share=set.byte(0x18);
    put(0x50,!share || share==100?one:pct(share));
    put(0x58,pct(set.byte(14)));put(0x5c,num(15)*k1);
    put(0x60,int_to_f(10*set.byte(16))*degrees);
    gt3r::wr32(out,0x68,10*set.byte(17));
    put(0x64,(set.byte(18)?num(18):F(80))*k1);
    put(0x6c,one);
    put(0x70,(p(0x10b8)+p(0x10bc))/p(0x1088));
    put(0x74,p.byte(0x10c3)==7?(p(0x10d0)*F::raw(0x3f4ccccc))/p(0x1088):zero);
    out[0x78]=set.byte(0x1d) && set.byte(0x1c);
    put(0x7c,out[0x78]?num(0x1c)*degrees:zero);
    put(0x80,out[0x78]?(num(0x1d)*k1)*ratio(settings.byte(0x6548+cls)):zero);
    for (u32 i=0;i<3;++i) {
        put(0xa8+4*i,set.byte(0x1b)==32?ratio(set.byte(0x20+i)):one);
        const auto value=set.byte(0x27+i);
        put(0xb4+4*i,int_to_f(value?value:settings.byte(0x6390+i)));
    }
    out[0xc0]=set.byte(0x1e);
    out[0xc1]=set.byte(0x2a);
    if (apply_event) apply_driver_event(z,event,cls);
    return z;
}

// 433898 also runs on the existing source-zero driver's profile at
// the finish. Layout 1 skips the intervening grid adjustments.
void apply_driver_event(DriverSetup& z,Record event,unsigned cls) {
    auto pct=[](int n){return int_to_f(n)*F::raw(0x3c23d70a);};
    const u8 throttle=event.byte(12+cls);
    if (throttle && throttle<100) gt3r::wr32(z.profile,0x6c,pct(throttle).bits);
    if (u8 br=event.byte(16+cls);br && br!=100) z.brake*=pct(br);
    if (u8 co=event.byte(20+cls);co && co!=100) z.corner*=pct(co);
}

// 4323D8. The yaw ratio feeds both lateral and speed controllers.
// At a ratio of exactly one TT switches directly to the lower gain.
BankRequest aim_bank(const Input& b,F yaw) {
    const auto s=b.state,t=b.tuning;
    F rd=yaw*t(0x651c);
    if (s(0xa8)==zero && s(0x19c)==zero) rd=zero;
    const F r=s(0x59c);
    F stick=((-s(0x55c)*rd)*F::raw(0x3dd0fac7))*t(0x6520),ratio{};
    if (r*rd>zero) {
        ratio=r/rd;
        if ((r>zero && rd<=r) || (r<zero && r<=rd)) {
            ratio=std::min(ratio,F(2));
            stick=stick*t(0x6510);
        } else if (ratio>t(0x650c)) {
            stick=stick*(t(0x6510)+((one-t(0x6510))*(one-ratio))/(one-t(0x650c)));
        }
    }
    return {limit(-stick,-one,one),ratio,stick};
}

// 3146C8 is shared by the initial speed setter and the shift cue.
int gear_for_speed(const Input& b,F wanted) {
    const auto s=b.state,h=b.hit,p=b.params;
    const u8 kind=p.byte(0x252);
    if (wanted<zero) return 0;
    if (kind==1 || kind==3 || kind==7) return 1;
    unsigned rpm=u16(p.half(0x26e));
    if (s.byte(0x486)==1 && !s.byte(0x487)) rpm=(rpm*h.byte(0x6f))>>7;
    const auto count=p.byte(0x242);
    if (count>7) throw gt3r::FormatError("Invalid motorcycle transmission");
    for (u32 i=1;i<count;++i) {
        const auto limit=int_to_f(int(rpm)-(i==1?2000:500))*F::raw(0x3dd6774e)/p(0x2a8+4*i);
        if (wanted<limit) return int(i);
    }
    return count;
}

// 4367F8 reports a suggestion. It never applies the shift.
Suggestion suggestion(const Input& b) {
    const auto s=b.state,h=b.hit;
    const auto mode=h.byte(0x1e);
    const F wanted=mode==4?std::min(h(0x24),h(0x28)):h(0x28);
    if (s(0x55c)<wanted) return {255,0};
    return {u8(gear_for_speed(b,wanted)),u8(mode==3 || mode==4)};
}

// 42FEB0. The caller releases the clutch while this runs.
Runup launch_throttle(const Input& b,int countdown) {
    const auto h=b.hit,s=b.state,p=b.params;
    const int rpm=s.half(0x51a),high=u16(p.half(0x26e));
    const F rank=int_to_f(s8(s.byte(0x4cf)));
    auto rising=h.byte(0x3f);
    F gas{};
    if (countdown<13) {
        gas=(F(.625f)-rank*F::raw(0x3b03126e));
        const F delta=int_to_f(rpm-high)/int_to_f(u16(p.half(0x20c)));
        gas=gas-(delta+delta);
    } else {
        if (!rising && rpm<(high*3)/4) rising=1;
        else if (rising && rpm>=(high*15)/16) rising=0;
        gas=rising?h(0x34)+s(0x468)*(F(5)-rank*F::raw(0x3e4ccccc))
                  :h(0x34)-s(0x468)*(F(10)-rank*F::raw(0x3ecccccc));
    }
    return {limit(gas,zero,one),rising};
}

// 4311F8. The separate rear request is always cleared for a CPU bike.
Applied apply_driver(const Input& b) {
    const auto h=b.hit,s=b.state,t=b.tuning;
    const F dt=s(0x468);
    F gas=h(0x34),rate=h(0x14);
    if (t.byte(0x63a8)) {
        rate+=((t(0x63cc)*(gas-s(0x4a8)))-(t(0x63ec)*rate))*dt;
        gas=s(0x4a8)+rate*dt;
        if (gas>one || gas<zero) {
            gas=limit(gas,zero,one);
            rate=zero;
        }
    } else if (h.byte(0x1e)==1 || h.byte(0x1e)==2) gas=approach(s(0x4a8),gas,dt);
    u8 flags=s.byte(0x69d)|2;
    if (gas<one || s(0x55c)<k50) flags^=2;
    return {gas,rate,h(0x30),h(0x38),h.byte(0x3e),flags,h.half(0x3c)?h.byte(0x3c):s.byte(0x546)};
}

namespace {
// TT's own lines have up to 255 points, counted at H+1D. A mod course's can have more:
// the rest of the count goes in a byte of the record TT leaves at zero.
constexpr u32 kNextHigh=0xef;
constexpr int kMaxPoints=0xffff;
struct Driver {
    const RaceDriver& race;
    const Input& b;
    const Record s,p,h,d,t;
    const int kind,control,line;
    const F v,dt,lap;
    Decision out;
    const std::vector<ai::LinePoint>& points;
    int mode,next,state,status,ticks,seed;
    F current,future,blend,steer,gas,brake;
    Driver(const RaceDriver& r) : race(r),b(r.bike),s(b.state),p(b.params),h(b.hit),d(r.profile),
        t{b.tuning.data.subspan(0x63a8)},kind(s.byte(0x487)),control(s.byte(0x486)),line(h.byte(0x1c)),
        v(s(0x55c)),dt(s(0x468)),lap(r.course.lap()),points(r.course.line(line)),
        mode(h.byte(0x1e)),next(h.byte(0x1d)|h.byte(kNextHigh)<<8),state(h.byte(0x1b)),status(h.byte(0x43)),ticks(u16(h.half(0x22))),
        seed(u16(h.half(0x68))),current(h(0x24)),future(h(0x28)),blend(h(0x2c)),steer(s(0x488)) {
        out.driver.assign(h.data.begin(),h.data.end());
        out.state.assign(s.data.begin(),s.data.end());
    }
    bool cpu() const {return control==1 || control==2;}
    F corner_target(F speed) const {
        if(!race.event_driver || line==3 || line==4 || speed==p(0x101c) || race.event_driver->speed==100)return speed;
        return speed*F(float(race.event_driver->speed)/100.f);
    }
    void put(u32 i,F f){gt3r::wr32(out.driver,i,f.bits);}
    void sh(u32 i,int n){gt3r::write_le(out.driver,i,u16(n));}
    void set(u32 i,F f){gt3r::wr32(out.state,i,f.bits);}
    void reset() {
        out.driver[0x3e]=out.driver[0x42]=0;
        sh(0x3c,0);
        gas=brake=zero;
        steer=F::raw(gt3r::rd32(out.state,0x488));
        if (!t.byte(4) && blend>zero) blend=std::max(zero,blend-dt);
    }
    void keep_next() {
        out.driver[0x1d]=u8(next);
        out.driver[kNextHigh]=u8(next>>8);
    }
    void publish(){
        out.driver[0x1b]=u8(state);
        keep_next();
        out.driver[0x1e]=u8(mode);
        out.driver[0x43]=u8(status);
        sh(0x22,ticks);
        sh(0x68,seed);
        put(0x24,current);put(0x28,future);put(0x2c,blend);
        put(0x30,steer);put(0x34,gas);put(0x38,brake);
    }
    F grip(int surface) const {
        if (!cpu() && !kind) return one;
        return d(0xa8+4*p.byte(0xfdc+surface));
    }
    F variation(F factor,bool corner) const {
        if (cpu() && !kind && t.byte(corner?10:11)) {
            const u32 lo=corner?0xac:0xdc;
            const F a=curve(t,lo,factor,0x5863a8);
            const F z=curve(t,lo+12,factor,0x5863a8);
            factor=factor+(a+(z-a)*(int_to_f(seed)*F::raw(0x38000000)));
        }
        return factor;
    }
    F speed(const ai::LinePoint& a);
    void shift(const ai::LinePoint& q);
    F plan();
    F lookahead();
    struct XY {F x,y;};
    XY target(int k,F& look,F x,F y) const;
    XY aim();
    F heading() const;
    void stop(F command);
    void act(XY goal,F scale);
    void pedals(int drive,bool slow,F error,F scale);
    void run();
};

// 433C70. Both wheels use the greater of the two axle factors.
// On every motorcycle the corner multiplier has a further square-root cap.
F Driver::speed(const ai::LinePoint& a) {
    out.corner=true;
    const int surf=a.surface;
    F w=d(0x58);
    if (p.byte(0x1096) || s.byte(0x5de)) w=(w+half)*half;
    const F mu=grip(surf),axle=std::max(p(0x1014),p(0x1018));
    F total{};
    for (unsigned j=0;j<2;++j) {
        const auto q=tire(p,j,surf);
        F part=((((j?one-w:w)*p(q+8+4*surf))*p(q))*mu)*axle;
        if (race.wear && !(s.byte(0x4d1)&16)) part=wheel(b,j)(0x50)*part;
        total+=part;
    }
    if (s.byte(0x5de)) total=total*F::raw(0x3f666666);
    const F radius(a.radius),bank(a.bank);
    total=total*ee::abs(radius);
    if (radius>=zero && bank<zero) total=total/(one+ee::sin(bank));
    if (radius<zero && bank>zero) total=total/(one-ee::sin(bank));
    const F extra=a.crest?zero:d(0x74);
    F boost=extra+one,corner{};
    for (int i=0;i<3;++i) {
        corner=ee::sqrt(total*boost);
        boost=((d(0x70)*corner)*corner+one)+extra;
    }
    // 309B3C seeds P+1138 with one. The first 42FBB8 -> 434290
    // happens inside 30B0F0, before 2F1EC4 measures lean clearance.
    const F limit=race.before_clearance?one:ee::sqrt(p(0x1138));
    const F capped=std::min(control?h(0xb8):one,limit);
    F factor=d(4)*variation(capped,true);
    if (control==1 && kind==0) factor=factor*h(0x74);
    if (t.byte(9) && ((h.word(0x48)&0xff00ff00) || h.byte(0x4c) || h.byte(0x4a)))
        factor=factor*(one-t(0x90)*(control?h(0xc0):one));
    const F offset=d(8)+int_to_f(a.speed_adjust==-128?0:a.speed_adjust)*k1;
    if (!p.byte(0xfdc+surf)) factor=factor*curve(t,0x158,p(0x45c),0x5863a8);
    const F target=factor*corner+offset;
    return target>p(0x101c)?p(0x101c):std::max(k20,target);
}


// 4341A8. Both a line change and a normal passage advance the same
// per-rider generator. The braking target may differ from the current arc.
void Driver::shift(const ai::LinePoint& q) {
    seed=((u32(seed)*0x41c64e6du+0x3039u)>>16)&0x7fff;
    current=future;
    out.driver[0x1f]=q.kind;
    future=q.kind?speed(q):p(0x101c);
}

// 430080. H+1D is a cursor, not an index modulo the number of points.
// The end sentinel survives until the station wraps.
F Driver::plan() {
    status=0;
    if (line==4) return one;
    const int n=int(points.size());
    const F station=s(0x4c4);
    if (!next && station>lap*half) next=n,out.advanced=true;
    else if (next<n && F(points[next].dist)<=station) ++next,out.advanced=true;
    else if (next==n && station<lap*half) next=0;
    else if (next>0 && next<=n && station<F(points[next-1].dist)) --next,out.advanced=true;
    int bp=next==n?0:next;
    if (points.at(bp).speed_adjust==-128) bp=(bp+1)%n;
    const auto& q=points.at(bp);
    if (out.advanced) {
        mode=h.byte(0x1f);
        shift(q);
    }
    F share=one;
    const F approach=corner_target(future);
    if (mode==3 || mode==4) status=2;
    else if (out.driver[0x1f] && approach<v) {
        out.braking=true;
        F factor=d(0)*variation(control?h(0xbc):one,false);
        if (control==1 && !kind) factor=factor*h(0x70);
        const auto surf=q.surface;
        const u32 front=tire(p,0,surf);
        F mu=p(front+8+4*surf)*grip(surf);
        mu=mu*curve(p,front+0x1ac,(p(0x1088)*half)/p(0x2e0),b.params_base);
        mu=(mu*p(front+0x16c))*p(0x1038);
        if (!(s.byte(0x4d1)&16)) mu=mu*wheel(b,0)(0x50);
        const F extra=q.crest?zero:d(0x74);
        const auto load=[&](F speed){return ((d(0x70)*speed)*speed+one)+extra;};
        const F decel=(mu*g)*(load(v)+load(approach))*half;
        const F coeff=std::max(p(0x1068),one/(decel+decel))*(one-ee::sin(F(q.slope)));
        F length=((v+approach)*(v-approach))*coeff;
        if (!cpu() && !kind) length+=v;
        length=length*std::max(F::raw(0x3dcccccc),int_to_f(q.brake_adjust)*F::raw(0x3c23d70a)+one);
        if (factor>one) length=length/factor;
        if(race.event_driver && race.event_driver->braking!=100 && line!=3)
            length=length*F(float(race.event_driver->braking)/100.f);
        if (cpu() && !race.solo) {
            length+=int_to_f(h.byte(0x6a));
            if (!h.half(0x18) && h(0x44)>zero) {
                const int care=race.event_driver?race.event_driver->care:100;
                length+=care==100?F(10):F(float(care)*.1f);
                if (s8(h.byte(0x51))>=0 && race.leader_contact>zero) length+=care==100?F(8):F(float(care)*.08f);
            }
        }
        const F remaining=distance(F(q.x)-s(0),F(q.y)-s(4));
        out.brake_distance=length;
        out.brake_to=remaining;
        if (length<remaining) {
            const F soft=factor<one?length*(one/factor-one):zero;
            const F margin=remaining-length;
            if (margin<soft+F(25)) status=1;
            if (soft>zero && margin<soft) share=margin/soft;
        } else {
            status=2;
            mode=mode?4:3;
        }
    }
    const F sum=s(0x508)+s(0x50c);
    if (line!=3 && d(0x6c)<one && sum!=zero)
        share=share*((d(0x6c)*s(0x508)+s(0x50c))/sum);
    return share;
}

// Motorcycles always take 431110. The speed is divided by the square
// root of the leading tire's grip on the current material.
F Driver::lookahead() {
    if (kind==3) return F(5);
    if (kind==4 && h.byte(0x20)) return v<k30?F(5):F(40);
    if (state) return state==1?F(10):F(40);
    const auto surf=wheel(b,0).byte(0x89);
    const F x=v/ee::sqrt(p(tire_base(b,0)+8+4*surf));
    constexpr F per=F::raw(0x3d1374bd),hundred=F::raw(0x41de38e2);
    const F a=d(0xb4),mid=d(0xb8),end=d(0xbc);
    F look=x<=zero?a:x<=hundred?a+((x-zero)*(mid-a))*per:mid+((x-hundred)*(end-mid))*per;
    const bool long_start=!h.byte(0x1a);
    if (!long_start && v>=k30) out.driver[0x1a]=1;
    const int window=long_start?5000:2000;
    const int left=window-race.elapsed_ms+1000*race.delay_s;
    if (left>0) look+=int_to_f(left)*int_to_f(long_start?200:40)/int_to_f(window);
    if (const auto n=h.byte(0x52)) look+=int_to_f(n)*F::raw(0x3eaaaaaa);
    return look;
}

// 430A60 walks up to ten probes even for zero requested look.
Driver::XY Driver::target(int k,F& look,F x,F y) const {
    F a=x,z=y,height=s(8);
    XY delta{};
    for (int i=0;i<10;++i) {
        if (d.byte(0xc0)==1) race.course.place_along(k,next,s(0x4c4),look,a,z,height);
        else race.course.place(k,next,s(0x4c4)+look,a,z,height);
        delta={a-x,z-y};
        if (distance(delta.x,delta.y)>=F(5)) break;
        if (i<9) look+=one;
    }
    const auto* profile=race.event_driver;
    if(profile && race.road && (profile->edge || profile->kerbs!=100) && k!=3 && k!=4) {
        const F dist=distance(delta.x,delta.y);
        if(dist>one) {
            const F nx=-delta.y/dist,ny=delta.x/dist;
            const float offset=gt3r::rules::line_offset(*profile,p(8).host()*.5f,[&](float side) {
                using gt3r::rules::Surface;
                gt4r::sim::GroundHit hit;
                if(!race.road->under({(a+nx*F(side)).host(),height.host(),-(z+ny*F(side)).host()},hit))
                    return Surface::Outside;
                const auto m=hit.material;
                if((hit.flags&1) || (m>=2 && m<=4) || m==6 || m==12)return Surface::Outside;
                return m==1 || m==10 || m==11?Surface::Kerb:Surface::Road;
            });
            if(offset)delta.x+=nx*F(offset),delta.y+=ny*F(offset);
        }
    }
    return delta;
}
Driver::XY Driver::aim() {
    F x=s(0),y=s(4);
    if (b.tuning.word(0x3278)) {
        x=x-p(0x3c)*s(0x24);
        y=y-p(0x3c)*s(0x28);
    }
    out.look=lookahead();
    XY goal=target(line,out.look,x,y);
    auto mix=[&](XY dest,XY old) {
        return XY{dest.x+(old.x-dest.x)*blend,dest.y+(old.y-dest.y)*blend};
    };
    if (blend>zero) {
        F old_look=out.look;
        const XY old=target(h.byte(0x21),old_look,x,y);
        if (t.byte(4)==1) {
            const F step=t(0x74)*dt,gap=distance(goal.x-old.x,goal.y-old.y);
            blend=gap<step?zero:std::max(zero,blend-step/gap);
        }
        goal=mix(goal,old);
    }
    const auto flags=t.byte(5);
    if (!state && flags) {
        F offset{};
        if (flags&1) {
            F look{};
            XY pos=target(line,look,x,y);
            if (blend!=zero) {
                F nil{};
                pos=mix(pos,target(h.byte(0x21),nil,x,y));
            }
            offset=t((line==3||line==4)?0x7c:0x78)*(ee::cos(s(0x590))*pos.x+ee::sin(s(0x590))*pos.y)+offset;
        }
        if ((flags&2) && line!=4) {
            F bias{};
            if (h(0x58)<F(2)) bias+=F(2)-h(0x58);
            if (h(0x5c)<F(2)) bias=bias-(F(2)-h(0x5c));
            offset+=bias;
        }
        // Layout +1C and +1D are both 2. Neither wheel occupies
        // a car's left/right soft-surface channel (flags & 4).
        if (t.byte(8)) {
            const F a=ee::abs(s(0x5ac)),hi=t(0x8c),lo=t(0x88);
            const F cap=a>=hi?zero:a>lo?(hi-a)/(hi-lo):t(0x84);
            offset=limit(offset,-cap,cap);
        }
        const F z=approach(h(0x54),offset,t(0x80)*dt);
        put(0x54,z);
        goal.x+=z*s(0x18);
        goal.y+=z*s(0x1c);
    }
    set(0x638,x+goal.x);
    set(0x63c,y+goal.y);
    return goal;
}
F Driver::heading() const {
    F u=s(0x4c4),x=s(0),y=s(4),height=s(8);
    race.course.place(line,next,u,x,y,height);
    F a=x,z=y;
    for (int i=0;i<10;++i) {
        u+=half;
        race.course.place(line,next,u,a,z,height);
        if (distance(a-x,z-y)>=F::raw(0x3e4ccccc)) break;
    }
    return ai::atan2(x-a,z-y);
}


// 430EB8. Kind 6 enters here before throttle selection in TT.
void Driver::stop(F command) {
    reset();
    steer=approach(steer,command,d(0x60)*dt);
    auto norm=[&](u32 x,u32 y,u32 z){return ee::sqrt((s(x)*s(x)+s(y)*s(y))+s(z)*s(z));};
    if (norm(0x564,0x568,0x56c)<F::raw(0x3d8e38e3) &&
        norm(0x59c,0x5a4,0x5a0)<F::raw(0x3d56774e)) {
        out.state[0x487]=8;
        return;
    }
    if (kind!=6) {brake=half;return;}
    const int count=h.byte(0x52);
    const F maximum=F::raw(0x3f4ccccc);
    if (!count) {brake=maximum;return;}
    gas=hold_speed(b,v-k1);
    if (count<30) {
        const F k=int_to_f(count)*F::raw(0x3d088888);
        gas=gas*k;
        brake=(one-k)*maximum;
    }
    out.driver[0x52]=u8(count-1);
}

void Driver::pedals(int drive,bool slow,F error,F scale) {
    if (drive!=1) {
        out.driver[0x3e]=drive==-1;
        gas=drive==-1?one:zero;
        brake=slow?one:zero;
        ticks=0;
    } else {
        if (slow) brake=F::raw(0x3db851eb);
        out.driver[0x20]=0;
        F aim=corner_target(current),cap=corner_target(future);
        int phase=mode;
        if (line==4) {
            aim=cap=k25;
            phase=3;
            out.driver[0x20]=1;
        } else if (line==3) {
            const auto& stop=race.course.line(4);
            F at=s(0x4c4);
            if (at<lap*half) at+=lap;
            if (stop.size()>=4 && at>=F(stop[1].dist) && at>=F(stop[2].dist) && at<F(stop[stop.size()-3].dist)) {
                const F max_speed=d(0x64)+k2;
                if (aim>=max_speed) {
                    aim=max_speed;
                    phase=1;
                    out.driver[0x20]=1;
                }
                cap=std::min(max_speed,cap);
            }
        } else if (s8(h.byte(0x51))!=-1 && h.half(0x18)<120) {
            out.following=true;
            F limit=status==0||status>=6?race.leader_speed-k5:status<3?race.leader_speed-k20:(race.leader_speed-k10)-k5;
            cap=std::min(cap,std::max(limit,k30));
            phase=4;
        }
        auto control_speed=[&](F target,F gain) {
            const F delta=limit(v-(target-k2),-k10,k10);
            gas=limit(F(.75f)+gain*delta,zero,one);
            if (mode!=3 && mode!=4 && (kind<2 || kind>4)) target+=k20;
            if (gas==zero && target<v) brake=one;
            if (gas!=one && gas!=zero) sh(0x3c,12);
        };
        if (state==2) {
            control_speed(line==3 || line==4?aim:k50,-half);
            ticks=0;
        } else if (!phase) {
            gas=one;
            ticks=0;
            const auto& before=points.at(next?next-1:points.size()-1);
            if (!before.kind && before.brake_adjust>0) out.driver[0x42]=u8(before.brake_adjust);
        } else if (phase==3 || phase==4) {
            control_speed(cap,phase==3?F(-2):-one);
            ticks=phase==3?0:ticks+1;
        } else if (phase==1 || phase==2) {
            if (!(s.byte(0x4d1)&16)) {
                if (ticks>=gt3r::s32(d.word(0x68))) {
                    aim+=d(0x5c);
                    if (d.byte(0x78) && error<d(0x7c)) aim+=(d(0x80)*(d(0x7c)-error))/d(0x7c);
                }
                aim+=t(0x16c)+out.ratio*t(0x170);
            }
            control_speed(aim,-half);
            if (!status) {
                const F peak=(p(tire_base(b,0))+p(tire_base(b,1)))/F(2);
                const F share=ee::abs(s(0x580)/peak);
                if (share>F::raw(0x3f666666)) status=5;
                else if (share>half) status=phase==1?4:3;
            }
            ++ticks;
        }
        ticks=std::min(ticks,6000);
        gas=gas*scale;
        // 436470 returns immediately for motorcycle layout.
    }
    if (b.tuning.byte(0x3977) && s(0x490)>zero && s.byte(0x540)>=2) {
        gas=gas*std::max(zero,one-d(0x10)*s(0x490));
        brake=std::min(one,brake+s(0x490)*d(0x14));
    }
    if (kind==5) {
        const int k=race.limit_kmh<=80?race.limit_kmh:0;
        F wanted=k?int_to_f(k)*k1:F::raw(0x41b1c71b),share=one;
        if (const int n=h.byte(0x52)) {
            if (!k) {
                wanted=v-k1;
                if (n<30) share=int_to_f(n)*F::raw(0x3d088888);
            }
            out.driver[0x52]=u8(n-1);
        }
        gas=std::min(gas,hold_speed(b,wanted)*share);
    }
}

void Driver::act(XY goal,F scale) {
    const F heading0=s(0x590);
    const F eps=angle(ai::atan2(-goal.x,goal.y),heading0);
    const F error=ee::abs(eps);
    F theta=d60;
    int drive=0;
    bool slow=false;
    if (state==1) {
        if (v>=zero) theta=d10;
        else if (v> -k30) theta=d10-(v*d50)/k30;
        drive=-1;
    } else if (error<theta || state==2) {
        if (v> -k2) {
            drive=1;
            slow=v<zero && !s.byte(0x542);
        } else slow=true;
    } else if (v>k2) slow=true;
    else drive=-1;

    if (const auto n=h.byte(0x6b)) out.driver[0x6b]=n-1;
    else {
        const bool stayed=ee::abs(v)<k1;
        if (state==1) {
            if (error<theta) state=v>k3?0:2;
            else if (race.hit_rear) state=2;
        } else if (state==2) {
            if (error<d40 && v>k30) state=0;
            else if (race.hit_front && (ee::abs(angle(heading(),heading0))>d60 || stayed || error>d60)) state=1;
        } else if (error>=theta) state=2;
        else if (race.hit_front && stayed) state=1;
        else if (race.hit_rear && error>d45) state=2;
        if (p.byte(0x32)==4 && state==1) state=2;
        if (state!=h.byte(0x1b)) out.driver[0x6b]=180;
    }

    F target{};
    if (ee::abs(v)>k2) {
        if (drive!=1) {
            target=eps< -d20?-d30:eps>d20?d30:eps*F::raw(0x3fbffffe);
            if (v<zero) target=-target;
        } else if (state && error>d80) {
            const F peak=p(tire_base(b,0)+0xb8);
            target=limit((eps>zero?peak:-peak)+s(0x90),-d45,d45);
        } else {
            const F vx=s(0x564),vy=s(0x568),speed=distance(vx,vy);
            const F angle0=speed<k5?heading0:ai::atan2(-vx,vy);
            const F side=ee::cos(angle0)*goal.x-(-ee::sin(angle0))*goal.y;
            out.yaw=((speed*F(-2))*side)/(goal.x*goal.x+goal.y*goal.y);
            if (v<zero) out.yaw=-out.yaw;
            auto z=aim_bank(b,out.yaw);
            out.banked=true;
            out.ratio=z.ratio;
            set(0x6a4,z.request);
            const auto r=handlebar(b,z.stick,true);
            set(0x488,r.command);
            set(0x4a0,r.rate);
            set(0x4b8,r.low);
            set(0x4bc,r.high);
            target=r.command;
        }
    }
    target=limit(target,-p(0x58),p(0x58));
    if (kind==6) return stop(target);
    if ((cpu() || kind) && (t.byte(2)<2 || state)) steer=approach(steer,target,d(0x60)*dt);
    pedals(drive,slow,error,scale);
}

void Driver::run() {
    const bool held=cpu() && s.byte(0x4dc);
    reset();
    if (held) gas=h(0x34);
    if (b.flag(4)) return;
    if (kind==7) return stop(zero);
    if (line>=8 || points.empty()) throw gt3r::FormatError("Missing motorcycle AI line");
    const F scale=plan();
    XY goal=aim();
    if ((!control && (!kind || s.half(0x4da))) || held) {out.shadow=true;return;}
    act(goal,scale);
}
} // namespace
gt3r::Bytes enter_line(const RaceDriver& race) {
    Driver d(race);
    const auto& points=d.points;
    const int n=int(points.size());
    if(!n || n>kMaxPoints)throw gt3r::FormatError("Invalid racing line length");
    d.next=0;
    while(d.next<n && F(points[d.next].dist)<=d.s(0x4c4))++d.next;
    int prev=(d.next+n-1)%n,next=d.next%n;
    if(points[prev].speed_adjust==-128)prev=(prev+n-1)%n;
    if(points[next].speed_adjust==-128)next=(next+1)%n;
    d.mode=points[prev].kind;
    d.future=d.mode?d.speed(points[prev]):d.p(0x101c);
    d.shift(points[next]);
    d.keep_next();
    d.out.driver[0x1e]=u8(d.mode);
    d.sh(0x68,d.seed);
    d.put(0x24,d.current);
    d.put(0x28,d.future);
    return std::move(d.out.driver);
}
// 431078 -> 431190 / 430DE8. Reset the controls and ease the
// steering to centre without consuming another point on the line.
Decision idle_driver(const RaceDriver& race) {
    Driver driver(race);
    driver.reset();
    driver.steer=approach(driver.steer,zero,driver.d(0x60)*driver.dt);
    driver.publish();
    return std::move(driver.out);
}
Decision decide(const RaceDriver& race) {
    Driver driver(race);
    driver.run();
    driver.publish();
    return std::move(driver.out);
}
} // namespace tt::motion
