#pragma once
#include "tt/events.h"
#include "gt4r/menu/game.h"
#include "tt/rider_pose.h"
#include <ctime>
#include <optional>
#include <span>

namespace tt::tour {
struct Tune {
    // Zero keeps the stock part. Positive values are the menu levels.
    int front_spring=0, rear_spring=0, front_preload=0, rear_preload=0;
    int front_compression=0,rear_compression=0,rear_rebound=0;
    int gear=0, roller=0;
    int front_rebound=0, front_brake=0, rear_brake=0;
    // Catalog category + 1. Look up parts on this bike when loading.
    int front_tire=0, rear_tire=0, exhaust=0;
    std::array<int,6> ratios{};
    int final=0, last_final=0;
    bool operator==(const Tune&) const = default;
};
struct Gear {
    std::string suit="pdi_0007",helmet,gloves,boots;
    Form form{};
    std::string pants;
    int height=175; // MRidingForm::riderHeight in centimetres
    static Gear from_items(const Events&,const std::array<u32,6>&);
};
struct Owned {
    bool favorite=false;
    std::array<Tune,3> setups{};
    u32 km=0;
    int slot=0;
    int plate=-1; // factory number, or garage "decken"
    // Garage order belongs to an individual paint. A missing place
    // denotes an older file or a bike just awarded outside the menu.
    int place=-1,ride_rank=0x3ff;
    u32 acquired=0;
    const Tune& active() const { return setups.at(slot); }
    Tune& active() { return setups.at(slot); }
};
struct LapTime {
    u32 ms=0, date=0; // year in low 16 bits, followed by month and day
    int medal=0;
    bool operator==(const LapTime&) const=default;
};
struct Distance {
    u32 aspec=0,bspec=0;
};
struct CourseTime {
    u32 ms=0,date=0;
    std::string bike;
    bool operator==(const CourseTime&) const=default;
};
struct Result {
    int place=0,medal=0;
    u32 best=0,lap=0,attempts=0;
    // MRaceRecordUnit's independent four-bit script values. 15 = NONE.
    int present=15,spot=15;
    u32 unit(const Event&) const;
};
struct Finish {
    // One-based places by grid slot. Slot zero is always the player.
    std::string key,bike;
    int paint=0;
    std::vector<int> places;
    std::vector<u32> times;
    u32 elapsed=0,best=0;
    bool failed=false;
    int test_code=-2; // R+88. Older result providers supply only order.
};
struct Championship {
    std::string series;
    List riders;
    std::vector<int> points;
    size_t round=0;
    std::vector<int> paints;
    // Live 3495C8 grid only. 112130 rebuilds opponents without
    // temporary numbers and 111E50 takes the player from the garage.
    std::array<int,4> plates{-1,-1,-1,-1};
    int overall() const;
    int plate_place() const;
    static int points_for(int place,std::span<const int> scale={});
    void score(const Finish&,std::span<const int> scale={});
};
struct Award {
    int medal=0,overall=0;
    int plate=0; // candidate for the original confirmation dialog
    bool win=false,unlocked_ending=false;
    List bikes,gear;
    std::vector<int> points;
};

// In the interactive game PresentRoot chooses colors, prompts for race
// numbers and grants each item. Headless catalog tests collect immediately.
enum class Delivery { Menu, Immediate };

class Progress {
    void prizes(const Events&, const std::string& key,int paint,Award&,Delivery);
    void note(const std::string&,int place,u32 time,u32 lap,int medal);
public:
    std::string region="us"; // Untagged legacy slots were US only.
    std::string name="Rider",selected;
    int height=175,number=1,style=0;
    bool manual=false, auto_tuck=true,separate=false, ending=false;
    Gear gear{};
    std::array<Form,4> forms{};
    std::array<int,4> presets{1,0,2,3};
    int fitting=0;
    std::array<Gear,4> outfits{};
    std::set<std::string> new_items;
    // MGarage::pickupCar(label, color) distinguishes two bikes of
    // the same model. Every color has its own number and three sheets.
    std::map<std::string,std::map<int,Owned>> garage;
    // PresentRoot::present_new_car updates both even when isFull
    // prevents the garage insertion. Only store additions to the boot list.
    std::set<std::string> arcade_unlocks;
    u32 prize_bikes=0;
    int selected_paint=0;
    size_t bike_count() const;
    bool owns(const std::string& label,int paint) const;
    const Owned& riding() const {return garage.at(selected).at(selected_paint);}
    // PresentRoot checks both these fields against the Challenge row.
    std::string challenge;
    int challenge_paint=0;
    std::set<std::string> closet;
    std::map<std::string,Result> records;
    std::map<std::string,std::vector<LapTime>> rankings;
    std::set<int> displayed;
    std::vector<std::string> favorite_bikes,favorite_courses;
    u32 days=0;
    gt4r::menu::DayEvent last_day{}; // TT's CalendarT<1> keeps just yesterday
    gt3r::s64 aspec_distance=0,bspec_distance=0;
    std::map<std::string,u32> records_by_course;
    std::map<std::string,std::vector<CourseTime>> course_times;
    int last_place=0; // MGame.last_race_record_unit, zero means NONE
    std::set<int> numbers; // previously accepted numbers in saved rider files
    std::set<int> received;
    Championship cup;
    u32 starts=0,wins=0; // all attempts in the native profile
    std::array<u32,7> rank_counts{}; // 401870, retirements then places 1..6
    static Progress fresh(const Release&);
    static Progress fresh(const Events&);
    int class_medal(int level) const;
    int license() const;
    int cleared(const Events&) const;
    Result result(const std::string& key) const;
    void enter(const Events&,const std::string& series,const List& riders,std::vector<int> paints={});
    Award finish(const Events&,const Finish&,bool championship=false,Delivery delivery=Delivery::Immediate);
    // What the file has of mod bikes that are not installed now: the
    // lines of its sections and the lap times. Written back as read, so
    // the bikes return with their mod.
    std::vector<std::array<std::string,3>> absent;
    std::map<std::string,std::vector<CourseTime>> absent_times;
    std::string encode() const;
    static Progress decode(const Events&,std::string_view text);
};

struct Slot {
    std::string file,name;
    int bikes=0,level=0;
    std::time_t when=0;
    bool good=false,active=false;
};

// I/O failure after a valid profile has been serialized. The menu can
// offer to retain this update in memory without hiding a format error.
struct WriteError : gt3r::FormatError { using gt3r::FormatError::FormatError; };

// Small native profiles. They live under the TT save directory. A file
// chosen for import is read only, and always gets a separate local slot.
class Saves {
    friend class RiderEdit;
    std::string folder,archive;
    const Events& book;
    std::string path(const std::string& file) const;
    std::string next() const;
    void pin_selection();
    std::string copy(const std::string& bytes);
    std::string backup(const std::string& file,const std::string& original) const;
    std::vector<Slot> files(bool backups) const;
    std::vector<Slot> scan(bool backups) const;
public:
    Saves(std::string dir, const Events& events);
    std::vector<Slot> list() const {return scan(false);}
    std::vector<Slot> backups() const {return scan(true);}
    std::string current() const;
    // The rider that list() marks active, without decoding the others.
    // Empty with no rider, or when the selected file cannot be read.
    std::optional<Progress> active_rider() const;
    std::string add(const Progress& p);
    void select(const std::string& file);
    Progress load(const std::string& file) const;
    void write(const std::string& file,const Progress& p) const;
    void remove(const std::string& file);
    static bool rider_path(const std::string& path);
    std::string import_game(const std::string& from);
    void export_game(const std::string& file,const std::string& to) const;
};
} // namespace tt::tour
