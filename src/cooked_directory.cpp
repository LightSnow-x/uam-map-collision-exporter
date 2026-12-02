#include "uam/detail/cooked_directory.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <system_error>

namespace uam::collision {
namespace {

std::string PathText(const std::filesystem::path &path) {
    const auto utf8 = path.generic_u8string();
    return {utf8.begin(), utf8.end()};
}

}

std::string FoldPath(std::string_view text) {
    std::string folded(text);
    for (char &character : folded) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return folded;
}

CookedDirectory::CookedDirectory(const std::function<bool()> &cancelled) : cancelled_(cancelled) {}

bool CookedDirectory::Cancelled() const { return cancelled_ && cancelled_(); }

bool CookedDirectory::Open(const std::filesystem::path &root, std::string &error) {
    std::unordered_map<std::string, Entry> entries;
    for (const std::string_view mount : std::array<std::string_view, 2>{"Game", "Engine"}) {
        const auto directory = root / mount;
        std::error_code ec;
        const auto state = std::filesystem::symlink_status(directory, ec);
        if (mount == "Engine" && (ec == std::errc::no_such_file_or_directory ||
                                  state.type() == std::filesystem::file_type::not_found)) {
            continue;
        }
        if (ec || !std::filesystem::is_directory(state)) {
            error = "Cooked directory required: " + PathText(directory);
            return false;
        }

        std::filesystem::recursive_directory_iterator it(directory, ec);
        const std::filesystem::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            if (Cancelled()) {
                error = "Export cancelled";
                return false;
            }
            const auto entryState = it->symlink_status(ec);
            if (ec) {
                break;
            }
            if (!std::filesystem::is_regular_file(entryState)) {
                continue;
            }
            const auto extension = FoldPath(PathText(it->path().extension()));
            if (extension != ".umap" && extension != ".uasset" && extension != ".uexp") {
                continue;
            }
            std::string logical = "/" + PathText(it->path().lexically_relative(root));
            const auto key = FoldPath(logical);
            if (!entries.emplace(key, Entry{it->path(), logical, {}}).second) {
                error = "Duplicate cooked resource path: " + logical;
                return false;
            }
        }
        if (ec) {
            error = "Cannot index " + PathText(directory) + ": " + ec.message();
            return false;
        }
    }
    entries_ = std::move(entries);
    error.clear();
    return true;
}

std::vector<std::string> CookedDirectory::Levels(std::string_view prefix) const {
    const auto foldedPrefix = FoldPath(prefix);
    std::vector<std::string> levels;
    for (const auto &[key, entry] : entries_) {
        if (key.starts_with(foldedPrefix) && key.ends_with(".umap")) {
            levels.push_back(entry.logical.substr(0, entry.logical.size() - 5));
        }
    }
    std::sort(levels.begin(), levels.end());
    return levels;
}

std::optional<std::string> CookedDirectory::FindLevel(std::string_view level) const {
    auto key = FoldPath(level);
    if (!key.starts_with("/game/")) {
        return std::nullopt;
    }
    if (!key.ends_with(".umap")) {
        key += ".umap";
    }
    const auto entry = entries_.find(key);
    if (entry == entries_.end()) {
        return std::nullopt;
    }
    return entry->second.logical.substr(0, entry->second.logical.size() - 5);
}

bool CookedDirectory::Contains(std::string_view logical) const {
    return entries_.contains(FoldPath(logical));
}

std::optional<CookedDirectory::Stamp> CookedDirectory::Stat(const std::filesystem::path &path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) {
        return std::nullopt;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return std::nullopt;
    }
    return Stamp{size, time};
}

bool CookedDirectory::Read(std::string_view logical, std::vector<std::uint8_t> &bytes,
                           std::string &error) {
    bytes.clear();
    if (Cancelled()) {
        error = "Export cancelled";
        return false;
    }
    const auto key = FoldPath(logical);
    const auto found = entries_.find(key);
    if (found == entries_.end()) {
        error = "Missing cooked resource: " + std::string(logical);
        return false;
    }

    auto &entry = found->second;
    const auto stamp = Stat(entry.path);
    const std::uintmax_t maximum = (key.ends_with(".uexp") ? 128U : 64U) * 1024U * 1024U;
    if (!stamp || stamp->size == 0 || stamp->size > maximum) {
        error = "Unavailable or invalid resource size: " + entry.logical;
        return false;
    }
    if (entry.readStamp && stamp != entry.readStamp) {
        error = "Cooked resource changed: " + entry.logical;
        return false;
    }

    std::ifstream input(entry.path, std::ios::binary);
    if (!input) {
        error = "Cannot open cooked resource: " + entry.logical;
        return false;
    }
    std::vector<std::uint8_t> contents(static_cast<std::size_t>(stamp->size));
    for (std::size_t offset = 0; offset < contents.size();) {
        if (Cancelled()) {
            error = "Export cancelled";
            return false;
        }
        const auto length = std::min<std::size_t>(contents.size() - offset, 1024U * 1024U);
        if (!input.read(reinterpret_cast<char *>(contents.data() + offset),
                        static_cast<std::streamsize>(length))) {
            error = "Cannot read cooked resource: " + entry.logical;
            return false;
        }
        offset += length;
    }
    if (Stat(entry.path) != stamp) {
        error = "Cooked resource changed: " + entry.logical;
        return false;
    }
    entry.readStamp = stamp;
    bytes = std::move(contents);
    error.clear();
    return true;
}

bool CookedDirectory::CheckUnchanged(std::string &error) const {
    for (const auto &[key, entry] : entries_) {
        if (Cancelled()) {
            error = "Export cancelled";
            return false;
        }
        if (entry.readStamp && Stat(entry.path) != entry.readStamp) {
            error = "Cooked resource changed: " + entry.logical;
            return false;
        }
    }
    return true;
}

}
