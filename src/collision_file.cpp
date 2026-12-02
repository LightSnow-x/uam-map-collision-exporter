#include "uam/collision_file.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <limits>
#include <unordered_set>

namespace uam::collision::file {
namespace {
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(Vertex) == 12 && sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
constexpr std::uint64_t kMaximumFileBytes = 1024ULL * 1024 * 1024;
constexpr std::uint32_t kMaximumObjects = 1000000;
constexpr std::uint64_t kMaximumCommentBytes = 16384;
class Reader {
  public:
    explicit Reader(const std::filesystem::path &filename, const std::function<bool()> &cancel)
        : file(filename, std::ios::binary), cancelled(cancel) {
        if (!file)
            return;
        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        if (size < 64 || static_cast<std::uint64_t>(size) > kMaximumFileBytes)
            return;
        remaining = static_cast<std::uint64_t>(size);
        file.seekg(0);
        valid = bool(file);
    }
    bool Bytes(void *output, std::uint64_t bytes) {
        if (!valid || bytes > remaining)
            return false;
        auto *target = static_cast<char *>(output);
        while (bytes) {
            if (cancelled && cancelled())
                return false;
            const auto count = std::min<std::uint64_t>(bytes, 1024 * 1024);
            if (!file.read(target, static_cast<std::streamsize>(count)))
                return false;
            target += count;
            bytes -= count;
            remaining -= count;
        }
        return true;
    }
    template <class T> bool Value(T &output) { return Bytes(&output, sizeof(output)); }
    std::ifstream file;
    std::uint64_t remaining{};
    bool valid{};
    const std::function<bool()> &cancelled;
};
}
bool Load(const std::filesystem::path &filename, Scene &output, std::string &error,
          const std::function<bool()> &cancelled) try {
    const auto fail = [&](const char *reason) {
        error = reason;
        return false;
    };
    if (cancelled && cancelled())
        return fail("Collision load cancelled");
    if (filename.empty())
        return fail("Collision filename unavailable");
    Reader reader(filename, cancelled);
    if (!reader.valid)
        return fail("Cannot open collision file or invalid file size");
    char magic[8]{};
    std::uint32_t version{}, header{}, meshCount{}, instanceCount{};
    std::uint64_t vertexCount{}, triangleCount{}, meshBytes{}, instanceBytes{}, reserved{};
    if (!reader.Bytes(magic, 8) || !reader.Value(version) || !reader.Value(header) ||
        !reader.Value(meshCount) || !reader.Value(instanceCount) || !reader.Value(vertexCount) ||
        !reader.Value(triangleCount) || !reader.Value(meshBytes) || !reader.Value(instanceBytes) ||
        !reader.Value(reserved))
        return fail("Invalid collision header");
    const bool legacy =
        std::memcmp(magic, "UAMCOL1\0", 8) == 0 && version == 1 && header == 64 && reserved == 0;
    const bool annotated = std::memcmp(magic, "UAMCOL2\0", 8) == 0 && version == 2 &&
                           reserved > 0 && reserved <= kMaximumCommentBytes &&
                           header == 64 + reserved;
    if ((!legacy && !annotated) || reserved > reader.remaining)
        return fail("Unsupported collision version or invalid comment bounds");
    const auto payloadBytes = reader.remaining - reserved;
    if (!meshCount || !instanceCount || meshCount > kMaximumObjects ||
        instanceCount > kMaximumObjects || instanceBytes != std::uint64_t(instanceCount) * 64 ||
        meshBytes > payloadBytes || instanceBytes != payloadBytes - meshBytes ||
        meshBytes < std::uint64_t(meshCount) * 16 || vertexCount > meshBytes / 12 ||
        triangleCount > meshBytes / 12)
        return fail("Unsupported collision format or invalid section bounds");
    Scene candidate;
    candidate.formatVersion = version;
    if (annotated) {
        candidate.comment.resize(static_cast<std::size_t>(reserved));
        if (!reader.Bytes(candidate.comment.data(), reserved) ||
            candidate.comment.find('\0') != std::string::npos)
            return fail("Invalid collision comment");
    }
    candidate.meshes.reserve(meshCount);
    std::uint64_t vertices{}, triangles{};
    for (std::uint32_t i = 0; i < meshCount; ++i) {
        if (cancelled && cancelled())
            return fail("Collision load cancelled");
        std::uint32_t count{}, indices{}, flags{}, padding{};
        if (reader.remaining < instanceBytes + 16 || !reader.Value(count) ||
            !reader.Value(indices) || !reader.Value(flags) || !reader.Value(padding) || !count ||
            !indices || indices % 3 || flags > 1 || padding ||
            std::uint64_t(count) * 12 + std::uint64_t(indices) * 4 >
                reader.remaining - instanceBytes)
            return fail("Invalid mesh section");
        Mesh mesh;
        mesh.heightfield = flags != 0;
        mesh.vertices.resize(count);
        mesh.indices.resize(indices);
        if (!reader.Bytes(mesh.vertices.data(), std::uint64_t(count) * 12) ||
            !reader.Bytes(mesh.indices.data(), std::uint64_t(indices) * 4))
            return fail("Truncated mesh");
        for (const auto &p : mesh.vertices)
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                return fail("Nonfinite vertex");
        for (const auto index : mesh.indices)
            if (index >= count)
                return fail("Triangle index outside vertex array");
        vertices += count;
        triangles += indices / 3;
        candidate.meshes.push_back(std::move(mesh));
    }
    if (vertices != vertexCount || triangles != triangleCount || reader.remaining != instanceBytes)
        return fail("Mesh totals do not match header");
    candidate.instances.resize(instanceCount);
    std::unordered_set<std::uint64_t> keys;
    keys.reserve(instanceCount);
    for (auto &instance : candidate.instances) {
        if (!reader.Value(instance.mesh) || !reader.Value(instance.flags) ||
            !reader.Value(instance.key) || !reader.Bytes(instance.transform.data(), 48) ||
            instance.mesh >= meshCount || instance.flags > 3)
            return fail("Invalid instance");
        const auto index = static_cast<std::size_t>(&instance - candidate.instances.data());
        if (!keys.insert(instance.key ? instance.key : index + 1).second)
            return fail("Duplicate collision instance identity");
        for (const auto f : instance.transform)
            if (!std::isfinite(f))
                return fail("Nonfinite transform");
    }
    if (reader.remaining)
        return fail("Unexpected trailing bytes");
    if (cancelled && cancelled())
        return fail("Collision load cancelled");
    output = std::move(candidate);
    error.clear();
    return true;
} catch (...) {
    try {
        error = "Collision reader allocation or library failure";
    } catch (...) {
    }
    return false;
}
}
