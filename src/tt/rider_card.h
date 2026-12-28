#pragma once

#include "base/bytes.h"
#include "tt/progress.h"
#include "gt4r/save/codec.h"
#include "gt4r/formats/db/specdb.h"
#include <string>

namespace tt::tour::ps2 {
// The serialized profile uses the same values as the live rider, in
// a different order. It has no EE pointers or virtual method tables.
constexpr size_t profile_size=0x24060,record_size=0x500;
constexpr size_t ending_offset=0x25088;

struct Layout {
    size_t length;
    gt3r::u32 option_size,game_zone;
    size_t file_size() const {return length+0x20;}
};
Layout layout(const Release&);
inline std::string folder(const Release& release) {return release.card+"GAMEDATA";}

struct Rider {
    std::string product;
    gt3r::Bytes profile,garage,payload;
    // A snapshot of the chosen image for Save PS2 copy. A folder
    // import does not have an image or the card's directory entries.
    gt3r::Bytes image;
    gt4r::save::Coding coding=gt4r::save::Coding::Retail;
    bool ending=false;
    // The active machine lives in the profile. Call this only for
    // other occupied slots, whose settings are in the garage file.
    gt3r::Bytes stored_bike(unsigned slot) const;
};

bool save_path(const std::string& path);
// The US and European games store the same rider under a different
// folder. Each disc also opens the other one's save, as a new rider only:
// `product` names the game that wrote it, and there is no image to update.
const Release* counterpart(const Release&);
Rider read(const std::string& path,const Release&);
Rider parse_image(gt3r::ByteSpan image,const Release&);
// TT stores the suspended series separately from the garage. Decode
// it after the current motorcycle and its number have been restored.
void restore_championship(gt3r::ByteSpan record,Progress&,const Events&,gt4r::db::SpecDb&);
void update_garage(const Rider& base,const Progress& before,Progress& after,const Events&,
                   gt4r::db::SpecDb&,gt3r::Bytes& data,gt3r::Bytes& garage);
std::string save_copy(const Rider& base,const Progress& edits,const Events&,gt4r::db::SpecDb&,
                      const std::string& directory);
} // namespace tt::tour::ps2

namespace tt::tour {
Progress import_card_rider(const ps2::Rider&,const Events&,gt4r::db::SpecDb&);
Progress import_card_rider(const std::string& path,const Events&,gt4r::db::SpecDb&);
} // namespace tt::tour
