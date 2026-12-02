#include "uam/detail/game_package.h"
#include "uam/detail/offsets.h"
#include "uam/detail/utf16.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace uam::collision {
namespace {
struct Cursor {
    Bytes bytes;
    ModelReadStatus &status;
    std::size_t at{};
    Bytes Take(std::size_t n) {
        if (!status)
            return {};
        if (at > bytes.size() || n > bytes.size() - at) {
            status.Fail("Cooked package bounds");
            at = bytes.size();
            return {};
        }
        const auto result = bytes.subspan(at, n);
        at += n;
        return result;
    }
    template <class T> T Read() {
        T value{};
        const auto b = Take(sizeof(value));
        if (status)
            std::memcpy(&value, b.data(), sizeof(value));
        return value;
    }
    std::string String() {
        const auto n = Read<std::int32_t>();
        if (!status)
            return {};
        if (n < -4096 || n > 4096) {
            status.Fail("Unsupported cooked FString");
            return {};
        }
        if (!n)
            return {};
        if (n < 0) {
            const auto count = static_cast<std::size_t>(-n), size = count * sizeof(std::uint16_t);
            const auto b = Take(size);
            if (!status)
                return {};
            std::vector<std::uint16_t> units(count);
            std::memcpy(units.data(), b.data(), b.size());
            if (units.back() != 0) {
                status.Fail("Unterminated cooked UTF-16 FString");
                return {};
            }
            std::string text(count * 3 + 1, '\0');
            text.resize(
                uam::collision::Utf16ToUtf8(units.data(), count - 1, text.data(), text.size()));
            return text;
        }
        const auto b = Take(static_cast<std::size_t>(n));
        if (!status)
            return {};
        if (b.back() != 0) {
            status.Fail("Unterminated cooked FString");
            return {};
        }
        return {reinterpret_cast<const char *>(b.data()), b.size() - 1};
    }
};
template <class T> T At(Bytes bytes, std::size_t at, ModelReadStatus &status) {
    Cursor cursor{bytes, status, at};
    return cursor.Read<T>();
}
bool TableBounds(std::size_t count, std::size_t stride, std::size_t offset, std::size_t total,
                 ModelReadStatus &status) {
    return status && ((count <= 1000000 && offset <= total && count <= (total - offset) / stride) ||
                      status.Fail("Cooked table bounds"));
}
}
GamePackage::GamePackage(Unparsed, std::string path, std::vector<std::uint8_t> header,
                         std::vector<std::uint8_t> data)
    : path_(std::move(path)), header_(std::move(header)), data_(std::move(data)) {}
std::optional<GamePackage> GamePackage::TryLoad(std::string path, std::vector<std::uint8_t> header,
                                                std::vector<std::uint8_t> data,
                                                ModelReadStatus &status) {
    if (!status)
        return std::nullopt;
    GamePackage result(Unparsed{}, std::move(path), std::move(header), std::move(data));
    if (!result.Parse(status))
        return std::nullopt;
    return result;
}
namespace {
bool ReadPackageSummary(Bytes header, std::size_t dataBytes, ModelReadStatus &status,
                        std::size_t &fieldsOffset) {
    if (!status)
        return false;
    if (header.size() < 28 || header.size() > 64 * 1024 * 1024 || dataBytes < 4 ||
        dataBytes > 128 * 1024 * 1024)
        return status.Fail("Cooked package size");
    const auto magic = At<std::uint32_t>(header, 0, status);
    if (magic != 0x9e2a83c1)
        return status.Fail("Expected an unencrypted cooked package header");
    Cursor r{header, status};
    r.Take(4);
    const auto legacy = r.Read<std::int32_t>();
    r.Read<std::int32_t>();
    const auto version = r.Read<std::int32_t>(), licensee = r.Read<std::int32_t>();
    if (!status || !offsets::CookedLayout(legacy, version, licensee))
        return status.Fail("Unsupported game package version");
    const auto custom = r.Read<std::uint32_t>();
    if (custom > 1024)
        return status.Fail("Cooked custom versions");
    r.Take(std::size_t(custom) * 20);
    if (r.Read<std::uint32_t>() != header.size())
        return status.Fail("Cooked header size mismatch");
    if (!status)
        return false;
    fieldsOffset = r.at;
    return true;
}
}
bool GamePackage::Parse(ModelReadStatus &status) {
    std::size_t fieldsOffset{};
    if (!ReadPackageSummary(header_, data_.size(), status, fieldsOffset))
        return false;
    const auto version = At<std::int32_t>(header_, 12, status);
    const auto layout = offsets::CookedLayout(At<std::int32_t>(header_, 4, status), version,
                                              At<std::int32_t>(header_, 16, status));
    if (!status || !layout)
        return status.Fail("Unsupported game package version");
    Cursor r{header_, status, fieldsOffset};
    r.String();
    const auto packageFlags = r.Read<std::uint32_t>();
    if (packageFlags & 0x2000U)
        return status.Fail("Unsupported unversioned cooked property layout");
    const bool editorData = (packageFlags & 0x80000000U) == 0;
    const auto nameCount = r.Read<std::uint32_t>(), nameOffset = r.Read<std::uint32_t>();
    if (version >= 516 && editorData)
        r.String();
    r.Take(8);
    const auto exportCount = r.Read<std::uint32_t>(), exportOffset = r.Read<std::uint32_t>();
    const auto importCount = r.Read<std::uint32_t>(), importOffset = r.Read<std::uint32_t>(),
               depends = r.Read<std::uint32_t>();
    const std::size_t importBytes = version >= 520 && editorData ? 36 : 28;
    if (!TableBounds(nameCount, 8, nameOffset, header_.size(), status) ||
        !TableBounds(importCount, importBytes, importOffset, header_.size(), status) ||
        !TableBounds(exportCount, layout->exportBytes, exportOffset, header_.size(), status))
        return false;
    const auto exportEnd = exportOffset + std::uint64_t(exportCount) * layout->exportBytes;
    if (!nameCount || nameOffset < r.at || (exportCount && exportOffset < r.at) ||
        (importCount && importOffset < r.at) ||
        (depends && (depends > header_.size() || depends < exportEnd)))
        return status.Fail("Unsupported cooked export layout");
    r.at = nameOffset;
    names_.reserve(nameCount);
    for (std::size_t i = 0; i < nameCount && status; ++i) {
        names_.push_back(r.String());
        r.Take(4);
    }
    if (!status)
        return false;
    const auto overlaps = [](std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d) {
        return a < b && c < d && a < d && c < b;
    };
    const auto importEnd = importOffset + std::uint64_t(importCount) * importBytes;
    if (overlaps(nameOffset, r.at, importOffset, importEnd) ||
        overlaps(nameOffset, r.at, exportOffset, exportEnd) ||
        overlaps(importOffset, importEnd, exportOffset, exportEnd))
        return status.Fail("Cooked name table overlap");
    r.at = importOffset;
    imports_.reserve(importCount);
    for (std::size_t i = 0; i < importCount && status; ++i) {
        const auto b = r.Take(importBytes);
        imports_.push_back(
            {Name(b, status, 8), Name(b, status, 20), At<std::int32_t>(b, 16, status)});
        if (importBytes == 36)
            (void)Name(b, status, 28);
    }
    if (!status)
        return false;
    r.at = exportOffset;
    exports_.reserve(exportCount);
    for (std::size_t i = 0; i < exportCount && status; ++i) {
        const auto b = r.Take(layout->exportBytes);
        Cursor entry{b, status};
        PackageExport e;
        e.type = entry.Read<std::int32_t>();
        e.parent = entry.Read<std::int32_t>();
        if (layout->templateIndex)
            e.archetype = entry.Read<std::int32_t>();
        e.outer = entry.Read<std::int32_t>();
        e.name = Name(entry.Take(8), status);
        e.flags = entry.Read<std::uint32_t>();
        if (layout->serial64) {
            e.size = entry.Read<std::uint64_t>();
            e.offset = entry.Read<std::uint64_t>();
        } else {
            e.size = entry.Read<std::uint32_t>();
            e.offset = entry.Read<std::uint32_t>();
        }
        if (!status)
            return false;
        if (e.offset < header_.size() || e.offset - header_.size() > data_.size() - 4 ||
            e.size > data_.size() - 4 - (e.offset - header_.size()))
            return status.Fail("Cooked export payload bounds");
        e.offset -= header_.size();
        exports_.push_back(std::move(e));
    }
    if (At<std::uint32_t>(data_, data_.size() - 4, status) != 0x9e2a83c1)
        return status.Fail("Cooked export end tag");
    for (const auto &e : exports_) {
        ObjectName(e.type, status);
        ObjectName(e.outer, status);
        ObjectName(e.archetype, status);
        if (!status)
            return false;
    }
    return bool(status);
}
std::string GamePackage::Name(Bytes data, ModelReadStatus &status, std::size_t offset) const {
    const auto id = At<std::uint32_t>(data, offset, status),
               number = At<std::uint32_t>(data, offset + 4, status);
    if (!status)
        return {};
    if (id >= names_.size() || number > 100000000) {
        status.Fail("Cooked FName bounds");
        return {};
    }
    return names_[id] + (number ? "_" + std::to_string(number - 1) : "");
}
std::string GamePackage::ObjectName(std::int32_t index, ModelReadStatus &status) const {
    if (!status || !index)
        return {};
    if (index > 0 && std::uint32_t(index) <= exports_.size())
        return exports_[std::size_t(index) - 1].name;
    if (index < 0 && index != std::numeric_limits<std::int32_t>::min() &&
        std::uint32_t(-index) <= imports_.size())
        return imports_[std::size_t(-index) - 1].name;
    status.Fail("Cooked object reference bounds");
    return {};
}
std::string GamePackage::ObjectPath(std::int32_t index, ModelReadStatus &status) const {
    if (!status || !index)
        return {};
    std::vector<std::string> parts;
    std::unordered_set<std::int32_t> seen;
    const bool imported = index < 0;
    while (index) {
        if (parts.size() >= 64 || !seen.insert(index).second) {
            status.Fail("Cyclic cooked object path");
            return {};
        }
        parts.push_back(ObjectName(index, status));
        if (!status)
            return {};
        index = index > 0 ? exports_[std::size_t(index) - 1].outer
                          : imports_[std::size_t(-index) - 1].outer;
    }
    std::string result = imported ? "" : path_;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (!result.empty())
            result += '.';
        result += *it;
    }
    return result;
}
std::string GamePackage::ObjectClassName(std::int32_t index, ModelReadStatus &status) const {
    ObjectName(index, status);
    if (!status || !index)
        return {};
    return index > 0 ? ObjectName(exports_[std::size_t(index) - 1].type, status)
                     : imports_[std::size_t(-index) - 1].type;
}
Bytes GamePackage::ExportData(std::size_t index, ModelReadStatus &status) const {
    if (!status)
        return {};
    if (index >= exports_.size()) {
        status.Fail("Cooked export index");
        return {};
    }
    const auto &e = exports_[index];
    return Bytes(data_).subspan(e.offset, e.size);
}
std::vector<Property> GamePackage::Properties(Bytes data, ModelReadStatus &status,
                                              std::size_t *consumed) const {
    Cursor r{data, status};
    std::vector<Property> result;
    const auto name = [&]() { return Name(r.Take(8), status); };
    for (unsigned i = 0; i < 65536 && status; ++i) {
        Property p;
        p.name = name();
        if (!status)
            return {};
        if (p.name == "None") {
            if (consumed)
                *consumed = r.at;
            return result;
        }
        p.type = name();
        const auto size = r.Read<std::int32_t>();
        p.arrayIndex = r.Read<std::int32_t>();
        if (!status)
            return {};
        if (size < 0 || p.arrayIndex < 0) {
            status.Fail("Invalid cooked property size");
            return {};
        }
        if (p.type == "StructProperty") {
            p.structure = name();
            r.Take(16);
        } else if (p.type == "ByteProperty" || p.type == "EnumProperty")
            p.structure = name();
        else if (p.type == "ArrayProperty" || p.type == "SetProperty")
            p.inner = name();
        else if (p.type == "MapProperty") {
            p.inner = name();
            p.structure = name();
        } else if (p.type == "BoolProperty") {
            const auto b = r.Read<std::uint8_t>();
            if (b > 1 || size != 0) {
                status.Fail("Cooked bool property");
                return {};
            }
            p.boolean = b != 0;
        }
        const auto guid = r.Read<std::uint8_t>();
        if (guid > 1) {
            status.Fail("Cooked property GUID flag");
            return {};
        }
        if (guid)
            r.Take(16);
        p.value = r.Take(static_cast<std::size_t>(size));
        if (!status)
            return {};
        result.push_back(std::move(p));
    }
    status.Fail("Cooked property count");
    return {};
}
const Property *FindProperty(const std::vector<Property> &properties, const char *name) noexcept {
    const auto it = std::find_if(properties.begin(), properties.end(), [&](const auto &p) {
        return p.name == name && p.arrayIndex == 0;
    });
    return it == properties.end() ? nullptr : &*it;
}
std::vector<std::vector<Property>> GamePackage::StructArray(const Property &property,
                                                            ModelReadStatus &status) const {
    if (!status)
        return {};
    if (property.type != "ArrayProperty" || property.inner != "StructProperty") {
        status.Fail("Expected cooked struct array");
        return {};
    }
    Cursor r{property.value, status};
    const auto count = r.Read<std::uint32_t>();
    if (count > 100000) {
        status.Fail("Cooked struct array count");
        return {};
    }
    Name(r.Take(8), status);
    if (Name(r.Take(8), status) != "StructProperty") {
        status.Fail("Cooked array inner tag");
        return {};
    }
    const auto size = r.Read<std::uint32_t>();
    r.Take(4);
    Name(r.Take(8), status);
    r.Take(16);
    const auto guid = r.Read<std::uint8_t>();
    if (guid > 1) {
        status.Fail("Cooked array GUID");
        return {};
    }
    if (guid)
        r.Take(16);
    if (!status)
        return {};
    if (size > r.bytes.size() - r.at) {
        status.Fail("Cooked array inner size");
        return {};
    }
    std::vector<std::vector<Property>> result;
    result.reserve(count);
    for (unsigned i = 0; i < count && status; ++i) {
        std::size_t used{};
        result.push_back(Properties(r.bytes.subspan(r.at), status, &used));
        r.Take(used);
    }
    if (!status)
        return {};
    if (r.at != r.bytes.size()) {
        status.Fail("Cooked struct array trailing bytes");
        return {};
    }
    return result;
}
}
