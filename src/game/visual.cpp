#include "game/visual.h"
#include "tt/mod_bike.h"
#include "tt/race_session.h"
#include "game/catalog.h"
#include "race/cinema_scene.h"
#include "gt4r/race/light_model.h"
#include "tt/bike_cues.h"
#include "tt/bike_meter.h"
#include "gt4r/formats/model/mdls.h"
#include "tt/bike_joints.h"
#include "gt4r/formats/model/car_model.h"
#include "race/wheel_fx.h"
#include <cstdlib>
#include "base/log.h"
#include "platform/render_scale.h"
#include "tt/rider_dimensions.h"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace tt::game {
using namespace render;
using gt3r::ByteSpan;
using gt3r::FormatError;
using gt3r::u32;
namespace mdls=gt4r::mdls;
namespace {
constexpr float rad=std::numbers::pi_v<float>/180;
using motion::Fields;

namespace lighting {
namespace race=gt4r::race;
namespace course=gt4r::course;
namespace scene=gt3r::scene;
#include "course_lighting.inc"

// US 34DB48 sets C0 and C1 for the same MDLS draw passes as GT4R.
// The constant rows on individual materials must stay independent.
void reflections(Motorcycle& bike,const CourseScene& track) {
    auto env=track.section(course::kSlotEnv);
    if(env.size()<0x38)return;
    const float c0=gt3r::read_le<float>(env,0x34);
    const float c1=c0*gt3r::read_le<float>(env,0x30);
    for(auto& part:bike.parts)weigh_reflections(part,false,c0,c1);
}
}

Vec3 point(const Fields& s,u32 a) {return {s.get(a),s.get(a+4),s.get(a+8)};}
int joint(const std::string& name) {
    for(int n=0;n<posture::kNodes;++n) if(name==posture::kNodeNames[n]) return n;
    throw FormatError("Invalid TT rider joint "+name);
}
}

Human::Human(GpuContext& gpu,gt3r::Vfs& vfs,const Outfit& kit,int lod,bool menu,u32 color) {
    const std::string prefix=menu?"rider/menu/":"rider/lod/";
    const auto preset=required(vfs,prefix+kit.suit);
    const RiderDimensions size(kit.height);
    rest=size.skeleton(menu && !size.fitted()?required(vfs,"rider/lod/"+kit.suit):preset);
    actual=rest;
    auto load=[&](ByteSpan set,const std::string& name,bool base,bool shadow=false) {
        mdls::Converted converted(set,mdls::Scene{});
        for(auto& part:gt4r::race::driver_parts(set)) {
            if(base && !kit.helmet.empty() && part.node==posture::kCranium) continue;
            if(base && !kit.gloves.empty() && (part.node==posture::kLHand || part.node==posture::kRHand))continue;
            gt3r::gtm1::Options o;
            o.node=int(part.model);
            o.run.lod=shadow?0:lod;
            o.program_alpha_test=true;
            o.program_cull=true;
            // GTM1's CPU reflection weighting splits triangles. The moving suit
            // needs the original packet vertices for its per-vertex weights.
            o.weighted_reflection=!part.skinned || part.node>=0;
            o.reflection=o.weighted_reflection;
            o.gs_mip_levels=true;
            std::vector<gt3r::gtm1::PacketRecipe> recipes;
            if(part.skinned && part.node<0)o.recipes=&recipes;
            auto model=converted.build(o,"rider/"+name);
            if(model.meshes.empty())continue;
            auto& p=parts.emplace_back();
            p.node=part.node;
            p.shadow=shadow;
            if(shadow)silhouette(model,color);
            p.gpu=std::make_unique<GpuModel>(gpu,model);
            if(!part.skinned)continue;
            p.bones=mdls::read_bones(set);
            p.palette.resize(p.bones.size());
            for(auto& bone:p.bones) {
                const int node=joint(bone.name);
                p.nodes.push_back(node);
                size.fit(node,bone.inverse_bind);
            }
            if(p.node<0) {
                p.meshes=std::move(model.meshes);
                if(p.meshes.size()!=1)throw FormatError("TT rider skin topology mismatch");
                p.skin.emplace(set,p.meshes[0],recipes);
                p.textures=std::move(p.gpu);
                p.gpu=std::make_unique<GpuModel>(gpu,*p.textures);
            }
        }
    };
    load(preset,kit.suit,true);
    for(const auto& part:{kit.helmet,kit.gloves,kit.boots,kit.pants})
        if(!part.empty()) load(required(vfs,prefix+part),part,false);
    load(required(vfs,"character/e3ridershadow.mdl"),"shadow",false,true);
}

Mat4 Human::bone(int node)const {
    return on_stage?stage.at(node):gt4r::race::node_matrix(actual[node]);
}
void Human::update(const std::map<std::string,Mat4>& nodes) {
    for(int i=0;i<posture::kNodes;++i) {
        auto it=nodes.find(posture::kNodeNames[i]);
        if(it!=nodes.end())stage[i]=it->second;
    }
    origin={};
    on_stage=true;
    dirty={true,true};
}

void Human::update(const RidingRecord& pose) {
    on_stage=false;
    actual=rest;
    auto local=pose;
    origin={pose.values[5].host(),pose.values[6].host(),pose.values[7].host()};
    local.values[5]=local.values[6]=local.values[7]={};
    solve_rider(actual,rider_targets(local,actual));
    dirty={true,true};
}

void Human::update(const posture::Skeleton& world) {
    on_stage=false;
    actual=world;
    // Keep skinning near the local origin, even after bike and rider
    // separate. Reapply the pelvis translation once when drawing.
    const auto p=world[posture::kPelvis].pos;
    origin={p.x.host(),p.y.host(),p.z.host()};
    for(auto& bone:actual.bone)bone.pos=bone.pos-p;
    dirty={true,true};
}

void Human::pose(bool shadow) {
    bool& moved=shadow?dirty.shadow:dirty.suit;
    bool& shaped=shadow?posed.shadow:posed.suit;
    if(!moved || (hold && shaped))return;
    for(auto& p:parts) if(p.skin && p.shadow==shadow) {
        for(size_t i=0;i<p.bones.size();++i) {
            const auto& b=p.bones[i];
            p.palette.at(b.index)=bone(p.nodes[i])*b.inverse_bind;
        }
        p.skin->apply(p.palette,p.meshes[0]);
        if(!p.gpu->update_geometry(p.meshes))throw FormatError("Unable to upload rider");
    }
    moved=false;
    shaped=true;
}
void Human::cast(Items& items,const Projection& projection) {
    if(projection.alpha<.005f)return;
    pose(true);
    for(const auto& p:parts)if(p.shadow)projection.draw(items,p.gpu.get(),translate(origin));
}

void Human::draw(Items& items,bool hide_head) {
    pose(false);
    for(const auto& p:parts) {
        if(p.shadow || (hide_head && p.node==posture::kCranium))continue;
        Mat4 at{};
        if(p.node>=0) {
            at=bone(p.node);
            for(size_t i=0;i<p.bones.size();++i)if(p.nodes[i]==p.node)at=at*p.bones[i].inverse_bind;
        }
        items.push_back({p.gpu.get(),translate(origin)*at,0});
    }
}

BikeVisual::BikeVisual(GpuContext& gpu,gt3r::Vfs& vfs,const Outfit& kit,ByteSpan car,ByteSpan colors,int paint,bool frame_alpha,const CourseScene* scene,bool menu,int number,bool tandem):
    human(gpu,vfs,kit,0,menu,shadow_color(scene)),track(scene) {
    if(!menu)detail=BikeDetail::read(car);
    auto levels=painted_levels(vfs,car,colors,paint,0,menu?1:detail.levels(),number,frame_alpha);
    model=std::move(levels[0]);
    if(tandem) {
        // 36A790..36A7FC selects just the shadow and the complete rear suit.
        Outfit rear;
        rear.suit="pdi_0016";
        rear.height=175;
        passenger=std::make_unique<Human>(gpu,vfs,rear,0,false,shadow_color(scene));
    }
    if(track || menu)shadow.load(gpu,car,model,shadow_color(track));
    if(track) {
        lighting::reflections(model,*track);
        lamps=BikeLamps::read(car);
        spark_points=motion::spark_points(car);
        auto& chassis=model.parts[Motorcycle::Chassis];
        chassis.compute_bounds();
        box_min={chassis.bounds_min[0],chassis.bounds_min[1],chassis.bounds_min[2]};
        box_max={chassis.bounds_max[0],chassis.bounds_max[1],chassis.bounds_max[2]};
        cameras=gt4r::race::read_camera_mounts(car);
        occluder.add(chassis,0);
        occluder.build();
    }
    if(menu) {
        for(int i=0;i<Motorcycle::Count;++i)if(!model.parts[i].meshes.empty())
            pieces[i]=std::make_unique<GpuModel>(gpu,model.parts[i]);
    } else {
        BikeDetail::Parts data;
        detail.append(data,model,0);
        for(int lod=1;lod<detail.levels();++lod) {
            auto level=std::move(levels[size_t(lod)]);
            if(track)lighting::reflections(level,*track);
            detail.append(data,level,lod);
        }
        if(track) {
            const auto env=track->section(gt4r::course::kSlotEnv);
            wheel_time=gt3r::race::WheelEnv::parse(env).blur_time;
            const auto painted=gt4r::car::painted_file(car,colors,unsigned(std::max(0,paint)));
            const auto own=mods::body(car);
            for(int i=0;i<2;++i) {
                // A mod's own wheel has no turning pictures. It just turns.
                if(own && own->has(i?mods::Piece::RearWheel:mods::Piece::FrontWheel))continue;
                const auto images=WheelPictures::split(painted,i,data[Motorcycle::Front+i],
                                                       data[BikeDetail::FrontRim+i],frame_alpha);
                auto& wheel=wheels[i];
                wheel.tread=std::make_unique<GpuModel>(gpu,images.tread);
                wheel.width=images.width;
                if(!images.face.meshes.empty()) {
                    wheel.face=std::make_unique<GpuModel>(gpu,images.face);
                    wheel.turning=std::make_unique<GpuModel>(gpu,images.turning);
                }
            }
        }
        for(int i=0;i<BikeDetail::Count;++i)if(!data[i].meshes.empty())
            pieces[i]=std::make_unique<GpuModel>(gpu,data[i]);
    }
    for(size_t side=0;side<lit_dash.size();++side)
        if(!model.lit[side].meshes.empty())lit_dash[side]=std::make_unique<GpuModel>(gpu,model.lit[side]);
    model.lit={};
    model.parts={};
    const auto info=gt3r::rd32(car,0x10);
    const auto n=gt3r::rd32(car,info+0x40),at=gt3r::rd32(car,info+0x44);
    if(n<21 || n>128 || at>car.size() || 32*n>car.size()-at) throw FormatError("Invalid TT cameras");
    mounts.assign(car.begin()+at,car.begin()+at+32*n);
}
size_t BikeVisual::Snapshot::size_bytes() const {
    return sizeof(*this)+sizeof(u32)*(script.registers.size()+script.second.size()+script.host.size());
}
BikeVisual::Snapshot BikeVisual::capture() const {
    return {model.script_state,model.gauges,brake_strength,braking,lit};
}
void BikeVisual::restore(const Snapshot& saved,const tt::race::Session& race,size_t slot) {
    for(auto& wheel:wheels)wheel.sample={};
    model.script_state=saved.script;
    model.gauges=saved.gauges;
    brake_strength=saved.brake_strength;
    braking=saved.braking;
    lit=saved.lit;
    show_riders(race,slot);
}
// A replay step, a seek and a live frame all need the complete seat pair.
void BikeVisual::show_riders(const tt::race::Session& race,size_t slot) {
    const auto& rider=race.pose(slot);
    separated=rider.detached.active;
    rider_visible=!separated || rider.detached.visible;
    human.update(rider.skeleton());
    if(passenger) {
        const auto& rear=race.pose(1);
        passenger_separated=rear.detached.active;
        passenger_visible=!passenger_separated || rear.detached.visible;
        passenger->update(rear.skeleton());
    }
}

void BikeVisual::update_machine(const motion::Machine& bike,bool reset) {
    if(reset)for(auto& wheel:wheels)wheel.sample={};
    const auto& s=bike.state;
    const float brake=std::max(s.get(0xc4),s.get(0x1b8));
    // 2E5D50 uses requested, independent brake inputs for the lights.
    braking=s.get(0x4ac)>0 || s.get(0x6ac)>0;
    motion::CueContext context{};
    context.display=true;
    lit=motion::draw_mode(bike.input(),context)>=2;
    brake_strength=reset ? float(braking) : std::clamp(brake_strength+(braking?.25f:-.25f),0.f,1.f);
    model.instruments(s.get(0x650),s.get(0x5e0),brake,reset);
}

void BikeVisual::update(const tt::race::Session& race,size_t slot,bool reset) {
    update_machine(race.field.bikes.at(slot),reset);
    show_riders(race,slot);
}

Mat4 BikeVisual::body_of(const motion::Machine& bike) {
    const auto& s=bike.state;
    return translate(point(s,0x7f0))*rotate_y(s.get(0x590))*rotate_x(s.get(0x588))*rotate_z(-s.get(0x58c));
}
void BikeVisual::cast(Items& items,const motion::Machine& bike,Vec3 eye,float near) {
    if(!track)return;
    const auto& s=bike.state;
    const auto pos=point(s,0x7f0);
    const auto joints=motion::bike_joints(model.rig,bike.input());
    auto project=[&](Vec3 at) {
        const auto light=gt4r::race::car_light(track->road(),track->env(),at,at.y+.6f);
        auto cast=cast_shadow(*track,light,at);
        cast.toward(eye,near);
        return cast;
    };
    auto cast=project(pos);
    if(s.read().half(0x69e)<0)cast.alpha*=.56f;
    shadow.draw(items,cast,motion::render_matrix(joints.body),model.transforms(joints));
    auto rider=[&](Human& figure,bool detached) {
        figure.cast(items,detached?project(figure.position()):cast);
    };
    if(rider_visible)rider(human,separated);
    if(passenger_visible)rider(*passenger,passenger_separated);
}
void BikeVisual::draw_dash(Items& items,const Mat4& body,const std::array<Mat4,Motorcycle::Count>& parts,
                           const mods::Dash::Reading& reading) {
    if(!model.dash || !(lit_dash[0] || lit_dash[1]))return;
    model.dash->show(reading,shown_dash);
    for(size_t side=0;side<lit_dash.size();++side) {
        const auto& on=side?shown_dash.bars:shown_dash.chassis;
        if(!lit_dash[side] || on.empty())continue;
        auto& item=items.emplace_back(DrawItem{lit_dash[side].get(),body*parts[side?Motorcycle::Bars:Motorcycle::Chassis],0});
        item.nodes=&on;
        item.draw_distance=25; // too small to read from further off
    }
}
BikeDetail::Selection BikeVisual::add(Items& items,const motion::Machine& bike,int camera,bool hidden,int picture,
                                      const BikeDetail::View& view,bool ghost,Shading shading) {
    const auto& s=bike.state;
    const auto joints=motion::bike_joints(model.rig,bike.input());
    const auto body=motion::render_matrix(joints.body);
    body_matrix=body;
    const auto parts=model.transforms(joints);
    if(!lamps.fork.empty())fork_matrix=body*parts[Motorcycle::Bars];
    if(track) {
        auto pos=point(s,0x7f0);
        lighting=gt4r::race::car_light(track->road(),track->env(),pos,pos.y+.6f);
    }
    if(hidden)return {};
    const auto selection=detail.select(view,body,parts);
    const size_t from=items.size();
    std::array<WheelTurn,2> turns{};
    for(unsigned i=0;i<2;++i) {
        const auto mode=shading.wheels;
        if(mode==WheelTurn::Mode::Still)continue;
        using F=WheelTurn::F;
        F attenuation(1.f);
        auto& wheel=wheels[i];
        if(mode==WheelTurn::Mode::Blur && shading.clip) {
            // 41C1C8 measures the hub before the arm and fork callbacks.
            // Keep the previous projection local to this rider and view.
            const auto& hub=joints.wheels[i].position;
            const Vec3 world=body.transform_point({hub.x.host(),hub.y.host(),hub.z.host()});
            const auto& clip=*shading.clip;
            const auto pos=clip.transform_point(world);
            const float w=clip.at(3,0)*world.x+clip.at(3,1)*world.y+clip.at(3,2)*world.z+clip.at(3,3);
            if(w>1.e-5f) {
                const Vec3 screen{pos.x/w,pos.y/w,0};
                auto& sample=wheel.sample;
                if(sample.picture!=picture) {
                    const Vec3 delta=screen-sample.hub;
                    sample.falloff=WheelTurn::falloff(F(delta.x),F(delta.y));
                    sample.hub=screen;
                    sample.picture=picture;
                }
                attenuation=sample.falloff;
            } else {
                wheel.sample={};
                attenuation=F{};
            }
        }
        turns[i]=WheelTurn::select(mode,WheelTurn::degrees(bike.input().state,i,F(wheel_time)),attenuation);
    }
    for(int i=0;i<BikeDetail::Count;++i) {
        const auto matrix=body*parts[detail.parent(i)];
        const auto lod=selection.level[i];
        auto* piece=pieces[i].get();
        if(i==(braking?Motorcycle::Tail:Motorcycle::Brake))continue;
        if(i==Motorcycle::Front || i==Motorcycle::Rear) {
            const int axle=i-Motorcycle::Front;
            if(turns[axle].tread && wheels[axle].tread)piece=wheels[axle].tread.get();
        }
        if(piece)items.push_back({piece,matrix,lod});
        if(i==BikeDetail::FrontRim || i==BikeDetail::RearRim) {
            const int axle=i-BikeDetail::FrontRim;
            const auto& turn=turns[axle];
            const auto& wheel=wheels[axle];
            auto* face=(turn.face?wheel.turning:wheel.face).get();
            if(!face)continue;
            render::DrawItem item{face,matrix,lod};
            if(turn.radians!=motion::F{}) {
                item.wheel_blur=2;
                item.wheel_steps=gt3r::race::rim_blur_angles(turn.radians.host(),false);
                item.wheel_blur_lod=gt3r::race::rim_blur_lod(wheel.width.at(lod));
            }
            items.push_back(item);
        }
    }
    // The same numbers as the race display's (Instruments::draw).
    const motion::F speed(s.get(0x5e0));
    draw_dash(items,body,parts,{int(s.get(0x650)),motion::meter_speed(speed,false),motion::meter_speed(speed,true),
                                s.bytes[0x540],speed.host(),miles,picture});
    // Flagged lens materials multiply their emission by the brake ramp.
    for(size_t j=from;j<items.size();++j)items[j].lamp=brake_strength;
    static const bool trace_wheels=std::getenv("TTR_TRACE_WHEELS")!=nullptr;
    if(trace_wheels && picture%30==0)
        LOG_INFO("TT wheels frame=%d mode=%d tread=%d,%d face=%d,%d angle=%.6f,%.6f",
                 picture,int(shading.wheels),turns[0].tread,turns[1].tread,turns[0].face,turns[1].face,
                 turns[0].radians.host(),turns[1].radians.host());
    const bool exterior=camera!=6 && camera!=0 && camera!=25;
    auto draw_rider=[&](Human& figure,bool detached) {
        if(!detached && !exterior)return;
        const auto rider_start=items.size();
        figure.draw(items,false);
        // The seated mesh was skinned in world space at its own tick.
        // Carry it to the fractional ghost anchor without advancing IK.
        if(ghost && s(0x470)!=motion::F{} && !detached) {
            const auto move=body*affine_inverse(body_of(bike));
            for(size_t j=rider_start;j<items.size();++j)items[j].transform=move*items[j].transform;
        }
    };
    if(rider_visible)draw_rider(human,separated);
    if(passenger_visible)draw_rider(*passenger,passenger_separated);
    // The visible forks, wheels and riders all cast directly. They have
    // no separate low-poly shadow caster like some GT4 car bodies.
    if(!ghost)gt3r::race::mark_car_items(items,from,items.size(),body,shading.previous);
    for(size_t j=from;j<items.size();++j) {
        // 37BCA0 -> 2D3E10. Use the shared GT4R half-sample path.
        // This leaves material alpha and depth writing intact.
        if(ghost || s.read().half(0x69e)<0) {
            items[j].fade=.5f;
            items[j].half_samples=gt3r::u8(1+(picture&1));
        }
        if(lighting.own)items[j].lights=&lighting.lights;
        else std::copy_n(lighting.scale,3,items[j].light_scale);
    }
    return selection;
}

BikeVisual::View BikeVisual::camera(const motion::Machine& bike,const motion::RoadGround& ground,int id,bool rear,const view::Filters& filters,float free_look,bool shake) const {
    Fields state(0xa10),q(0x2c4);
    std::copy(bike.state.bytes.begin(),bike.state.bytes.end(),state.bytes.begin()+0x104);
    filters.configure(q,id,rear,shake);
    const auto z=view::place(state.read(),bike.view.read(),q.read(),{mounts},ground,free_look);
    auto out=z.pose(true);
    if(!(out.fov>0 && out.fov<std::numbers::pi_v<float>))out.fov=72*rad;
    out.body_hidden=id==0 || id==25;
    return {out,z.look.host()*rad,z.sound_mode};
}

DrawOptions track_lighting(const CourseScene& course) {
    return lighting::draw_options(course,course.far_clip(),true);
}
} // namespace tt::game
