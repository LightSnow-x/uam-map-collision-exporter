#include "UamCookedPackage.h"
#include "UamCollisionOffsets.h"
#include <algorithm>
#include <cstring>
#include <array>
#include <fstream>
#include <limits>
#include <unordered_set>

namespace uam::collision {
namespace {
std::string DecodeUtf16(Bytes bytes) {
    std::string result;
    result.reserve(bytes.size());
    const auto unit = [&](std::size_t offset) {
        return std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset + 1]) << 8);
    };
    for (std::size_t offset = 0; offset + 2 < bytes.size(); offset += 2) {
        std::uint32_t codePoint = unit(offset);
        if (codePoint == 0)
            break;
        if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
            const auto low = unit(offset + 2);
            if (low >= 0xdc00 && low <= 0xdfff) {
                codePoint = 0x10000 + ((codePoint - 0xd800) << 10) + (low - 0xdc00);
                offset += 2;
            } else {
                codePoint = 0xfffd;
            }
        } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
            codePoint = 0xfffd;
        }

        if (codePoint < 0x80) {
            result.push_back(static_cast<char>(codePoint));
        } else {
            const unsigned trailing = codePoint < 0x800 ? 1 : codePoint < 0x10000 ? 2 : 3;
            const std::uint32_t lead = trailing == 1 ? 0xc0 : trailing == 2 ? 0xe0 : 0xf0;
            result.push_back(static_cast<char>(lead | (codePoint >> (trailing * 6))));
            for (unsigned remaining = trailing; remaining > 0; --remaining) {
                result.push_back(
                    static_cast<char>(0x80 | ((codePoint >> ((remaining - 1) * 6)) & 0x3f)));
            }
        }
    }
    return result;
}

std::string ReadString(ByteReader &reader) {
    auto &status = reader.status;
    const auto n = reader.Read<std::int32_t>();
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
        const auto b = reader.Take(size);
        if (!status)
            return {};
        if (b[b.size() - 1] != 0 || b[b.size() - 2] != 0) {
            status.Fail("Unterminated cooked UTF-16 FString");
            return {};
        }
        return DecodeUtf16(b);
    }
    const auto b = reader.Take(static_cast<std::size_t>(n));
    if (!status)
        return {};
    if (b.back() != 0) {
        status.Fail("Unterminated cooked FString");
        return {};
    }
    return {reinterpret_cast<const char *>(b.data()), b.size() - 1};
}
template <class T> T At(Bytes bytes, std::size_t at, ReadStatus &status) {
    ByteReader cursor{bytes, status, at};
    return cursor.Read<T>();
}
bool TableBounds(std::size_t count, std::size_t stride, std::size_t offset, std::size_t total,
                 ReadStatus &status) {
    return status && ((count <= 1000000 && offset <= total && count <= (total - offset) / stride) ||
                      status.Fail("Cooked table bounds"));
}
}
CookedPackage::CookedPackage(std::string path, std::vector<std::uint8_t> data)
    : path_(std::move(path)), data_(std::move(data)) {}
std::optional<CookedPackage> CookedPackage::TryLoad(std::string path, Bytes header,
                                                    std::vector<std::uint8_t> data,
                                                    ReadStatus &status) {
    if (!status)
        return std::nullopt;
    CookedPackage result(std::move(path), std::move(data));
    if (!result.Parse(header, status))
        return std::nullopt;
    return result;
}
bool CookedPackage::Parse(Bytes header, ReadStatus &status) {
    if (header.size() < 28 || header.size() > 64 * 1024 * 1024 || data_.size() < 4 ||
        data_.size() > 128 * 1024 * 1024)
        return status.Fail("Cooked package size");

    ByteReader r{header, status};
    if (r.Read<std::uint32_t>() != 0x9e2a83c1)
        return status.Fail("Expected an unencrypted cooked package header");
    const auto legacy = r.Read<std::int32_t>();
    r.Read<std::int32_t>();
    const auto version = r.Read<std::int32_t>(), licensee = r.Read<std::int32_t>();
    const auto layout = offsets::CookedLayout(legacy, version, licensee);
    if (!status || !layout)
        return status.Fail("Unsupported game package version");
    const auto custom = r.Read<std::uint32_t>();
    if (custom > 1024)
        return status.Fail("Cooked custom versions");
    r.Take(std::size_t(custom) * 20);
    if (r.Read<std::uint32_t>() != header.size())
        return status.Fail("Cooked header size mismatch");

    ReadString(r);
    const auto packageFlags = r.Read<std::uint32_t>();
    if (packageFlags & 0x2000U)
        return status.Fail("Unsupported unversioned cooked property layout");
    const bool editorData = (packageFlags & 0x80000000U) == 0;
    const auto nameCount = r.Read<std::uint32_t>(), nameOffset = r.Read<std::uint32_t>();
    if (version >= 516 && editorData)
        ReadString(r);
    r.Take(8);
    const auto exportCount = r.Read<std::uint32_t>(), exportOffset = r.Read<std::uint32_t>();
    const auto importCount = r.Read<std::uint32_t>(), importOffset = r.Read<std::uint32_t>(),
               depends = r.Read<std::uint32_t>();
    const std::size_t importBytes = version >= 520 && editorData ? 36 : 28;
    if (!TableBounds(nameCount, 8, nameOffset, header.size(), status) ||
        !TableBounds(importCount, importBytes, importOffset, header.size(), status) ||
        !TableBounds(exportCount, layout->exportBytes, exportOffset, header.size(), status))
        return false;
    const auto exportEnd = exportOffset + std::uint64_t(exportCount) * layout->exportBytes;
    if (!nameCount || nameOffset < r.offset || (exportCount && exportOffset < r.offset) ||
        (importCount && importOffset < r.offset) ||
        (depends && (depends > header.size() || depends < exportEnd)))
        return status.Fail("Unsupported cooked export layout");
    r.offset = nameOffset;
    names_.reserve(nameCount);
    for (std::size_t i = 0; i < nameCount && status; ++i) {
        names_.push_back(ReadString(r));
        r.Take(4);
    }
    if (!status)
        return false;
    const auto overlaps = [](std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d) {
        return a < b && c < d && a < d && c < b;
    };
    const auto importEnd = importOffset + std::uint64_t(importCount) * importBytes;
    if (overlaps(nameOffset, r.offset, importOffset, importEnd) ||
        overlaps(nameOffset, r.offset, exportOffset, exportEnd) ||
        overlaps(importOffset, importEnd, exportOffset, exportEnd))
        return status.Fail("Cooked name table overlap");
    r.offset = importOffset;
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
    r.offset = exportOffset;
    exports_.reserve(exportCount);
    for (std::size_t i = 0; i < exportCount && status; ++i) {
        const auto b = r.Take(layout->exportBytes);
        ByteReader entry{b, status};
        CookedExport e;
        e.type = entry.Read<std::int32_t>();
        (void)entry.Read<std::int32_t>();
        if (layout->templateIndex)
            e.archetype = entry.Read<std::int32_t>();
        e.outer = entry.Read<std::int32_t>();
        e.name = Name(entry.Take(8), status);
        (void)entry.Read<std::uint32_t>();
        if (layout->serial64) {
            e.size = entry.Read<std::uint64_t>();
            e.offset = entry.Read<std::uint64_t>();
        } else {
            e.size = entry.Read<std::uint32_t>();
            e.offset = entry.Read<std::uint32_t>();
        }
        if (!status)
            return false;
        if (e.offset < header.size() || e.offset - header.size() > data_.size() - 4 ||
            e.size > data_.size() - 4 - (e.offset - header.size()))
            return status.Fail("Cooked export payload bounds");
        e.offset -= header.size();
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
std::string CookedPackage::Name(Bytes data, ReadStatus &status, std::size_t offset) const {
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
std::string CookedPackage::ObjectName(std::int32_t index, ReadStatus &status) const {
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
std::string CookedPackage::ObjectPath(std::int32_t index, ReadStatus &status) const {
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
std::string CookedPackage::ObjectClassName(std::int32_t index, ReadStatus &status) const {
    ObjectName(index, status);
    if (!status || !index)
        return {};
    return index > 0 ? ObjectName(exports_[std::size_t(index) - 1].type, status)
                     : imports_[std::size_t(-index) - 1].type;
}
Bytes CookedPackage::ExportData(std::size_t index, ReadStatus &status) const {
    if (!status)
        return {};
    if (index >= exports_.size()) {
        status.Fail("Cooked export index");
        return {};
    }
    const auto &e = exports_[index];
    return Bytes(data_).subspan(e.offset, e.size);
}
std::vector<Property> CookedPackage::Properties(Bytes data, ReadStatus &status,
                                                std::size_t *consumed) const {
    ByteReader r{data, status};
    std::vector<Property> result;
    const auto name = [&]() { return Name(r.Take(8), status); };
    for (unsigned i = 0; i < 65536 && status; ++i) {
        Property p;
        p.name = name();
        if (!status)
            return {};
        if (p.name == "None") {
            if (consumed)
                *consumed = r.offset;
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
            (void)name();
            r.Take(16);
        } else if (p.type == "ByteProperty" || p.type == "EnumProperty")
            (void)name();
        else if (p.type == "ArrayProperty" || p.type == "SetProperty")
            p.inner = name();
        else if (p.type == "MapProperty") {
            p.inner = name();
            (void)name();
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
std::vector<std::vector<Property>> CookedPackage::StructArray(const Property &property,
                                                              ReadStatus &status) const {
    if (!status)
        return {};
    if (property.type != "ArrayProperty" || property.inner != "StructProperty") {
        status.Fail("Expected cooked struct array");
        return {};
    }
    ByteReader r{property.value, status};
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
    if (size > r.bytes.size() - r.offset) {
        status.Fail("Cooked array inner size");
        return {};
    }
    std::vector<std::vector<Property>> result;
    result.reserve(count);
    for (unsigned i = 0; i < count && status; ++i) {
        std::size_t used{};
        result.push_back(Properties(r.bytes.subspan(r.offset), status, &used));
        r.Take(used);
    }
    if (!status)
        return {};
    if (r.offset != r.bytes.size()) {
        status.Fail("Cooked struct array trailing bytes");
        return {};
    }
    return result;
}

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
    changed_ = false;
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
        changed_ = true;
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
        changed_ = true;
        error = "Cooked resource changed: " + entry.logical;
        return false;
    }
    entry.readStamp = stamp;
    bytes = std::move(contents);
    error.clear();
    return true;
}

bool CookedDirectory::CheckUnchanged(std::string &error) const {
    if (changed_) {
        error = "Cooked resources changed during export";
        return false;
    }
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

std::optional<CookedPackage> CookedDirectory::ReadPackage(const std::string &path, bool level,
                                                          std::string &error) {
    std::string headerPath = path + (level ? ".umap" : ".uasset");
    if (!level && !Contains(headerPath) && Contains(path + ".umap")) {
        headerPath = path + ".umap";
    }
    std::vector<std::uint8_t> header;
    std::vector<std::uint8_t> data;
    if (!Read(headerPath, header, error) || !Read(path + ".uexp", data, error)) {
        return std::nullopt;
    }
    ReadStatus status;
    auto package = CookedPackage::TryLoad(path, header, std::move(data), status);
    if (!package) {
        error = path + ": " + (status.error ? status.error : "Invalid cooked package");
    }
    return package;
}

}
