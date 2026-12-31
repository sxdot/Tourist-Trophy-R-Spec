#pragma once
#include "tt/race_session.h"
#include "tt/bike_sample.h"
#include "gt4r/race/start_camera_prologue.h"
#include "gt4r/race/race_flow.h"
#include "gt4r/race/race_display.h"
#include <algorithm>
#include <numeric>
#include <string_view>

namespace tt::race {
// The test movie gets the conductor's verdict, not the current order,
// the career reward, or a fresh evaluation of the three target times.
struct TestBoard {
    int grade=3;
    bool movie=false,orbit=false;
    std::string title,time,difference;
    motion::F age{};

    // 3F5B30. This placeholder has an extra minute digit compared with
    // the lap timer. The hour form resets the minute count at sixty.
    static std::string stamp(u32 ms) {
        if(ms==359999999)return "\x7f\x7f'\x7f\x7f.\x7f\x7f\x7f";
        auto result=gt4r::race::format_lap_time(ms%3600000);
        if(ms>=3600000) {
            if(ms%3600000<600000)result.insert(0,"0");
            result=std::to_string(ms/3600000)+":"+result;
        }
        return result;
    }

    // 37FD88 and 37F038. Challenge suppresses title, lecture and gap.
    // The US school caller 371354 passes a null lecture to 37FC78.
    static TestBoard open(bool challenge,size_t riders,int code,u32 ms,u32 bronze,
                          const std::string& prefix={},int number=0) {
        TestBoard r;
        if(code==1 || code==2)r.grade=0;
        else if(code==3)r.grade=1;
        else if(code==4 || code==5)r.grade=2;
        r.movie=test_movie(challenge,riders,code);
        // 380890 requests CameraFinishType1 for a foul. 37F3D0
        // also requests it for the player's pursuit finish message,
        // including a loss at the line without a movie.
        r.orbit=code<0 || (challenge && riders>1);
        if(!challenge) {
            r.title=prefix+std::to_string(number)+"\n";
            if(code<=0 && ms!=359999999 && ms>=bronze)r.difference="+"+stamp(ms-bronze);
        }
        if(!challenge || code>0 || riders<2)r.time=stamp(ms);
        return r;
    }

    // 325E90 / 325EE0. The same orbit is available in GT4R. TT
    // samples the body at its current substep before positioning it.
    static gt4r::race::ViewPose camera(motion::BikeSample bike,u32 ticks) {
        gt4r::race::PrologueFinishCamera camera{4.f,30.f,65.f,.5f*float(ticks%720)};
        auto at=[&](u32 i){return bike.position(i,motion::F{}).host();};
        gt4r::race::ViewPose pose{};
        // Compose in the same order as GT4R's license fail view.
        // Form the basis before translating into course coordinates.
        namespace render=gt3r::render;
        const render::Vec3 center{at(0),at(4),at(8)};
        camera.pose({},pose);
        pose.eye=pose.eye+center;
        pose.view=pose.view*render::translate(center*-1.f);
        pose.focus=camera.distance;
        return pose;
    }

    // 37F1A8. A pursuit lost at the line stays on the course for up
    // to twenty seconds. The check precedes the increment.
    bool step(u32 menu_edges) {
        const bool exit=!movie && ((menu_edges&0x70) || age>motion::F(20.f));
        age+=motion::F::raw(0x3c888888);
        return exit;
    }
};

// 37ED78, 37E390 and 37E190. Resolve finishers in the conductor's
// updated order, then follow the riders still on the course. Only
// finished rows are latched. A rider can leave while a row is live.
inline void update_results(gt4r::race::ResultBoard& board,const Session& session) {
    // A later finisher can beat the provisional winner on corrected time.
    // Rebuild all fixed rows in order so every gap uses the new leader.
    if(session.rules.behavior) {
        for(size_t row=0;row<board.rows().size();++row) {
            const auto& prev=board.rows()[row];
            if(prev.fixed && prev.car!=session.rank.order[row]) {
                board.reset_finishes();
                break;
            }
        }
    }
    std::array<size_t,kMaxField> order{};
    for(size_t row=0;row<session.entries.size();++row) {
        const auto i=order.at(row)=session.rank.order[row];
        const auto& e=session.entries[i];
        if(e.finished && !e.failed)board.finish_at(row,i,e.time,e.laps);
    }
    board.follow(std::span(order).first(session.entries.size()));
}

// ResultChampionship 37F578 inserts equal totals behind earlier finishers.
// Keep the order of the race intact for the two independent rankings.
inline std::vector<size_t> point_order(std::span<const int> points_by_place) {
    std::vector<size_t> order(points_by_place.size());
    std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b) {
        return points_by_place[a]>points_by_place[b];
    });
    return order;
}

// 37F6E0 indexes the last character of the movie's named row.
inline int point_row(std::string_view name) {
    return !name.empty() && name.back()>='1' && name.back()<='6'?name.back()-'1':-1;
}
} // namespace tt::race
