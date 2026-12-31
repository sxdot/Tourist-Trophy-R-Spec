#pragma once

#include "tt/bike_session.h"
#include "tt/bike_contact.h"
#include "gt4r/sim/ai/course_lines.h"

namespace tt::motion {
// 437788. Where the bike returns to a line: the line's place at the
// station, facing its place ten metres on, standing on the road. The
// road search starts two metres above the line, then up to three more
// times from one metre higher each. Without any road the height is 0.
struct ReturnPoint {
    F x, y, h, heading; // simulation frame
    gt3r::s32 hint = -1; // cluster << 16 | triangle of the road found
    int tries = 0;      // road searches made, 1 to 4
    bool found = false; // a search met the road
};
// False when no line of the request's fallback row is present or the
// line has no span there (the native routine then leaves its outputs
// unwritten).
bool return_point(const gt4r::sim::ai::CourseLines& lines, const RoadGround& road,
                  int line, F station, bool one_way, ReturnPoint& out);

// 302AA0 and 2E79D8. Stand the bike on the road below its wheels: the
// road frame, the body pitch with the ride-height difference, the axes,
// the height and the hub offsets. 6A8 is left at one. Both placement on
// the grid (30A5D0) and recovery use it.
void settle(Machine& bike);

// 2E6FE0. Both 3050F0 (recovery) and 300070 (lap restore) restart
// the view springs from the current bike pose.
void reset_view(Machine& bike);

// 3050F0. Put a fallen bike back on the course. `line` is the driver's
// H+1C (or the start signal's replacement line), `course_type` C+20A26:
// 1 a course without a lap, 2 no return point (the bike stays where it
// is and its station becomes zero). `keep` (the native second argument,
// zero from 2E5670) keeps the position and takes only the line heading.
//
// Repositions the chassis (30A5D0), resets the camera (2E6FE0) and the
// motion (30AA90), applies the course's rolling restart (30AE38), then
// records history (2E5058) and the display pose (2E51D0). Retained
// state (the driver record, wear, heat, fuel, laps, timers other than
// F+69E, the hull) is left as it was. The caller still owns the
// conductor's +30 call before placement, the collision body
// (2E72F0 / 425BB0) and the rider (315990). `exported` receives the
// pose 2E72F0 reads, which is taken before the history and display.
void relocate(Machine& bike, const RoadGround& road, const gt4r::sim::ai::CourseLines& lines,
              int course_type, int line, bool keep = false, ContactPose* exported = nullptr);
} // namespace tt::motion
