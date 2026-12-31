// Run the original conductor in a private memory image. Prime the native
// rider once from a running race. From then on read bike records and
// driver inputs only. Carry the riding record, spring histories, seed
// and fitted skeleton continuously through separation and recovery.
#include "tt/assets.h"
#include "tt_rider.h"
#include "tt/rider_state.h"
#include "tt/rider_clip.h"
#include "tt/rider_dimensions.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/sim/ground.h"
#include "gt4r/sim/collide.h"

#include <charconv>
#include <iostream>
#include <optional>
#include <string_view>

namespace {
using gt3r::diff::Arg;
using gt3r::diff::Ee;
using gt3r::u32;
using gt3r::FormatError;
using namespace tt::posture;
namespace fall=tt::fall;

struct Compare {
    Ee& ref;
    u32 seat;
    unsigned tick=0,words=0,bad=0;
    F word(u32 a)const {return F::raw(ref.r32(a));}
    V3 vec(u32 a)const {return {word(a),word(a+4),word(a+8)};}
    Quat rotation(u32 a)const {return {word(a),word(a+4),word(a+8),word(a+12)};}
    Skeleton skeleton(u32 base)const {
        Skeleton out{};
        for(int i=0;i<kNodes;++i) {
            const u32 a=base+tt::CapturedPose::offsets[i];
            auto& bone=out[i];
            bone.pos=vec(a);
            bone.q=rotation(a+0x10);
            bone.vec=vec(a+0x30);
            bone.len=word(a+0x40);
            bone.inv=word(a+0x44);
            if(i==0 || i==9) {
                bone.left=vec(a+0x50);
                bone.right=vec(a+0x60);
            }
        }
        return out;
    }
    void check(u32 a,u32 value) {
        ++words;
        if(value==ref.r32(a))return;
        if(++bad<=8)std::cerr<<"tick="<<tick<<" J+0x"<<std::hex<<a-seat
            <<" native=0x"<<value<<" TT=0x"<<ref.r32(a)<<std::dec<<'\n';
    }
    void check(u32 a,F f){check(a,f.bits);}
    void check(u32 a,V3 v){check(a,v.x);check(a+4,v.y);check(a+8,v.z);}
    void check(u32 a,Quat q){check(a,V3{q.x,q.y,q.z});check(a+12,q.w);}
    void lengths(u32 base,const Skeleton& pose) {
        for(int i=0;i<kNodes;++i) {
            const auto a=base+tt::CapturedPose::offsets[i];
            check(a+0x30,pose[i].vec);
            check(a+0x40,pose[i].len);
            check(a+0x44,pose[i].inv);
            if(i==kPelvis || i==kScapula) {
                check(a+0x50,pose[i].left);
                check(a+0x60,pose[i].right);
            }
        }
    }
    void bones(u32 base,const Skeleton& pose) {
        for(int i=0;i<kNodes;++i) {
            const u32 a=base+tt::CapturedPose::offsets[i];
            check(a,pose[i].pos);
            check(a+0x10,pose[i].q);
        }
    }
    void after(const fall::Detached& sim) {
        const auto& doll=sim.doll;
        const u32 d=seat+0xc60;
        for(unsigned i=0;i<doll.body.size();++i) {
            const auto& body=doll.body[i];
            const auto a=d+0x180*i;
            check(a+0x70,body.force);
            check(a+0x80,body.position);
            check(a+0x90,body.velocity);
            check(a+0xa0,body.acceleration);
            check(a+0xb0,body.torque);
            check(a+0xc0,body.rotation);
            check(a+0xd0,body.spin);
            check(a+0xe0,body.angular_acceleration);
        }
        check(d+0x1080,doll.head.offset);
        check(d+0x10d4,u32(doll.clock.style));
        check(d+0x10d8,u32(doll.state));
        check(d+0x10dc,doll.substeps);
        check(d+0x10e0,doll.clock.time);
        check(d+0x10e4,doll.state_time);
        check(d+0x10e8,doll.joints.roll_time);
        check(d+0x10ec,doll.clock.first_contact);
        check(d+0x10f0,doll.clock.delay);
        check(d+0x10f4,doll.previous.x);
        check(d+0x10f8,doll.previous.z);
        check(d+0x10fc,u32(doll.joints.spine_twist));
        check(seat+0x1d70,u32(sim.visible));
        check(seat+0x324,sim.origin);
        bones(seat+0x590,sim.skeleton);
    }
};

// 44F488 aligns the joint planes at full weight. A small nonzero tilt
// can survive while its squared norm flushes to zero. Include both
// sides of this boundary and compare the four raw quaternion words.
int alignments(Ee& ref) {
    constexpr u32 base=0x91000;
    Compare check{ref,base};
    const auto put=[&](u32 addr,V3 v) {
        ref.w32(addr,v.x.bits);ref.w32(addr+4,v.y.bits);
        ref.w32(addr+8,v.z.bits);ref.w32(addr+12,0);
        return Arg::ptr(addr);
    };
    const V3 a=axis_y(),b=-axis_z();
    for(unsigned power=0;power<4;++power)for(int step=-32;step<=32;++step) {
        ++check.tick;
        const auto rot=axis_angle(axis_x(),f(step*.0481f));
        V3 along=rotate(rot,a);
        const V3 side=rotate(rot,b);
        along.x=F::raw(0x1a500000+power*0x02000000);
        ref.call(0x44f488,{Arg::ptr(base),put(base+16,a),put(base+32,b),
                            put(base+48,along),put(base+64,side),Arg::flt(1.f)});
        check.check(base,align(a,b,along,side));
    }
    std::cout<<"planes="<<check.tick<<" words="<<check.words<<" differences="<<check.bad<<'\n';
    return check.bad!=0;
}

// Put a test skin, its bind matrices and a skeleton in private low RAM.
// The program's actual option getter supplies both interpolation tables.
int dimensions(Ee& ref) {
    constexpr u32 skin=0x80000,base=skin+0x1000,matrices=skin+0x2000;
    Compare c{ref,skin};
    gt3r::render::Mat4 input;
    for(int k=0;k<16;++k)input.m[k]=(k-6)*.125f;
    for(int h=159;h<=191;++h) {
        c.tick=h;
        std::fill_n(ref.host_ptr(skin,0x1000),0x1000,0);
        for(int i=0;i<kNodes;++i) {
            const auto matrix=matrices+i*64;
            ref.w32(skin+12+4*i,matrix);
            for(int k=0;k<16;++k)ref.w32(matrix+4*k,F(input.m[k]).bits);
        }
        ref.call(0x3cc950,{Arg::ptr(skin),Arg::ptr(base),Arg::integer(0),Arg::integer(h)},5000000);
        const tt::RiderDimensions fit(h);
        c.lengths(base,fit.skeleton());
        for(int i=0;i<kNodes;++i) {
            auto matrix=input;
            fit.fit(i,matrix);
            for(int k=0;k<16;++k)c.check(matrices+i*64+4*k,F(matrix.m[k]));
        }
    }
    std::cout<<"heights=33 words="<<c.words<<" differences="<<c.bad<<'\n';
    return c.bad!=0;
}
} // namespace

int main(int argc,char** argv) try {
    const bool reduced=argc>=4 && std::string_view(argv[3])=="--reduced";
    const bool wall=argc==5 && std::string_view(argv[3])=="--wall";
    const bool through=argc==5 && (reduced || wall || std::string_view(argv[3])=="--through");
    const bool place=(argc==6 || argc==7) && std::string_view(argv[3])=="--place";
    const bool seated=place || ((argc==5 || argc==6) && std::string_view(argv[3])=="--seated");
    const bool sizes=argc==4 && std::string_view(argv[3])=="--dimensions";
    const bool planes=argc==4 && std::string_view(argv[3])=="--alignment";
    if(argc!=3 && !seated && !(reduced && argc==4) && !through && !sizes && !planes) {
        std::cerr<<"usage: ttfallcheck DISC race.ram [--dimensions | --alignment | --reduced [TICKS] | --through TICKS | --wall TICKS | --seated TICKS [SLOT] | --place TICKS SLOT [FORM]]\n";
        return 2;
    }
    const auto number=[](std::string_view s) {
        unsigned value=0;
        const auto end=s.data()+s.size();
        const auto r=std::from_chars(s.data(),end,value);
        if(r.ec!=std::errc{} || r.ptr!=end)throw FormatError("Invalid count or slot");
        return value;
    };
    const unsigned limit=seated || through?number(argv[4]):110,slot=argc>=6?number(argv[5]):0;
    auto file=gt3r::File::open(argv[1]);
    if(!file)throw FormatError("Cannot open TT image");
    auto disc=tt::mount(*file, nullptr, tt::DiscUse::USReference);
    gt3r::Volume volume(disc,0,disc.size(),"TT.VOL");
    const auto ram=tt::read_snapshot(argv[2]);
    if(sizes || planes) {
        Ee ee;
        tt::load_snapshot(ee,ram);
        return planes?alignments(ee):dimensions(ee);
    }
    const auto race=tt::find_race(ram);
    if(slot>=race.count || !limit || limit>100000)throw FormatError("Count or slot out of range");
    auto db=tt::database(volume);
    const auto manager=gt3r::rd32(ram,race.conductor);
    std::string track;
    for(const auto& course:db.courses())if(course.id==gt3r::rd32(ram,manager+0x78))track=course.label;
    if(track.empty())throw FormatError("Course missing from COURSE");
    if(!wall && !seated && (race.count>2 || track!="tt_new_fisco"))
        throw FormatError("Expected a small Fuji field before a fall");
    auto data=tt::require(volume,"crs/"+track);
    const auto course=gt4r::course::CourseFile::parse(data);
    auto runway=gt4r::course::Runway::parse(course.section(data,gt4r::course::kSlotRunway));
    tt::motion::Field field(runway);
    const u32 b=race.bike(slot),j=b+0xa10,d=j+0xc60;
    Ee ref;
    tt::load_snapshot(ref,ram);
    tt::enable_rider_rotations(ref);
    ref.hle(0x504a80,[](Ee& e){e.set_v0(0);});
    Compare c{ref,j};
    field.bikes.resize(race.count);
    auto& bike=field.bikes.at(slot);
    tt::RiderState rider;
    auto& sim=rider.detached;
    auto& m=rider.motion;
    rider.ready=true;
    rider.seed=ref.r32(j+0x1c);
    m.origin=c.vec(j+0x324);
    m.angles=c.vec(j+0x330);
    m.point=c.vec(j+0x54);
    m.velocity=c.vec(j+0x6c);
    m.previous_origin=c.vec(j+0x190);
    const auto angles=[&] {return V3{c.word(b+0x68c),c.word(b+0x694),-c.word(b+0x690)};};
    const auto clip=fall::recovery_clip(tt::require(volume,"pit/getupTEST"));
    const auto entry=race.entry(ram,slot);
    const auto id=gt3r::rd32(ram,entry+0xfd8);
    const auto bikes=db.cars();
    auto model=std::find_if(bikes.begin(),bikes.end(),[&](const auto& candidate){return candidate.id==id;});
    if(model==bikes.end())throw FormatError("Bike missing from CAR");
    const auto rig=tt::BikeRig::from_car(tt::require(volume,"car/open/"+model->model));
    auto& params=bike.params.bytes;
    std::copy_n(ref.host_ptr(race.params(slot),params.size()),params.size(),params.begin());
    auto copy_bike=[&] {
        auto& hit=bike.driver.bytes;
        std::copy_n(ref.host_ptr(b+0x14,hit.size()),hit.size(),hit.begin());
        for(unsigned i=0;i<race.count;++i) {
            auto& state=field.bikes[i].state.bytes;
            std::copy_n(ref.host_ptr(race.bike(i)+0x104,state.size()),state.size(),state.begin());
        }
    };
    auto& riding_pose=rider.riding;
    riding_pose.form=tt::riding_form(gt3r::ByteSpan(ram).subspan(entry,0x4844));
    riding_pose.height=ref.r8(entry+0x11f0);
    if(place && argc==7) {
        const unsigned type=number(argv[6]);
        if(type>3)throw FormatError("Expected a riding form from 0 to 3");
        ref.call(0x3826e0,{Arg::ptr(entry+0x11d0),Arg::integer(type)},5000000);
        riding_pose.form=tt::riding::form(tt::riding::preset(type));
    }
    riding_pose.pose=tt::RidingRecord::read(gt3r::ByteSpan(ram).subspan(j+0x310,0x140));
    auto& history=riding_pose.history;
    auto& torso=history.torso;
    torso.saddle_velocity=c.vec(j+0x9c);
    torso.hip_yaw_rate=c.word(j+0x200);
    torso.hip_roll_rate=c.word(j+0x204);
    torso.head_rate=c.word(j+0x1f4);
    torso.tuck=c.word(j+0x2b0);
    torso.tuck_rate=c.word(j+0x2b4);
    torso.mode=int(ref.r32(j+0x1d68));
    torso.lean={c.word(j+0x23c),c.word(j+0x240),c.word(j+0x24c),c.word(j+0x250),
                c.word(j+0x3bc),c.word(j+0x1fc),c.word(j+0x3cc),c.word(j+0x18c),
                c.word(j+0x218),c.word(j+0x21c),c.word(j+0x224),c.word(j+0x228),
                c.word(j+0x244),c.word(j+0x248),c.word(j+0x230),c.word(j+0x234)};
    auto& controls=history.controls;
    controls={ref.r32(j+4),ref.r32(j+8),ref.r32(j+0x28),ref.r32(j+0x2c),ref.r32(j+0x30),
              c.word(j+0x2c0),c.word(j+0x2c4),c.word(j+0x2c8)};
    for(unsigned i=0;i<5;++i)controls.velocity[i]=c.word(j+0x40+4*i);
    history.shift=tt::seated_shift(ref,j);
    history.impact={c.vec(j+0x1b4),c.vec(j+0x29c),c.word(j+0x298)};
    history.walk={c.word(j+0x268),{c.vec(j+0x120),c.vec(j+0x12c)}};
    history.dirt.duration=c.word(j+0x2d4);
    for(unsigned side=0;side<2;++side) {
        history.feet[side]={ref.r32(j+0x20+4*side),c.word(j+0x2b8+4*side)};
        history.dirt.leg[side].reach=c.word(j+0x2cc+4*side);
    }
    history.arms.velocity={c.vec(j+0xa8),c.vec(j+0xc0)};
    history.arms.elbow_velocity={c.word(j+0x1c4),c.word(j+0x1c8)};
    history.arms.gesture=c.word(j+0x208);
    history.arms.gesture_rate=c.word(j+0x20c);
    history.arms.lift=c.word(j+0x210);
    history.arms.lift_rate=c.word(j+0x214);
    history.gaze={int(ref.r32(j+0xc)),c.word(j+0x260),c.word(j+0x264),
                  c.vec(j+0x13c),c.vec(j+0x254),c.vec(j+0x3d0)};
    history.gesture={history.gaze.gesture,int(ref.r32(j+0x14)),int(ref.r32(j+0x18)),
                     c.word(j+0x2f4),c.word(j+0x2f8)};
    history.head_turn_rate=c.word(j+0x288);
    history.opening=c.word(j+0x1e4);
    history.pitch=c.word(j+0x1e8);
    history.limit=c.word(j+0x1ec);
    history.torso_length=c.word(j+0x1f0);
    history.hint=std::int32_t(ref.r32(j+0xc4c));
    sim.doll.clock.style=int(ref.r32(j+0x1d34));
    history.knee_spread={{c.word(j+0x3a8),c.word(j+0x3ac)},
                         {c.word(j+0x1dc),c.word(j+0x1e0)}};
    history.shank_rate={c.word(j+0x1cc),c.word(j+0x1d0)};
    history.heel_rate={c.word(j+0x1d4),c.word(j+0x1d8)};
    history.boots={c.vec(j+0xd8),c.vec(j+0xf0)};
    const auto pair=ref.r32(entry+0x4840)+0x620;
    rider.buffer=tt::CapturedPose::read(ram,race,slot).buffer;
    rider.reduced=ref.r32(race.bike()+0xa10+0x3b28)!=0;
    const auto current=pair+0x6a0*unsigned(rider.buffer);
    const bool placed=place || ref.r32(j+0x10)!=0;
    // A running capture includes its own rounded dimensions. At placement
    // rerun both initializers from height and machine data independently.
    const auto rest=placed?tt::RiderDimensions(riding_pose.height).skeleton():c.skeleton(current);
    if(placed) {
        constexpr u32 skin=0x80000;
        ref.w32(skin+0x988,1);
        for(u32 address:{pair,pair+0x6a0u})
            ref.call(0x3cc950,{Arg::ptr(skin),Arg::ptr(address),Arg::integer(0),
                              Arg::integer(riding_pose.height)},5000000);
        c.lengths(current,rest);
        ref.call(0x3af120,{Arg::ptr(j),Arg::ptr(b),Arg::integer(ref.r32(j+0x1d64))},5000000);
        copy_bike();
        rider.place(bike,rig,rest,&field);
        c.check(j+0x54,m.point);
        for(unsigned k=0;k<=0x104;k+=4)c.check(j+0x310+k,riding_pose.pose.at(k));
        c.check(j+4,controls.selected);
        c.check(j+8,controls.last);
        c.check(j+0x190,m.previous_origin);
        c.check(j+0x19c,m.previous_angles);
        ref.w32(pair+0xd40,unsigned(!rider.buffer));
        ref.call(0x345740,{Arg::ptr(pair-0x620),Arg::integer(0),Arg::integer(1)},5000000);
        c.check(pair+0xd40,unsigned(rider.buffer));
        c.bones(pair,rider.seated);
    } else {
        rider.seated=rest;
        riding_pose.observe(rider.seated);
    }
    F speed;
    unsigned riding=0,launches=0,steps=0,samples=0,returns=0,substeps=0;
    ref.add_probe(0x3af120,[&](Ee& e){
        if(e.a(0)!=j)return;
        copy_bike();
        rider.place(bike,rig,rest,&field);
    });
    ref.add_probe(0x3b1994,[&](Ee& e){
        const auto sp=e.g32(29);
        if(e.r32(sp+0x990)!=j)return;
        copy_bike();
        if(sim.active && bike.state.read().half(0x69e)>0)return;
        c.check(j+0x1c,rider.seed);
        c.check(pair+0xd40,unsigned(rider.buffer));
        if(riding)c.bones(e.r32(sp+0x998),rider.skeleton());
        const auto velocity=e.r32(j+0x10)?tt::posture::V3{c.word(b+0x668),c.word(b+0x670),-c.word(b+0x66c)}
                                          :(c.vec(b+0x8f4)-m.previous_origin)*tt::posture::f(60);
        speed=tt::RiderState::signed_speed(angles(),velocity,c.word(b+0x6e4));
        if(!sim.active)c.check(sp+0x9a4,speed);
        if(bike.state.read().half(0x69e)>0)return;
        ++riding;
        rider.advance(bike,rig,rest,false,&field,&clip);
    });
    ref.add_probe(0x3b2d90,[&](Ee& e){
        const auto sp=e.g32(29);
        if(sim.active || e.r32(sp+0x990)!=j)return;
        c.check(sp+0x470,riding_pose.seat_base(rig));
    });
    ref.add_probe(0x3b31d4,[&](Ee& e){
        if(sim.active || e.r32(e.g32(29)+0x990)!=j)return;
        c.check(j+0x54,m.point);
        c.check(j+0x60,m.point_velocity);
        c.check(j+0x6c,m.velocity);
        c.check(j+0x78,m.spin);
        c.check(j+0x84,m.acceleration);
        c.check(j+0x190,m.previous_origin);
        c.check(j+0x19c,m.previous_angles);
        c.check(j+0x1a8,m.previous_velocity);
    });
    ref.add_probe(0x3b500c,[&](Ee& e){
        if(sim.active || e.r32(e.g32(29)+0x990)!=j)return;
        for(unsigned k=0xcc;k<0xe4;k+=4)c.check(j+0x310+k,riding_pose.pose.at(k));
        c.check(j+0x278,history.shift.weight);
        c.check(j+0x270,history.shift.follow);
        c.check(j+0x298,history.impact.remaining);
    });
    ref.add_probe(0x3b61b0,[&](Ee& e){
        const auto sp=e.g32(29);
        if(sim.active || e.r32(sp+0x990)!=j || e.g32(20))return;
        const auto f=b+0x104;
        F rear{};
        if(e.r8(race.params(slot)+0x30)==1) {
            rear=c.word(f+0x6ac);
            if(!e.r8(f+0x6b8) && !(F{}<rear))rear=c.word(f+0x4ac);
        }
        const auto shift=tt::posture::f(1)-tt::posture::f(2)*c.word(f+0x808);
        const auto steep=tt::FootReturn::steep(c.word(f+0x58c),c.word(f+0x598));
        c.check(sp+0x9d4,u32(steep));
        for(unsigned i=0;i<2;++i) {
            auto peg=tt::FootReturn::peg(i,speed,shift,rear);
            c.check(sp+0x890+4*i,u32(peg));
        }
    });
    ref.add_probe(0x3bac1c,[&](Ee& e){
        if(sim.active || e.r32(e.g32(29)+0x990)!=j)return;
        for(unsigned k=0;k<5;++k) {
            c.check(j+0x310+4*k,riding_pose.pose.values[k]);
            c.check(j+0x40+4*k,controls.velocity[k]);
        }
        c.check(j+4,controls.selected);
        c.check(j+0x30,controls.foot);
        c.check(j+0x2c8,controls.release_foot);
        const auto& lean=torso.lean;
        c.check(j+0x1f8,torso.head_goal);
        c.check(j+0x1f4,torso.head_rate);
        c.check(j+0x200,torso.hip_yaw_rate);
        c.check(j+0x204,torso.hip_roll_rate);
        c.check(j+0x2b0,torso.tuck);
        c.check(j+0x2b4,torso.tuck_rate);
        c.check(j+0x9c,torso.saddle_velocity);
        c.check(j+0x238,torso.pitch_alt_goal);
        c.check(j+0x218,V3{lean.pitch,lean.pitch_velocity,torso.pitch_goal});
        c.check(j+0x224,lean.pitch_transient);
        c.check(j+0x228,lean.pitch_transient_velocity);
        c.check(j+0x230,lean.pitch_alt);
        c.check(j+0x234,lean.pitch_alt_velocity);
        c.check(j+0x23c,lean.lean);
        c.check(j+0x240,lean.lean_velocity);
        c.check(j+0x244,lean.roll_transient);
        c.check(j+0x248,lean.roll_transient_velocity);
        c.check(j+0x24c,lean.lean_alt);
        c.check(j+0x250,lean.lean_alt_velocity);
        c.check(j+0x18c,lean.head_level_velocity);
        c.check(j+0x1fc,lean.twist_velocity);
        c.check(j+0x288,history.head_turn_rate);
        c.check(j+0x1e4,history.opening);
        c.check(j+0x260,history.gaze.settle);
        c.check(j+0x264,history.gaze.last_line);
        c.check(j+0x13c,history.gaze.target);
        c.check(j+0x254,history.gaze.velocity);
        c.check(j+0xc,unsigned(history.gesture.gesture));
        c.check(j+0x14,unsigned(history.gesture.target_id));
        c.check(j+0x18,unsigned(history.gesture.side));
        c.check(j+0x2f4,history.gesture.approach);
        c.check(j+0x2f8,history.gesture.bike_glance);
        for(unsigned k=0x14;k<=0xc8;k+=4)c.check(j+0x310+k,riding_pose.pose.at(k));
        for(unsigned k=0xe4;k<=0x104;k+=4)if(k<0xe8 || k>0xf4)
            c.check(j+0x310+k,riding_pose.pose.at(k));
        c.check(j+0x208,history.arms.gesture);
        c.check(j+0x20c,history.arms.gesture_rate);
        c.check(j+0x210,history.arms.lift);
        c.check(j+0x214,history.arms.lift_rate);
        c.check(j+0x268,history.walk.distance);
        if(riding_pose.form.type==3) {
            c.check(j+0x2d4,history.dirt.duration);
            for(unsigned i=0;i<2;++i)c.check(j+0x2cc+4*i,history.dirt.leg[i].reach);
        }
        for(unsigned i=0;i<2;++i) {
            c.check(j+0x20+4*i,history.feet[i].phase);
            c.check(j+0x2b8+4*i,history.feet[i].time);
            c.check(j+0x120+12*i,history.walk.boots[i]);
            c.check(j+0xa8+24*i,history.arms.velocity[i]);
            c.check(j+0x1c4+4*i,history.arms.elbow_velocity[i]);
            c.check(j+0x1cc+4*i,history.shank_rate[i]);
            c.check(j+0x1dc+4*i,history.knee_spread.velocity[i]);
            c.check(j+0x1d4+4*i,history.heel_rate[i]);
            c.check(j+0xd8+24*i,history.boots[i]);
        }
    });
    ref.add_probe(0x3bb018,[&](Ee& e){
        if(sim.active || e.r32(e.g32(29)+0x990)!=j)return;
        c.check(j+8,controls.last);
        c.check(j+0x28,controls.brake);
        c.check(j+0x2c,controls.clutch);
        c.check(j+0x2c0,controls.release_brake);
        c.check(j+0x2c4,controls.release_clutch);
        for(unsigned k:{0xe8,0xec,0xf0,0xf4})c.check(j+0x310+k,riding_pose.pose.at(k));
    });
    unsigned sweeps=0,wall_hits=0,clips=0;
    std::optional<V3> unstaged;
    const auto edges=fall::walls::runway_edges(field.walls);
    fall::clearance::Clearance sweep;
    ref.add_probe(0x3bb810,[&](Ee& e){
        if(e.a(0)!=j)return;
        c.check(j+0x1e8,history.pitch);
        c.check(j+0x1ec,history.limit);
        c.check(j+0x1f0,history.torso_length);
        c.check(j+0x1d68,unsigned(torso.mode));
        if(!sim.active)c.check(j+0xc4c,unsigned(history.hint));
        // Isolate the rider-only contact. Translate both sweeps to straddle a
        // listed wall for this one call. Leave the motorcycle collision solver,
        // fall request, clipped velocity, descriptor and launch untouched.
        if(wall && !wall_hits && torso.mode==0) {
            const auto model=rider.check_wall(bike,rig,[](auto&,auto,auto&){});
            const V3 p=c.vec(b+0x8f4);
            const F reach=f(100);
            std::vector<fall::walls::Edge> list;
            edges({p.x-reach,p.z-reach,p.x+reach,p.z+reach},history.hint,list);
            const auto move=model.head_world-model.peg_world;
            for(const auto& edge:list) {
                const F dx=edge.b.x-edge.a.x,dz=edge.b.z-edge.a.z;
                if(!(dz*move.x<dx*move.z))continue;
                const auto mid=(model.peg_world+model.head_world)*F(.5f);
                const F x=p.x+((edge.a.x+edge.b.x)*F(.5f)-mid.x);
                const F z=p.z+((edge.a.z+edge.b.z)*F(.5f)-mid.z);
                unstaged=p;
                e.w32(b+0x8f4,x.bits);e.w32(b+0x8fc,z.bits);
                bike.state.put(0x7f0,x);bike.state.put(0x7f8,z);
                m.velocity={-dz,f(1),dx};
                e.w32(j+0x6c,m.velocity.x.bits);
                e.w32(j+0x70,m.velocity.y.bits);
                e.w32(j+0x74,m.velocity.z.bits);
                break;
            }
        }
        sweep=rider.check_wall(bike,rig,edges);
    });
    ref.add_probe(0x3bbc2c,[&](Ee& e){
        const u32 sp=e.g32(29);
        if(e.r32(sp+0x4f0)!=j)return;
        ++sweeps;
        c.check(sp+0x50,sweep.peg_world.x);
        c.check(sp+0x54,sweep.peg_world.z);
        c.check(sp+0x110,sweep.head_world.x);
        c.check(sp+0x114,sweep.head_world.z);
        c.check(sp+0x1d0,sweep.detector.radius[0]);
        c.check(sp+0x404,u32(sweep.detector.hint));
        c.check(sp+0x234,unsigned(sweep.hit));
        if(sweep.hit) {
            ++wall_hits;
            if(sweep.clipped)++clips;
            c.check(sp+0x204,sweep.detector.time[0]);
            c.check(sp+0x270,sweep.detector.plane[0].normal);
            c.check(sp+0x280,sweep.detector.plane[0].d);
        }
    });
    ref.add_probe(0x3bbd80,[&](Ee& e){
        if(e.r32(e.g32(29)+0x4f0)!=j)return;
        c.check(j+0x1d34,unsigned(sim.doll.clock.style));
        if(sweep.ran)c.check(j+0x6c,m.velocity);
        c.check(b+0x7a0,gt3r::rd32(bike.state.bytes,0x69c));
        if(unstaged) {
            e.w32(b+0x8f4,unstaged->x.bits);e.w32(b+0x8fc,unstaged->z.bits);
            bike.state.put(0x7f0,unstaged->x);bike.state.put(0x7f8,unstaged->z);
            unstaged.reset();
        }
    });
    ref.add_probe(0x3b1af4,[&](Ee& e){
        if(e.r32(e.g32(29)+0x990)!=j)return;
        if(seated)throw FormatError("Seated interval includes a fall at tick "+std::to_string(c.tick));
        ++launches;
        // Stage the same option before either implementation reads it.
        if(reduced)e.w32(j+0x3b28,1);
        rider.reduced=reduced;
        c.bones(j+0x590,rider.seated);
        c.check(j+0x324,m.origin);
        c.check(j+0x330,m.angles);
        c.check(j+0x6c,m.velocity);
        c.check(j+0x78,m.spin);
    });
    ref.add_probe(0x3e4c78,[&](Ee& e){
        if(e.g32(31)!=0x3bb7bc)return;
        ++samples;
        const F sample=sim.rising.time+F::raw(0x3c888888);
        c.check(e.g32(29)+0x1f0,sample);
        const auto rotations=fall::clip_rotations(clip,sample);
        for(int i=0;i<kNodes;++i)
            for(int k=0;k<9;++k)c.check(e.a(1)+64*i+16*(k/3)+4*(k%3),rotations[i].m[k]);
    });
    ref.add_probe(0x335fc8,[&](Ee& e){
        if(e.a(0)!=d)return;
        if(!launches)throw FormatError("Capture starts after separation");
        ++steps;
        fall::Scene scene;
        scene.locate(field.ground,sim.active?sim.origin:m.origin);
        c.check(j+0xc4c,u32(scene.hint));
        c.check(j+0xc2c,scene.ground.normal);
        c.check(j+0xc38,scene.ground.d);
        copy_bike();
        if(bike.state.read().half(0x69e)<=0)throw FormatError("Expected positive separation timer");
        rider.advance(bike,rig,rest,false,&field,&clip);
    });
    ref.add_probe(0x3bc610,[&](Ee&){
        if(steps==returns)return;
        substeps=sim.doll.substeps;
        c.after(sim);
        ++returns;
    });
    for(;c.tick<limit;++c.tick) {
        ref.call(0x2f2140,{Arg::ptr(race.conductor),Arg::integer(0)},50000000);
        if(c.bad)break;
    }
    if(!c.bad && (seated || through))c.bones(pair+0x6a0*ref.r32(pair+0xd40),rider.skeleton());
    std::cout<<"sweeps="<<sweeps<<" wall_hits="<<wall_hits<<" clips="<<clips<<' ';
    if(seated) {
        std::cout<<"track="<<track<<" slot="<<slot<<" placed="<<placed<<" form="<<riding_pose.form.type<<" riding="<<riding
                 <<" words="<<c.words<<" differences="<<c.bad<<'\n';
        return c.bad || riding!=limit;
    }
    std::cout<<"riding="<<riding<<" launches="<<launches<<" detached="<<steps<<" substeps="<<substeps
             <<" recovery="<<samples<<" words="<<c.words<<" differences="<<c.bad<<'\n';
    return c.bad || (wall && (wall_hits!=1 || clips!=1)) || !riding || launches!=1 || !steps || steps!=returns || (through && (riding+steps!=limit || sim.active)) || substeps!=((reduced || race.count>=3)?2u:3u);
} catch(const std::exception& ex) {
    std::cerr<<"ttfallcheck: "<<ex.what()<<'\n';
    return 1;
}
