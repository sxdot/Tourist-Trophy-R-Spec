#include "tt/bike_controls.h"
#include "tt/bike_driver.h"

#include "tt/bike_tire.h"
#include "gt4r/sim/rules_steer.h"
#include "gt4r/sim/rules_aids.h"
#include "base/ee_math.h"

namespace tt::motion {
namespace rules=gt4r::sim::rules;
namespace ex=gt3r::sim::exact;
namespace ee=gt3r::ee;
namespace {
constexpr F zero{},one=F::raw(0x3f800000);
rules::WheelLayout wheels() {
    rules::WheelLayout l{};
    l.kind=1;
    l.count=l.groups=2;
    l.geometry=l.axle={0,1};
    l.group_axle=l.group_first={0,1};
    l.axle_wheels=l.group_wheels={1,1};
    l.side={2,2};
    l.fore_aft={8,0xf8};
    l.partner={127,127};
    return l;
}
} // namespace

// 2EFBD0. The TT projection runs before the offsets and compliance.
// Use the GT4 response filters with the TT alignment and parameter data.
std::array<WheelSteer,2> wheel_steer(const Input& b) {
    const auto s=b.state,p=b.params,g=b.tuning,d=b.direct;
    ex::Car car{};
    rules::TireExtra t{};
    rules::SteerExtra x{};
    rules::SteerTables settings{};
    settings.mode=d.word(0x98);
    settings.scale=d.word(0x9c);
    settings.compliance_on=g.byte(0x3680);
    settings.compliance_max=g(0x3694);
    settings.compliance_spring=g(0x3698);
    settings.compliance_damping=g(0x369c);
    auto table=[&](ex::Table<2>& dest,u32 at) {
        if (g.half(at)!=2) throw gt3r::FormatError("Invalid TT compliance table");
        dest.n=2;
        for (u32 i=0;i<2;++i) {
            dest.x[i]=g(g.word(at+4)-0x580000+4*i);
            dest.y[i]=g(g.word(at+8)-0x580000+4*i);
        }
    };
    if (settings.compliance_on) {
        table(settings.age_curve,0x36b4);
        table(settings.dead_band,0x36d0);
        table(settings.compliance_gain,0x36e4);
    }
    car.dt=s(0x468);
    car.x408[0]=s.word(0x604);
    const auto l=wheels();
    std::array<WheelSteer,2> result;
    for (u32 i=0;i<2;++i) {
        const auto w=wheel(b,i);
        auto& r=car.w[i];
        r.steer=i?zero:s(0x488)*projection(b);
        r.slip_dir=w(0x30);
        r.slip_fade=w(0x60);
        r.surface=w.byte(0x89);
        r.hub_vx=w(0x28);
        r.force_a=w(0x68);
        r.peak_force=w(0x4c);
        if (r.surface>=24) throw gt3r::FormatError("Invalid TT steering surface");
        car.prev.steer[i]=s(0x848+4*i);
        settings.fixed_aim[r.surface]=g.byte(0x2df8+r.surface);
        settings.limit[i]=d(0xa0+4*i);
        settings.spring[i]=d(0xa8+4*i);
        settings.damping[i]=d(0xb0+4*i);
        x.offset_rate[i]=w(0x18);
        t.steer_offset[i]=w(0x1c);
        x.axle_load[i]=p(0x108c+4*i);
        x.compliance_base[i]=p(0x109c+4*i);
        x.compliance_per_n[i]=p(0x10a4+4*i);
        x.compliance[i]=w(0xcc);
        x.compliance_rate[i]=w(0xd0);
        if (settings.mode) rules::steer_offset(car,x,t,l,settings,i);
        if (settings.compliance_on) rules::compliance_steer(car,x,l,settings,i);
        result[i]={r.steer,t.steer_offset[i],x.offset_rate[i],x.compliance[i],x.compliance_rate[i]};
    }
    return result;
}

// 2EEA58. The stock row follows the GT4 Online indicators. A
// separate, normally disabled selector reads F+694 instead.
Handling indicators(const Input& b) {
    const auto s=b.state,g=b.tuning;
    ex::Car c{};
    rules::AidExtra x{};
    rules::AidTables settings{};
    rules::TireExtra t{};
    c.speed=s(0x55c);
    c.lat_speed=s(0x560);
    c.steer_cmd=s(0x488);
    c.yaw_rate=s(0x59c);
    c.yaw_accel=s(0x5a8);
    c.a_y=s(0x574);
    c.p.wheelbase=b.params(0x18);
    c.driver_kind=s.byte(0x487);
    c.control=s.byte(0x486);
    c.dt=s(0x468);
    x.scale_on=b.hit.byte(0x55-0x14);
    x.understeer=s(0x490);
    x.understeer_v=s(0x494);
    x.oversteer=s(0x498);
    x.oversteer_v=s(0x49c);
    settings.under_scale=g(0x2e14);
    settings.over_scale=g(0x2e18);
    settings.under_scale_on=g.byte(0x399c);
    settings.over_scale_on=g.byte(0x399d);
    settings.under_follow=g.byte(0x399e);
    settings.over_follow=g.byte(0x399f);
    for (unsigned i=0;i<2;++i) {
        settings.over_angle[i]=g.byte(0x3945+i);
        settings.over_gain[i]=g.byte(0x3947+i);
        c.t[i].slip_angle=wheel(b,i)(0x34);
        c.w[i].surface=wheel(b,i).byte(0x89);
        t.tire[i].grip=b.params(tire_base(b,i));
        t.tire_index[i][c.w[i].surface]=u8(i);
    }
    if (c.speed>zero && !b.alternate() && g.byte(0x39c0)) {
        F under{},over{};
        if (s(0x694)>one) over=ee::min(one,s(0x694)-one);
        // This subtraction is routed through software double precision.
        else under=F::raw(ee::from_double(1.0-s(0x694).value(),ee::Round::Chop));
        auto advance=[&](F v,F& rate,F target,bool enable) {
            if (!enable) return target;
            rate+=((target-v)*F(500)-rate*F(20))*c.dt;
            return v+rate*c.dt;
        };
        x.understeer=advance(x.understeer,x.understeer_v,under,settings.under_follow);
        x.oversteer=advance(x.oversteer,x.oversteer_v,over,settings.over_follow);
    } else rules::indicators(c,x,t,wheels(),settings);
    return {x.understeer,x.understeer_v,x.oversteer,x.oversteer_v};
}

namespace {
constexpr F kmh=F::raw(0x3e8e38e3),half_kmh=F::raw(0x3e0e38e3);
constexpr F five=F::raw(0x3fb1c71b),ten=F::raw(0x4031c71b);
F unit(F v) {return v>one?one:v<zero?zero:v;}
struct Pace {F throttle,brake;};

// 2EEFB8. The gear-zero case has no ordinary forward speed ratio.
// It has its own mass-based reverse speed controller.
Pace maintain(const Input& b,F target) {
    const auto s=b.state,p=b.params;
    const F total=s(0x508)+s(0x50c);
    if (total<=zero) return {one,zero};
    const auto gear=s.byte(0x540);
    const F past=(gear?s(0x55c):-s(0x55c))-(target+half_kmh);
    const F k=p(0x2a8+4*gear);
    const F limit=gear?(s(0x5d8)+s(0x50c)*k)/(total*k)-past/five:
        s(0x5d8)/(-p(0x48)*F::raw(0x401ccccc))-past/ten;
    return {unit(limit),unit((past-five)/ten)};
}
} // namespace

F hold_speed(const Input& b,F speed) {return maintain(b,speed).throttle;}

// 2EF3F8 and 2EF5E0. Start pace belongs to the slot in the
// conductor. It can end even when a fallen bike bypasses all caps.
Cap speed_cap(const Input& b,const Limits& limits) {
    const auto s=b.state;
    const int source=s.byte(0x486),kind=s.byte(0x487);
    Cap out{s(0x4b4),s(0x4ac),s(0x6ac),{wheel(b,0)(0x64),wheel(b,1)(0x64)},
            gt3r::u16(s.half(0x62a)),limits.pace,limits.speed};
    if (out.pace) {
        if (s.half(0x4cc)>0 || kind!=1) out.pace=out.speed=0;
        else if (limits.length-s(0x4c4)<=ee::int_to_f(out.speed*3)*kmh) {
            out.pace=2;
            out.speed=0;
        }
    }
    if (b.flag(4)) return out;
    int cap=source==2?limits.alternate:limits.regular;
    auto lower=[&](int value){if (!cap || value<cap) cap=value;};
    if (b.alternate() && b.hit.byte(0x56-0x14)) lower(10*gt3r::s8(b.hit.byte(0x56-0x14)));
    if (out.countdown) {
        --out.countdown;
        lower(limits.penalty_kmh);
    }
    if (s(0x4ec)>zero && s(0x4f0)<=zero) lower(limits.fuel);
    if (s.byte(0x5df)) cap=10;
    if (out.pace) cap=out.speed;
    const bool forward=s.byte(0x540);
    if (!forward) cap=4;
    out.limit=cap;
    if (cap) {
        const auto z=maintain(b,ee::int_to_f(cap)*kmh);
        if (forward!=bool(s.byte(0x482)) && z.throttle<out.throttle) out.throttle=z.throttle;
        for (auto& v:out.pressure) if (v<z.brake) v=z.brake;
        if (out.main<z.brake) out.main=z.brake;
        if (!b.alternate() && out.rear<z.brake) out.rear=z.brake;
    }
    if ((s.byte(0x505)&2) && (source==0 || source==3) && !kind) {
        const F k=unit((s(0x5ac)*s(0x5ac))*F(1.5f)-F::raw(0x3e199999));
        const F f=maintain(b,s(0x55c)).throttle*k;
        if (s(0x4a8)<f) out.throttle=f;
    }
    return out;
}

namespace {
// 2FD528 / 2FD5E0. Invert one side of tire curve D. It has
// the same X samples as the longitudinal curve.
F inverse_slip(const Input& b,unsigned i,bool driving) {
    const u32 a=tire_base(b,i)+0x170;
    const auto p=b.params;
    const int n=p.half(a);
    std::array<F,16> x,y;
    if (n<=0 || n>int(x.size())) throw gt3r::FormatError("Invalid TT slip table");
    const u32 xs=p.word(a+4)-b.params_base,ys=p.word(a+8)-b.params_base;
    for (int j=0;j<n;++j) {
        x[j]=p(xs+4*j);
        y[j]=p(ys+4*j);
    }
    const F value=wheel(b,i)(0x5c);
    return driving?rules::rising_slip(n,x.data(),y.data(),value):rules::falling_slip(n,x.data(),y.data(),value);
}
} // namespace

// 3046A0 dispatches layout 1 to 304BC0. This has its own control
// law on both sides of neutral throttle, including engine braking.
Traction traction(const Input& b,Record aid) {
    const auto s=b.state,p=b.params,g=b.tuning,w=wheel(b,1);
    Traction out{s(0x4b4),aid(0x20)==zero?0:1,s.byte(0x6ca)};
    if (!out.status) return out;
    if (g.word(0x33ac) && s.byte(0x6b8) && !b.alternate()) {
        const F bank=ee::abs(s(0x58c)-s(0x598));
        if (!out.latch && bank>p(0x113c)-g(0x33d8) && s(0x4a8)==zero) out.latch=1;
        else if (out.latch==1 && bank<g(0x33dc)) out.latch=0;
    }
    if ((out.latch && s(0x4a8)==one) || s(0x508)<=zero || w(0x48)<=zero) return out;
    const F total=s(0x508)+s(0x50c),neutral=s(0x50c)/total;
    const u32 row=tire_base(b,1);
    const F slip=w(0x38),scale=w(0x3c);
    if (slip<zero && neutral<out.throttle) {
        F target=p(row+0x164);
        if (g.byte(0x397f)==1) target=ee::max(target,inverse_slip(b,1,true));
        target*=aid(0x2c);
        if (s.byte(0x486)==1 && !s.byte(0x487)) target*=g(0x2d08+4*b.hit.byte(0x81-0x14));
        if (g.byte(0x39ac)) {
            const F speed=s(0x55c),lo=ee::int_to_f(g.byte(0x39ad))*ten;
            if (lo<speed) {
                const F hi=ee::int_to_f(g.byte(0x39ae))*ten;
                F k=ee::int_to_f(g.byte(0x39af))*F::raw(0x3c23d70a);
                if (speed<hi) k*=(speed-lo)/(hi-lo);
                target*=one+k;
            }
        }
        const auto gear=s.byte(0x540);
        F resistance=((w(0x4c)+s(0x5d8))*p(0x2d4))/p(0x280+4*gear);
        if (!gear) resistance=-resistance;
        const F k=unit((resistance+s(0x50c))/total+(slip-target)*(aid(0x20)*scale));
        if (k<one) out.status=2;
        out.throttle=neutral+(out.throttle-neutral)*k;
    } else if (slip>zero && out.throttle<neutral) {
        const F k=unit(zero+(slip-p(row+0x168))*(g(0x33e4)*scale));
        if (k>zero) out.status=2;
        out.throttle+=k*(neutral-out.throttle);
    }
    return out;
}

// 303EA0. In the rider-controlled rear brake mode, arming and
// activation are distinct. The low-speed action leaves the rider's
// rear pressure intact. At speed it changes the target slip instead.
Antilock brake_control(const Input& b,Record aid,Record settings,bool enabled) {
    const auto s=b.state,g=b.tuning,p=b.params;
    const F bank=ee::abs(s(0x58c)-s(0x598)),rear=s(0x6ac);
    int latch=s.byte(0x6c9),action=0;
    if (s.byte(0x6b8)) {
        const bool fast=s(0x55c)>=g(0x33c0);
        if (fast) {
            if (!latch) {
                if (bank>p(0x113c)-g(0x33c4) && rear==zero) latch=1;
            } else if (latch==1) {
                if (bank<g(0x33c8)) latch=0;
                else if (rear==one) action=1;
            }
        } else if (bank<=g(0x33d0)) latch=0;
        else if (!latch) {
            if (rear==zero) latch=1;
        } else if (latch==1 && rear==one) action=2;
    }
    const F lean=ee::min(bank,settings(0));
    std::array<F,4> cap{};
    for (unsigned i=0;i<2;++i) {
        const u32 r=tire_base(b,i);
        cap[i]=p(r+0x168);
        if (i==1 && action==1) cap[i]*=g(0x33cc);
        if (action?(i==1 && rear>zero):!g.byte(0x397d+i)) continue;
        if (p.byte(r+0x1d8)!=1) continue;
        const F limit=inverse_slip(b,i,false)*ee::cos(ee::min(F::raw(0x40490fda),lean*settings(4+4*i)));
        if (limit<cap[i]) {
            const F blend=settings(0xc+4*i);
            cap[i]=blend*limit+(one-blend)*cap[i];
        }
    }
    auto shares=rules::brake_shares();
    if (g.byte(0x39c6)) {
        const F turn=ee::abs(s(0x488));
        shares.axle_brake[0]*=one-(turn>=settings(0x1c)?one:turn/settings(0x1c))*settings(0x14);
    }
    ex::Car c{};
    c.yaw_rate=s(0x59c);
    c.brake_pedal=s(0x4ac);
    c.throttle_pedal=s(0x4a8);
    c.throttle=s(0x4b4);
    c.control=s.byte(0x486);
    c.driver_kind=s.byte(0x487);
    rules::AidExtra x{};
    x.understeer=s(0x490);
    x.oversteer=s(0x498);
    x.ascc_status=s.byte(0x614);
    auto& a=x.own;
    a.a_gain=aid(0);
    a.a_thr=aid(4);
    a.d_gain=aid(8);
    a.c_gain=aid(0x10);
    a.c_thr=aid(0x14);
    a.e_gain=aid(0x18);
    for (u32 i=0;i<2;++i) {
        c.w[i].brake=wheel(b,i)(0x64);
        x.slip_scale[i]=p(0x1078+4*i);
        a.a_wheels[i]=aid.byte(0xc+i);
        a.d_wheels[i]=aid.byte(0xe + i);
        a.c_wheels[i]=aid.byte(0x1c+i);
        a.e_wheels[i]=aid.byte(0x1e + i);
    }
    for (u32 i=0;i<4;++i) a.on[i]=aid.byte(0x30+i);
    rules::AidTables k{};
    k.c_status=g.byte(0x34c3);
    k.c_throttle=g.byte(0x34c4);
    k.e_quiet=g.byte(0x34c5);
    k.ascc_cut=g.byte(0x39a0);
    k.ascc_cut_gain=g(0x2e10);
    rules::ascc(c,x,a,shares,enabled,k);
    rules::apply_shares(c,wheels(),shares,cap);
    Antilock out{{},c.throttle,x.ascc_status,latch,action,{}};
    for (u32 i=0;i<4;++i) {
        const bool changed=shares.brake_add[i]!=zero || shares.cap_mul[i]!=one || shares.brake_mul[i]!=one;
        out.mark[i]=p.byte(0x32)==2?int(changed):s.byte(wheel_offset(i)+0x88);
    }
    for (u32 i=0;i<2;++i) {
        const auto w=wheel(b,i);
        auto& v=out.pressure[i];
        v=c.w[i].brake;
        if (v==zero || (i==1 && action==2 && rear==one)) continue;
        const F peak=w(0x4c)*p(0x1080+4*i);
        const F f=unit(peak*(one-(w(0x38)-cap[i])*(p(0x1070+4*i)*w(0x3c))));
        v=f*v;
        if (v==zero) v=F::raw(0x3a83126e);
    }
    return out;
}

namespace {
F slew(F value,F target,F up,F down) {
    if (value<target) return ee::min(value+up,target);
    if (value>target) return ee::max(value-down,target);
    return value;
}
constexpr F axis_scale=F::raw(0x39800000);
} // namespace

// 2EB7D8 and 2EC048. The first two pedals share the Online
// response. TT gives the fourth axis to the rear wheel and makes
// the clutch depend on its selected request. Cover both stock boxes.
Pedals pedals(const Input& b,Record frame) {
    const auto s=b.state,p=b.params,g=b.tuning;
    const int drive=p.byte(0x252);
    if (drive!=0 && drive!=7) throw gt3r::FormatError("Unknown TT stock transmission");
    const int flags=frame.byte(0),kind=s.byte(0x487);
    const int style=s.byte(0x486)==1 || kind?0:s.byte(0x462);
    const bool hold=s.half(0x4da)!=0,start=s.byte(0x4dc)!=0,limit=g.byte(0x49b1)!=0;
    const auto axis=[&](u32 a,int mask){
        return gt3r::u16(unsigned(frame.half(a))<<((flags&mask)?0:12));
    };
    auto throttle=axis(8,2),back=axis(0xc,8);
    bool analog=flags&2;
    if (hold || start || s(0x55c)>F::raw(0x40b1c71b)) back=0;
    if (p.byte(0x32)==4) {
        back=0;
        if (frame.half(0xa)>0) throttle=0;
    }
    if (style<=2) {
        if (back<throttle) back=0;
        else { throttle=back; analog=flags&8; }
    } else if (style==5) back=0;
    Pedals out{{},{},{},{},back!=0,hold?0:gt3r::s8(frame.byte(2)),s.byte(0x484),{}};
    auto target=[&](int v) {
        const F t=ee::int_to_f(v)*axis_scale;
        return v?t+g(0x2dd0)*(one-t):zero;
    };
    if (!analog && throttle) {
        out.throttle=ee::min(one,s(0x4a8)+g(0x2dd8));
        out.mode=back?3:2;
    } else if (throttle) {
        out.throttle=target(throttle);
        if (limit) out.throttle=slew(s(0x4a8),out.throttle,g(0x2dd8),g(0x2ddc));
        out.mode=back?1:0;
    } else if (!analog || out.mode>=2) {
        out.throttle=s(0x4a8)-g(0x2ddc);
        if (analog?out.throttle<=zero:out.throttle<zero) {
            out.throttle=zero;
            if (out.mode==2 || out.mode==3) out.mode-=2;
        }
        if (out.mode==1 || out.mode==3) out.reverse=1;
    }
    out.brake=(flags&4)?target(gt3r::u16(frame.half(0xa))):frame.half(0xa)?one:zero;
    if (!(flags&4) || limit) out.brake=slew(s(0x4ac),out.brake,g(0x2de0),g(0x2de4));
    if (drive==7 || s(0x55c)>-half_kmh)
        out.rear=(flags&16)?ee::int_to_f(frame.half(0xe))*axis_scale:frame.half(0xe)?one:zero;
    const bool separate=s.byte(0x6b8);
    if (!(flags&16) || limit) {
        const u32 a=separate?0x2df0:0x2de0;
        out.rear=slew(s(0x6ac),out.rear,g(a),g(a+4));
    }
    const bool running=s.byte(0x542);
    const bool idle=s.half(0x51a)>=gt3r::u16(p.half(0x20e));
    if (drive==7) out.clutch=!running || idle?one:zero; // 306C50
    else if (!start && !hold && kind!=8) { // 2E9FB0
        if (style==3) {
            out.clutch=one-out.brake;
            out.brake=zero;
            if (out.clutch!=zero) out.reverse=out.shift=0;
        } else if (!(style==6 && (frame.byte(2) || frame.half(0xc))) &&
                   !(p.byte(0x243)==1 && s(0x4b0)>F::raw(0x3f4ccccc))) {
            const F brake=separate || out.rear>zero?out.rear:out.brake;
            out.clutch=(running?idle:brake<F(.25f))?one:zero;
        }
    }
    out.selected=separate || out.rear>zero?out.rear:out.brake;
    return out;
}

// 2EB678. If neither wheel is touching, keep the existing bit.
int auto_tuck(const Input& b,bool full,bool released) {
    const auto s=b.state,g=b.tuning,w=wheel(b,1);
    const int flags=s.byte(0x69d);
    if (!w.byte(0xe4) && !wheel(b,0).byte(0xe4)) return flags;
    const F grip=b.params(tire_base(b,1)+8+4*w.byte(0x89));
    const F k=ee::abs(s(0x580)/(grip*F::raw(0x411ccccc)*w(0x50)));
    if (flags&2) {
        if (released || s(0x55c)<F::raw(0x4131c71b) || k>g(0x32a0) || s.byte(0x648)) return flags&~2;
    } else if (full && s(0x55c)>F::raw(0x415e38e2) && k<g(0x329c) && !s.byte(0x648)) return flags|2;
    return flags;
}

// 2EC320. Called on the final controller frame, after crash clearing
// and event dispatch. Computer drivers preserve their existing tuck.
int rider_flags(const Input& b,Record frame,bool inhibit) {
    const int buttons=frame.byte(7);
    int bits=b.state.byte(0x69d);
    if (b.alternate()) return bits&0xa7;
    if (buttons&1) bits|=2;
    else if (b.state.byte(0x69c)) bits=auto_tuck(b,frame.half(8)==4096,frame.half(8)<=0);
    else bits&=~2;
    if (!inhibit && !b.state.byte(0x6b9)) bits=(bits&~0x18)|((buttons&6)<<2);
    return (bits&~0x40)|((buttons&8)<<3);
}

// 2EA2D8. 2EC4BC sets the full throttle byte before this routine.
Gauges gauges(Record frame) {
    const int mask=frame.byte(0),x=frame.half(4),t=frame.half(8);
    return {mask&1?x*100/4096:x>0?100:x<0?-100:0,(mask&2)?t==4096:t!=0};
}

} // namespace tt::motion
