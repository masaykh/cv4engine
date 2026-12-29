// Reader for uncompressed .FPK archives.
// SPDX-License-Identifier: Apache-2.0
#ifndef _WIN32
#define _FILE_OFFSET_BITS 64 // must precede every system header
#endif

#include "fpk_archive.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>

namespace cv4engine {
namespace {

constexpr uint32_t kMaxNameLength = 1024;
constexpr uint64_t kMinEntryBytes = 4 + 4 + 8 + 4 + 4; // with the shortest name
constexpr std::size_t kBufferBytes = 64 * 1024;

struct FileCloser {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, FileCloser>;

// Plain fseek/ftell use a 32-bit long on Windows.
bool seekTo(std::FILE* file, uint64_t pos, int origin = SEEK_SET) {
#ifdef _WIN32
    return _fseeki64(file, static_cast<long long>(pos), origin) == 0;
#else
    return fseeko(file, static_cast<off_t>(pos), origin) == 0;
#endif
}

int64_t tell(std::FILE* file) {
#ifdef _WIN32
    return _ftelli64(file);
#else
    return ftello(file);
#endif
}

bool readBytes(std::FILE* file, void* out, std::size_t size) {
    return std::fread(out, 1, size, file) == size;
}

bool readU32(std::FILE* file, uint32_t& value) {
    std::array<uint8_t, 4> b;
    if (!readBytes(file, b.data(), b.size()))
        return false;
    value = uint32_t{b[0]} | uint32_t{b[1]} << 8 | uint32_t{b[2]} << 16 | uint32_t{b[3]} << 24;
    return true;
}

bool inside(const FpkArchive::Entry& entry, uint64_t fileSize) {
    return uint64_t{entry.offset} + entry.size <= fileSize;
}

std::string lookupKey(std::string name) {
    for (char& c : name) {
        if (c == '\\')
            c = '/';
        else if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return name;
}

bool fail(const std::string& path, const char* why) {
    std::fprintf(stderr, "[fpk] %s: %s\n", path.c_str(), why);
    return false;
}

// Returns NULL on success, otherwise what is wrong.
const char* readDirectory(std::FILE* file, uint64_t fileSize,
                          std::vector<std::pair<std::string, FpkArchive::Entry>>& entries) {
    uint32_t version = 0;
    if (!readU32(file, version))
        return "file too short";
    uint64_t pos = 4;
    if (version == 4) {
        std::array<char, 5> tag; // "FPK_" and one byte of unknown meaning
        if (!readBytes(file, tag.data(), tag.size()))
            return "file too short";
        if (std::memcmp(tag.data(), "FPK_", 4) != 0)
            return "signature missing";
        pos += tag.size();
    } else if (version != 2) {
        return "unknown version";
    }

    uint32_t count = 0;
    if (!readU32(file, count))
        return "file too short";
    pos += 4;
    if (count > (fileSize - pos) / kMinEntryBytes)
        return "entry count does not fit the file";

    // Not the full count: it is only a claim until the entries have been read.
    entries.reserve(std::min<uint32_t>(count, 4096));
    std::array<char, kMaxNameLength + 8> field; // padded name and the ignored bytes
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t length = 0;
        if (!readU32(file, length))
            return "directory is cut off";
        if (length < 1 || length > kMaxNameLength)
            return "bad name length";
        const uint32_t padded = (length + 3) & ~uint32_t{3};
        FpkArchive::Entry entry{};
        if (!readBytes(file, field.data(), padded + 8) || !readU32(file, entry.size) ||
            !readU32(file, entry.offset))
            return "directory is cut off";
        if (!inside(entry, fileSize))
            return "entry lies outside the file";

        std::string name(field.data(), length);
        for (char& c : name) {
            c = static_cast<char>(static_cast<uint8_t>(c) - 1);
            if (c == '\\')
                c = '/';
        }
        entries.emplace_back(std::move(name), entry);
    }
    return nullptr;
}

} // namespace

bool FpkArchive::open(const std::string& path) {
    m_path.clear();
    m_fileSize = 0;
    m_entries.clear();
    m_index.clear();

    File file(std::fopen(path.c_str(), "rb"));
    if (!file)
        return fail(path, "cannot open");
    std::setvbuf(file.get(), nullptr, _IOFBF, kBufferBytes);
    if (!seekTo(file.get(), 0, SEEK_END))
        return fail(path, "cannot seek");
    const int64_t size = tell(file.get());
    if (size < 0 || !seekTo(file.get(), 0))
        return fail(path, "cannot seek");

    try {
        std::vector<std::pair<std::string, Entry>> entries;
        if (const char* why = readDirectory(file.get(), static_cast<uint64_t>(size), entries))
            return fail(path, why);
        std::unordered_map<std::string, std::size_t> index;
        index.reserve(entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i)
            index[lookupKey(entries[i].first)] = i; // a later duplicate wins

        m_path = path;
        m_fileSize = static_cast<uint64_t>(size);
        m_entries = std::move(entries);
        m_index = std::move(index);
    } catch (const std::bad_alloc&) {
        return fail(path, "out of memory");
    }
    return true;
}

const FpkArchive::Entry* FpkArchive::find(const std::string& path) const {
    const auto it = m_index.find(lookupKey(path));
    return it == m_index.end() ? nullptr : &m_entries[it->second].second;
}

bool FpkArchive::readEntry(const Entry& entry, std::vector<uint8_t>& out) const {
    out.clear();
    if (m_path.empty())
        return fail("(no archive)", "not open");
    if (!inside(entry, m_fileSize))
        return fail(m_path, "entry lies outside the file");

    File file(std::fopen(m_path.c_str(), "rb"));
    if (!file)
        return fail(m_path, "cannot open");
    if (entry.size == 0)
        return true;
    try {
        out.resize(entry.size);
    } catch (const std::bad_alloc&) {
        return fail(m_path, "out of memory");
    } catch (const std::length_error&) { // 32-bit builds
        return fail(m_path, "entry too large");
    }
    if (!seekTo(file.get(), entry.offset) || !readBytes(file.get(), out.data(), out.size())) {
        out.clear();
        return fail(m_path, "cannot read entry");
    }
    return true;
}

const std::vector<const FpkArchive*>& archivesOf(const std::string& root) {
    static std::mutex mutex;
    static std::map<std::string, std::vector<const FpkArchive*>> known;
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = known.find(root);
    if (it != known.end())
        return it->second;
    std::vector<std::pair<bool, std::string>> files; // no patch, name
    std::error_code ec;
    for (std::filesystem::directory_iterator dir(root + "/Assets", ec), end; !ec && dir != end; dir.increment(ec)) {
        const std::string name = dir->path().filename().string(), low = lookupKey(name);
        if (low.size() > 4 && low.compare(low.size() - 4, 4, ".fpk") == 0)
            files.emplace_back(low.find("patch") == std::string::npos, name);
    }
    std::sort(files.begin(), files.end());
    std::vector<const FpkArchive*>& out = known[root];
    for (const auto& file : files) {
        auto archive = std::make_unique<FpkArchive>();
        if (!archive->open(root + "/Assets/" + file.second))
            continue;
        std::fprintf(stderr, "[fpk] %s: %zu files\n", archive->path().c_str(), archive->entries().size());
        out.push_back(archive.release()); // for the whole run
    }
    return out;
}

} // namespace cv4engine
