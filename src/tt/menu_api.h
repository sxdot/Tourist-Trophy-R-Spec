#pragma once
#include "tt/progress.h"
#include "gt4r/menu/native.h"
#include <functional>

namespace gt4r::menu {class Runtime;}
namespace tt::tour {
// Native state for the bike-specific classes imported by projects-tt.
// The scripts edit copies. set* calls publish those edits, so backing
// out of a fitting must not change the original closet.
class Menu {
    using Value=gt4r::script::Value;
    using Object=gt4r::menu::Object;
    using Kit=std::array<u32,6>;
    struct Rider {
        Kit items{};
        std::string set; // empty when MRider::clearRiderSetID selected a custom outfit
    };
    using Style=riding::Style;
    const Events& book;
    std::shared_ptr<Object> game;
    std::map<u32,int> closet;
    std::array<Rider,4> grid{},closets{};
    std::array<Style,4> riding{},profiles{};
    const Equipment* item(u32 id) const;
    Kit equipment(const Gear&) const;
    Value rider(const Rider&) const;
    static Rider read_rider(const Value&);
    Gear outfit(const Kit&,const Style&) const;
    static Value style(const Style&);
public:
    Menu(gt4r::menu::Runtime&,const Events&);
    Menu(const Menu&)=delete;
    Menu& operator=(const Menu&)=delete;
    Gear gear(size_t index=0) const;
    Gear race_gear(size_t index,const std::string& bike,const std::function<u32()>& draw) const;
    Gear fitted() const;
    void load(const Progress&);
    void save(Progress&) const;
    void grant(const std::string&);
};
} // namespace tt::tour
