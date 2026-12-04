#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace sportscompiled::hle {

// Read-only view of the Wii data partition extracted by dtk. Offsets refer to
// the decrypted partition, not to the WBFS or ISO file on the host.
class ExtractedDisc {
public:
    bool Mount(const std::filesystem::path& directory, std::string& error);
    std::span<const uint8_t> FileSystemTable() const noexcept { return fst_; }
    bool Read(uint64_t byte_offset, std::span<uint8_t> out) const;
    const std::filesystem::path* FileAt(uint64_t byte_offset) const noexcept;

private:
    struct Extent {
        uint64_t offset;
        uint64_t size;
        std::filesystem::path path;
    };

    std::vector<uint8_t> fst_;
    std::vector<Extent> files_;
};

} // namespace sportscompiled::hle
