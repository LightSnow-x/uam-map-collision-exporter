#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace uam::collision {

std::string FoldPath(std::string_view text);

class CookedDirectory {
  public:
    explicit CookedDirectory(const std::function<bool()> &cancelled);

    bool Open(const std::filesystem::path &root, std::string &error);
    std::vector<std::string> Levels(std::string_view prefix = "/Game/") const;
    std::optional<std::string> FindLevel(std::string_view level) const;
    bool Contains(std::string_view logical) const;
    bool Read(std::string_view logical, std::vector<std::uint8_t> &bytes, std::string &error);
    bool CheckUnchanged(std::string &error) const;
    bool Cancelled() const;

  private:
    struct Stamp {
        std::uintmax_t size;
        std::filesystem::file_time_type modified;
        bool operator==(const Stamp &) const = default;
    };

    struct Entry {
        std::filesystem::path path;
        std::string logical;
        std::optional<Stamp> readStamp;
    };

    static std::optional<Stamp> Stat(const std::filesystem::path &path);

    std::function<bool()> cancelled_;
    std::unordered_map<std::string, Entry> entries_;
};

}
