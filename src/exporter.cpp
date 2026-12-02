#include "uam/exporter.h"

#include "uam/collision_file.h"
#include "uam/detail/scene_builder.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <fstream>
#include <unordered_map>

namespace uam::collision {
namespace {

using Json = nlohmann::json;

constexpr std::uint32_t kHeaderBytes = 64;
constexpr std::uint32_t kInstanceBytes = 64;
constexpr std::uint32_t kMeshHeaderBytes = 16;

static_assert(std::endian::native == std::endian::little && sizeof(Point) == 12);

struct Totals {
    std::uint64_t meshes = 0;
    std::uint64_t vertices = 0;
    std::uint64_t triangles = 0;
    std::uint64_t instancedTriangles = 0;
    std::uint64_t meshBytes = 0;
};

class OutputFiles {
  public:
    OutputFiles(const std::filesystem::path &root, bool partial)
        : root_(root), collision(root / (partial ? "scene.partial.uamcol" : "scene.uamcol")),
          placements(root / "instances.json"), manifest(root / "manifest.json") {}

    OutputFiles(const OutputFiles &) = delete;
    OutputFiles &operator=(const OutputFiles &) = delete;

    ~OutputFiles() {
        if (created_) {
            std::error_code ignored;
            std::filesystem::remove(manifest, ignored);
            std::filesystem::remove(placements, ignored);
            std::filesystem::remove(collision, ignored);
            std::filesystem::remove(root_, ignored);
        }
    }

    bool Create(std::error_code &error) {
        created_ = std::filesystem::create_directory(root_, error);
        return created_;
    }

    void Commit() { created_ = false; }

  private:
    std::filesystem::path root_;
    bool created_ = false;

  public:
    const std::filesystem::path collision;
    const std::filesystem::path placements;
    const std::filesystem::path manifest;
};

bool Finish(std::ofstream &file) {
    file.flush();
    file.close();
    return bool(file);
}

bool WriteBytes(std::ofstream &file, const void *data, std::size_t size) {
    return bool(file.write(static_cast<const char *>(data), static_cast<std::streamsize>(size)));
}

template <class T> bool WriteValue(std::ofstream &file, T value) {
    return WriteBytes(file, &value, sizeof(value));
}

bool WriteCollision(const OutputFiles &output, const StaticScene &scene,
                    const CookedDirectory &directory, Totals &totals) {
    std::vector<const Geometry *> meshes;
    std::unordered_map<const Geometry *, std::uint32_t> indices;
    for (const auto &instance : scene.instances) {
        if (directory.Cancelled()) {
            return false;
        }
        const auto &mesh = *instance.geometry;
        if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 ||
            mesh.vertices.size() > UINT32_MAX || mesh.indices.size() > UINT32_MAX) {
            return false;
        }
        if (indices.try_emplace(&mesh, static_cast<std::uint32_t>(meshes.size())).second) {
            meshes.push_back(&mesh);
            totals.vertices += mesh.vertices.size();
            totals.triangles += mesh.indices.size() / 3;
            totals.meshBytes += kMeshHeaderBytes + mesh.vertices.size() * sizeof(Point) +
                                mesh.indices.size() * sizeof(std::uint32_t);
        }
        totals.instancedTriangles += mesh.indices.size() / 3;
    }

    totals.meshes = meshes.size();
    const auto instanceCount = static_cast<std::uint32_t>(scene.instances.size());
    const auto instanceBytes = std::uint64_t(instanceCount) * kInstanceBytes;

    std::ofstream binary(output.collision, std::ios::binary);
    if (!binary || !WriteBytes(binary, "UAMCOL1\0", 8) || !WriteValue(binary, std::uint32_t{1}) ||
        !WriteValue(binary, kHeaderBytes) ||
        !WriteValue(binary, static_cast<std::uint32_t>(totals.meshes)) ||
        !WriteValue(binary, instanceCount) || !WriteValue(binary, totals.vertices) ||
        !WriteValue(binary, totals.triangles) || !WriteValue(binary, totals.meshBytes) ||
        !WriteValue(binary, instanceBytes) || !WriteValue(binary, std::uint64_t{0})) {
        return false;
    }

    for (const auto *mesh : meshes) {
        if (directory.Cancelled() ||
            !WriteValue(binary, static_cast<std::uint32_t>(mesh->vertices.size())) ||
            !WriteValue(binary, static_cast<std::uint32_t>(mesh->indices.size())) ||
            !WriteValue(binary, std::uint32_t(mesh->heightfield)) ||
            !WriteValue(binary, std::uint32_t{0}) ||
            !WriteBytes(binary, mesh->vertices.data(), mesh->vertices.size() * sizeof(Point)) ||
            !WriteBytes(binary, mesh->indices.data(),
                        mesh->indices.size() * sizeof(std::uint32_t))) {
            return false;
        }
    }

    std::ofstream placements(output.placements, std::ios::binary);
    if (!(placements << "[\n")) {
        return false;
    }
    for (std::size_t i = 0; i < scene.instances.size(); ++i) {
        if (directory.Cancelled()) {
            return false;
        }
        const auto &instance = scene.instances[i];
        const auto mesh = indices.find(instance.geometry.get())->second;
        const auto flags = std::uint32_t((instance.enabled ? 1 : 0) | (instance.drawable ? 2 : 0));
        const auto key = static_cast<std::uint64_t>(i) + 1;
        const auto &transform = instance.transform.values;
        if (!WriteValue(binary, mesh) || !WriteValue(binary, flags) || !WriteValue(binary, key) ||
            !WriteBytes(binary, transform.data(), transform.size() * sizeof(float))) {
            return false;
        }
        Json record{{"mesh", mesh},
                    {"key", key},
                    {"enabled", instance.enabled},
                    {"drawable", instance.drawable}};
        if (instance.source) {
            record["level"] = instance.source->level;
            record["component"] = instance.source->component;
            record["asset"] = instance.source->asset;
            record["kind"] = static_cast<int>(instance.source->kind);
        }
        if (i != 0) {
            placements << ",\n";
        }
        placements << "  " << record.dump(-1, ' ', false, Json::error_handler_t::replace);
        if (!placements) {
            return false;
        }
    }
    placements << "\n]\n";
    return Finish(binary) && Finish(placements);
}

bool SaveManifest(const OutputFiles &output, const std::string &level, const ExportOptions &options,
                  const StaticScene &scene, const Totals &totals, std::size_t instances) {
    Json levels = Json::array();
    for (const auto &item : scene.levels) {
        levels.push_back({{"path", item.level}, {"instances", item.instances}});
    }
    Json issues = Json::array();
    for (const auto &item : scene.issues) {
        issues.push_back(
            {{"level", item.level}, {"component", item.component}, {"detail", item.detail}});
    }
    Json data{
        {"schema", 1},
        {"map", level},
        {"region", options.region == Region::Global ? "global" : "china"},
        {"scope", options.singleLevel ? "single_level" : "static_map"},
        {"status", scene.skipped ? "partial_static_scene" : "complete_static_scene"},
        {"format", "UAMCOL1"},
        {"units", "centimetres"},
        {"coordinates", "Unreal world, row-major 3x4 instance transform"},
        {"file", output.collision.filename().string()},
        {"fileBytes", kHeaderBytes + totals.meshBytes + std::uint64_t(instances) * kInstanceBytes},
        {"meshCount", totals.meshes},
        {"instanceCount", instances},
        {"uniqueVertices", totals.vertices},
        {"uniqueTriangles", totals.triangles},
        {"instancedTriangles", totals.instancedTriangles},
        {"levels", std::move(levels)},
        {"skipped", scene.skipped},
        {"issues", std::move(issues)}};
    std::ofstream manifest(output.manifest, std::ios::binary);
    if (!manifest) {
        return false;
    }
    manifest << data.dump(2, ' ', false, Json::error_handler_t::replace) << '\n';
    return Finish(manifest);
}

ExportResult Failure(ExportStatus status, std::string detail) {
    ExportResult result;
    result.status = status;
    result.detail = std::move(detail);
    return result;
}

bool Verify(const std::filesystem::path &path, const ExportOptions &options, const Totals &totals,
            std::size_t instances, std::string &error) {
    file::Scene reread;
    if (!file::Load(path, reread, error, options.cancelled)) {
        return false;
    }
    if (reread.formatVersion != 1 || reread.meshes.size() != totals.meshes ||
        reread.instances.size() != instances) {
        error = "Collision file totals differ from the export";
        return false;
    }
    return true;
}

}

bool ListLevels(const std::filesystem::path &cooked, std::vector<std::string> &levels,
                std::string &error) try {
    CookedDirectory directory({});
    if (!directory.Open(cooked, error)) {
        return false;
    }
    levels = directory.Levels();
    return true;
} catch (const std::exception &exception) {
    error = exception.what();
    return false;
}

ExportResult ExportMap(const std::filesystem::path &cooked, std::string_view level,
                       const std::filesystem::path &output, const ExportOptions &options) try {
    CookedDirectory directory(options.cancelled);
    const auto fail = [&](ExportStatus status, std::string detail) {
        if (directory.Cancelled()) {
            return Failure(ExportStatus::Cancelled, "Export cancelled");
        }
        return Failure(status, std::move(detail));
    };

    std::error_code ec;
    if (output.empty() || std::filesystem::exists(output, ec) || ec) {
        return fail(ExportStatus::OutputError, "Output directory must be new");
    }

    std::string error;
    if (!directory.Open(cooked, error)) {
        return fail(ExportStatus::InputError, std::move(error));
    }
    const auto main = directory.FindLevel(level);
    if (!main) {
        return fail(ExportStatus::InputError, "Unknown cooked map: " + std::string(level));
    }

    StaticScene scene;
    {
        SceneBuilder builder(directory, options.region);
        if (!builder.Build(*main, options.singleLevel, scene, error)) {
            return fail(ExportStatus::InputError, std::move(error));
        }
    }
    if (!directory.CheckUnchanged(error)) {
        return fail(ExportStatus::InputError, std::move(error));
    }
    if (scene.instances.empty()) {
        if (scene.skipped) {
            return fail(ExportStatus::InputError, scene.issues.front().detail);
        }
        return fail(ExportStatus::Empty, "The selected levels have no static collision to export");
    }

    const bool partial = scene.skipped != 0;
    OutputFiles files(output, partial);
    if (!files.Create(ec)) {
        return fail(ExportStatus::OutputError,
                    ec ? "Cannot create output directory: " + ec.message()
                       : "Output directory must be new");
    }
    Totals totals;
    const auto instances = scene.instances.size();
    if (!WriteCollision(files, scene, directory, totals)) {
        return fail(ExportStatus::OutputError, "Cannot write collision and instance files");
    }
    scene.instances.clear();
    if (!Verify(files.collision, options, totals, instances, error)) {
        return fail(ExportStatus::ValidationError, std::move(error));
    }
    if (!SaveManifest(files, *main, options, scene, totals, instances)) {
        return fail(ExportStatus::OutputError, "Cannot write export manifest");
    }
    if (!directory.CheckUnchanged(error)) {
        return fail(ExportStatus::InputError, std::move(error));
    }

    ExportResult result;
    result.status = partial ? ExportStatus::Partial : ExportStatus::Complete;
    result.collisionFile = files.collision;
    result.meshes = totals.meshes;
    result.instances = instances;
    result.skipped = scene.skipped;
    files.Commit();
    return result;
} catch (const std::exception &exception) {
    return Failure(ExportStatus::InternalError, exception.what());
}

}
