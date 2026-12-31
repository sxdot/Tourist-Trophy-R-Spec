#include "tt/motorcycle.h"
#include "tt/mod_bike.h"
#include "tt/bike_joints.h"
#include "tt/bike_wheel.h"
#include "base/ee_math.h"
#include "gt4r/race/posture_math.h"
#include "tt/bike_physics.h"
#include "formats/course/course_model.h"
#include "formats/model/build_cache.h"
#include "gt4r/formats/model/car_model.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tt {
using namespace gt4r;
using namespace gt3r::render;
namespace {
using Model = gt3r::scene::Model;

void bake(Model& model, const Mat4& frame) {
    for (auto& mesh : model.meshes) {
        const auto matrix = frame * Mat4::from(mesh.transform);
        const Vec3 o = matrix.transform_point({});
        for (auto& v : mesh.vertices) {
            auto& p = v.pos;
            auto& n = v.normal;
            const auto a = matrix.transform_point({p[0], p[1], p[2]});
            const auto b = matrix.transform_point({n[0], n[1], n[2]}) - o;
            p[0] = a.x;
            p[1] = a.y;
            p[2] = a.z;
            n[0] = b.x;
            n[1] = b.y;
            n[2] = b.z;
        }
        mesh.transform = Mat4::identity().m;
    }
}

Model part(mdls::Converted& set, const mdls::Options& opt, const std::string& name, bool frame_alpha) {
    gt3r::gtm1::Options o;
    o.node=opt.model;
    o.run.lod=opt.lod;
    o.run.texture_lod=opt.texture_list;
    o.program_alpha_test=true;
    o.weighted_reflection=true;
    o.frame_alpha_reflection=frame_alpha;
    o.gs_mip_levels=true;
    o.program_cull=true;
    o.node_fog=true;
    return set.build(o,name);
}

void wheels(std::vector<Motorcycle>& levels,ByteSpan data,const car::CarFile& file,unsigned axle,ByteSpan rig,
            int first,bool frame_alpha,gt3r::gtm1::SharedBuilds& shared) {
    const auto fitted=BikeWheel::fit(data.subspan(file.tire[axle]),rig,axle);
    mdls::Options opt;
    mdls::Converted tires(fitted.tire,opt.scene,&shared);
    opt.scene.outside_sets[mdls::kWheelFaceSlot]=mdls::kWheelFaceSet;
    opt.scene.wheel_face=0;
    mdls::Converted rims(data.subspan(file.wheel),opt.scene,&shared);
    for(size_t i=0;i<levels.size();++i) {
        opt.lod=first+int(i);
        opt.model=0;
        auto& tire=levels[i].parts[Motorcycle::Front+axle];
        tire=part(tires,opt,"tire",frame_alpha);
        levels[i].tire_meshes[axle]=tire.meshes.size();
        opt.model=axle*2;
        gt3r::course::append_model(tire,part(rims,opt,"rim",frame_alpha));
        // 41D728..41D794 draws both sets with uniform rim scale. Bake
        // the scale into the vertices, leaving the original normals intact.
        for(auto& mesh:tire.meshes)
            for(auto& v:mesh.vertices)
                for(auto& x:v.pos)x*=fitted.rim_radius;
        tire.compute_bounds();
    }
}
// A dial's place, with Z along its axis.
Mat4 dial(Vec3 at,Vec3 axis) {
    const Vec3 aside=std::fabs(axis.y)<.9f?Vec3{0,1,0}:Vec3{1,0,0};
    const Vec3 x=normalize(cross(aside,axis)),y=cross(axis,x);
    return Mat4::from({x.x,x.y,x.z,0,y.x,y.y,y.z,0,axis.x,axis.y,axis.z,0,at.x,at.y,at.z,1});
}
} // namespace

// Decode the moving pictures with the same MDLS programs as the still
// wheel. A rim program names its own face per axle and detail level.
// Reuse the fitted geometry, reflection weights and material state.
WheelPictures WheelPictures::split(ByteSpan painted,unsigned axle,const Model& tire,Model& rim,bool frame_alpha) {
    if(axle>1)throw FormatError("Unknown wheel axle");
    const auto file=car::CarFile::parse(painted);
    auto alternate=[&](const Model& still,bool face) {
        mdls::Options opt;
        if(face) {
            opt.model=2*axle;
            opt.scene.outside_sets[mdls::kWheelFaceSlot]=mdls::kWheelFaceSet+1;
            opt.scene.wheel_face=1;
        } else {
            opt.model=0;
            opt.texture_list=1;
        }
        mdls::Converted src(painted.subspan(face?file.wheel:file.tire[axle]),opt.scene);
        Model alt;
        int level=-1;
        for(const auto& mesh:still.meshes)if(mesh.lod!=level) {
            opt.lod=level=mesh.lod;
            gt3r::course::append_model(alt,part(src,opt,"turning",frame_alpha));
        }
        if(alt.meshes.size()!=still.meshes.size())throw FormatError("Mismatched wheel variants");
        for(size_t k=0;k<alt.meshes.size();++k) {
            auto& m=alt.meshes[k];
            const auto& src=still.meshes[k];
            if(m.primitives.size()!=src.primitives.size())throw FormatError("Mismatched wheel draws");
            auto primitives=std::move(m.primitives);
            m=src;
            for(size_t i=0;i<primitives.size();++i)m.primitives[i].texture=primitives[i].texture;
        }
        alt.compute_bounds();
        return alt;
    };
    WheelPictures out;
    out.tread=alternate(tire,false);
    out.turning=alternate(rim,true);
    out.face=rim;
    for(size_t k=0;k<rim.meshes.size();++k) {
        auto& fixed=rim.meshes[k];
        auto& face=out.face.meshes[k];
        auto& turn=out.turning.meshes[k];
        size_t both=0,changing=0;
        for(size_t i=0;i<fixed.primitives.size();++i) {
            const auto a=fixed.primitives[i].texture,b=turn.primitives[i].texture;
            // GTM1 names each picture by its source set and index. The
            // wheel callback changes only its face pictures. A fully
            // modeled wheel can use the same pictures on every draw.
            if(a<0 || b<0 || rim.textures.at(a).name==out.turning.textures.at(b).name) {
                fixed.primitives[both++]=fixed.primitives[i];
                continue;
            }
            auto& width=out.width.at(fixed.lod);
            const auto w=rim.textures.at(a).width;
            if(width && width!=w)throw FormatError("Inconsistent rim face dimensions");
            width=w;
            face.primitives[changing]=face.primitives[i];
            turn.primitives[changing++]=turn.primitives[i];
        }
        fixed.primitives.resize(both);
        face.primitives.resize(changing);
        turn.primitives.resize(changing);
    }
    auto used=[](const auto& mesh){return !mesh.primitives.empty();};
    rim=gt3r::scene::extract(rim,used);
    out.face=gt3r::scene::extract(out.face,used);
    out.turning=gt3r::scene::extract(out.turning,used);
    return out;
}

// 41E698, 33A624 and 41DC30. CAR4's three-character name gives
// both the graphic family and the factory number. Zero is the blank
// plate on a new bike, -1 keeps the factory number, 101..104 are awards.
std::string Motorcycle::plate(ByteSpan file,int number) {
    const auto at=size_t(car::CarFile::parse(file).info)+0x64;
    if(at+3>file.size())throw FormatError("Missing motorcycle number tag");
    if(!file[at])return {};
    std::string tag(reinterpret_cast<const char*>(file.data()+at),3);
    if(tag[0]<'s' || tag[0]>'v' || tag[1]<'0' || tag[1]>'9' || tag[2]<'0' || tag[2]>'9')
        throw FormatError("Invalid motorcycle number tag");
    if(number>=0 && number<=104) {
        if(number>=100) {
            tag[0]='w';
            number-=100;
        }
        tag[1]=char('0'+number/10);
        tag[2]=char('0'+number%10);
    }
    return "decken/"+tag;
}

// Bind the supplied Tex1 as MDLS's outside set 1 (0x50 01).
// The retail bike bodies have a single list. Extend its table in a
// transient model without modifying the data used for paint or wheels.
static Bytes numbered_body(ByteSpan set,ByteSpan texture,unsigned palette) {
    const auto h=mdls::read_header(set);
    if(h.texture_lists!=1 || !h.texture_sets || h.texture_sets>=255 ||
       texture.size()<0x30 || !gt3r::has_magic(texture,"Tex1") ||
       gt3r::read_le<u32>(texture,0xc)>texture.size())
        throw FormatError("Invalid motorcycle plate");
    const auto list=gt3r::read_le<u32>(set,h.texture_table);
    if(size_t(list)+4*h.texture_sets>h.size)throw FormatError("Invalid motorcycle texture set");
    Bytes out(set.begin(),set.begin()+h.size);
    const auto at=u32(out.size());
    out.insert(out.end(),set.begin()+list,set.begin()+list+4*h.texture_sets);
    const auto last=out.size();
    out.resize((last+4+0x7f)&~size_t(0x7f));
    const auto image=out.size();
    gt3r::write_le(out,last,u32(image));
    out.insert(out.end(),texture.begin(),texture.end());
    // 41AA38 -> 466CA0. A light digit and a dark digit use the same
    // texels. Only this external set changes CLUT, not the bike paint.
    if(palette) {
        const auto variants=gt3r::gtm1::paint_variants(texture);
        if(palette<variants.size())for(const auto& c:variants[palette].clut) {
            const size_t reg=gt3r::read_le<u32>(texture,0x18)+size_t(c.texture)*0x28;
            if(reg+8>texture.size())throw FormatError("Invalid number plate palette");
            constexpr u64 mask=(u64(0x3fff)<<37)|(u64(15)<<51)|(u64(31)<<56);
            const u64 bits=(u64(c.cbp)<<37)|(u64(c.cpsm)<<51)|(u64(c.csa)<<56);
            gt3r::write_le(out,image+reg,(gt3r::read_le<u64>(texture,reg)&~mask)|bits);
        }
    }
    gt3r::write_le(out,h.texture_table,at);
    gt3r::write_le(out,0x10,u32(out.size()));
    gt3r::write_le(out,0x1c,u16(h.texture_sets+1));
    return out;
}

Motorcycle Motorcycle::read(ByteSpan file, ByteSpan paint, unsigned color, int lod,ByteSpan plate_texture,bool frame_alpha) {
    return std::move(levels(file,paint,color,lod,1,plate_texture,frame_alpha).front());
}

std::vector<Motorcycle> Motorcycle::levels(ByteSpan file, ByteSpan paint, unsigned color, int first,int count,
                                           ByteSpan plate_texture,bool frame_alpha) {
    const auto car = car::CarFile::parse(file);
    const auto block = BikeRig::block(file);
    Motorcycle m;
    m.rig = BikeRig::from_car(file);
    m.stand = parked(m.rig, block);
    const auto painted = gt4r::car::painted_file(file, paint, color);
    const ByteSpan bytes = painted;
    if(const auto own=mods::body(file)) {
        // A mod's own body. Its parts are modeled where they rest, so
        // take each one's rest pose off to move it like the disc's.
        const auto rest=m.transforms();
        constexpr std::pair<Part,mods::Piece> pieces[]={{Chassis,mods::Piece::Chassis},{Bars,mods::Piece::Bars},
            {Slider,mods::Piece::Fork},{Arm,mods::Piece::Swingarm},{Front,mods::Piece::FrontWheel},{Rear,mods::Piece::RearWheel}};
        std::vector<Motorcycle> out(size_t(count),m);
        // Its own parts have one level. The disc's wheels keep theirs.
        auto& first_level=out.front();
        const auto place=[&](Model& model,Part p) {
            bake(model,affine_inverse(rest[p]));
            model.compute_bounds();
        };
        for(const auto& [p,piece]:pieces) {
            if(!own->has(piece))continue;
            first_level.parts[p]=own->model(piece,color);
            place(first_level.parts[p],p);
        }
        gt3r::gtm1::SharedBuilds shared;
        for(unsigned axle=0;axle<2;++axle) {
            if(own->has(axle?mods::Piece::RearWheel:mods::Piece::FrontWheel))
                first_level.tire_meshes[axle]=first_level.parts[Front+axle].meshes.size();
            else wheels(out,bytes,car,axle,block,first,frame_alpha,shared);
        }
        if(own->dash) {
            first_level.dash=own->dash;
            const auto& pivot=own->def.rig.at("pivot");
            for(size_t i=0;i<first_level.gauges.size();++i) {
                const auto& n=i?own->dash->speed:own->dash->tach;
                if(n.points.empty())continue;
                auto& g=first_level.gauges[i];
                g.parent=n.bars?Bars:Chassis;
                // The .glb faces +Z from the ground, the bike -Z from its swingarm's pivot.
                g.pivot=affine_inverse(rest[g.parent])*
                    dial({pivot[0]-n.pivot[0],n.pivot[1]-pivot[1],pivot[2]-n.pivot[2]},{-n.axis[0],n.axis[1],-n.axis[2]});
                g.inverse=affine_inverse(g.pivot);
                auto& needle=first_level.parts[Gauge0+i];
                needle=own->needle(i!=0,color);
                place(needle,g.parent);
            }
            for(size_t side=0;side<2;++side) {
                first_level.lit[side]=own->lit(side!=0,color);
                place(first_level.lit[side],side?Bars:Chassis);
            }
            first_level.instruments(0,0,0,true);
        }
        return out;
    }
    ByteSpan set=bytes.subspan(car.body);
    Bytes numbered;
    int external=-1;
    if(!plate_texture.empty()) {
        external=mdls::read_header(set).texture_sets;
        numbered=numbered_body(set,plate_texture,gt3r::read_le<u8>(bytes,size_t(car.info)+0x67));
        set=numbered;
    }
    m.script=mdls::Script::parse(set);
    m.instruments(0,0,0,true);
    const auto reads=m.script.empty()?mdls::RegisterReads{}:mdls::register_reads(set,0);
    if(reads.turns.size()>m.gauges.size()) throw FormatError("Too many motorcycle instrument pivots");
    for(size_t i=0;i<reads.turns.size();++i) {
        const auto& t=reads.turns[i];
        if(t.op!=0x48 || size_t(t.cell)+4>m.script_state.registers.size())
            throw FormatError("Invalid motorcycle gauge turn");
        auto& g=m.gauges[i];
        g.cell=t.cell;
        g.pivot=Mat4::from(t.pivot);
        g.inverse=affine_inverse(g.pivot);
    }
    std::vector<Motorcycle> out(size_t(count),m);
    // Pictures several sets use. A converted set is held only while its own
    // part is built: together they are many times the size of the bike.
    gt3r::gtm1::SharedBuilds shared;
    auto body = [&](int id,int callback,int cell=-1,int brake=0) {
        mdls::Options opt;
        opt.model = 0;
        opt.scene.resolve_callbacks = true;
        opt.scene.only_inside = callback;
        opt.scene.turned=cell;
        opt.scene.registers=m.script_state.registers;
        opt.scene.outside_sets[1]=external;
        auto& values = opt.scene.callback_values;
        if (callback < 0) values[0] = values[20] = values[22] = -1;
        if (callback == 20) values[21] = -1; // nested inside the fork
        if (callback == 0) values[0] = brake;
        mdls::Converted converted(set,opt.scene,&shared);
        for (int i = 0; i < count; ++i) {
            opt.lod = first + i;
            auto& to = out[size_t(i)].parts[size_t(id)];
            if (!to.meshes.empty()) continue;
            const auto model = part(converted, opt, "body",frame_alpha);
            to = gt3r::scene::extract(model, [](const auto&) { return true; });
        }
    };
    body(Chassis,-1);
    body(Bars,20);
    body(Slider,21);
    body(Arm,22);
    // Callback 0 selects one of two lens draws. Some models supply
    // only the lit branch, with a permanent lens in the chassis.
    body(Tail,0);
    body(Brake,0,-1,1);
    for(size_t i=0;i<reads.turns.size();++i) {
        const int id=Gauge0+int(i);
        body(id,-1,m.gauges[i].cell);
        bool fork=false;
        for(auto& level:out)if(level.parts[size_t(id)].meshes.empty()) {
            level.gauges[i].parent=Bars;
            fork=true;
        }
        if(fork) body(id,20,m.gauges[i].cell);
    }
    if(!m.script.empty()) for(auto& level:out)level.instruments(0,0,0,true);
    for(unsigned axle=0;axle<2;++axle)wheels(out,bytes,car,axle,block,first,frame_alpha,shared);
    return out;
}

// GT4Model::CarModel's host table 600188. The RPM and speed getters
// (41D258 and 41D268) read the sponsor's integer display RPM (37BB58)
// and metres/second (37BB80). Each body script supplies its own stop,
// angle range and axis. Draws already have their pivot baked into them.
void Motorcycle::instruments(float rpm, float speed, float brake, bool reset) {
    if(dash) {
        const mods::Dash::Reading now{.rpm=int(rpm),.speed=speed};
        const std::array degrees{dash->tach_degrees(now),dash->speed_degrees(now)};
        for(size_t i=0;i<gauges.size();++i) {
            auto& g=gauges[i];
            g.degrees=degrees[i];
            // About the dial's axis, which the pivot turns to Z.
            g.transform=g.pivot*gt3r::render::rotate_z(g.degrees*std::numbers::pi_v<float>/180)*g.inverse;
        }
        return;
    }
    if(script.empty())return;
    if(reset)script_state=mdls::ScriptState(script);
    auto& s=script_state;
    // The model reads last tick's sponsor, then the sponsor updates.
    // Prime from the current sample on a seek, spawn or relocation.
    auto latch=[&] {
        s.set_host_f(script.host_cell("engineRPM"),std::trunc(rpm));
        s.set_host_f(script.host_cell("speed"),speed);
        s.set_host_f(script.host_cell("brake"),brake);
    };
    if(reset)latch();
    auto run=[&](int entry) {
        if(entry>=0 && !mdls::run_script(script,entry,s)) throw FormatError("Motorcycle instrument script failed");
    };
    if(reset)for(const auto& e:script.models)run(e.setup);
    for(const auto& e:script.models)run(e.tick);
    for(const auto& e:script.models)run(e.draw);
    latch();
    for(auto& g:gauges) {
        if(g.cell<0)continue;
        const auto c=u32(g.cell);
        g.degrees=s.register_f(c);
        const auto r=mdls::register_turn(g.degrees,s.register_f(c+1),s.register_f(c+2),s.register_f(c+3));
        g.transform=g.pivot*Mat4::from(r)*g.inverse;
    }
}

std::array<Mat4, Motorcycle::Count> Motorcycle::transforms(const motion::BikeJoints& joints) const {
    const auto q=joints.parts(rig);
    using motion::render_matrix;
    std::array<Mat4,Count> parts{Mat4{},render_matrix(q.bars),render_matrix(q.slider),
                                render_matrix(q.arm),render_matrix(q.front),render_matrix(q.rear)};
    for(size_t i=0;i<gauges.size();++i)parts[Gauge0+i]=parts[gauges[i].parent]*gauges[i].transform;
    return parts;
}

std::array<Mat4, Motorcycle::Count> Motorcycle::transforms(float steer) const {
    return transforms(motion::showroom_joints(rig,gt3r::ee::F(steer)));
}

// 179300 -> 41E548 / 424A38. When the two stand references
// coincide the rear contact is the third support. With a paddock stand
// the two references support the rear frame and the bars stay straight.
Motorcycle::Stand Motorcycle::parked(const BikeRig& bike, ByteSpan rig) {
    namespace ee=gt3r::ee;
    using ee::F;
    using Point=motion::BikeJoints::Point;
    const motion::Record d{rig};
    const Point a{d(0x60),d(0x64),d(0x68)},b{d(0x6c),d(0x70),d(0x74)};
    const bool side=a.x==b.x && a.y==b.y && a.z==b.z;
    const F steer=side && !(d.word(0)&1)?d(a.x<F{}?0x30:0x2c):F{};
    const auto joints=motion::showroom_joints(bike,steer);
    F pitch{},lean{},rise{},shift{};
    // 4248E8 reads the loaded radius and half section from the
    // showroom sponsor. Both contact points move with the last tilt.
    const auto contact=[&](unsigned i) {
        const auto& axle=joints.wheels[i].position;
        const F half=d(0x50+12*i)*F(.5f);
        const F ring=d(0x4c+12*i)-F(20.f)*F::raw(0x38d1b715)-half;
        return Point{ee::sin(lean)*half,axle.y-ee::cos(pitch)*ring-ee::cos(lean)*half,
                     axle.z-ee::sin(pitch)*ring};
    };
    // 424A38 uses the front contact and two stand points, or the
    // rear contact when the two stand points coincide.
    for(int i=0;i<3;++i) {
        const auto front=contact(0),rear=contact(1);
        const auto& last=side?rear:b;
        const Point v{front.x-a.x,front.y-a.y,front.z-a.z};
        const Point w{last.x-a.x,last.y-a.y,last.z-a.z};
        const F x=v.y*w.z-v.z*w.y,y=v.z*w.x-v.x*w.z,z=v.x*w.y-v.y*w.x;
        F norm=ee::rsqrt(F(1.f),(x*x+y*y)+z*z);
        if(y<F{})norm=-norm;
        const Point n{x*norm,y*norm,z*norm};
        lean=-posture::asin(n.x);
        pitch=posture::atan2(n.z,n.y);
        rise=-((n.x*a.x+n.y*a.y)+n.z*a.z)-F::raw(0x3c23d70a);
        shift=-(front.z+rear.z)*F(.5f);
    }
    return {rise.host(),shift.host(),(-pitch).host(),(-lean).host(),steer.host()};
}
Mat4 Motorcycle::Stand::matrix() const {
    return translate({0,rise,shift}) * rotate_z(lean) * rotate_x(pitch);
}

Motorcycle::Model Motorcycle::display() && {
    Model out;
    const auto frame = transforms(stand.steer);
    const auto placement = stand.matrix();
    for (int i = 0; i < Brake; ++i) {
        bake(parts[i], placement * frame[i]);
        gt3r::course::append_model(out, std::move(parts[i]));
    }
    if(dash) {
        mods::Dash::Shown shown;
        dash->show({},shown);
        for(size_t side=0;side<lit.size();++side) {
            const auto& on=side?shown.bars:shown.chassis;
            auto part=gt3r::scene::extract(lit[side],[&](const auto& m) {return std::find(on.begin(),on.end(),m.node)!=on.end();});
            for(auto& mesh:part.meshes)mesh.node=-1;
            bake(part,placement*frame[side?Bars:Chassis]);
            gt3r::course::append_model(out,std::move(part));
        }
    }
    out.compute_bounds();
    return out;
}
} // namespace tt
