// Read-only unpacker and inspector for Tourist Trophy's TT.VOL archive.
// Accepts either a Tourist Trophy ISO image (locating TT.VOL inside it) or a standalone TT.VOL file.
#include "base/config.h"
#include "base/file.h"
#include "base/log.h"
#include "disc/core_image.h"
#include "disc/iso9660.h"
#include "gt4r/disc/archive_index.h"
#include "gt4r/disc/program_cipher.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace gt4r;
namespace fs = std::filesystem;
using std::string;
using std::string_view;

constexpr size_t kStreamChunk = 4u << 20; // 4 MiB chunks for large uncompressed streams

struct Options {
    string input;
    string out_dir;
    bool list = false;
    bool info = false;
    bool program = false;
    bool dry_run = false;
    bool skip_existing = false;
    bool keep_timestamps = false;
    bool verbose = false;
    bool quiet = false;
    unsigned jobs = 0;
    std::vector<string> filters;
    std::vector<string> globs;
};

void usage(std::ostream& out) {
    out << "usage:\n"
        << "  ttunpack <image.iso | TT.VOL> <out_dir> [options]\n"
        << "  ttunpack --program <image.iso> <out_file> [options]\n"
        << "  ttunpack --list <image.iso | TT.VOL> [options]\n"
        << "  ttunpack --info <image.iso | TT.VOL> [options]\n\n"
        << "options:\n"
        << "  -o, --out <path>       output directory (or output file with --program)\n"
        << "  -p, --program          extract the unpacked flat runtime image from the ISO\n"
        << "  -l, --list             list entries instead of unpacking\n"
        << "  -i, --info             print volume summary and directory breakdown\n"
        << "  -f, --filter <prefix>  include only paths starting with <prefix> (repeatable)\n"
        << "  -g, --glob <pattern>   include only paths matching wildcard (*, ?) (repeatable)\n"
        << "  -j, --jobs <N>         worker threads (default: hardware concurrency)\n"
        << "  --skip-existing        skip files already present with the expected byte size\n"
        << "  --dry-run              validate archive and report counts without writing files\n"
        << "  --keep-timestamps      restore archive modification timestamps on unpacked files\n"
        << "  -v, --verbose          print each unpacked file path\n"
        << "  -q, --quiet            suppress summary output (with --list, print paths only)\n"
        << "  -h, --help             show this help\n";
}

bool glob_match(string_view pattern, string_view text) {
    size_t pi = 0, ti = 0;
    size_t star = string_view::npos, match = 0;
    while (ti < text.size()) {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            star = pi++;
            match = ti;
        } else if (star != string_view::npos) {
            pi = star + 1;
            ti = ++match;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

void validate_archive_path(string_view path) {
    if (path.empty() || path.front() == '/' || path.back() == '/')
        throw FormatError("Unsafe archive path: " + string(path));
    size_t pos = 0;
    while (pos <= path.size()) {
        const size_t slash = path.find('/', pos);
        const string_view seg = slash == string_view::npos ? path.substr(pos) : path.substr(pos, slash - pos);
        if (seg.empty() || seg == "." || seg == ".." || seg.find('\\') != string_view::npos ||
            seg.find(':') != string_view::npos)
            throw FormatError("Unsafe archive path: " + string(path));
        if (slash == string_view::npos) break;
        pos = slash + 1;
    }
}

// A file on the disc, checked to lie inside the image.
gt3r::Iso9660::Entry need(const gt3r::Iso9660& iso, gt3r::File& file, const string& name, const string& missing = {}) {
    const auto e = iso.find(name);
    if (!e || e->is_dir) throw FormatError(missing.empty() ? "Missing " + name : missing);
    const u64 off = iso.offset(*e);
    if (off > file.size() || e->size > file.size() - off) throw FormatError("Truncated " + name);
    return *e;
}

struct VolumeSource {
    bool from_iso = false;
    u64 base = 0;
    u64 length = 0;
    ArchiveIndex index;
};

VolumeSource open_volume(gt3r::File& file) {
    VolumeSource src;
    if (ArchiveIndex::find(file, 0, file.size()).has_value()) {
        src.from_iso = false;
        src.base = 0;
        src.length = file.size();
        src.index = ArchiveIndex::read(file, src.base, src.length);
    } else {
        gt3r::Iso9660 iso(file);
        if (iso.volume_bytes() > file.size()) throw FormatError("Truncated disc image");
        const auto vol =
            need(iso, file, "TT.VOL", "Expected a Tourist Trophy ISO containing TT.VOL or a standalone TT.VOL file");
        src.from_iso = true;
        src.base = iso.offset(vol);
        src.length = vol.size;
        src.index = ArchiveIndex::read(file, src.base, src.length);
    }
    std::set<string_view> seen;
    for (const auto& f : src.index.files) {
        validate_archive_path(f.path);
        if (!seen.insert(f.path).second) throw FormatError("Duplicate archive path: " + f.path);
        const u64 stored = f.packed ? u64(f.stored_size) : u64(f.size);
        if (f.offset > src.length || stored > src.length - f.offset)
            throw FormatError("Archive entry exceeds TT.VOL bounds: " + f.path);
    }
    return src;
}

bool matches_filters(const string& path, const Options& opt) {
    if (!opt.filters.empty()) {
        bool ok = false;
        for (const auto& prefix : opt.filters) {
            if (path.starts_with(prefix)) {
                ok = true;
                break;
            }
        }
        if (!ok) return false;
    }
    if (!opt.globs.empty()) {
        bool ok = false;
        for (const auto& g : opt.globs) {
            if (glob_match(g, path)) {
                ok = true;
                break;
            }
        }
        if (!ok) return false;
    }
    return true;
}

void apply_timestamp(const fs::path& dest, u32 unix_seconds) {
    if (unix_seconds == 0) return;
    using namespace std::chrono;
    const auto sys_tp = system_clock::time_point(seconds(unix_seconds));
    const auto now_sys = system_clock::now();
    const auto now_file = fs::file_time_type::clock::now();
    const auto file_tp = now_file + duration_cast<fs::file_time_type::duration>(sys_tp - now_sys);
    std::error_code ec;
    fs::last_write_time(dest, file_tp, ec);
}

void extract_one(gt3r::File& reader, u64 vol_base, const ArchiveFile& entry, const fs::path& dest,
                 bool keep_timestamps, Bytes& chunk_buf) {
    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create output file: " + dest.string());

    try {
        if (entry.packed) {
            Bytes stored = reader.read_at(vol_base + entry.offset, entry.stored_size);
            Bytes unpacked = unpack_file(stored, entry.size);
            if (!unpacked.empty()) {
                out.write(reinterpret_cast<const char*>(unpacked.data()), std::streamsize(unpacked.size()));
            }
        } else {
            u64 remaining = entry.size;
            u64 pos = vol_base + entry.offset;
            if (chunk_buf.size() < kStreamChunk) chunk_buf.resize(kStreamChunk);
            while (remaining > 0) {
                const size_t n = size_t(std::min<u64>(remaining, chunk_buf.size()));
                reader.read_at(pos, chunk_buf.data(), n);
                out.write(reinterpret_cast<const char*>(chunk_buf.data()), std::streamsize(n));
                if (!out) throw std::runtime_error("Write failed: " + dest.string());
                pos += n;
                remaining -= n;
            }
        }
        out.close();
        if (!out) throw std::runtime_error("Write failed on close: " + dest.string());
    } catch (...) {
        out.close();
        std::error_code ec;
        fs::remove(dest, ec);
        throw;
    }

    if (keep_timestamps) apply_timestamp(dest, entry.modified);
}

string boot_name_from_cnf(const gt3r::IniDocument& cnf) {
    string boot = cnf.get("", "BOOT2").value_or("");
    if (boot.empty()) throw FormatError("Missing BOOT2 in SYSTEM.CNF");
    const size_t colon = boot.find(':');
    if (colon != string::npos) boot = boot.substr(colon + 1);
    while (!boot.empty() && (boot.front() == '\\' || boot.front() == '/')) boot.erase(0, 1);
    const size_t semi = boot.find(';');
    if (semi != string::npos) boot.resize(semi);
    std::replace(boot.begin(), boot.end(), '\\', '/');
    if (boot.empty()) throw FormatError("Invalid BOOT2 in SYSTEM.CNF");
    return boot;
}

int extract_program(gt3r::File& file, const Options& opt) {
    const auto t0 = std::chrono::steady_clock::now();
    gt3r::Iso9660 iso(file);
    if (iso.volume_bytes() > file.size()) throw FormatError("Truncated disc image");
    const Bytes cnf_bytes = iso.read(need(iso, file, "SYSTEM.CNF"));
    const auto cnf = gt3r::IniDocument::parse(string(cnf_bytes.begin(), cnf_bytes.end()));
    const Bytes boot = iso.read(need(iso, file, boot_name_from_cnf(cnf)));
    const Bytes raw = iso.read(need(iso, file, "CORE.TT"));

    gt3r::CoreImage image;
    if (program_is_plain(raw)) {
        image = gt3r::CoreImage::decode(raw);
    } else {
        const auto k = find_program_key(boot, raw);
        if (!k) throw FormatError("Unable to open program image from disc");
        image = gt3r::CoreImage::decode(decipher_program(raw, *k));
    }

    if (!opt.dry_run) {
        const fs::path dest(opt.out_dir);
        if (dest.has_parent_path()) fs::create_directories(dest.parent_path());
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("Cannot create output file: " + dest.string());
        try {
            if (!image.program.empty()) {
                out.write(reinterpret_cast<const char*>(image.program.data()),
                          std::streamsize(image.program.size()));
            }
            out.close();
            if (!out) throw std::runtime_error("Write failed: " + dest.string());
        } catch (...) {
            out.close();
            std::error_code ec;
            fs::remove(dest, ec);
            throw;
        }
    }

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    if (!opt.quiet) {
        if (opt.dry_run) std::cout << "dry_run=1\n";
        std::cout << "load_address=0x" << std::hex << std::setw(8) << std::setfill('0') << image.load_address << '\n'
                  << "entry_point=0x" << std::setw(8) << image.entry_point << std::dec << std::setfill(' ') << '\n'
                  << "bytes=" << image.program.size() << '\n'
                  << "elapsed_ms=" << elapsed_ms << '\n';
    }
    return 0;
}

int parse_args(int argc, char** argv, Options& opt) {
    std::vector<string> positional;
    auto need_value = [&](int& i, const char* flag) -> string {
        if (i + 1 >= argc) throw std::invalid_argument(string("Missing value for ") + flag);
        return argv[++i];
    };
    for (int i = 1; i < argc; ++i) {
        const string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            usage(std::cout);
            return -1;
        } else if (arg == "-l" || arg == "--list") {
            opt.list = true;
        } else if (arg == "-i" || arg == "--info") {
            opt.info = true;
        } else if (arg == "-p" || arg == "--program") {
            opt.program = true;
        } else if (arg == "--dry-run") {
            opt.dry_run = true;
        } else if (arg == "--skip-existing") {
            opt.skip_existing = true;
        } else if (arg == "--keep-timestamps") {
            opt.keep_timestamps = true;
        } else if (arg == "-v" || arg == "--verbose") {
            opt.verbose = true;
        } else if (arg == "-q" || arg == "--quiet") {
            opt.quiet = true;
        } else if (arg == "-o" || arg == "--out") {
            opt.out_dir = need_value(i, arg.c_str());
        } else if (arg == "-f" || arg == "--filter") {
            string p = need_value(i, arg.c_str());
            while (!p.empty() && p.front() == '/') p.erase(0, 1);
            opt.filters.push_back(std::move(p));
        } else if (arg == "-g" || arg == "--glob") {
            opt.globs.push_back(need_value(i, arg.c_str()));
        } else if (arg == "-j" || arg == "--jobs") {
            const string v = need_value(i, arg.c_str());
            unsigned long n = std::stoul(v);
            if (n == 0 || n > 64) throw std::invalid_argument("--jobs must be between 1 and 64");
            opt.jobs = unsigned(n);
        } else if (!arg.empty() && arg[0] == '-') {
            throw std::invalid_argument("Unknown option: " + arg);
        } else {
            positional.push_back(arg);
        }
    }
    if (positional.empty()) throw std::invalid_argument("Missing input ISO or TT.VOL path");
    opt.input = positional[0];
    if (positional.size() >= 2) {
        if (!opt.out_dir.empty()) throw std::invalid_argument("Output directory specified twice");
        opt.out_dir = positional[1];
    }
    if (positional.size() > 2) throw std::invalid_argument("Too many positional arguments");
    if (opt.list && opt.info) throw std::invalid_argument("Use only one of --list or --info");
    if (opt.program && (opt.list || opt.info))
        throw std::invalid_argument("--program cannot be combined with --list or --info");
    if (!opt.list && !opt.info && !opt.dry_run && opt.out_dir.empty())
        throw std::invalid_argument("Missing output path (or pass --list / --info / --dry-run)");
    return 0;
}

void print_info(const VolumeSource& src, const std::vector<const ArchiveFile*>& selected) {
    u64 unpacked_bytes = 0, stored_bytes = 0;
    size_t packed_count = 0;
    struct DirInfo {
        size_t files = 0;
        u64 bytes = 0;
    };
    std::map<string, DirInfo> dirs;
    for (const auto* f : selected) {
        unpacked_bytes += f->size;
        stored_bytes += f->packed ? f->stored_size : f->size;
        packed_count += f->packed ? 1 : 0;
        const size_t slash = f->path.find('/');
        const string top = slash == string::npos ? "<root>" : f->path.substr(0, slash);
        dirs[top].files++;
        dirs[top].bytes += f->size;
    }
    std::cout << "source=" << (src.from_iso ? "iso" : "vol") << '\n'
              << "volume.bytes=" << src.length << '\n'
              << "volume.index_offset=" << src.index.offset << '\n'
              << "volume.total_files=" << src.index.files.size() << '\n'
              << "selected.files=" << selected.size() << '\n'
              << "selected.packed=" << packed_count << '\n'
              << "selected.stored_bytes=" << stored_bytes << '\n'
              << "selected.unpacked_bytes=" << unpacked_bytes << '\n';
    for (const auto& [name, d] : dirs) {
        std::cout << "dir." << name << ".files=" << d.files << '\n'
                  << "dir." << name << ".bytes=" << d.bytes << '\n';
    }
}

} // namespace

int main(int argc, char** argv) {
    Options opt;
    try {
        if (parse_args(argc, argv, opt) < 0) return 0;
    } catch (const std::exception& e) {
        std::cerr << "ttunpack: " << e.what() << "\n\n";
        usage(std::cerr);
        return 2;
    }

    try {
        gt3r::log_set_level(gt3r::LogLevel::Warn);
        auto file = gt3r::File::open(opt.input);
        if (!file) throw FormatError("Cannot open input file: " + opt.input);

        if (opt.program) return extract_program(*file, opt);

        const auto t0 = std::chrono::steady_clock::now();
        const VolumeSource src = open_volume(*file);

        std::vector<const ArchiveFile*> selected;
        selected.reserve(src.index.files.size());
        for (const auto& f : src.index.files) {
            if (matches_filters(f.path, opt)) selected.push_back(&f);
        }

        if (opt.info) {
            print_info(src, selected);
            return 0;
        }

        if (opt.list) {
            for (const auto* f : selected) {
                if (opt.quiet) {
                    std::cout << f->path << '\n';
                } else {
                    std::cout << f->size << '\t' << (f->packed ? "packed" : "raw") << '\t' << f->path << '\n';
                }
            }
            return 0;
        }

        u64 total_bytes = 0;
        for (const auto* f : selected) total_bytes += f->size;

        if (opt.dry_run) {
            if (!opt.quiet) {
                std::cout << "dry_run=1\n"
                          << "selected=" << selected.size() << '\n'
                          << "bytes=" << total_bytes << '\n';
            }
            return 0;
        }

        const fs::path root(opt.out_dir);
        fs::create_directories(root);

        // Pre-create all unique parent directories once on the main thread.
        std::set<string> parent_dirs;
        for (const auto* f : selected) {
            const size_t slash = f->path.rfind('/');
            if (slash != string::npos) parent_dirs.insert(f->path.substr(0, slash));
        }
        for (const auto& dir : parent_dirs) fs::create_directories(root / fs::path(dir));

        unsigned jobs = opt.jobs ? opt.jobs : std::max(1u, std::thread::hardware_concurrency());
        jobs = std::min<unsigned>(jobs, std::max<unsigned>(1u, unsigned(selected.size())));

        std::atomic<size_t> next_idx{0};
        std::atomic<size_t> extracted{0};
        std::atomic<size_t> skipped{0};
        std::atomic<u64> written_bytes{0};
        std::atomic<bool> failed{false};
        std::mutex err_mutex;
        std::mutex log_mutex;
        string first_error;

        auto worker = [&]() {
            try {
                auto local_file = gt3r::File::open(opt.input);
                if (!local_file) throw FormatError("Worker cannot open input file: " + opt.input);
                Bytes chunk_buf;
                while (!failed.load(std::memory_order_relaxed)) {
                    const size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
                    if (idx >= selected.size()) break;
                    const ArchiveFile& entry = *selected[idx];
                    const fs::path dest = root / fs::path(entry.path);
                    if (opt.skip_existing) {
                        std::error_code ec;
                        if (fs::is_regular_file(dest, ec) && !ec && fs::file_size(dest, ec) == entry.size && !ec) {
                            skipped.fetch_add(1, std::memory_order_relaxed);
                            continue;
                        }
                    }
                    extract_one(*local_file, src.base, entry, dest, opt.keep_timestamps, chunk_buf);
                    extracted.fetch_add(1, std::memory_order_relaxed);
                    written_bytes.fetch_add(entry.size, std::memory_order_relaxed);
                    if (opt.verbose) {
                        std::lock_guard lock(log_mutex);
                        std::cout << entry.path << '\n';
                    }
                }
            } catch (const std::exception& e) {
                failed.store(true, std::memory_order_relaxed);
                std::lock_guard lock(err_mutex);
                if (first_error.empty()) first_error = e.what();
            }
        };

        if (jobs <= 1) {
            worker();
        } else {
            std::vector<std::thread> threads;
            threads.reserve(jobs);
            for (unsigned t = 0; t < jobs; ++t) threads.emplace_back(worker);
            for (auto& th : threads) th.join();
        }

        if (failed.load()) {
            std::cerr << "ttunpack failed: " << first_error << '\n';
            return 1;
        }

        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        if (!opt.quiet) {
            std::cout << "unpacked=" << extracted.load() << '\n'
                      << "skipped=" << skipped.load() << '\n'
                      << "bytes=" << written_bytes.load() << '\n'
                      << "elapsed_ms=" << elapsed_ms << '\n';
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ttunpack failed: " << e.what() << '\n';
        return 1;
    }
}
