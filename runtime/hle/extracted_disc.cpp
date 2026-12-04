#include "hle/extracted_disc.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <string_view>
#include <utility>

namespace sportscompiled::hle {
namespace {

namespace fs = std::filesystem;

constexpr size_t kBootHeaderSize = 0x42Cu;
constexpr size_t kMaxFstSize = 1024u * 1024u;
constexpr size_t kNodeSize = 12u;
constexpr std::array<uint8_t, 8> kDiscId{'R', 'S', 'P', 'E', '0', '1', 0, 1};

uint32_t ReadBe32(const uint8_t* p) {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

uint64_t WordToByteOffset(uint32_t words) {
    return uint64_t{words} * 4u;
}

bool ReadFile(const fs::path& path, uint64_t offset, std::span<uint8_t> out) {
    std::ifstream file(path, std::ios::binary);
    return file.seekg(static_cast<std::streamoff>(offset)) &&
           file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
}

bool FileHasSize(const fs::path& path, uint64_t size) {
    std::error_code ec;
    return fs::is_regular_file(path, ec) && fs::file_size(path, ec) == size && !ec;
}

} // namespace

bool ExtractedDisc::Mount(const fs::path& directory, std::string& error) {
    const auto fail = [&](std::string message) {
        error = std::move(message);
        return false;
    };
    const fs::path sys = directory / "sys";
    std::array<uint8_t, kBootHeaderSize> boot{};
    if (!ReadFile(sys / "boot.bin", 0, boot) ||
        !std::equal(kDiscId.begin(), kDiscId.end(), boot.begin()) ||
        ReadBe32(boot.data() + 0x18) != 0x5D1C9EA3u) {
        return fail("expected sys/boot.bin from Wii Sports USA Revision 1 (RSPE01)");
    }

    const uint64_t fst_offset = WordToByteOffset(ReadBe32(boot.data() + 0x424));
    const uint64_t fst_size = WordToByteOffset(ReadBe32(boot.data() + 0x428));
    const fs::path fst_path = sys / "fst.bin";
    if (fst_offset == 0 || fst_size < kNodeSize || fst_size > kMaxFstSize ||
        !FileHasSize(fst_path, fst_size)) {
        return fail("sys/fst.bin does not match the disc header");
    }
    std::vector<uint8_t> fst(static_cast<size_t>(fst_size));
    if (!ReadFile(fst_path, 0, fst)) {
        return fail("could not read sys/fst.bin");
    }
    const uint32_t count = ReadBe32(fst.data() + 8);
    if (fst[0] != 1 || count == 0 || count > fst.size() / kNodeSize) {
        return fail("invalid disc filesystem root");
    }

    struct Directory {
        uint32_t index;
        uint32_t end;
        fs::path path;
    };
    std::vector<Directory> parents{{0, count, directory / "files"}};
    std::vector<Extent> files{{fst_offset, fst_size, fst_path}};
    const size_t names_offset = count * kNodeSize;
    for (uint32_t i = 1; i < count; ++i) {
        while (i == parents.back().end) {
            parents.pop_back();
        }
        const auto* node = fst.data() + i * kNodeSize;
        const size_t name_offset = names_offset + (ReadBe32(node) & 0x00FFFFFFu);
        if (name_offset >= fst.size()) {
            return fail("invalid disc filesystem name offset");
        }
        const auto end = std::find(fst.begin() + name_offset, fst.end(), uint8_t{0});
        if (end == fst.end()) {
            return fail("unterminated disc filesystem name");
        }
        const std::string_view name(reinterpret_cast<const char*>(fst.data() + name_offset),
                                    end - (fst.begin() + name_offset));
        if (name.empty() || name == "." || name == ".." ||
            name.find_first_of("/\\") != std::string_view::npos) {
            return fail("invalid disc filesystem name");
        }

        fs::path path = parents.back().path / name;
        const uint32_t arg1 = ReadBe32(node + 4);
        const uint32_t arg2 = ReadBe32(node + 8);
        if (node[0] == 1) {
            if (arg1 != parents.back().index || arg2 <= i || arg2 > parents.back().end ||
                parents.size() >= 64) {
                return fail("invalid disc filesystem directory");
            }
            parents.push_back({i, arg2, std::move(path)});
        } else if (node[0] == 0) {
            if (!FileHasSize(path, arg2)) {
                return fail("missing or incorrectly sized disc file: " + path.string());
            }
            if (arg2 != 0) {
                files.push_back({WordToByteOffset(arg1), arg2, std::move(path)});
            }
        } else {
            return fail("invalid disc filesystem entry type");
        }
    }

    std::sort(files.begin(), files.end(), [](const Extent& a, const Extent& b) {
        return a.offset < b.offset;
    });
    for (size_t i = 1; i < files.size(); ++i) {
        if (files[i - 1].offset + files[i - 1].size > files[i].offset) {
            return fail("overlapping disc filesystem extents");
        }
    }
    fst_ = std::move(fst);
    files_ = std::move(files);
    error.clear();
    return true;
}

const fs::path* ExtractedDisc::FileAt(uint64_t byte_offset) const noexcept {
    const auto next = std::upper_bound(files_.begin(), files_.end(), byte_offset,
                                       [](uint64_t offset, const Extent& file) {
                                           return offset < file.offset;
                                       });
    if (next == files_.begin()) {
        return nullptr;
    }
    const Extent& file = *(next - 1);
    return byte_offset - file.offset < file.size ? &file.path : nullptr;
}

bool ExtractedDisc::Read(uint64_t byte_offset, std::span<uint8_t> out) const {
    auto next = std::upper_bound(files_.begin(), files_.end(), byte_offset,
                                 [](uint64_t offset, const Extent& file) {
                                     return offset < file.offset;
                                 });
    if (next == files_.begin() || out.empty()) {
        return false;
    }
    const Extent& file = *(next - 1);
    const uint64_t offset_in_file = byte_offset - file.offset;
    const uint64_t padded_size = (file.size + 31u) & ~uint64_t{31u};
    if (offset_in_file >= file.size || out.size() > padded_size - offset_in_file) {
        return false;
    }
    // DVD callers round the final transfer up to 32 bytes. That tail can
    // include alignment gaps and the start of the next tightly packed file.
    while (!out.empty()) {
        const Extent& extent = *(next - 1);
        const uint64_t end = extent.offset + extent.size;
        if (byte_offset < end) {
            const auto n = static_cast<size_t>(std::min<uint64_t>(out.size(), end - byte_offset));
            if (!ReadFile(extent.path, byte_offset - extent.offset, out.first(n))) {
                return false;
            }
            byte_offset += n;
            out = out.subspan(n);
        }
        if (next == files_.end()) {
            std::ranges::fill(out, uint8_t{0});
            break;
        }
        const auto gap = static_cast<size_t>(std::min<uint64_t>(out.size(), next->offset - byte_offset));
        std::ranges::fill(out.first(gap), uint8_t{0});
        byte_offset += gap;
        out = out.subspan(gap);
        ++next;
    }
    return true;
}

} // namespace sportscompiled::hle
