// Exercise the original RaceCarParamSponsor and model callbacks in a
// live field. Stop before 4193F8 submits packets to the graphics system.
#include "tt_boundary.h"
#include "tt_rider.h"
#include "tt/bike_joints.h"
#include "tt/bike_detail.h"
#include "tt/bike_wheel.h"
#include "race/wheel_fx.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/formats/course/course_file.h"
#include "tt/bike_parameters.h"
#include "tt/bike_tire.h"
#include "tt/motorcycle.h"

namespace ttcheck {
// Exercise the race's per-view setup and the actual MDLS interpreter
// for command 07. The captured Tsukuba field supplies both vtables.
int bike_detail(Boundary& check,gt3r::Volume& volume,gt4r::db::SpecDb& db) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    using D=tt::BikeDetail;
    auto& e=check.ref;
    const u32 slot=check.race.entry(check.ram)+0x4840,car=e.r32(slot);
    constexpr u32 sp=0x82000,env=0x83000,context=0x83400,command=0x83501;
    struct End {};
    e.probe(0x2d4220,[&](Ee& cpu) {
        cpu.set32(29,sp);
        cpu.set32(3,slot);
        cpu.set32(20,sp+0x470);
        cpu.w32(sp+0x470,slot);
    });
    e.probe(0x2d42b0,[](Ee&){throw End{};});
    e.w32(sp+0x490,env);
    e.w32(context+0x14,car+0x1c);
    e.probe(0x4211b8,[&](Ee& cpu) {
        cpu.set32(18,command);
        cpu.set32(23,context);
    });
    int branch=-1;
    e.probe(0x421244,[&](Ee& cpu){branch=int(cpu.gpr[3].lo);throw End{};});
    e.hle(0x46be80,[](Ee&){},"Keep the supplied projection registers");
    e.hle(0x473178,[](Ee&){},"Keep the supplied viewport");
    auto run=[&](u32 pc) {
        try {e.call(pc);throw gt3r::FormatError("Detail switch ran past its stop");}
        catch(const End&) {}
    };
    for(float height:{-.25f,0.f,112.f,224.f,298.67f,432.125f,714.5f}) {
        for(int i=28;i<=31;++i)e.vf[i]={};
        e.vf[29][1]=F(1.f).bits;
        e.vf[20].fill(F(height).bits);
        e.vf[21]={};
        e.call(0x41a170,{Arg::flt(1.f)});
        const F span=F::raw(e.vf[2][1])-F::raw(e.vf[1][1]);
        check.difference("detail scale",0,0,D::scale(span,F(1.f)).bits,e.r32(0x585d50));
    }
    unsigned courses=0,requests=0;
    auto apply=[&](int forced,bool own,F limit) {
        e.w32(sp+0x484,forced);
        e.w32(sp+0x4a4,own?car:0);
        e.w32(env+0x54,limit.bits);
        run(0x2d4220);
        check.difference("detail force",0,0xbc,u32(forced),e.r32(car+0xbc));
        check.difference("detail limit",0,0xc0,D::threshold(limit,own).bits,e.r32(car+0xc0));
        ++requests;
    };
    auto choose=[&](F scale,F size,F depth,F limit,int forced,int count) {
        e.w32(0x585d50,scale.bits);
        for(int i=24;i<=27;++i)e.vf[i]={};
        e.vf[27][3]=depth.bits;
        for(int i=0;i<4;++i)e.w8(command+12+i,size.bits>>(8*i));
        e.w8(command+16,count);
        branch=-1;
        run(0x4211b8);
        ++check.step;
        check.difference("detail branch",count,0,D::level(D::projected(scale,size,depth),limit,forced,count),branch);
    };
    for(const auto& track:db.courses()) {
        const auto bytes=tt::require(volume,"crs/"+track.label);
        const auto file=gt4r::course::CourseFile::parse(bytes);
        const auto block=file.section(bytes,gt4r::course::kSlotEnv);
        F limit=F::raw(gt3r::rd32(block,0x54));
        for(int forced:{-1,0,1,2})for(bool own:{false,true}) {
            apply(forced,own,limit);
            const F cut=D::threshold(limit,own);
            for(int count:{1,2,3}) {
                for(F edge:{cut,cut*F::raw(0x3ea8f5c2)})
                    for(int offset:{-1,0,1})choose(F::raw(edge.bits+offset),F(1.f),F(1.f),cut,forced,count);
                for(float depth:{-3.f,0.f,1.f,8.f,22.f,60.f,250.f})
                    choose(F(721.2088f),F(3.f),F(depth),cut,forced,count);
            }
        }
        ++courses;
    }
    unsigned bikes=0,switches=0,draws=0,faces=0,treads=0;
    for(const auto& list:db.cars()) {
        const auto file=tt::require(volume,"car/open/"+list.model);
        auto detail=D::read(file);
        for(const auto& group:detail.switches)switches+=group.size();
        D::Parts parts;
        for(int lod=0;lod<detail.levels();++lod) {
            auto bike=tt::Motorcycle::read(file,{},0,lod,{},bikes%2);
            detail.append(parts,bike,lod);
            ++draws;
        }
        const auto full=detail.select({},gt3r::render::Mat4::identity(),{});
        if(!full.triangles || !detail.triangles[tt::Motorcycle::Chassis][0])
            throw gt3r::FormatError("Empty nearest motorcycle level "+list.model);
        for(int request=0;request<3;++request) {
            D::View view;
            view.forced=request;
            const auto chosen=detail.select(view,gt3r::render::Mat4::identity(),{});
            size_t triangles=0;
            for(int i=0;i<D::Count;++i) {
                const auto n=chosen.level[i];
                for(const auto& mesh:parts[i].meshes)if(mesh.lod==n)triangles+=mesh.indices.size()/3;
                if(i==tt::Motorcycle::Chassis || i==tt::Motorcycle::Front || i==tt::Motorcycle::Rear)
                    if(!detail.triangles[i][n])throw gt3r::FormatError("Empty motorcycle level "+list.model);
            }
            check.difference("detail triangles",bikes,request,chosen.triangles,triangles);
        }
        // Keep the static rim band once. Only the face changes on a
        // switch. Both variants must retain every draw of the still bike.
        auto indices=[](const tt::Motorcycle::Model& model,int level) {
            u32 n=0;
            for(const auto& m:model.meshes)if(m.lod==level)
                for(const auto& p:m.primitives)n+=p.index_count;
            return n;
        };
        for(int axle=0;axle<2;++axle) {
            auto& tire=parts[tt::Motorcycle::Front+axle];
            auto& rim=parts[D::FrontRim+axle];
            const u32 before[]={indices(rim,0),indices(rim,1),indices(rim,2)};
            auto images=tt::WheelPictures::split(file,axle,tire,rim,bikes%2);
            for(int k=0;k<3;++k) {
                const u32 face=indices(images.face,k),band=indices(rim,k);
                check.difference("fixed rim",axle,k,face+band,before[k]);
                check.difference("turning rim",axle,k,indices(images.turning,k)+band,before[k]);
                check.difference("turning tire",axle,k,indices(images.tread,k),indices(tire,k));
                check.difference("face image",axle,k,images.width[k]>0,face>0);
                if(face)++faces;
                if(indices(tire,k))++treads;
            }
        }
        ++bikes;
    }
    std::cout<<"courses="<<courses<<" requests="<<requests<<" branches="<<check.step
             <<" bikes="<<bikes<<" switches="<<switches<<" draws="<<draws<<" faces="<<faces<<" treads="<<treads
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

int bike_joints(Boundary& check,gt3r::Volume& volume,gt4r::db::SpecDb& db) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    using Point=tt::motion::BikeJoints::Point;
    auto& e=check.ref;
    tt::enable_rider_rotations(e);
    const u32 car=e.r32(check.race.entry(check.ram)+0x4840),sponsor=e.r32(car),model=car+0x18;
    const u32 b=e.r32(sponsor+4),f=b+0x104,p=e.r32(b+0x10),info=e.r32(e.r32(model)+0x10);
    if(!e.r32(info+0x60) || e.r32(sponsor)!=0x5d40f8)throw gt3r::FormatError("Expected TT race model");
    constexpr u32 rig=0x88000;
    struct Stop {};
    e.probe(0x41a9cc,[&](Ee& cpu){cpu.set32(18,model);cpu.set32(29,0x84000);});
    e.probe(0x41aa2c,[](Ee&){throw Stop{};});
    constexpr u32 show=0x89000,index=0x89100,desc=0x89200;
    e.probe(0x17939c,[](Ee& cpu){
        cpu.set32(17,rig);
        cpu.set32(18,show);
        cpu.set32(29,0x84000);
    });
    e.probe(0x179418,[](Ee&){throw Stop{};});
    e.probe(0x41d778,[](Ee&){throw Stop{};}); // after wheel spin, before surface and size
    e.hle(0x4193f8,[](Ee&){},"Skip display packets");
    std::array<std::array<u32,4>,4> body{};
    e.probe(0x41ba24,[&](Ee& cpu){std::copy_n(cpu.vf.begin()+28,4,body.begin());});
    u32 words=0,bikes=0,parked=0;
    const auto compare=[&](const char* name,u32 off,F value,u32 expected) {
        check.difference(name,bikes,off,value.bits,expected);
        ++words;
    };
    const auto point=[&](const char* name,u32 off,Point q) {
        for(F v:{q.x,q.y,q.z}) {
            compare(name,off,v,e.r32(model+off));
            off+=4;
        }
    };
    const auto callback=[&](u32 id,const tt::motion::BikeJoints::Matrix& m) {
        if(id==20 || id==22)e.call(0x4751fc);
        try {e.call(0x41d438,{Arg::ptr(model+4),Arg::integer(id)});}
        catch(Stop&) {if(id<48)throw;}
        for(u32 k=0;k<4;++k) {
            const auto& col=m.c[k];
            const u32 at=64*id+16*k;
            compare("callback x",at,col.x,e.vf[28+k][0]);
            compare("callback y",at+4,col.y,e.vf[28+k][1]);
            compare("callback z",at+8,col.z,e.vf[28+k][2]);
        }
    };
    const auto callbacks=[&](const tt::motion::BikeJoints::Parts& parts) {
        callback(20,parts.bars);
        callback(21,parts.slider);
        callback(48,parts.front);
        callback(22,parts.arm);
        callback(49,parts.rear);
    };
    const auto put=[&](u32 at,float x){e.w32(f+at,F(x).bits);};
    for(const auto& list:db.cars()) {
        const auto file=tt::require(volume,"car/open/"+list.model);
        const auto layout=tt::BikeRig::from_car(file);
        const auto params=tt::bike_parameters(tt::bike_spec(db,tt::stock_bike(db,list.label)),file);
        e.write_bytes(rig,tt::BikeRig::block(file));
        e.w32(info+0x60,rig);
        e.write_bytes(p,params.bytes);
        try {e.call(0x41a9cc);}
        catch(Stop&) {}
        const tt::motion::Input input{{{e.host_ptr(f,0x90c),0x90c}},{params.bytes},{},{},{}};
        for(int j=-3;j<=3;++j) {
            const float u=j*.4f;
            put(0x680,u);
            put(0x8fc,-u*.9f);
            put(0x470,j%2?.25f:0.f);
            for(u32 i=0;i<2;++i) {
                const u32 w=tt::motion::wheel_offset(i),k=i*4;
                const float h=input.params(0x324+0x74*i).host();
                put(w+0x94,h+u*.4f);
                put(0x838+k,h-u*.65f);
                put(w+0x24,u*4.85f);
                put(0x878+k,u*5.16f);
            }
            for(float t:{0.f,.125f,.5f,.75f}) {
                ++check.step;
                const auto out=tt::motion::bike_joints(layout,input,F(t));
                e.call(0x4751fc);
                e.call(0x41b900,{Arg::ptr(model),Arg::ptr(sponsor),Arg::integer(1),
                                 Arg::integer(0),Arg::integer(1),Arg::flt(t)});
                e.call(0x41b548,{Arg::ptr(model)});
                for(u32 k=0;k<4;++k) {
                    const auto& col=out.body.c[k];
                    compare("body",16*k,col.x,body[k][0]);
                    compare("body",16*k+4,col.y,body[k][1]);
                    compare("body",16*k+8,col.z,body[k][2]);
                    point("bars",0x1a0+16*k,out.bars.c[k]);
                    point("slider",0x1e0+16*k,out.slider.c[k]);
                    point("arm",0x220+16*k,out.arm.c[k]);
                }
                for(u32 i=0;i<2;++i) {
                    point("hub",0xac+0x78*i,out.wheels[i].position);
                    point("wheel",0xb8+0x78*i,out.wheels[i].angles);
                }
                callbacks(out.parts(layout));
                compare("fork travel",0xdc,out.fork_travel,e.r32(model+0xdc));
                compare("arm travel",0x154,out.arm_travel,e.r32(model+0x154));
            }
        }
        // 17939C selects the steering stop and stand points, then calls
        // the showroom sponsor's three-pass contact solver.
        for(bool parked_menu:{false,true}) {
            const auto menu=parked_menu?tt::require(volume,"car/menu/"+list.model):gt3r::Bytes{};
            const ByteSpan data=parked_menu?ByteSpan(menu):ByteSpan(file);
            const auto block=tt::BikeRig::block(data);
            const auto frame=tt::BikeRig::from_car(data);
            e.write_bytes(rig,block);
            try {e.call(0x41a9cc);}
            catch(Stop&) {}
            const auto stand=tt::Motorcycle::parked(frame,block);
            const auto fixed=tt::motion::showroom_joints(frame,F(stand.steer));
            e.w32(show,0x5d9c30);
            e.w32(index,desc);
            e.write_bytes(desc+0x600,params.bytes);
            e.call(0x424578,{Arg::ptr(show),Arg::ptr(index),Arg::ptr(info)});
            try {e.call(0x17939c);}
            catch(Stop&) {}
            const F deg=F::raw(0x42652ee0);
            compare("rise",12,F(stand.rise),e.r32(show+12));
            compare("shift",16,F(stand.shift),e.r32(show+16));
            compare("stand pitch",20,F(stand.pitch)*deg,e.r32(show+20));
            compare("stand lean",28,F(stand.lean)*deg,e.r32(show+28));
            compare("lock",32,F(stand.steer)*F(180.f)/F::raw(0x40490fda),e.r32(show+32));
            e.call(0x41b900,{Arg::ptr(model),Arg::ptr(show),Arg::integer(0),
                              Arg::integer(0),Arg::integer(1),Arg::flt(0.f)});
            e.call(0x41b548,{Arg::ptr(model)});
            point("parked front",0xac,fixed.wheels[0].position);
            point("parked rear",0x124,fixed.wheels[1].position);
            callbacks(fixed.parts(frame));
            ++parked;
        }
        ++bikes;
    }
    std::cout<<"bikes="<<bikes<<" parked="<<parked<<" joints="<<check.step<<" words="<<words
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// Compare both the load-time tire rewrite and the subsequent uniform
// draw scale. Keep the captured car's callbacks but supply fresh MDLS
// bytes, rig dimensions and the pointers the loader follows for each set.
int bike_wheels(Boundary& check,gt3r::Volume& volume,gt4r::db::SpecDb& db) {
    using gt3r::diff::Arg;
    using gt3r::ee::F;
    auto& e=check.ref;
    const u32 model=e.r32(check.race.entry(check.ram)+0x4840)+0x18;
    const u32 car=e.r32(model),info=e.r32(car+0x10);
    constexpr u32 rig=0x88000,tire=0x90000;
    tt::enable_rider_rotations(e);
    e.hle(0x4193f8,[](Ee&){},"Skip display packets");
    e.hle(0x46f0f8,[](Ee&){},"Skip draw state push");
    struct Scale {};
    e.probe(0x4756a8,[](Ee& cpu){if(cpu.g32(31)==0x41d798)throw Scale{};});
    u32 vertices=0,scales=0,bytes=0;
    e.probe(0x42583c,[&](Ee&){++vertices;});
    for(const auto& bike:db.cars())for(const char* path:{"car/open/","car/menu/"}) {
        const auto file=tt::require(volume,path+bike.model);
        const auto layout=gt4r::car::CarFile::parse(file);
        const auto block=tt::BikeRig::block(file);
        e.write_bytes(rig,block);
        e.w32(info+0x60,rig);
        for(unsigned i=0;i<2;++i) {
            ++check.step;
            const auto source=ByteSpan(file).subspan(layout.tire[i]);
            const auto h=gt4r::mdls::read_header(source);
            const auto fitted=tt::BikeWheel::fit(source,block,i);
            if(h.size>0x60000 || fitted.tire.size()!=h.size)throw gt3r::FormatError("Unexpected TT tire size");
            e.write_bytes(tire,source.first(h.size));
            e.w32(car+0x2c+i*4,tire);
            // Packet pointers are relative to the shape, other tables
            // relative to the whole set. Restore each after the call.
            std::vector<std::pair<u32,u32>> links;
            auto link=[&](u32 off,u32 base=0) {
                const auto value=e.r32(tire+off);
                links.emplace_back(off,value);
                if(value)e.w32(tire+off,tire+base+value);
                return value;
            };
            link(0x38);
            link(0x3c);
            for(u32 j=0;j<h.shapes;++j) {
                const u32 shape=link(h.shape_table+4*j);
                const u32 packets=e.r16(tire+shape+10);
                for(u32 k=0;k<packets;++k)link(shape+16+8*k,shape);
            }
            for(u32 j=0;j<h.models;++j)link(h.model_table+0x28*j+4);
            e.call(0x41e1e8,{Arg::ptr(car),Arg::integer(2*i)});
            for(auto [off,value]:links)e.w32(tire+off,value);
            const auto* expected=e.host_ptr(tire,h.size);
            for(u32 off=0;off<h.size;++off)if(fitted.tire[off]!=expected[off]) {
                check.difference("tire set",i,off,fitted.tire[off],expected[off]);
                break;
            }
            bytes+=h.size;
            try {
                e.call(0x41d438,{Arg::ptr(model+4),Arg::integer(48+i)});
                throw gt3r::FormatError("Missing motorcycle wheel scale");
            } catch(Scale&) {
                for(int k=0;k<3;++k) {
                    check.difference("wheel scale",i,4*k,F(fitted.rim_radius).bits,e.fpr[12+k]);
                    ++scales;
                }
            }
        }
    }
    std::cout<<"bike-wheels="<<check.step<<" bytes="<<bytes<<" vertices="<<vertices<<" scales="<<scales
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}

// The view chooses a blur mode before calling the model. Follow the
// sponsor through the tire and rim callbacks, stopping at texture I/O.
int wheel_turn(Boundary& check,gt3r::Volume& volume,gt4r::db::SpecDb& db) {
    using gt3r::diff::Arg;
    using tt::WheelTurn;
    using F=WheelTurn::F;
    auto& e=check.ref;
    const u32 slot=check.race.entry(check.ram)+0x4840,car=e.r32(slot),model=car+0x18;
    const u32 sponsor=e.r32(car),b=e.r32(sponsor+4),f=b+0x104;
    const u32 env=e.r32(e.r32(e.r32(b+8)+4)+0x80);
    constexpr u32 sp=0x82000,image=0x84000,tex=0x84100,target=0x84200;
    struct End {};
    auto stop=[](Ee&){throw End{};};
    auto run=[&](u32 pc,std::initializer_list<Arg> args={}) {
        try {e.call(pc,args);throw gt3r::FormatError("Wheel callback passed stop");}
        catch(const End&) {}
    };
    e.w32(sp+0x20,slot);
    e.probe(0x2d468c,[&](Ee& cpu){
        cpu.set32(16,16);
        cpu.set32(22,sp+0x20);
        cpu.set32(29,sp);
    });
    e.probe(0x2d46b4,stop);
    u32 chosen=0;
    e.probe(0x2d4738,[&](Ee& cpu){
        cpu.set32(16,chosen);
        cpu.set32(22,sp+0x20);
        cpu.set32(29,sp);
    });
    e.probe(0x2d4754,stop);
    for(bool own:{false,true})for(bool enabled:{false,true}) {
        e.w32(sp+0x4a4,own?car:0);
        e.w32(sp+0x488,enabled);
        run(0x2d468c);
        chosen=e.g32(16);
        run(0x2d4738);
        check.difference("wheel mode",own,enabled,u32(WheelTurn::mode(enabled,own)),e.g32(5));
    }
    unsigned speeds=0;
    for(const auto& track:db.courses()) {
        const auto bytes=tt::require(volume,"crs/"+track.label);
        const auto file=gt4r::course::CourseFile::parse(bytes);
        const auto block=file.section(bytes,gt4r::course::kSlotEnv);
        const F time(gt3r::race::WheelEnv::parse(block).blur_time);
        e.w32(env+0xea0,gt3r::rd32(block,0xea0));
        for(u32 i=0;i<2;++i)for(float fraction:{0.f,.15f,.5f,.9375f})for(float delta:{-4.f,-.05f,0.f,1.f}) {
            e.w32(f+0x470,F(fraction).bits);
            e.w32(f+0x878+4*i,F(3.1f).bits);
            e.w32(f+tt::motion::wheel_offset(i)+0x24,F(3.1f+delta).bits);
            const tt::motion::Record state{{e.host_ptr(f,0x90c),0x90c}};
            const F speed=WheelTurn::degrees(state,i,time);
            e.call(0x37b930,{Arg::ptr(sponsor),Arg::integer(i*2)});
            check.difference("wheel degrees",i,speeds++,speed.bits,e.fpr[0]);
        }
    }
    // Supply the projected coordinates after VU division. Run the
    // displacement, exponential and per-wheel history in the original.
    const u32 wheel=model+0xac;
    e.probe(0x41c248,[&](Ee& cpu){cpu.set32(17,wheel);cpu.set32(29,sp);});
    e.probe(0x41c28c,stop);
    e.probe(0x41d014,stop);
    e.probe(0x419f54,stop);
    // Observe each source angle in the generated four-pass picture.
    // The GS surface, texture bindings and drawing calls have no host side effects.
    for(u32 pc:{0x473228,0x104ba8,0x104a28,0x104a38,0x104b10,0x104c88,0x467728,0x46ac48,
                0x478c98,0x470478,0x477e30,0x472268,0x473df0,0x104d10,0x474318,0x472628})
        e.hle(pc,[](Ee&){},"Skip wheel graphics I/O");
    std::vector<u32> turns;
    e.hle(0x419a78,[&](Ee& cpu){turns.push_back(cpu.fpr[12]);},"Record rim angle");
    e.probe(0x419e28,stop);
    e.w32(image+0x18,tex);
    u32 samples=0,prepared=0,treads=0;
    for(float x:{0.f,1.f/1024,.0135f,.1f,2.f})for(float y:{-.012f,0.f,.31f}) {
        const F dx(x),dy(y),attenuation=WheelTurn::falloff(dx,dy);
        e.w32(wheel+0x34,0);
        e.w32(wheel+0x38,0);
        e.w32(sp,dx.bits);
        e.w32(sp+4,dy.bits);
        run(0x41c248);
        const auto gain=F::raw(e.fpr[0]);
        check.difference("wheel falloff",0,0,attenuation.bits,e.fpr[0]);
        check.difference("wheel history",0,0,dx.bits,e.r32(wheel+0x34));
        check.difference("wheel history",0,4,dy.bits,e.r32(wheel+0x38));
        for(bool own:{false,true})for(bool enabled:{false,true})for(u32 i=0;i<2;++i) {
            const auto mode=WheelTurn::mode(enabled,own);
            for(float sign:{1.f,-1.f})for(u32 bits:{0u,0x409ffffeu,0x409fffffu,0x40a00000u,
                                                    0x40a00001u,0x40a00002u,0x42d60000u}) {
                const F input=F::raw(bits)*F(sign);
                const auto pick=WheelTurn::select(mode,input,attenuation);
                const F speed=enabled?(own?input*gain:input):F{};
                e.w32(model+0xd0+i*0x78,speed.bits);
                run(0x41cfb0,{Arg::ptr(model),Arg::integer(i*2)});
                check.difference("tread list",i,bits,pick.tread,e.g32(4));
                const u32 face=model+0xc,index=i?9:3;
                e.w32(face+8,u32(mode));
                e.w32(face+0x24,2*i);
                run(0x419e88,{Arg::ptr(face),Arg::integer(index)});
                check.difference("face set",i,bits,index+pick.face,e.g32(5));
                check.difference("face blur",i,bits,pick.radians.bits,e.g32(18)?e.fpr[20]:0);
                prepared+=pick.face;
                treads+=pick.tread;
                if(e.g32(18)) {
                    turns.clear();
                    e.w32(tex,((check.step%3)+5)<<26);
                    run(0x419bd0,{Arg::ptr(target),Arg::ptr(image),Arg::integer(16),Arg::flt(F::raw(e.fpr[20]).host())});
                    if(turns.size()!=8)throw gt3r::FormatError("Unexpected rim sample count");
                    const auto angles=gt3r::race::rim_blur_angles(pick.radians.host(),false);
                    for(u32 j=0;j<4;++j) {
                        check.difference("base angle",i,j,0,turns[2*j]);
                        check.difference("offset angle",i,j,F(angles[j]).bits,turns[2*j+1]);
                    }
                    samples+=turns.size();
                }
                ++check.step;
            }
        }
    }
    std::cout<<"wheel-turn="<<check.step<<" speeds="<<speeds<<" angles="<<samples
             <<" prepared="<<prepared<<" treads="<<treads<<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace ttcheck

