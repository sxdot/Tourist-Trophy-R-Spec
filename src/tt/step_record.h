#pragma once
#include "tt/bike_session.h"
#include "tt/rider_state.h"
#include <atomic>
#include <cstring>
#include <type_traits>

namespace tt::motion {
// An online guest simulates its unconfirmed steps again whenever the host
// saw other inputs. This keeps, for one of those steps, what the three
// costly passes of every seat read and what they left behind. A pass that
// would read the same bytes again takes the earlier result. The bike's
// parts, the rules and the course are fixed for the race.
struct StepRecord {
    struct Image {
        std::array<u8,0xb7c> bytes; // the six blocks of a Machine, one after another
        ContactPatch patch;
        int pace,limit;
        // Pairs each block of the bike with its place in this image.
        template<class M,class Fn> static void blocks(M& m,Fn f) {
            size_t at=0;
            for(auto* q:{&m.state,&m.driver,&m.view,&m.feedback,&m.profile,&m.hull}) {
                if(at+q->bytes.size()>sizeof(bytes))throw gt3r::FormatError("Unexpected motorcycle state size");
                f(q->bytes,at);
                at+=q->bytes.size();
            }
        }
        void save(const Machine& m) {
            blocks(m,[&](const auto& b,size_t at) {std::memcpy(bytes.data()+at,b.data(),b.size());});
            patch=m.patch;
            pace=m.pace;
            limit=m.limit;
        }
        bool same(const Machine& m) const {
            bool equal=pace==m.pace && limit==m.limit && patch==m.patch;
            blocks(m,[&](const auto& b,size_t at) {equal=equal && !std::memcmp(b.data(),bytes.data()+at,b.size());});
            return equal;
        }
        void load(Machine& m) const {
            blocks(m,[&](auto& b,size_t at) {std::memcpy(b.data(),bytes.data()+at,b.size());});
            m.patch=patch;
            m.pace=pace;
            m.limit=limit;
        }
    };
    struct Pass {Image before,after;};
    // The leader and road contacts of a DriverFrame, after the pad packet.
    struct Request {
        std::array<u8,32> pad;
        int elapsed;
        bool front,rear;
        u32 speed,contact;
        bool operator==(const Request&) const=default;
    };
    // The nearest bike, for a computer rider: the only other one its pose
    // looks at, since no rider starts gesture 6. Zero for everyone else.
    using Neighbor=std::array<u32,4>;
    static_assert(std::is_trivially_copyable_v<RiderState>);
    struct Seat {
        Request request;
        Pass forces,wheels,rider;
        Neighbor neighbor;
        std::array<u8,sizeof(RiderState)> pose_before,pose_after;
    };
    std::array<Seat,Pairs::kCars> seats;
    bool filled=false;
    std::atomic<unsigned> reused=0; // passes skipped in the latest simulation, three a seat at most

    template<class Run> void bike(Pass& pass,Machine& m,bool same,Run run) {
        if(filled && same && pass.before.same(m)) {
            pass.after.load(m);
            ++reused;
            return;
        }
        pass.before.save(m);
        run();
        pass.after.save(m);
    }
    template<class Run> void rider(size_t i,Machine& m,RiderState& pose,const Neighbor& neighbor,Run run) {
        auto& s=seats.at(i);
        if(filled && s.neighbor==neighbor && !std::memcmp(s.pose_before.data(),&pose,sizeof(pose)) && s.rider.before.same(m)) {
            std::memcpy(&pose,s.pose_after.data(),sizeof(pose));
            s.rider.after.load(m);
            ++reused;
            return;
        }
        s.neighbor=neighbor;
        std::memcpy(s.pose_before.data(),&pose,sizeof(pose));
        s.rider.before.save(m);
        run();
        std::memcpy(s.pose_after.data(),&pose,sizeof(pose));
        s.rider.after.save(m);
    }
};
} // namespace tt::motion
