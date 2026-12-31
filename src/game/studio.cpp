#include "game/bike_stage.h"
#include "gt4r/app/menu_face3d.h"
#include "gt4r/formats/model/mdls.h"
#include "tt/menu_studio.h"
#include <algorithm>
#include <cmath>

namespace tt::game {
using namespace render;
using menu_face3d::kDeg;
namespace {
Vec3 vector3(const float* a) {return {a[0],a[1],a[2]};}

// A motion group uses the same joint names as the race equipment. The
// order of the model slots is different on each page. Read the part kind
// from the equipment database instead of treating it as the slot number.
Outfit costume(const tour::Events& db,const studio::Group& group) {
    Outfit kit;
    for(const auto& [_,path]:group.models) {
        if(!path.starts_with("/rider/menu/"))continue;
        const auto code=path.substr(path.find_last_of('/')+1);
        auto part=db.gear.find(code);
        if(part==db.gear.end())continue;
        switch(part->second.kind) {
        case 1:kit.helmet=code;break;
        case 2:case 3:kit.suit=code;break;
        case 4:kit.pants=code;break;
        case 5:kit.gloves=code;break;
        case 6:kit.boots=code;break;
        }
    }
    return kit;
}
}

void BikeVisual::studio(Items& items,const riding::EditorMotion& editor,const Form& form,
                        const RiderFrame& frame,posture::F steer,const Projection& cast) {
    auto rider=human.dimensions();
    editor.pose(rider,model.rig,form,frame,steer);
    human.update(rider);
    const auto& p=frame.origin;
    const auto& r=frame.angles;
    const auto body=translate({p.x.host(),p.y.host(),p.z.host()})*
                    rotate_y(r.y.host())*rotate_x(r.x.host())*rotate_z(r.z.host());
    const auto parts=model.transforms(steer.host());
    shadow.draw(items,cast,body,parts);
    human.cast(items,cast);
    for(int i=0;i<Motorcycle::Brake;++i)
        if(pieces[i])items.push_back({pieces[i].get(),body*parts[i],-2});
    draw_dash(items,body,parts,{});
    human.draw(items,false);
}

void BikeStage::studio(View& f,menu::LiveWidget& face,menu::Project* files,const std::string& page,
                       const menu::Rect& at,const SDL_FRect& dst,float opacity,const Outfit& equipment) {
    auto scene=tt::studio::scene(face);
    if(!scene || scene->groups.empty())return;
    auto& gpu=*app.gpu();
    auto& vfs=*app.vfs();
    const auto frame=face.runtime->motion_frame();
    const auto& camera=scene->camera;
    const auto eye=vector3(camera.camera_trans);
    auto view=look_at(eye,vector3(scene->target),{0,1,0});
    auto projection=menu_face3d::projection_of(camera,at,at);
    auto zoom=std::clamp(scene->zoom,.025f,4.f);
    projection.at(0,0)/=zoom;
    projection.at(1,1)/=zoom;
    auto source=vector3(camera.lights[0].pos);
    const float k=source.y>.01f?-1/source.y:0;
    const auto shadow=Projection::onto({0,.002f,0},{0,1,0},{source.x*k,0,source.z*k},scene->shadow[3]);
    const auto file=[&](const std::string& path) {
        if(path.starts_with('/'))return required(vfs,path.substr(1));
        auto data=files->entry(page,path);
        if(!data)throw gt3r::FormatError("Missing TT model viewer resource "+path);
        return std::move(*data);
    };
    Items items;
    for(const auto& [id,g]:scene->groups) {
        auto& group=f.groups[id];
        std::string key=g.car+"#"+g.folder+"#"+std::to_string(g.paint)+"#"+g.motion+(g.seated?"#r":"");
        for(const auto& [slot,path]:g.models)key+="#"+std::to_string(slot)+":"+path;
        const int height=g.profile?g.height:equipment.height;
        if(g.seated)key+="#"+std::to_string(height);
        if(app.per_pixel_reflections())key+="#p";
        if(group.key!=key) {
            group={};
            group.key=key;
            group.first=frame;
            if(!g.motion.empty()) {
                group.clip=menu::SkeletonMotion::parse(file(g.motion));
                if(std::any_of(g.models.begin(),g.models.end(),[](const auto& m){return m.second.starts_with("/rider/menu/");}))
                    group.figure=std::make_unique<Human>(gpu,vfs,costume(db->events,g),0,true);
            } else if(!g.car.empty()) {
                auto& info=db->bikes.at(db->bike(g.car));
                auto name=g.folder+"/"+info.model;
                auto bytes=required(vfs,name);
                auto paint=vfs.read(name+".pat");
                auto pat=paint?ByteSpan(*paint):ByteSpan{};
                if(g.seated) {
                    group.mount.emplace(BikeRig::block(bytes));
                    auto kit=costume(db->events,g);
                    kit.height=height;
                    group.seated=std::make_unique<BikeVisual>(gpu,vfs,kit,bytes,pat,g.paint,app.per_pixel_reflections(),nullptr,true);
                } else {
                    auto bike=painted_bike(vfs,bytes,pat,g.paint,0,-1,app.per_pixel_reflections());
                    group.models.push_back(std::make_unique<GpuModel>(gpu,std::move(bike).display(),false,true));
                }
            } else if(!g.seated) {
                for(const auto& [_,path]:g.models) {
                    if(path=="/character/e3ridershadow.mdl")continue;
                    auto data=file(path);
                    gt3r::gtm1::Options opt;
                    opt.program_alpha_test=true;
                    opt.program_cull=true;
                    opt.gs_mip_levels=true;
                    opt.reflection=true;
                    opt.weighted_reflection=true;
                    auto model=gt4r::mdls::build_model(data,opt,gt4r::mdls::Scene{},path);
                    group.models.push_back(std::make_unique<GpuModel>(gpu,model));
                }
            }
        }
        auto pos=vector3(g.position.data());
        auto rot=vector3(g.rotation.data())*kDeg;
        auto root=translate(pos)*rotate_y(rot.y)*rotate_x(rot.x)*rotate_z(rot.z);
        for(auto& model:group.models)items.push_back({model.get(),root,-2});
        if(group.seated) {
            // 1AC530. The seated group uses the owner's bank in degrees.
            // A second draw of this menu tick must not advance the spring.
            using posture::F;
            const auto placed=group.mount->place(F(g.rotation[2]));
            auto ticks=group.stepped && frame>=*group.stepped?frame-*group.stepped:1;
            for(u64 tick=0;tick<ticks;++tick)
                group.editor.step(placed.angles.z);
            group.stepped=frame;
            const auto form=g.profile?riding::form(*g.profile):equipment.form;
            const auto steer=F(g.steer)*F::raw(0x3c8efa35);
            group.seated->studio(items,group.editor,form,placed,steer,g.shadow?shadow:Projection{});
        }
        if(group.figure && group.clip) {
            auto& motion=*group.clip;
            float t=float(frame-std::min(frame,group.first))/60;
            if(t>motion.length())t=motion.loop_start()+std::fmod(t-motion.loop_start(),std::max(.001f,motion.length()-motion.loop_start()));
            group.figure->update(motion.nodes(t,root));
            if(g.shadow)group.figure->cast(items,shadow);
            group.figure->draw(items,false);
        }
    }
    if(items.empty())return;
    DrawOptions light;
    menu_face3d::light(camera,light);
    if(!scene->env.empty()) {
        if(!f.room) {
            f.room=std::make_unique<MenuCars>(app);
            if(scene->env.ends_with(".mdl"))f.room->load_stage();
        }
        f.room->begin_frame(face.runtime->frame(),frame);
        light.env_sphere=scene->env.ends_with(".mdl")?f.room->stage_environment():f.room->env_texture(files,page,scene->env);
        light.reflection_strength=1.5f;
        light.reflection_fresnel=.8f/1.5f;
    }
    light.clear[3]=0;
    light.composite_alpha=opacity;
    light.mod_shaders=DrawOptions::ShaderMods::MenuCar;
    const auto px=app.menu_model_size(dst);
    light.fixed_width=px.x;
    light.fixed_height=px.y;
    f.view->draw(app.renderer(),dst,view,projection,eye,items,light);
}
} // namespace tt::game
