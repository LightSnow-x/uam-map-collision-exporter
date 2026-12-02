#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace uam::collision {
using Bytes = std::span<const std::uint8_t>;

struct ModelReadStatus final {
    const char *error{};
    explicit operator bool() const noexcept { return error == nullptr; }
    bool Fail(const char *message) noexcept {
        if (!error)
            error = message;
        return false;
    }
};

struct Property final {
    std::string name, type, structure, inner;
    Bytes value;
    bool boolean{};
    std::int32_t arrayIndex{};
};
struct PackageImport final {
    std::string type, name;
    std::int32_t outer{};
};
struct PackageExport final {
    std::string name;
    std::int32_t type{}, parent{}, archetype{}, outer{};
    std::uint32_t flags{};
    std::uint64_t offset{}, size{};
};
class GamePackage final {
  public:
    static std::optional<GamePackage> TryLoad(std::string path, std::vector<std::uint8_t> header,
                                              std::vector<std::uint8_t> data,
                                              ModelReadStatus &status);
    std::string Name(Bytes bytes, ModelReadStatus &status, std::size_t offset = 0) const;
    std::string ObjectPath(std::int32_t index, ModelReadStatus &status) const;
    std::string ObjectName(std::int32_t index, ModelReadStatus &status) const;
    std::string ObjectClassName(std::int32_t index, ModelReadStatus &status) const;
    Bytes ExportData(std::size_t index, ModelReadStatus &status) const;
    std::vector<Property> Properties(Bytes data, ModelReadStatus &status,
                                     std::size_t *consumed = nullptr) const;
    std::vector<std::vector<Property>> StructArray(const Property &property,
                                                   ModelReadStatus &status) const;
    const std::vector<PackageExport> &Exports() const noexcept { return exports_; }
    const std::string &Path() const noexcept { return path_; }

  private:
    struct Unparsed {};
    GamePackage(Unparsed, std::string path, std::vector<std::uint8_t> header,
                std::vector<std::uint8_t> data);
    bool Parse(ModelReadStatus &status);
    std::string path_;
    std::vector<std::uint8_t> header_, data_;
    std::vector<std::string> names_;
    std::vector<PackageImport> imports_;
    std::vector<PackageExport> exports_;
};
const Property *FindProperty(const std::vector<Property> &properties, const char *name) noexcept;
}
