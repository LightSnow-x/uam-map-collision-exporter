#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <unordered_map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace uam::collision {
using Bytes = std::span<const std::uint8_t>;

struct ReadStatus final {
    const char *error{};
    explicit operator bool() const noexcept { return error == nullptr; }
    bool Fail(const char *message) noexcept {
        if (!error)
            error = message;
        return false;
    }
};

struct ByteReader {
    Bytes bytes;
    ReadStatus &status;
    std::size_t offset{};

    Bytes Take(std::size_t size) {
        if (!status)
            return {};
        if (offset > bytes.size() || size > bytes.size() - offset) {
            status.Fail("Cooked data bounds");
            offset = bytes.size();
            return {};
        }
        const auto result = bytes.subspan(offset, size);
        offset += size;
        return result;
    }

    template <class T> T Read() {
        T result{};
        const auto value = Take(sizeof(result));
        if (status)
            std::memcpy(&result, value.data(), sizeof(result));
        return result;
    }
};

struct Property final {
    std::string name, type, inner;
    Bytes value;
    bool boolean{};
    std::int32_t arrayIndex{};
};
struct CookedImport final {
    std::string type, name;
    std::int32_t outer{};
};
struct CookedExport final {
    std::string name;
    std::int32_t type{}, archetype{}, outer{};
    std::uint64_t offset{}, size{};
};
class CookedPackage final {
  public:
    static std::optional<CookedPackage> TryLoad(std::string path, Bytes header,
                                                std::vector<std::uint8_t> data, ReadStatus &status);
    std::string Name(Bytes bytes, ReadStatus &status, std::size_t offset = 0) const;
    std::string ObjectPath(std::int32_t index, ReadStatus &status) const;
    std::string ObjectName(std::int32_t index, ReadStatus &status) const;
    std::string ObjectClassName(std::int32_t index, ReadStatus &status) const;
    Bytes ExportData(std::size_t index, ReadStatus &status) const;
    std::vector<Property> Properties(Bytes data, ReadStatus &status,
                                     std::size_t *consumed = nullptr) const;
    std::vector<std::vector<Property>> StructArray(const Property &property,
                                                   ReadStatus &status) const;
    const std::vector<CookedExport> &Exports() const noexcept { return exports_; }
    const std::string &Path() const noexcept { return path_; }

  private:
    CookedPackage(std::string path, std::vector<std::uint8_t> data);
    bool Parse(Bytes header, ReadStatus &status);
    std::string path_;
    std::vector<std::uint8_t> data_;
    std::vector<std::string> names_;
    std::vector<CookedImport> imports_;
    std::vector<CookedExport> exports_;
};
const Property *FindProperty(const std::vector<Property> &properties, const char *name) noexcept;

std::string FoldPath(std::string_view text);

class CookedDirectory {
  public:
    explicit CookedDirectory(const std::function<bool()> &cancelled);

    bool Open(const std::filesystem::path &root, std::string &error);
    std::vector<std::string> Levels(std::string_view prefix = "/Game/") const;
    std::optional<std::string> FindLevel(std::string_view level) const;
    bool Contains(std::string_view logical) const;
    std::optional<CookedPackage> ReadPackage(const std::string &path, bool level,
                                             std::string &error);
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

    bool Read(std::string_view logical, std::vector<std::uint8_t> &bytes, std::string &error);
    static std::optional<Stamp> Stat(const std::filesystem::path &path);

    std::function<bool()> cancelled_;
    bool changed_ = false;
    std::unordered_map<std::string, Entry> entries_;
};

}
