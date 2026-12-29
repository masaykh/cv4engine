// Reader for uncompressed .FPK archives.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cv4engine {

class FpkArchive {
public:
    struct Entry {
        uint32_t offset; // from the start of the archive file
        uint32_t size;
    };

    // Reads the directory only. On failure the object is left empty.
    bool open(const std::string& path);

    // Ignores ASCII case and accepts both slashes. The pointer lives until the next open().
    const Entry* find(const std::string& path) const;

    // Opens the file anew each time, so several threads may read at once.
    bool readEntry(const Entry& entry, std::vector<uint8_t>& out) const;

    const std::string& path() const { return m_path; }

    // In file order, duplicates included, names with '/'.
    const std::vector<std::pair<std::string, Entry>>& entries() const { return m_entries; }

private:
    std::string m_path;
    uint64_t m_fileSize = 0;
    std::vector<std::pair<std::string, Entry>> m_entries;
    std::unordered_map<std::string, std::size_t> m_index; // normalized name -> m_entries
};

// Every archive directly in "<root>/Assets", whatever its name; read once and shared.
// Patches ("...Patch0.FPK") come first, so that the first hit is the one to use.
const std::vector<const FpkArchive*>& archivesOf(const std::string& root);

} // namespace cv4engine
