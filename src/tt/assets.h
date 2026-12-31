#pragma once

// Shared by the race, catalog and disc probes. The program is never loaded.
#include "tt/release.h"
#include "disc/iso9660.h"
#include "disc/volume.h"
#include "gt4r/disc/archive_image.h"
#include "gt4r/disc/archive_index.h"

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace tt {
struct DiscLayout {
    const Release* release = nullptr;
    gt3r::u64 base = 0, size = 0, index_offset = 0;
    size_t packed = 0;
};

enum class DiscUse { Assets, USReference };

inline gt4r::ArchiveImage mount(gt3r::Reader& file, DiscLayout* layout = nullptr, DiscUse use = DiscUse::Assets) {
    using namespace gt4r;
    using std::string;
    gt3r::Iso9660 iso(file);
    if (iso.volume_bytes() > file.size()) throw FormatError("Truncated disc image");
    const auto conf = iso.find("SYSTEM.CNF");
    const auto vol = iso.find("TT.VOL");
    if (!conf || conf->is_dir || conf->size > 65536 || !vol || vol->is_dir)
        throw FormatError("Expected Tourist Trophy with SYSTEM.CNF and TT.VOL");
    const auto bytes = iso.read(*conf);
    const auto ini = gt3r::IniDocument::parse(string(bytes.begin(), bytes.end()));
    const auto& disc = identify(ini);
    // Original-program comparisons use addresses from SCUS-97502 only.
    if (use == DiscUse::USReference && disc.region != "us")
        throw FormatError("This reference comparison requires Tourist Trophy US v1.00");
    const auto base = iso.offset(*vol);
    if (base > file.size() || vol->size > file.size() - base) throw FormatError("Truncated TT.VOL");
    std::vector<ImageFile> files;
    std::set<string> seen;
    const auto index = ArchiveIndex::read(file, base, vol->size);
    size_t packed = 0;
    for (const auto& e : index.files) {
        packed += e.packed;
        if (!seen.insert(e.path).second) throw FormatError("Duplicate archive path");
        files.push_back({e.path, base + e.offset, e.size, e.stored_size, e.packed, 0});
    }
    for (const auto& candidate : releases)
        if (seen.contains(candidate.database() + "RACE.dbt") != (&candidate == &disc))
            throw FormatError("TT.VOL database does not match " + disc.key);
    if (!seen.contains("projects-tt/boot/" + disc.language + "/rtext.rt2"))
        throw FormatError("TT.VOL does not match " + disc.key);
    if (layout) *layout = {&disc, base, vol->size, index.offset, packed};
    return ArchiveImage(file, std::move(files));
}

inline gt4r::Bytes require(const gt3r::Volume& volume, const std::string& path) {
    const auto* entry = volume.find(path);
    if (!entry) throw gt4r::FormatError("Missing " + path);
    return volume.read(*entry);
}

inline const Release& release_for_volume(const gt3r::Volume& volume) {
    for (const auto& disc : releases)
        if (volume.find(disc.database() + "RACE.dbt")) return disc;
    throw gt3r::FormatError("Missing Tourist Trophy database");
}

// A missing file reads as nullopt. Keep the volume alive for every read.
inline gt4r::db::SpecDb::Reader volume_reader(const gt3r::Volume& volume) {
    return [&volume](const std::string& path) -> std::optional<gt4r::Bytes> {
        if (auto* e = volume.find(path)) return volume.read(*e);
        return std::nullopt;
    };
}

// Keep the volume alive for the database's lazy reads.
inline gt4r::db::SpecDb database(const gt3r::Volume& volume) {
    using namespace gt4r;
    return db::SpecDb(volume_reader(volume), [&volume](const std::string& path) { return volume.list_dir(path); },
                      db::names_language(release_for_volume(volume).language));
}

} // namespace tt
