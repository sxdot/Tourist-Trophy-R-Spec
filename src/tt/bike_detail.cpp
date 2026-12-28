#include "tt/bike_detail.h"
#include "tt/mod_bike.h"
#include "formats/course/course_model.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/formats/model/mdls.h"
#include <algorithm>
#include <set>

namespace tt {
namespace {
using namespace gt4r;
using gt3r::s8;
using M=Motorcycle;

// Follow command offsets, including constructs inside a push. GT4R's
// car body looks for a top-level 07. TT also switches inside 20 (fork),
// 21 (slider) and 22 (swingarm). The innermost enclosing callback wins.
void read_program(BikeDetail& out,ByteSpan block,int node,int part) {
    const auto header=mdls::read_header(block);
    if(node>=int(header.models))throw FormatError("Missing motorcycle detail program");
    struct Scope {size_t first,end;int part;};
    std::vector<Scope> scopes;
    std::vector<size_t> found;
    std::vector<size_t> work{rd32(block,header.model_table+size_t(node)*0x28+0x18)};
    std::set<size_t> seen;
    auto check=[&](size_t pos,size_t length) {
        if(pos>block.size() || length>block.size()-pos)throw FormatError("Truncated motorcycle detail program");
    };
    auto jump=[&](size_t at) {
        check(at,2);
        return size_t(s64(at)+s16(rd16(block,at)));
    };
    while(!work.empty()) {
        size_t pc=work.back();
        work.pop_back();
        while(pc && seen.insert(pc).second) {
            check(pc,1);
            const auto op=block[pc++];
            if(!op)break;
            if(op==6 || op==0x4d || op==7) {
                const size_t head=op==7?17:3;
                check(pc,head);
                const int count=block[pc+head-1];
                size_t table=pc+head,after=table+2*count;
                check(table,2*count);
                size_t first=block.size();
                for(int i=0;i<count;++i) {
                    const auto dst=jump(table+2*i);
                    work.push_back(dst);
                    first=std::min(first,dst);
                }
                if(op==7) {
                    if(count) {
                        found.push_back(pc);
                        break; // no fallthrough from the level table
                    }
                } else if(op==6 && part==M::Chassis && count) {
                    const auto id=rd16(block,pc);
                    if(id>=20 && id<=22) {
                        check(after,2);
                        size_t end=0;
                        if(block[after]==8)end=size_t(s64(after+1)+s8(block[after+1]));
                        if(block[after]==9)end=jump(after+1);
                        if(end>first)scopes.push_back({first,end,int(M::Bars)+id-20});
                    }
                }
                pc=after;
            } else if(op==8) {
                check(pc,1);
                pc=size_t(s64(pc)+s8(block[pc]));
            } else if(op==9)pc=jump(pc);
            else if(op==10) {
                check(pc,1);
                pc+=1+12*size_t(block[pc]);
                work.push_back(jump(pc));
                pc+=2;
            } else {
                const auto bytes=mdls::command_operand_bytes(op);
                if(bytes<0)throw FormatError("Unknown motorcycle detail command");
                check(pc,bytes);
                pc+=bytes;
            }
        }
    }
    for(const auto pc:found) {
        int owner=part;
        size_t first=0;
        for(auto scope:scopes)if(scope.first<=pc && pc<scope.end && first<scope.first)
            first=scope.first,owner=scope.part;
        auto value=[&](int offset){return gt3r::read_le<float>(block,pc+offset);};
        out.switches[owner].push_back({{value(0),value(4),value(8)},value(12),block[pc+16]});
    }
}
} // namespace

// 41A170 and 4211B8. The PS2 constants are truncated, including 0.33.
BikeDetail::F BikeDetail::scale(F height,F factor) {
    return gt3r::ee::abs(height*F::raw(0x3fb6db6d))*factor;
}
BikeDetail::F BikeDetail::projected(F scale,F size,F depth) {
    return scale*size/gt3r::ee::max(depth,F::raw(0x38d1b717));
}
BikeDetail::F BikeDetail::threshold(F limit,bool followed) {
    return followed?limit*F(.5f):limit;
}
// 41D898 returns the requested level. 42122C clamps it to the
// number of cases in this individual switch.
int BikeDetail::level(F size,F limit,int forced,int count) {
    const int request=forced>=0?forced:size>limit?0:size>limit*F::raw(0x3ea8f5c2)?1:2;
    return std::min(request,std::max(0,count-1));
}

BikeDetail BikeDetail::read(gt3r::ByteSpan file) {
    const auto car=gt4r::car::CarFile::parse(file);
    BikeDetail out;
    // A mod's own parts have one level each.
    const auto own=mods::body(file);
    if(!own)read_program(out,file.subspan(car.body),0,M::Chassis);
    for(int axle=0;axle<2;++axle) {
        if(own && own->has(axle?mods::Piece::RearWheel:mods::Piece::FrontWheel))continue;
        read_program(out,file.subspan(car.tire[axle]),0,M::Front+axle);
        read_program(out,file.subspan(car.wheel),2*axle,FrontRim+axle);
    }
    return out;
}
int BikeDetail::levels(int part) const {
    int n=1;
    for(const auto& sw:switches[part])n=std::max(n,std::min(sw.count,3));
    return n;
}
int BikeDetail::levels() const {
    int n=1;
    for(int part=0;part<Count;++part)n=std::max(n,levels(part));
    return n;
}

void BikeDetail::append(Parts& out,M& bike,int lod) {
    auto add=[&](int part,M::Model&& model) {
        if(lod>=levels(part))return;
        for(auto& mesh:model.meshes) {
            mesh.lod=lod;
            triangles[part][lod]+=mesh.indices.size()/3;
        }
        if(!lod)nearest+=triangles[part][lod];
        gt3r::course::append_model(out[part],std::move(model));
    };
    if(!lod) {
        // These are draws nested inside a moving part's program.
        switches[M::Tail]=switches[M::Brake]=switches[M::Chassis];
        for(int i=0;i<2;++i)switches[M::Gauge0+i]=switches[bike.gauges[i].parent];
    }
    for(int i=0;i<M::Count;++i) {
        auto& data=bike.parts[i];
        if(i==M::Front || i==M::Rear) {
            const auto split=bike.tire_meshes[i-M::Front];
            auto rim=[&](const auto& m){return size_t(&m-data.meshes.data())>=split;};
            add(FrontRim+(i-M::Front),gt3r::scene::extract(data,rim));
            data.meshes.resize(split);
        }
        add(i,std::move(data));
    }
}

BikeDetail::Selection BikeDetail::select(const View& view,const Mat& body,const std::array<Mat,M::Count>& parts) const {
    Selection out;
    if(!view.forced) {out.triangles=nearest;return out;}
    for(int i=0;i<Count;++i) {
        const auto& group=switches[i];
        if(!group.empty()) {
            const auto matrix=body*parts[parent(i)];
            int best=2;
            for(const auto& sw:group) {
                const Vec pos=matrix.transform_point(sw.center);
                const F depth(gt3r::render::dot(pos-view.eye,view.forward));
                const F size=projected(F(view.scale),F(sw.size),depth);
                if(i==M::Chassis)out.size=std::max(out.size,size.host());
                // Several rigid branches can share one host draw. Keep
                // the nearer branch's detail if their thresholds straddle.
                best=std::min(best,level(size,F(view.limit),view.forced,sw.count));
            }
            out.level[i]=best;
        }
        out.triangles+=triangles[i][out.level[i]];
    }
    return out;
}
} // namespace tt

