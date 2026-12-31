#include "tt/bike_view.h"
#include "tt/bike_joints.h"
#include "tt/bike_sample.h"

#include "base/ee_math.h"
#include "gt4r/input/race_input.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace tt::view {
namespace {
namespace ee = gt3r::ee;
using gt3r::u32;
const auto one=F(1.f),degrees=F::raw(0x42652ee0);
F limit(F value,F size=one) {return ee::max(-size,ee::min(size,value));}

// 4A6008, positive input needed only for the helmet roll attenuation.
F logarithm(F x) {
    if(x<=F{}) return F::raw(0xffffffff);
    const F a=F::raw((x.bits&0x7fffff)|0x3f800000);
    const F a2=a*a,a3=a*a2,a4=a2*a2,a5=a2*a3;
    const F n=((((F(-137.f)-a*F(1625.f))-a2*F(2000.f))+a3*F(2000.f))+a4*F(1625.f))+a5*F(137.f);
    const F d=((((a*F(750.f)+F(30.f))+a2*F(3000.f))+a3*F(3000.f))+a4*F(750.f))+a5*F(30.f);
    return ee::int_to_f(int(x.bits>>23)-127)*F::raw(0x3f317217)+n/d;
}
F attenuation(F roll) {
    const auto x=ee::abs(roll/F(45.f));
    return one-ee::exp_later(logarithm(x)*F::raw(0x3f999999),true)*F(.5f);
}

struct Pose {
    Vec3 position;
    F yaw,pitch,roll,lag_yaw,lag_pitch;
    explicit Pose(Record b) {
        const F t=F{}+b(0x574);
        const auto mix=[&](u32 now,u32 prev){return b(prev)*t+b(now)*(one-t);};
        position={mix(0x8f4,0x910),mix(0x8f8,0x914),mix(0x8fc,0x918)};
        yaw=mix(0x694,0x930);
        pitch=mix(0x68c,0x928);
        roll=mix(0x690,0x92c);
        lag_yaw=mix(0x71c,0xa04);
        lag_pitch=mix(0x720,0xa08);
    }
};
void oriented(Vu0Matrix& m,Vec3 angles) {
    m.rotate_z(angles.z);
    m.rotate_x(angles.y);
    m.rotate_y(angles.x);
}
void offset(Vu0Matrix& m,Vec3 v) { m.translate(v.x,v.y,v.z); }
Vec3 negative(Vec3 p) {return {-p.x,-p.y,-p.z};}
Vec3 inverse_origin(const Vu0Matrix& m) {
    const Vec3 p=negative(m.c[3]);
    auto lane=[&](const Vec3& v){
        return ee::madd(ee::madd(v.x*p.x,v.y,p.y),v.z,p.z);
    };
    return {lane(m.c[0]),lane(m.c[1]),lane(m.c[2])};
}

// 3A82E8 and 3A97E0. First find the eye with the follower's angles,
// then lift it if the road query would put the camera in the road.
Vec3 chase_eye(Vec3 pos,Vec3 angles,Vec3 mount,const gt4r::sim::RoadGround& road,bool& lifted) {
    auto m=Vu0Matrix::identity();
    m.translate(F{},F{},F{});
    m.rotate_y(F{});
    offset(m,mount);
    oriented(m,angles);
    offset(m,negative(pos));
    Vec3 eye=inverse_origin(m);
    auto probe=Vu0Matrix::identity();
    probe.translate(-eye.x,-(eye.y+F(3.f)),-eye.z);
    auto p=inverse_origin(probe);
    const F origin[]{p.x,p.y+one,p.z};
    gt4r::sim::GroundHit hit;
    if(road.query(origin,hit)) {
        const auto v=hit.normal;
        F y{};
        if(v.y!=0.f) y=-(p.x*F(v.x)+p.z*F(v.z)+F(hit.plane_d))/F(v.y);
        y=y+F::raw(0x3e4ccccc);
        if(eye.y<y) eye.y=y,lifted=true;
    }
    return eye;
}
// 324DC8 -> 3A91E8. The mounted camera rejects the eye inside six
// planes of the bike, including padding. The comparison is in world
// space, so form each plane from a transformed corner and normal.
bool contains_eye(motion::BikeSample sample,Record p,Vec3 eye,F offset) {
    const F pad=F::raw(0x3d23d70a),end=F::raw(0x3d4ccccc);
    const Vec3 pos{sample.position(0,offset),sample.position(4,offset),sample.position(8,offset)};
    const Vec3 d{pos.x-eye.x,pos.y-eye.y,pos.z-eye.z};
    if(F(5.f)<ee::sqrt((d.x*d.x+d.y*d.y)+d.z*d.z)-end)return false;
    auto m=Vu0Matrix::identity();
    m.translate(pos.x,pos.y,pos.z);
    m.rotate_y(sample.interpolate(0x590,0x82c,offset)*degrees);
    m.rotate_x(sample.interpolate(0x588,0x824,offset)*degrees);
    m.rotate_z(-(sample.interpolate(0x58c,0x828,offset)*degrees));
    const F x=p(8)*F(.5f)+pad,y=p(12)+pad,front=-(p(0)+p(0x50)+end),rear=p(4)-p(0x50)+end;
    const auto outside=[&](Vec3 n,Vec3 point) {
        const auto dot=[&](Vec3 v){return (n.x*v.x+n.y*v.y)+n.z*v.z;};
        return F{}<dot(eye)-dot(point);
    };
    return !outside(negative(m.c[2]),m.point(x,y,front)) &&
           !outside(negative(m.c[0]),m.point(-x,y,front)) &&
           !outside(m.c[2],m.point(-x,y,rear)) &&
           !outside(m.c[0],m.point(x,y,rear)) &&
           !outside(m.c[1],m.point({},y,{})) &&
           !outside(negative(m.c[1]),m.point({},{},{}));
}
} // namespace

// 2D34B8, 2D3D6C -> 388E48. A recovering rider uses half coverage
// without either the eye test or the coincident ghost exclusion.
bool ghost_visible(int mode,const motion::Input& bike,Record player,const Vec3* eye,F offset) {
    if(mode!=2)return mode==3;
    const motion::BikeSample ghost{bike.state},live{player};
    if(eye && contains_eye(ghost,bike.params,*eye,offset))return false;
    for(u32 axis:{0u,4u,8u})
        if(ghost.position(axis,offset)!=live.position(axis,{}))return true;
    return false;
}

Mount Mount::read(Record r,unsigned index) {
    if(index>=r.data.size()/32) throw gt3r::FormatError("Missing TT camera mount");
    const u32 i=index*32;
    return {{r(i),r(i+4),r(i+8)},r(i+12),r(i+16),r(i+20),r(i+24),r.word(i+28)};
}

void Tuck::update(bool down) {
    const F value=down?one:F{};
    target=value*F(20.f);
    if(position<target) {
        rate=limit(rate+((target-position)*F(40.f)+rate*F(-10.f))/F(60.f),F(900.f));
        position=position+rate/F(60.f);
    } else position=ee::max(position*F::raw(0x3f4ccccc),target);
    blend=blend+(value-blend)*F::raw(0x3dcccccc);
}

// 323068 in TT, 23EAC8 in Online. The common position sample is the
// difference of two camera subject positions (3A7AD8) in metres per tick.
// state starts at F, so the wheel table at B+164 is at F+60 here.
void Filters::advance(Record s,Record v,Vec3 movement,int mount,bool back,
                      bool left,bool right,gt4r::ProgramRandom& random) {
    const F zero{},hz(60.f);
    const F low=F::raw(0x40f6e9df),width=F::raw(0x43f6e9df);
    const auto draw=[&]{return F::raw(random.next01_bits());};
    const F x=movement.x*hz,y=movement.y*hz,z=movement.z*hz;
    const F squared=x*x+y*y+z*z;
    const F strength=ee::min(width,ee::max(zero,squared-low))/width;
    // 32DE28 and 32DFC8 consume a second draw only on a target change.
    for(auto& w:wobble) {
        if(draw()<F::raw(0x3e999999)) {
            const F r=draw();
            w.rate=r+r-one;
        }
        w.position=w.position+(w.rate-w.position)*strength*F::raw(0x3ecccccb);
    }
    for(auto& a:offset) {
        F d=-a.position;
        if(draw()<F::raw(0x3e4ccccc)) {
            const F r=draw();
            d=d+strength*(r+r-one);
        }
        a.position=d*F::raw(0x3e088888);
    }
    auto jolt=[&](Axis& a,F u) {
        a.rate=a.rate+((u-a.input)+a.rate*F(-12.f))/hz;
        a.position=a.position+a.rate/hz;
        a.input=u;
    };
    speed=hit=zero;
    std::array<F,6> kicks{};
    const bool forward=mount==0 || mount==25;
    if(forward) {
        F slip{};
        for(u32 i=0;i<4;++i) {
            const auto w=0x60+i*0xf4;
            slip=slip+ee::abs(s(w+0x38)*F::raw(0x3e999999));
            slip=slip+ee::abs(s(w+0x34)/F::raw(0x3fc90fda));
        }
        const bool pulse=draw()<F(.5f);
        for(auto& a:shake)jolt(a,pulse?(draw()-F(.5f))*slip*F(250.f):zero);
        const F high=F::raw(0x42055555);
        speed=ee::min(high,ee::max(F::raw(0x4031c71c),ee::sqrt(squared)))/high;
        const auto either=[&](F hi,F lo) {
            const F r=draw()-F(.5f),part=(hi-lo)*r;
            return (r<zero?-lo:lo)+(part+part);
        };
        const F a=F::raw(0x3f4ccccc),b=F::raw(0x3ecccccc),c=F::raw(0x3dcccccc);
        // 2ECC00 tests the contact latch, even on a zero-magnitude hit.
        if(v.word(0x24)) {
            const F side=v(0x20)*ee::abs(v(0x20)),ahead=v(0x1c)*ee::abs(v(0x1c));
            hit=ee::sqrt(ee::abs(side)+ee::abs(ahead));
            const auto range=[&](F hi,F lo){return lo+(hi-lo)*draw();};
            const F k1=range(a,b);
            const F k2=range(F(.5f),c);
            const F tip=ee::abs(ahead)*F(10.f)*k1+ee::abs(side)*F(10.f)*k2;
            kicks[0]=zero<ahead?-tip:tip;
            kicks[1]=-side*F(10.f);
            kicks[2]=hit*F(5.f)*either(a,c);
        }
        // 32351C branches to 323614 without a hit. Translation consumes
        // three draws in either case, preserving the sign of zero.
        kicks[3]=hit*either(a,b);
        kicks[4]=hit*either(F::raw(0x3e4ccccc),F::raw(0x3d4ccccc));
        kicks[5]=hit*either(F::raw(0x3e999999),F::raw(0x3cf5c28f));
    } else {
        jolt(shake[0],s(0x574)*F(.5f));
        jolt(shake[1],s(0x578)+s(0x578));
    }
    for(size_t i=0;i<impact.size();++i) {
        auto& a=impact[i];
        a.input=kicks[i];
        a.rate=a.rate+((a.input-a.position)*F(750.f)+a.rate*F(-17.f))/hz;
        a.position=a.position+a.rate/hz;
    }
    // The 32E578 spring limits target speed before its two integrations.
    auto& t=steering;
    const auto change=F(8.f)/hz;
    const auto desired=limit(s(0x580)/F::raw(0x411ccccc),F(3.f));
    if(change<ee::abs(desired-t.input))t.input=desired<t.input?t.input-change:t.input+change;
    else t.input=desired;
    // EE multiplication depends on operand order, including both gains.
    t.rate=limit(t.rate+(hz*(t.input-t.position)+F(-20.f)*t.rate)/hz,F(35.f));
    t.position=t.position+t.rate/hz;
    if(mount==6)tuck.update((s.byte(0x69d)&2)!=0);

    // 323980: rear transitions clear the old look offset. On the road
    // mount right has priority when both view buttons are held.
    if(back!=rear)look=zero;
    rear=back;
    if(forward && s.byte(0x462)!=6) {
        const F target(right?60.f:left?-60.f:0.f);
        look=look+(target-look)*F::raw(0x3e4ccccb);
    }
}

void Filters::write(motion::Fields& q) const {
    q.put(0x194,steering.position);
    q.put(0x198,steering.input);
    q.put(0x19c,steering.rate);
    q.put(0x1b8,tuck.position);
    q.put(0x1bc,tuck.target);
    q.put(0x1c0,tuck.rate);
    q.put(0x1c4,tuck.blend);
    auto save=[&](u32 p,const auto& list) {
        for(const auto& a:list) {
            q.put(p,a.position);
            q.put(p+4,a.rate);
            q.put(p+8,a.input);
            p+=12;
        }
    };
    save(0x1cc,wobble);
    save(0x1e4,shake);
    save(0x1fc,offset);
    save(0x214,impact);
    q.put(0x25c,speed);
    q.put(0x29c,hit);
    q.put(0x2a0,look);
}

void Filters::configure(motion::Fields& q,int mount,bool back,bool vibrate) const {
    q.number(0x184,mount);
    q.put(0x188,90.f); // 322820. The default lens is independent of the mount.
    q.put(0x18c,60.f); // 322A20. The zoom override uses this angle.
    q.byte(0x297,back);
    write(q);
    // A host preference changes projection only. Keep the simulation,
    // draw sequence, crash reaction, steering and tuck running normally.
    if(!vibrate)for(int at:{0x1cc,0x1d8,0x1e4,0x1f0,0x1fc,0x208})q.put(at,0.f);
}

void Selection::select(u32 buttons,int count,bool locked) {
    using gt4r::input::RaceInput;
    // 3A64D8 -> 323980. Only the rising edge changes the live view.
    changed=!locked && (buttons & ~previous & RaceInput::kPlayView)!=0;
    if(changed && count>0)camera=(camera+1)%count;
    previous=buttons;
    rear=buttons&(RaceInput::kBackView|RaceInput::kRearView);
}

u32 OnBoard::session_seed(gt4r::ProgramRandom& global,u32 timer) {
    // 33AF88 → RaceBase +78 (339DB8) → 4B2AC8. The timed draw
    // replaces the constructor's default before 31B360 runs.
    return global.step()+timer;
}

bool OnBoard::opening(int hold,bool replay,u32 tick) {
    // 326690 sets the remaining ticks. 326978 presents the last
    // sample at -1 and the manager changes cameras on the next tick.
    if(hold<=0)return false;
    return replay?tick<=u32(hold)+60:tick==0 || (hold>=60 && tick<=u32(hold-60));
}

void OnBoard::reset(bool has_marks,u32 seed) {
    *this=OnBoard{};
    random.s=seed;
    // 31B780. Only a nonempty REP4 mark list consumes the first draw.
    if(has_marks)random.step();
}

F OnBoard::magnification(bool held) {
    // 31DC88 uses the same spring as the helmet's tuck. Only the
    // replay director moves it. A change of mount preserves its history.
    zoom.update(held);
    return ee::min(F(4.f),ee::max(one,zoom.position/F(20.f)*F(3.f)+one));
}

void OnBoard::step(unsigned player,Record s,Record v,int mount,bool back,bool left,bool right,bool changed) {
    // 31B858 draws once per camera manager tick, ahead of both views.
    if(!player)random.step();
    const motion::BikeSample sample{s};
    const Vec3 delta{sample.displacement(0),sample.displacement(4),sample.displacement(8)};
    auto& view=filters.at(player);
    if(changed)view.look={}; // 323A10, before this tick's direction buttons
    view.advance(s,v,delta,mount,back,left,right,random);
}

void FreeLook::step(float right,float ahead) {
    // GT4R DriveCamera::step. Reach controls how far to turn, direction
    // selects the angle. Cross behind the rider by the shorter arc.
    const auto wrap=[](float a) {
        constexpr float pi=std::numbers::pi_v<float>;
        if(a>pi)a-=2*pi;
        if(a<-pi)a+=2*pi;
        return a;
    };
    const float reach=std::sqrt(right*right+ahead*ahead);
    const float want=reach>.2f?std::atan2(right,ahead)*std::min(1.f,(reach-.2f)/.3f):0.f;
    yaw=wrap(yaw+wrap(want-yaw)*(1-std::exp(-14.f*(1.f/60))));
}

Camera place(Record b,Record v,Record q,Record mounts,const gt4r::sim::RoadGround& road,float free_look) {
    const u32 id=q.word(0x184);
    const bool rear=q.byte(0x297)||q.byte(0x295);
    if(rear)free_look=0;
    const bool zoom=q.byte(0x293)!=0;
    const auto mount=Mount::read(mounts,id==25?0:id);
    const Pose bike(b);
    Camera out{};
    // 324F10 copies mount flags bit 1 into camera +298. The chase
    // views and forward mounts override this in 324C80.
    if(id==1 || id==20)out.sound_mode=2;
    else if(id!=0 && id!=25)out.sound_mode=(mount.flags>>1)&1;
    out.matrix=Vu0Matrix::identity();
    auto& m=out.matrix;
    out.tuck={q(0x1b8),q(0x1bc),q(0x1c0),q(0x1c4)};
    out.lens=zoom?q(0x18c):q(0x188);
    out.scaled=zoom || (id!=0 && id!=1 && id!=20 && id!=25);
    out.body_translation=negative(bike.position);
    out.mount_offset=mount.offset;
    out.mount_angles={mount.yaw,mount.pitch,mount.roll};
    F yaw=bike.yaw,pitch=bike.pitch,roll=bike.roll;
    const F half_turn=F::raw(0x40490fda);
    if(id==1) {
        oriented(m,out.mount_angles);
        yaw=yaw-bike.lag_yaw;
        pitch=pitch-bike.lag_pitch;
        if(free_look) {
            yaw=yaw-F(free_look);
            pitch=pitch*F(std::cos(free_look));
            out.look=F(free_look)*degrees;
        }
        if(rear) {
            yaw=yaw+half_turn;
            pitch=-pitch;
            out.look=F(180.f);
        }
        out.body_angles={-yaw*degrees,-pitch*degrees,F{}};
        const auto eye=chase_eye(bike.position,out.body_angles,mount.offset,road,out.clamped);
        oriented(m,out.body_angles);
        offset(m,negative(eye));
    } else if(id==20) {
        m.rotate_x(F(9.f));
        m.translate(F{},F::raw(0xc0199999),F(-6.5f));
        m.rotate_y(-yaw*degrees);
        if(rear) m.rotate_y(F(180.f));
        offset(m,out.body_translation);
    } else if(id==0 || id==25) {
        auto shake=[&](u32 o){return limit(q(o));};
        m.rotate_x(shake(0x1f0)*F(8.f)*q(0x25c));
        m.rotate_y((shake(0x1e4)+shake(0x1e4))*q(0x25c));
        if(q.byte(0x291)) {
            m.rotate_y(shake(0x1d8)*F::raw(0x3e999999));
            m.rotate_x(shake(0x1cc)*F::raw(0x3f666666));
        }
        oriented(m,{limit(q(0x220),F(90.f)),limit(q(0x214),F(90.f)),limit(q(0x22c),F(90.f))});
        m.translate(limit(q(0x238),F::raw(0x3f199999)),limit(q(0x244),F::raw(0x3dcccccc)),
                    limit(q(0x250),F::raw(0x3e999999)));
        out.look=q(0x2a0);
        if(free_look)out.look=out.look+F(free_look)*degrees;
        m.rotate_y(out.look);
        out.mount_angles={};
        oriented(m,out.mount_angles);
        offset(m,mount.offset);
        // 324024 skips the steering rotation on the forward mount. The
        // alternate view shares its anchor but banks with the bars.
        if(id==25)m.rotate_z(-q(0x194)*F(15.f));
        pitch=pitch+v(0x18);
        roll=roll+(v(0x2c)-bike.roll);
        if(rear) {
            yaw=yaw+half_turn;
            pitch=-pitch;
            roll=-roll;
            out.look=out.look+F(180.f);
        }
        out.body_angles={-yaw*degrees,-pitch*degrees,roll*degrees+F{}};
        oriented(m,out.body_angles);
        offset(m,out.body_translation);
    } else {
        const bool helmet=id==6;
        if(!(mount.flags&4) || q.byte(0x291) || helmet) {
            const F w=F::raw(0x3f333333),k=helmet?w:one;
            m.rotate_x(limit(q(0x1cc))*w*k);
            m.rotate_y(limit(q(0x1d8))*(helmet?F(.25f):w)*k);
            if(helmet) {
                out.mount_offset.x=out.mount_offset.x+limit(q(0x1fc))*F::raw(0x3cf5c28f);
                out.mount_offset.y=out.mount_offset.y+limit(q(0x208))*F::raw(0x3cf5c28f);
            } else {
                auto dx=limit(q(0x1e4)),dy=limit(q(0x1f0));
                out.mount_offset.x=out.mount_offset.x+(dx+dx)*k;
                out.mount_offset.y=out.mount_offset.y+(dy+dy)*k;
            }
        }
        const auto turn=rear&&helmet?F(180.f):F{};
        if(helmet && free_look)out.mount_angles.x=mount.yaw+F(free_look)*degrees;
        if(rear&&helmet) {
            out.mount_angles.y=-mount.pitch;
            out.mount_angles.z=-mount.roll;
            out.mount_angles.x=mount.yaw+turn;
        }
        out.body_angles={-yaw*degrees,-pitch*degrees,roll*degrees};
        F shift{},lift{};
        if(helmet) {
            lift=out.tuck.blend*F::raw(0x3d4ccccc)-F::raw(0x3ca3d70a);
            const F bank=limit(out.body_angles.z,F(45.f));
            shift=bank/F::raw(0x4420b333);
            m.rotate_z(-bank*attenuation(bank));
        }
        oriented(m,out.mount_angles);
        m.translate(out.mount_offset.x,out.mount_offset.y+lift,out.mount_offset.z);
        m.rotate_z(out.body_angles.z);
        if(helmet) m.translate(-shift,-ee::abs(shift),F{});
        m.rotate_x(out.body_angles.y);
        m.rotate_y(out.body_angles.x);
        offset(m,out.body_translation);
        out.look=helmet && free_look?out.mount_angles.x:mount.yaw+turn;
        if(!zoom) {
            const F angle=ee::atan(one/mount.zoom);
            out.lens=(angle+angle)/F::raw(0x3c8efa34);
        }
    }
    return out;
}

// 322D80, 322E18 and 3A67B8. Use the US camera manager's base
// projection (+A80, vertical coefficient +14, zoom factor +40).
F Camera::zoom() const {
    return one/ee::tan(lens*F(.5f)*F::raw(0x3c8efa34));
}
F Camera::vertical_scale() const {
    auto factor=zoom();
    if(scaled)factor=factor*F::raw(0x3ed01708);
    // 3A689C and 3A68F8 multiply the base projection, then the zoom.
    // The first VU product with the identity matrix still rounds.
    return (one*F::raw(0x40103de6))*factor;
}
gt4r::race::ViewPose Camera::pose(bool boarded) const {
    gt4r::race::ViewPose out{};
    // 321C9C reconstructs the eye from the inverse view, even when
    // the course record already gave us the translation.
    const auto origin=inverse_origin(matrix);
    out.eye={origin.x.host(),origin.y.host(),origin.z.host()};
    out.view=motion::render_matrix(matrix);
    out.fov=horizontal_angle();
    // 322D80 leaves the base near plane unchanged. 322098 / 322178
    // modulate it with the lens of the course camera.
    const F factor=boarded?one:zoom()*F::raw(0x3f3340cd);
    out.near=(F::raw(0x3dcccccc)*factor).host();
    out.on_board=boarded;
    out.heard_in_car=boarded && sound_mode!=2;
    return out;
}

float Camera::horizontal_angle() const {
    // ViewPose carries the angle across a 4:3 image. GT4R handles
    // window aspect and the additional split view scale.
    return 2*std::atan((4.f/3)/vertical_scale().host());
}
} // namespace tt::view
