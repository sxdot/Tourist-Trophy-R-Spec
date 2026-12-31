#include "game/visual.h"
#include "tt/mod_bike.h"
#include "formats/course/course_model.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/race/car_visual.h"
#include "gt4r/race/picture_scale.h"
#include "base/log.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace tt::game {
using namespace render;
namespace scene=gt3r::scene;
using gt3r::u32;

void silhouette(scene::Model& m,u32 color) {
    // Bit 23 selects the silhouette stencil pass in the GT3R overlay.
    // None of the caster's materials, reflections or decals should light it.
    m.textures.clear();
    for(auto& mesh:m.meshes) {
        for(auto& v:mesh.vertices)v.color=0xff000000|color;
        for(auto& p:mesh.primitives) {
            p.texture=-1;
            p.flags=scene::kUnlit|scene::kDoubleSided|scene::kAlphaBlend|scene::kNoDepthWrite|(1u<<23);
            p.material={};
            p.env_kind=0;
        }
    }
}

void BikeShadow::load(GpuContext& gpu,gt3r::ByteSpan car,const Motorcycle& bike,u32 rgb) {
    const auto body=car.subspan(gt4r::car::CarFile::parse(car).body);
    auto upload=[&](int index,scene::Model m) {
        if(m.meshes.empty())return;
        silhouette(m,rgb);
        shapes[index]=std::make_unique<GpuModel>(gpu,m);
    };
    const auto own=mods::body(car);
    if(own) {
        // A mod's own silhouette, else all of its body as it rests.
        auto shape=own->model(mods::Piece::Shadow,0,true);
        if(shape.meshes.empty())
            for(const auto piece:{mods::Piece::Chassis,mods::Piece::Bars,mods::Piece::Fork,mods::Piece::Swingarm})
                gt3r::course::append_model(shape,own->model(piece,0,true));
        shape.compute_bounds();
        upload(0,std::move(shape));
    }
    // Node 4 is the opaque TT silhouette. Node 1 is a much narrower
    // gradient on some models. Neither includes both moving wheels.
    const int count=gt4r::mdls::read_header(body).models;
    if(!own && count>1) {
        gt3r::gtm1::Options opts;
        opts.node=count>4?4:1;
        opts.textures=false;
        upload(0,gt4r::mdls::build_model(body,opts,{},"shadow"));
    }
    for(int axle=0;axle<2;++axle) {
        scene::Model m;
        // Motorcycle::wheel appends the rim after the sized tire.
        const auto& wheel=bike.parts[axle?Motorcycle::Rear:Motorcycle::Front];
        if(wheel.meshes.empty())continue;
        if(own && own->has(axle?mods::Piece::RearWheel:mods::Piece::FrontWheel))m.meshes=wheel.meshes;
        else m.meshes.push_back(wheel.meshes.front());
        m.compute_bounds();
        upload(axle+1,std::move(m));
    }
}

void BikeShadow::draw(Items& items,const Projection& cast,const Mat4& body,
                      const std::array<Mat4,Motorcycle::Count>& parts)const {
    cast.draw(items,shapes[0].get(),body);
    cast.draw(items,shapes[1].get(),body*parts[Motorcycle::Front]);
    cast.draw(items,shapes[2].get(),body*parts[Motorcycle::Rear]);
}

void Projection::draw(Items& items,const GpuModel* shape,const Mat4& body)const {
    if(!shape || alpha<.005f)return;
    auto& item=items.emplace_back(DrawItem{shape,matrix*body,0});
    item.alpha=alpha;
    item.in_order=true;
}
void Projection::toward(Vec3 eye,float near) {
    if(near<=0)return;
    const float k=near/(near+gt4r::race::CarVisual::kShadowDepthBias);
    matrix=translate(eye*(1-k))*scale({k,k,k})*matrix;
}
Projection Projection::onto(Vec3 at,Vec3 n,Vec3 shear,float alpha) {
    const Vec3 ray{shear.x,-1,shear.z};
    const float d=dot(n,ray);
    if(std::abs(d)<.1f)return {};
    // Intersect p + t ray with the plane through at in a single transform.
    const Vec3 step=ray*(-1/d);
    Mat4 m;
    const float direction[3]{step.x,step.y,step.z};
    const float equation[4]{n.x,n.y,n.z,-dot(n,at)};
    for(int i=0;i<3;++i)
        for(int j=0;j<4;++j)m.at(i,j)+=direction[i]*equation[j];
    return {m,std::clamp(alpha,0.f,1.f)};
}

u32 shadow_color(const CourseScene* course) {
    if(!course)return 0;
    const float scale=course->color_scale();
    const float mult=scale>0?gt4r::race::stored_color_scale(scale)/scale:1;
    u32 rgb=0;
    for(int k=0;k<3;++k)
        rgb|=u32(std::clamp(course->env().shadow_rgb[k]*mult,0.f,1.f)*255)<<(8*k);
    return rgb;
}

Vec3 shadow_shear(const CourseScene& scene) {
    const auto& env=scene.env();
    constexpr float deg=std::numbers::pi_v<float>/180;
    const float az=-env.shadow_az*deg;
    return Vec3{std::sin(az),0,std::cos(az)}*(env.shadow_len*std::cos(env.shadow_elev*deg));
}

// The plane a shadow lies on, as the ground's rise per metre in x and z. The
// triangle under the tire is no measure of it: on a curb's slope, less than
// half a meter wide, the plane would run into the road or the grass beside it
// and lose the far part of the shadow. So take the rise out to where the
// shadow of the rider's head falls, and across the shadow between its sides.
Vec3 shadow_slope(const gt4r::course::Runway& road,Vec3 at,Vec3 under,Vec3 shear) {
    constexpr float reach=1.3f,side=.6f;
    const float len=length(shear);
    const Vec3 along=len>.01f?shear*(1/len):Vec3{1,0,0};
    const Vec3 across{-along.z,0,along.x};
    // No ground there, or a step up or down to another level: go on as
    // the triangle under the bike does.
    auto rise=[&](Vec3 way,float distance) {
        const float own=dot(under,way)*distance;
        float y=0;
        if(!road.height_at(at.x+way.x*distance,at.z+way.z*distance,at.y+.6f+std::max(own,0.f),y))return own;
        return std::abs(y-at.y)>.1f+.5f*distance?own:y-at.y;
    };
    const float tip=std::max(len*reach,side);
    const float left=rise(across,side),right=rise(-across,side);
    return along*(rise(along,tip)/tip)+across*((left-right)/(2*side));
}

Projection cast_shadow(const CourseScene& scene,const gt4r::race::CarLight& light,Vec3 at) {
    const auto& road=scene.road();
    int triangle=-1;
    float y=0;
    if(!road.height_at(at.x,at.z,at.y+.6f,y,&triangle) || at.y-y>5)return {};
    Vec3 under{};
    if(triangle>=0 && size_t(triangle)<road.triangles.size()) {
        const auto& t=road.triangles[triangle];
        auto corner=[&](int i) {
            auto p=road.vertices.at(t.v[i]).pos;
            return Vec3{p.x,p.y,p.z};
        };
        auto n=cross(corner(1)-corner(0),corner(2)-corner(0));
        if(std::abs(n.y)>.0001f)under={-n.x/n.y,0,-n.z/n.y};
    }
    const auto& env=scene.env();
    Vec3 shear=shadow_shear(scene);
    float strength=env.shadow_alpha*env.shadow_f_lit*light.shadow;
    if(light.lamps && !light.casts.empty()) {
        const auto& lamp=light.casts.front();
        shear=lamp.shear;
        strength=lamp.alpha;
    }
    const auto slope=shadow_slope(road,{at.x,y,at.z},under,shear);
    return Projection::onto({at.x,y+.015f,at.z},normalize(Vec3{-slope.x,1,-slope.z}),shear,strength);
}
} // namespace tt::game
