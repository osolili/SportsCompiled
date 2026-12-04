#include "hle/extracted_disc.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <fstream>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using sportscompiled::hle::ExtractedDisc;

void Put32(uint8_t* out, uint32_t value) {
    for (int i = 3; i >= 0; --i) {
        out[i] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

void Write(const fs::path& path, std::span<const uint8_t> data) {
    std::ofstream out(path, std::ios::binary);
    assert(out.write(reinterpret_cast<const char*>(data.data()), data.size()));
}

} // namespace

int main() {
    const fs::path dir = "test-disc";
    fs::create_directories(dir / "sys");
    fs::create_directories(dir / "files/folder");

    constexpr char names[] = "folder\0a.bin\0b.bin\0";
    std::array<uint8_t, 4 * 12 + sizeof(names)> fst{};
    const auto node = [&](size_t i, uint32_t type_and_name, uint32_t a, uint32_t b) {
        Put32(fst.data() + i * 12, type_and_name);
        Put32(fst.data() + i * 12 + 4, a);
        Put32(fst.data() + i * 12 + 8, b);
    };
    node(0, 0x01000000, 0, 4);
    node(1, 0x01000000, 0, 3);
    node(2, 7, 0x200, 5);
    node(3, 13, 0x202, 3);
    std::copy(std::begin(names), std::end(names), fst.begin() + 4 * 12);

    std::array<uint8_t, 0x440> boot{};
    constexpr std::string_view id = "RSPE01";
    std::copy(id.begin(), id.end(), boot.begin());
    boot[7] = 1;
    Put32(boot.data() + 0x18, 0x5D1C9EA3);
    Put32(boot.data() + 0x424, 0x100);
    static_assert(fst.size() % 4 == 0);
    Put32(boot.data() + 0x428, fst.size() / 4);
    Write(dir / "sys/boot.bin", boot);
    Write(dir / "sys/fst.bin", fst);
    Write(dir / "files/folder/a.bin", std::array<uint8_t, 5>{1, 2, 3, 4, 5});
    Write(dir / "files/b.bin", std::array<uint8_t, 3>{6, 7, 8});

    ExtractedDisc disc;
    std::string error;
    assert(disc.Mount(dir, error));
    assert(std::ranges::equal(fst, disc.FileSystemTable()));
    assert(disc.FileAt(0x804) && disc.FileAt(0x804)->filename() == "a.bin");
    assert(disc.FileAt(0x806) == nullptr);
    assert(disc.FileAt(0x808) && disc.FileAt(0x808)->filename() == "b.bin");
    std::array<uint8_t, 4> out{};
    assert(disc.Read(0x400, out));
    assert(std::equal(out.begin(), out.end(), fst.begin()));
    assert(disc.Read(0x804, out));
    assert((out == std::array<uint8_t, 4>{5, 0, 0, 0}));
    assert(disc.Read(0x808, out));
    assert((out == std::array<uint8_t, 4>{6, 7, 8, 0}));
    std::array<uint8_t, 8> cross_extent{};
    assert(disc.Read(0x804, cross_extent));
    assert((cross_extent == std::array<uint8_t, 8>{5, 0, 0, 0, 6, 7, 8, 0}));
    assert(!disc.Read(0x806, out)); // no read that starts inside padding
    std::array<uint8_t, 33> too_long{};
    assert(!disc.Read(0x800, too_long));
    assert(!disc.Read(0x900, out));
    assert(!disc.Read(UINT64_MAX, out));
    assert(!disc.Read(0x800, {}));

    boot[7] = 0;
    Write(dir / "sys/boot.bin", boot);
    ExtractedDisc invalid;
    assert(!invalid.Mount(dir, error));
    assert(!error.empty() && invalid.FileSystemTable().empty());
    boot[7] = 1;
    Write(dir / "sys/boot.bin", boot);
    fst[4 * 12] = '/';
    Write(dir / "sys/fst.bin", fst);
    assert(!invalid.Mount(dir, error));
}
