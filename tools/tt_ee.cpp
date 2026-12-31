#include "tt_ee.h"
#include "base/file.h"

#include <stdexcept>
#include <zlib.h>

// Never install the interpreter's optional GT3 library substitutions for TT.
namespace gt3r::diff {
u32 pa(u32) { throw std::logic_error("GT3 address requested for TT"); }
}

namespace tt {
namespace {
using namespace gt3r;
using gt3r::diff::Ee;
constexpr u32 load = programStart, imageEnd = 0x61b5fc, gp = 0x6235f0;
constexpr u32 imageSize = imageEnd - load;

void verify_program(ByteSpan bytes) {
    if (bytes.size() < textEnd - load || crc32(0, bytes.data(), textEnd - load) != 0xed1af58f)
        throw FormatError("Expected unmodified Tourist Trophy US 1.00 program text");
}
} // namespace

Bytes read_snapshot(const char* path) {
    const auto file = File::open(path);
    if (!file || file->size() != Ee::kRamSize) throw FormatError("Expected 32 MiB of raw EE RAM");
    auto ram = file->read_at(0, Ee::kRamSize);
    verify_program(ByteSpan(ram).subspan(load));
    return ram;
}

void load_snapshot(Ee& ee, ByteSpan ram) {
    if (ram.size() != Ee::kRamSize) throw std::runtime_error("Expected a full EE snapshot");
    ee.load_program(ram.subspan(load), load, textEnd, 0, 0, gp);
    ee.write_bytes(0, ram.first(load));
}

void load_program(Ee& ee, const char* path) {
    const auto file = File::open(path);
    const bool image = file && file->size() == imageSize;
    if (!image && (!file || file->size() != Ee::kRamSize)) throw FormatError("Expected 32 MiB of raw EE RAM");
    // A snapshot holds the program image at its load address.
    const auto bytes = file->read_at(image ? 0 : load, imageSize);
    verify_program(bytes);
    ee.load_program(bytes, load, textEnd, 0, 0, gp);
}
} // namespace tt
