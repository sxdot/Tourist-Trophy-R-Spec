#pragma once

#include "tt/bike_view.h"
#include "gt4r/race/replay_script.h"

namespace tt::view {
// The course director also takes the live view while a rider is down.
// One state per screen. Both directors and the mounted cameras draw
// from the manager's single stream, in screen order.
class CourseCamera {
public:
    void reset() { *this=CourseCamera{}; }
    void request(int record) {reset(); requested=record;}
    bool step(const gt4r::race::ReplayScript& script,Record state,Record points,
              int crossings,float length,gt4r::ProgramRandom& random,float zoom=1);
    // Returns true when this screen used the course camera instead
    // of OnBoard::step. The first tick back starts from clean filters.
    bool recovery(OnBoard& mounted,unsigned player,const gt4r::race::ReplayScript& script,
                  Record state,Record points,int crossings,float length);
    const gt4r::race::ReplayRecord* record() const { return current; }
    bool cut() const { return fresh; }
    float cut_dissolve() const { return dissolve; }
    gt4r::race::ViewPose pose() const;

    Vu0Matrix matrix{};
    Vec3 eye{};
    F pitch{},yaw{},roll{},lens{},focus{};
private:
    struct Spring {
        float k,damping,slew,down,up;
        F position{},want{},rate{};
        void reset(F value);
        F step(F target);
    };
    struct Aim {
        F angle{},rate{},last{},noise{},want{},velocity{};
        int clock=0;
        bool moving=false;
        void reset(F target,gt4r::ProgramRandom& random);
        F step(F target,F follow,gt4r::ProgramRandom& random);
    };
    const gt4r::race::ReplayRecord* current=nullptr;
    int requested=-1;
    bool fresh=false,late=false,ended=false;
    int frame=0;
    float dissolve=0;
    F scale{};
    Aim tilt,pan;
    Spring track_x{50,-20,1.5f,100,100},track_y{50,-20,1.5f,100,100};
    Spring across{70,-20,2,150,150},up{70,-20,2,150,150};
    Spring bank{300,-40,0,150,150},field{100,-20,0,150,100};
};
} // namespace tt::view

