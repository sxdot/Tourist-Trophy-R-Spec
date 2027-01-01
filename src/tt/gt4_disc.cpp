#include "tt/gt4_disc.h"

#include "base/config.h"
#include "base/file.h"
#include "base/log.h"
#include "disc/chd_image.h"
#include "disc/iso9660.h"
#include "disc/volume.h"
#include "gt4r/disc/archive_image.h"
#include "gt4r/disc/archive_index.h"
#include "gt4r/formats/db/specdb.h"

#include <memory>
#include <mutex>

namespace tt::gt4 {
using namespace gt4r;

namespace {
std::unique_ptr<gt3r::Reader> open_image(const std::string& path) {
    auto file = gt3r::File::open(path);
    if (!file) throw FormatError("The Gran Turismo 4 disc image could not be opened");
    if (gt3r::ChdImage::is_chd(*file)) return gt3r::ChdImage::open(std::move(file));
    return file;
}

// A disc's courses and its COURSE table; nothing else of it is listed.
struct Disc {
    std::unique_ptr<gt3r::Reader> file;
    std::unique_ptr<ArchiveImage> image;
    std::unique_ptr<gt3r::Volume> volume;
    std::optional<db::Labels> labels;
    std::optional<db::Table> rows;

    std::optional<Bytes> read(const std::string& path) const {
        const auto* entry = volume->find(path);
        if (!entry) return std::nullopt;
        return volume->read(*entry);
    }
};

std::shared_ptr<const Disc> open(const std::string& path) {
    auto disc = std::make_shared<Disc>();
    disc->file = open_image(path);
    gt3r::Iso9660 iso(*disc->file);
    const auto vol = iso.find("GT4.VOL");
    if (!vol || vol->is_dir) throw FormatError("This is not a Gran Turismo 4 disc");
    const u64 base = iso.offset(*vol);
    if (base > disc->file->size() || vol->size > disc->file->size() - base) throw FormatError("The Gran Turismo 4 disc image is cut short");
    const auto index = ArchiveIndex::read_if_present(*disc->file, base, vol->size);
    if (!index) throw FormatError("This disc is Gran Turismo 4 Prologue. Mod tracks need the full game");
    std::vector<ImageFile> files;
    std::string table;
    for (const auto& e : index->files) {
        const bool rows = e.path.starts_with("specdb/") && e.path.ends_with("/COURSE.dbt");
        if (rows) table = e.path.substr(0, e.path.size() - 4);
        if (!rows && !(e.path.starts_with("specdb/") && e.path.ends_with("/COURSE.idi")) &&
            !(e.path.starts_with("crs/") && e.path.find('/', 4) == std::string::npos))
            continue;
        files.push_back({e.path, base + e.offset, e.size, e.stored_size, e.packed, 0});
    }
    disc->image = std::make_unique<ArchiveImage>(*disc->file, std::move(files));
    disc->volume = std::make_unique<gt3r::Volume>(*disc->image, 0, disc->image->size(), "GT4.VOL");
    if (const auto f = disc->read(table + ".idi")) disc->labels = db::Labels::parse(*f);
    if (const auto f = disc->read(table + ".dbt")) disc->rows = db::Table::parse(*f);
    if (!disc->labels || !disc->rows) throw FormatError("The Gran Turismo 4 disc has no course list");
    return disc;
}

struct Chosen {
    std::mutex mutex;
    std::string path, problem;
    bool tried = false;
    std::shared_ptr<const Disc> disc;
};
Chosen& chosen() {
    static Chosen c;
    return c;
}

// The chosen disc, opened the first time. Null without one.
std::shared_ptr<const Disc> disc() {
    auto& c = chosen();
    std::lock_guard lock(c.mutex);
    if (!c.tried && !c.path.empty()) {
        c.tried = true;
        try {
            c.disc = open(c.path);
        } catch (const std::exception& e) {
            c.problem = e.what();
            LOG_WARN("Gran Turismo 4 disc %s: %s", c.path.c_str(), e.what());
        }
    }
    return c.disc;
}
} // namespace

std::string disc_path(const gt3r::IniDocument& config) { return config.get("game", "gt4_disc").value_or(""); }

void use(const std::string& path) {
    auto& c = chosen();
    std::lock_guard lock(c.mutex);
    if (c.path != path) c.path = path, c.problem.clear(), c.tried = false, c.disc.reset();
    gt3r::borrowed_course = [](const std::string& file) -> std::optional<Bytes> {
        const auto d = disc();
        return d ? d->read(file) : std::nullopt;
    };
    gt3r::borrows_course = [](const std::string& file) {
        const auto d = disc();
        return d && d->volume->find(file);
    };
}

std::optional<std::string> describe(const std::string& path) {
    try {
        const auto file = open_image(path);
        gt3r::Iso9660 iso(*file);
        if (!iso.find("GT4.VOL")) return {};
        const auto conf = iso.find("SYSTEM.CNF");
        if (!conf || conf->is_dir || conf->size > 65536) return "Gran Turismo 4";
        const auto bytes = iso.read(*conf);
        std::string boot = gt3r::IniDocument::parse(std::string(bytes.begin(), bytes.end())).get("", "BOOT2").value_or("");
        if (const size_t at = boot.find_last_of("\\/:"); at != std::string::npos) boot.erase(0, at + 1);
        return "Gran Turismo 4, " + boot.substr(0, boot.find(';'));
    } catch (const std::exception&) {
        return {}; // (the ordinary disc check says what is wrong with it)
    }
}

std::string problem() {
    disc();
    auto& c = chosen();
    std::lock_guard lock(c.mutex);
    return c.problem;
}

Bytes course_row(const std::string& label) {
    const auto d = disc();
    const auto id = d ? d->labels->id(label) : std::nullopt;
    if (!id || !d->volume->find("crs/" + label)) return {};
    const ByteSpan row = d->rows->row(*id);
    return Bytes(row.begin(), row.end());
}

std::vector<std::string> courses() {
    std::vector<std::string> out;
    const auto d = disc();
    if (!d) return out;
    for (const auto& [label, id] : d->labels->entries) {
        const ByteSpan row = d->rows->row(id);
        // No dirt or snow (+0x10: 2 and 3): these are road bikes. A mod may still bring one.
        if (row.size() > 0x10 && row[0x10] >= 2) continue;
        // (testcourse_100m and its like are the Test Course again, for GT4's machine tests)
        if (!label.starts_with("ss_") && !label.starts_with("testcourse_") && !row.empty() && d->volume->find("crs/" + label) && d->volume->find("crs/" + label + ".ad"))
            out.push_back(label);
    }
    return out;
}

std::string plain(const std::string& label) {
    if (label.starts_with("r_")) return label.substr(2);
    if (label.ends_with("24")) return label.substr(0, label.size() - 2);
    return label;
}

std::string missing(const std::string& label) {
    if (disc()) return "There is no course '" + label + "' on your Tourist Trophy or Gran Turismo 4 disc";
    if (const auto why = problem(); !why.empty()) return "Needs '" + label + "' from Gran Turismo 4. " + why;
    return "Needs '" + label + "' from Gran Turismo 4: add your disc under Settings > Disc & saves";
}
} // namespace tt::gt4
