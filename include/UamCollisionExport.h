#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace uam::collision {

enum class Region { China, Global };

enum class ExportStatus {
    Complete,
    Partial,
    InputError,
    Empty,
    Cancelled,
    OutputError,
    ValidationError,
    InternalError
};

struct ExportOptions {
    Region region = Region::China;
    bool singleLevel = false;
    std::function<bool()> cancelled;
};

struct ExportResult {
    ExportStatus status = ExportStatus::InternalError;
    std::string detail;
    std::filesystem::path collisionFile;
    std::uint64_t meshes = 0;
    std::uint64_t instances = 0;
    std::uint64_t skipped = 0;
};

bool ListLevels(const std::filesystem::path &cooked, std::vector<std::string> &levels,
                std::string &error);

ExportResult ExportMap(const std::filesystem::path &cooked, std::string_view level,
                       const std::filesystem::path &output, const ExportOptions &options = {});

}
