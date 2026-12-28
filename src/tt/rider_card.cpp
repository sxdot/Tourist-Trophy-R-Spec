#include "tt/rider_card.h"
#include "tt/storage.h"

#include "base/file.h"
#include "formats/ps2/memcard.h"
#include "gt4r/save/save_edit.h"

#include <algorithm>
#include <filesystem>
#include <string_view>

namespace tt::tour::ps2 {
namespace {
using namespace gt3r;
namespace fs=std::filesystem;
namespace save=gt4r::save;
using std::string;

constexpr size_t header=64,slot_bytes=save::slot_size(record_size);
constexpr size_t garage_size=header+1000*slot_bytes;
static_assert(slot_bytes==0x540);

void require(bool ok,const string& why) {
    if(!ok)throw FormatError(why);
}

bool image_name(const string& path) {
    const auto ext=storage::import_extension(path);
    if(ext==".ps2" || ext==".mcd")return true;
    // Emulators and phone file pickers can give a card another name.
    std::error_code ec;
    if(fs::is_directory(path,ec))return false;
    const auto file=File::open(path);
    constexpr std::string_view magic="Sony PS2 Memory Card Format";
    if(!file || file->size()<0x800000)return false;
    const auto start=file->read_at(0,magic.size());
    return start.size()==magic.size() && std::equal(magic.begin(),magic.end(),start.begin());
}

bool sized(const fs::path& p,size_t bytes) {
    std::error_code ec;
    return fs::is_regular_file(p,ec) && fs::file_size(p,ec)==bytes && !ec;
}

// Use GT4R's paired-file reader for an extracted save. Open images
// once and read their in-memory directories via the shared PS2 library.
bool holds(const fs::path& path,const Release& release) {
    const auto name=folder(release);
    std::error_code ec;
    return path.filename()==name || fs::is_regular_file(path/name,ec) || fs::is_directory(path/name,ec);
}

// The active disc's own save comes first, then its counterpart's.
const Release& extracted_release(const fs::path& path,const Release& release) {
    if(holds(path,release))return release;
    if(const auto* other=counterpart(release);other && holds(path,*other))return *other;
    for(const auto& other:releases)
        if(holds(path,other))throw FormatError("Open the "+other.zone+" disc to import this save.");
    return release;
}

save::EditFiles extracted(const fs::path& path,const Release& release) {
    const auto name=folder(release);
    auto dir=path;
    if(fs::is_regular_file(path) && path.filename()==name)dir=path.parent_path();
    else if(fs::is_directory(dir/name))dir/=name;
    require(sized(dir/name,layout(release).file_size()) && sized(dir/"garage",garage_size),
            "Choose "+name+" and its matching garage for the "+release.zone+" disc.");
    string why;
    auto pair=save::read_files({save::EditPlace::Kind::Folder,dir.string()},release.card,&why);
    require(bool(pair),why);
    return std::move(*pair);
}

// Status::vf5 (401250), UserProfile::vf5 (401AA0) and UserProfileTT::vf5
// (4022A8). Expand only the fields used by the rider reader. These
// offsets are relative to the game data payload and to UserProfileTT.
void unpack(ByteSpan bytes,Bytes& profile) {
    profile.resize(profile_size);
    const auto copy=[&](size_t from,size_t to,size_t size) {
        std::copy_n(bytes.begin()+from,size,profile.begin()+to);
    };
    copy(0x00010,0x00008,0x258);   // rider header
    copy(0x00274,0x1dd28,16);      // CalendarT<1> last entry
    copy(0x00284,0x1dd0c,4);       // today
    copy(0x00290,0x00268,1000*32); // GarageScratch summaries
    copy(0x07f90,0x08470,28);      // current slot and garage identity
    copy(0x07fac,0x07f70,record_size);
    copy(0x084b0,0x084a4,768*4);   // race results
    copy(0x090b0,0x090b8,128*0x238);
    copy(0x1b590,0x1dd5c,44*0x1f8);
    copy(0x20c30,0x1b5b0,0x2404);  // Arcade
    copy(0x23040,0x1d9c0,0x100);   // favorites
    copy(0x23150,0x1dad0,0x100);
    copy(0x23260,0x1dbdc,0x74);    // prize flags
    copy(0x232e0,0x1dc58,0x88);    // championship
    copy(0x233a0,0x23400,8);
    copy(0x23e50,0x23f84,8);
    for(size_t i=0;i<4;++i) {
        copy(0x233b0+0x20*i,0x2343c+0x54*i,0x20); // outfit
        copy(0x23e60+0x30*i,0x23f90+0x34*i,0x30); // form
    }
    for(size_t i=0;i<2;++i) {
        copy(0x23430+0x510*i,0x23564+0x514*i,8);
        copy(0x23440+0x510*i,0x2356c+0x514*i,320*4);
    }
}
} // namespace

// Japan's Option block ends 64 bytes earlier. The preceding rider and
// the ending flag have the same offsets in all three retail releases.
Layout layout(const Release& release) {
    if(release.zone=="JP")return {0x256a0,0x11e8,1};
    if(release.zone=="US")return {0x256e0,0x1228,2};
    if(release.zone=="EU")return {0x256e0,0x1228,4};
    throw FormatError("Unsupported TT memory card region.");
}

const Release* counterpart(const Release& release) {
    const string zone=release.zone=="US"?"EU":release.zone=="EU"?"US":"";
    for(const auto& other:releases)if(other.zone==zone)return &other;
    return nullptr;
}

bool save_path(const string& path) {
    if(image_name(path))return true;
    const fs::path p(path);
    std::error_code ec;
    const bool dir=fs::is_directory(p,ec);
    for(const auto& release:releases) {
        const auto name=folder(release);
        if(p.filename()==name || (dir && (fs::is_regular_file(p/name,ec) || fs::is_regular_file(p/name/name,ec))))
            return true;
    }
    return false;
}

static Rider decode(save::EditFiles pair,const Release& release) {
    const auto format=layout(release);
    const auto length=format.length;
    require(pair.game.size()==format.file_size() && pair.garage.size()==garage_size,
            "Incomplete "+release.zone+" Tourist Trophy save.");
    Rider rider;
    rider.product=release.key;
    auto bytes=save::unscramble(pair.game,0,save::FileKind::GameData,&rider.coding);
    require(bytes && bytes->size()>=length && rd32(*bytes,0)==save::kPayloadMagic &&
            rd32(*bytes,4)==u32(0x10-length) &&
            rd32(*bytes,8)==save::crc32(ByteSpan(*bytes).subspan(16,length-16)),
            "Invalid "+release.zone+" Tourist Trophy game data or checksum.");
    // Check the stored game zone independently of the folder name and
    // menu language. US and European saves are exactly the same size.
    require(rd32(*bytes,0x23f20)==format.option_size && rd32(*bytes,0x23f28+format.option_size)==format.game_zone,
            "This save does not match the "+release.zone+" disc.");
    const auto key=rd32(*bytes,0x7f94),serial=rd32(*bytes,0x7fa8);
    auto h=Bytes(pair.garage.begin(),pair.garage.begin()+header);
    save::decode_header(h.data(),key);
    require(rd32(h,0x38)==key &&
            (rd32(h,0x2c)==serial || rd32(h,0x30)==serial),
            "The garage does not belong to this Tourist Trophy save.");
    // A newly created save has no calendar entry until the first ride.
    const auto entries=rd32(*bytes,0x270);
    require((entries==1 || (!entries && rd32(*bytes,0x284)==gt4r::menu::GameState::kFirstDay)) &&
            rd32(*bytes,0x23430)==320 && rd32(*bytes,0x23940)==320,
            "Unexpected Tourist Trophy rider layout.");
    // 3FDCD0 stores Option starting at +8. Keep host settings local.
    const auto ending=rd32(*bytes,ending_offset);
    require(ending<=1,"Invalid TT ending flag.");
    unpack(*bytes,rider.profile);
    rider.payload=std::move(*bytes);
    rider.garage=std::move(pair.garage);
    rider.ending=ending!=0;
    return rider;
}

Rider parse_image(ByteSpan image,const Release& disc) {
    save::EditFiles pair;
    bool found=false;
    auto dirs=gt3r::ps2::read_card(image);
    const auto present=[&](const Release& r) {
        return std::any_of(dirs.begin(),dirs.end(),[&](const auto& dir){return dir.name==folder(r);});
    };
    const auto* other_game=counterpart(disc);
    const auto& release=!present(disc) && other_game && present(*other_game)?*other_game:disc;
    const auto name=folder(release);
    for(auto& dir:dirs) {
        if(dir.name!=name)continue;
        require(!found,"Duplicate "+name+" folder on the card.");
        found=true;
        for(auto& f:dir.files) {
            auto* target=f.name==name?&pair.game:f.name=="garage"?&pair.garage:nullptr;
            if(!target)continue;
            require(target->empty() && !f.data.empty(),"Incomplete or duplicate file in "+name+".");
            *target=std::move(f.data);
        }
    }
    if(!found) {
        string alternatives;
        for(const auto& other:releases) {
            if(present(other)) {
                if(!alternatives.empty())alternatives+=" or ";
                alternatives+=other.zone;
            }
        }
        const auto hint=alternatives.empty()?"Expected "+name+".":"Try the "+alternatives+" disc.";
        throw FormatError("No "+release.zone+" Tourist Trophy save on this card. "+hint);
    }
    return decode(std::move(pair),release);
}

Rider read(const string& path,const Release& release) {
    if(!image_name(path)) {
        const auto& source=extracted_release(path,release);
        return decode(extracted(path,source),source);
    }
    auto file=gt3r::File::open(path);
    require(file && file->size()>=0x800000 && file->size()<=0x4200000,
            "Expected an 8 to 64 MiB PS2 memory card image.");
    auto bytes=file->read_at(0,file->size());
    auto rider=parse_image(bytes,release);
    if(rider.product==release.key)rider.image=std::move(bytes);
    return rider;
}

Bytes Rider::stored_bike(unsigned slot) const {
    require(slot<1000 && garage.size()==garage_size,"Invalid TT garage slot.");
    auto bytes=ByteSpan(garage).subspan(header+slot*slot_bytes,slot_bytes);
    auto record=save::decode_slot(bytes,rd32(profile,0x8474),slot);
    require(record && record->size()==record_size,
            "Unreadable Tourist Trophy garage bike in slot "+std::to_string(slot+1)+".");
    return std::move(*record);
}
} // namespace tt::tour::ps2
