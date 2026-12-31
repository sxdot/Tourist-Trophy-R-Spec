#pragma once
#include "game/catalog.h"

namespace tt::game {
// The Event creator owns the championship. An individual ride and its
// recording receive only the resolved grid, bike settings and race rules.
struct RideRound {
    std::string course;
    int laps=0,minutes=0,wear=-1,catch_up=-1;
    bool standing=false;
    std::vector<std::string> grid;
    std::array<int,RidePlan::max_opponents> paints{};
    std::vector<int> places;
    gt3r::rules::Options behavior;
    void apply(Ride&)const;
};
struct RideEvent {
    std::string title;
    std::vector<RideRound> rounds;
    std::vector<std::string> allowed;
    std::vector<int> points;
    bool championship=false;
    bool accepts(const std::string& label)const;
};

// The mod page validates the entire file, just as the Event creator does.
// A draw is local to the creator. Inspecting a mod never consumes game RNG.
std::vector<RideEvent> read_presets(const Catalog&,const gt3r::ModInfo&,const std::string& file,
                                    gt3r::u32 seed=0);
} // namespace tt::game
