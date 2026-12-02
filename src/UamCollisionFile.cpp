#include "UamCollisionFile.h"
#include "UamCollisionScene.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace uam::collision {
namespace {

using Json = nlohmann::json;

constexpr auto format1 = std::to_array("UAMCOL1");
constexpr auto format2 = std::to_array("UAMCOL2");
constexpr std::uint64_t maxFileBytes = 1024ULL * 1024 * 1024;
constexpr std::uint64_t maxMetadataBytes = 16 * 1024;
constexpr std::uint32_t maxObjects = 1'000'000;

struct FileHeader {
    std::array<char, 8> magic = format1;
    std::uint32_t version = 1;
    std::uint32_t headerSize = 64;
    std::uint32_t meshes{}, instances{};
    std::uint64_t vertices{}, triangles{}, meshBytes{}, instanceBytes{}, metadataBytes{};
};

struct MeshHeader {
    std::uint32_t vertices{}, indices{}, flags{}, reserved{};
};

static_assert(std::endian::native == std::endian::little);
static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4);
static_assert(sizeof(FileHeader) == 64 && sizeof(MeshHeader) == 16);
static_assert(sizeof(file::Vertex) == 12 && sizeof(file::Instance) == 64);
static_assert(offsetof(file::Instance, transform) == 16);

class BinaryReader {
  public:
    BinaryReader(const std::filesystem::path &path, const std::function<bool()> &cancelled)
        : stream_(path, std::ios::binary), cancelled_(cancelled) {
        stream_.seekg(0, std::ios::end);
        const auto size = stream_.tellg();
        if (size >= static_cast<std::streamoff>(sizeof(FileHeader)) &&
            static_cast<std::uint64_t>(size) <= maxFileBytes) {
            remaining_ = static_cast<std::uint64_t>(size);
            stream_.seekg(0);
        }
    }

    std::uint64_t Remaining() const { return remaining_; }

    bool Read(void *destination, std::uint64_t bytes) {
        if (!stream_ || bytes > remaining_)
            return false;
        auto *buffer = static_cast<char *>(destination);
        while (bytes != 0) {
            if (cancelled_ && cancelled_())
                return false;
            const auto chunk = std::min<std::uint64_t>(bytes, 1024 * 1024);
            if (!stream_.read(buffer, static_cast<std::streamsize>(chunk)))
                return false;
            buffer += chunk;
            bytes -= chunk;
            remaining_ -= chunk;
        }
        return true;
    }

    template <class T> bool Read(T &value) { return Read(&value, sizeof(value)); }

  private:
    std::ifstream stream_;
    const std::function<bool()> &cancelled_;
    std::uint64_t remaining_{};
};

class OutputDirectory {
  public:
    OutputDirectory(const std::filesystem::path &path, bool partial)
        : scene(path / (partial ? "scene.partial.uamcol" : "scene.uamcol")),
          instances(path / "instances.json"), manifest(path / "manifest.json"), path_(path) {}

    OutputDirectory(const OutputDirectory &) = delete;
    OutputDirectory &operator=(const OutputDirectory &) = delete;

    ~OutputDirectory() {
        if (!created_)
            return;
        std::error_code ignored;
        std::filesystem::remove(manifest, ignored);
        std::filesystem::remove(instances, ignored);
        std::filesystem::remove(scene, ignored);
        std::filesystem::remove(path_, ignored);
    }

    bool Create(std::error_code &error) {
        created_ = std::filesystem::create_directory(path_, error);
        return created_;
    }

    void Commit() { created_ = false; }

    const std::filesystem::path scene, instances, manifest;

  private:
    std::filesystem::path path_;
    bool created_ = false;
};

bool Write(std::ofstream &stream, const void *data, std::size_t bytes) {
    return bool(stream.write(static_cast<const char *>(data), static_cast<std::streamsize>(bytes)));
}

template <class T> bool Write(std::ofstream &stream, const T &value) {
    return Write(stream, &value, sizeof(value));
}

bool Finish(std::ofstream &stream) {
    stream.close();
    return bool(stream);
}

bool WriteManifest(const OutputDirectory &output, const std::string &level,
                   const ExportOptions &options, const StaticScene &scene, const FileHeader &header,
                   std::uint64_t instancedTriangles) {
    Json levels = Json::array(), issues = Json::array();
    for (const auto &entry : scene.levels)
        levels.push_back({{"path", entry.level}, {"instances", entry.instances}});
    for (const auto &issue : scene.issues)
        issues.push_back(
            {{"level", issue.level}, {"component", issue.component}, {"detail", issue.detail}});

    const Json manifest{
        {"schema", 1},
        {"map", level},
        {"region", options.region == Region::Global ? "global" : "china"},
        {"scope", options.singleLevel ? "single_level" : "static_map"},
        {"status", scene.skipped ? "partial_static_scene" : "complete_static_scene"},
        {"format", "UAMCOL1"},
        {"units", "centimetres"},
        {"coordinates", "Unreal world, row-major 3x4 instance transform"},
        {"file", output.scene.filename().string()},
        {"fileBytes", header.headerSize + header.meshBytes + header.instanceBytes},
        {"meshCount", header.meshes},
        {"instanceCount", header.instances},
        {"uniqueVertices", header.vertices},
        {"uniqueTriangles", header.triangles},
        {"instancedTriangles", instancedTriangles},
        {"levels", std::move(levels)},
        {"skipped", scene.skipped},
        {"issues", std::move(issues)},
    };

    std::ofstream stream(output.manifest, std::ios::binary);
    stream << manifest.dump(2, ' ', false, Json::error_handler_t::replace) << '\n';
    return Finish(stream);
}

}

bool file::Load(const std::filesystem::path &path, Scene &output, std::string &error,
                const std::function<bool()> &cancelled) try {
    const auto fail = [&](const char *detail) {
        error = cancelled && cancelled() ? "Collision load cancelled" : detail;
        return false;
    };

    BinaryReader reader(path, cancelled);
    FileHeader header;
    if (!reader.Read(header))
        return fail("Invalid collision header or file size");
    const auto metadata = header.metadataBytes;
    const bool original = header.magic == format1 && header.version == 1 && metadata == 0;
    const bool extended = header.magic == format2 && header.version == 2 && metadata > 0 &&
                          metadata <= maxMetadataBytes;
    if ((!original && !extended) || header.headerSize != sizeof(header) + metadata ||
        metadata > reader.Remaining())
        return fail("Unsupported collision version or invalid metadata bounds");

    const auto payload = reader.Remaining() - metadata;
    if (header.meshes == 0 || header.instances == 0 || header.meshes > maxObjects ||
        header.instances > maxObjects ||
        header.instanceBytes != std::uint64_t(header.instances) * sizeof(Instance) ||
        header.meshBytes > payload || header.instanceBytes != payload - header.meshBytes ||
        header.meshBytes < std::uint64_t(header.meshes) * sizeof(MeshHeader) ||
        header.vertices > header.meshBytes / sizeof(Vertex) ||
        header.triangles > header.meshBytes / 12)
        return fail("Invalid collision section sizes");

    Scene scene;
    scene.formatVersion = header.version;
    if (metadata != 0) {
        scene.comment.resize(static_cast<std::size_t>(metadata));
        if (!reader.Read(scene.comment.data(), metadata) ||
            scene.comment.find('\0') != std::string::npos)
            return fail("Invalid collision metadata");
    }

    std::uint64_t vertices = 0, triangles = 0;
    scene.meshes.reserve(header.meshes);
    for (std::uint32_t i = 0; i < header.meshes; ++i) {
        MeshHeader meshHeader;
        if (reader.Remaining() < header.instanceBytes + sizeof(meshHeader) ||
            !reader.Read(meshHeader))
            return fail("Truncated mesh header");
        const auto vertexBytes = std::uint64_t(meshHeader.vertices) * sizeof(Vertex);
        const auto indexBytes = std::uint64_t(meshHeader.indices) * sizeof(std::uint32_t);
        if (!meshHeader.vertices || !meshHeader.indices || meshHeader.indices % 3 != 0 ||
            meshHeader.flags > 1 || meshHeader.reserved != 0 ||
            vertexBytes + indexBytes > reader.Remaining() - header.instanceBytes)
            return fail("Invalid collision mesh layout");

        Mesh mesh;
        mesh.heightfield = meshHeader.flags != 0;
        mesh.vertices.resize(meshHeader.vertices);
        mesh.indices.resize(meshHeader.indices);
        if (!reader.Read(mesh.vertices.data(), vertexBytes) ||
            !reader.Read(mesh.indices.data(), indexBytes))
            return fail("Truncated collision mesh");
        for (const auto &vertex : mesh.vertices)
            if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) || !std::isfinite(vertex.z))
                return fail("Nonfinite collision vertex");
        for (const auto index : mesh.indices)
            if (index >= meshHeader.vertices)
                return fail("Invalid collision triangle index");
        vertices += meshHeader.vertices;
        triangles += meshHeader.indices / 3;
        scene.meshes.push_back(std::move(mesh));
    }

    if (vertices != header.vertices || triangles != header.triangles ||
        reader.Remaining() != header.instanceBytes)
        return fail("Collision mesh totals do not match the header");

    scene.instances.resize(header.instances);
    std::unordered_set<std::uint64_t> keys;
    keys.reserve(header.instances);
    for (std::size_t i = 0; i < scene.instances.size(); ++i) {
        auto &instance = scene.instances[i];
        if (!reader.Read(instance) || instance.mesh >= header.meshes || instance.flags > 3 ||
            !keys.insert(instance.key ? instance.key : i + 1).second)
            return fail("Invalid collision instance");
        if (!std::all_of(instance.transform.begin(), instance.transform.end(),
                         [](float value) { return std::isfinite(value); }))
            return fail("Nonfinite instance transform");
    }

    if (cancelled && cancelled())
        return fail("Collision load cancelled");
    output = std::move(scene);
    error.clear();
    return true;
} catch (...) {
    try {
        error = "Collision reader allocation or library failure";
    } catch (...) {
    }
    return false;
}

ExportResult WriteScene(const std::filesystem::path &output, const std::string &level,
                        const ExportOptions &options, StaticScene &scene,
                        const CookedDirectory &directory) {
    const bool partial = scene.skipped != 0;
    std::error_code ec;
    OutputDirectory files(output, partial);
    if (!files.Create(ec))
        return SceneFailure(directory, ExportStatus::OutputError,
                            ec ? "Cannot create output directory: " + ec.message()
                               : "Output directory must be new");

    FileHeader header;
    header.instances = static_cast<std::uint32_t>(scene.instances.size());
    header.instanceBytes = std::uint64_t(header.instances) * sizeof(file::Instance);
    std::uint64_t instancedTriangles = 0;
    std::vector<const CollisionMesh *> meshes;
    std::unordered_map<const CollisionMesh *, std::uint32_t> meshIds;
    for (const auto &placement : scene.instances) {
        if (directory.Cancelled())
            return SceneFailure(directory, ExportStatus::Cancelled, {});
        const auto &mesh = *placement.geometry;
        const auto triangles = mesh.indices.size() / 3;
        if (meshIds.try_emplace(&mesh, static_cast<std::uint32_t>(meshes.size())).second) {
            meshes.push_back(&mesh);
            header.vertices += mesh.vertices.size();
            header.triangles += triangles;
            header.meshBytes += sizeof(MeshHeader) + mesh.vertices.size() * sizeof(file::Vertex) +
                                mesh.indices.size() * sizeof(std::uint32_t);
        }
        instancedTriangles += triangles;
    }
    header.meshes = static_cast<std::uint32_t>(meshes.size());

    std::ofstream binary(files.scene, std::ios::binary);
    const auto writeFailure = [&] {
        return SceneFailure(directory, ExportStatus::OutputError, "Cannot write collision files");
    };
    if (!Write(binary, header))
        return writeFailure();
    for (const auto *mesh : meshes) {
        const MeshHeader meshHeader{
            static_cast<std::uint32_t>(mesh->vertices.size()),
            static_cast<std::uint32_t>(mesh->indices.size()),
            std::uint32_t(mesh->heightfield),
            0,
        };
        if (directory.Cancelled() || !Write(binary, meshHeader) ||
            !Write(binary, mesh->vertices.data(), meshHeader.vertices * sizeof(file::Vertex)) ||
            !Write(binary, mesh->indices.data(), meshHeader.indices * sizeof(std::uint32_t)))
            return writeFailure();
    }

    std::ofstream instances(files.instances, std::ios::binary);
    if (!(instances << "[\n"))
        return writeFailure();
    for (std::size_t i = 0; i < scene.instances.size(); ++i) {
        const auto &placement = scene.instances[i];
        const file::Instance instance{
            meshIds.find(placement.geometry.get())->second,
            placement.drawable ? 3U : 1U,
            i + 1,
            placement.transform.values,
        };
        if (directory.Cancelled() || !Write(binary, instance))
            return writeFailure();
        const auto &source = *placement.source;
        const Json entry{{"mesh", instance.mesh}, {"key", instance.key},
                         {"enabled", true},       {"drawable", placement.drawable},
                         {"level", source.level}, {"component", source.component},
                         {"asset", source.asset}, {"kind", static_cast<int>(source.kind)}};
        if (i != 0)
            instances << ",\n";
        if (!(instances << "  " << entry.dump(-1, ' ', false, Json::error_handler_t::replace)))
            return writeFailure();
    }
    instances << "\n]\n";
    if (!Finish(binary) || !Finish(instances))
        return writeFailure();
    scene.instances.clear();

    file::Scene reread;
    std::string error;
    if (!file::Load(files.scene, reread, error, options.cancelled))
        return SceneFailure(directory, ExportStatus::ValidationError, std::move(error));
    if (reread.formatVersion != header.version || reread.meshes.size() != header.meshes ||
        reread.instances.size() != header.instances)
        return SceneFailure(directory, ExportStatus::ValidationError,
                            "Exported collision counts differ");
    if (!WriteManifest(files, level, options, scene, header, instancedTriangles))
        return writeFailure();
    if (!directory.CheckUnchanged(error))
        return SceneFailure(directory, ExportStatus::InputError, std::move(error));

    const ExportResult result{partial ? ExportStatus::Partial : ExportStatus::Complete,
                              {},
                              files.scene,
                              header.meshes,
                              header.instances,
                              scene.skipped};
    files.Commit();
    return result;
}

}
