#include "uam/detail/scene_builder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_set>

namespace uam::collision {
namespace {

constexpr std::size_t kMaximumGeometryBytes = 384U * 1024U * 1024U;
constexpr std::size_t kMaximumInstances = 1'000'000;
constexpr std::size_t kMaximumReportedIssues = 128;

template <class T> T Value(const Property *property, ModelReadStatus &status, T fallback = {}) {
    if (!property || !status) {
        return fallback;
    }
    if (property->value.size() != sizeof(T)) {
        status.Fail("Invalid scene property size");
        return fallback;
    }
    T value{};
    std::memcpy(&value, property->value.data(), sizeof(value));
    return value;
}

bool Enabled(const std::vector<Property> &properties, const char *name) {
    const auto *value = FindProperty(properties, name);
    return value && value->boolean;
}

void Record(StaticScene &scene, const std::string &level, std::string component,
            std::string detail) {
    ++scene.skipped;
    if (scene.issues.size() < kMaximumReportedIssues) {
        scene.issues.push_back({level, std::move(component), std::move(detail)});
    }
}

std::vector<std::string> PathFilters(const Property *property, ModelReadStatus &status) {
    if (!property || !status) {
        return {};
    }
    if (property->type != "ArrayProperty" || property->inner != "StrProperty") {
        status.Fail("Invalid world composition path filters");
        return {};
    }
    std::size_t offset = 0;
    const auto integer = [&]() {
        std::int32_t value = 0;
        if (offset > property->value.size() || property->value.size() - offset < sizeof(value)) {
            status.Fail("Truncated path filters");
            return value;
        }
        std::memcpy(&value, property->value.data() + offset, sizeof(value));
        offset += sizeof(value);
        return value;
    };

    const auto count = integer();
    if (!status || count < 0 || count > 128) {
        status.Fail("Invalid path filter count");
        return {};
    }
    std::vector<std::string> result;
    for (std::int32_t i = 0; i < count; ++i) {
        const auto size = integer();
        if (!status || size < 1 || size > 1024 ||
            static_cast<std::size_t>(size) > property->value.size() - offset ||
            property->value[offset + static_cast<std::size_t>(size) - 1] != 0) {
            status.Fail("Invalid path filter string");
            return {};
        }
        result.push_back(FoldPath(
            std::string_view(reinterpret_cast<const char *>(property->value.data() + offset),
                             static_cast<std::size_t>(size) - 1)));
        offset += static_cast<std::size_t>(size);
    }
    if (offset != property->value.size()) {
        status.Fail("Unexpected data in path filters");
        return {};
    }
    return result;
}

std::vector<std::string> SelectLevels(const GamePackage &root, const CookedDirectory &directory,
                                      ModelReadStatus &status) {
    const auto prefix = root.Path().substr(0, root.Path().find_last_of('/') + 1);
    auto candidates = directory.Levels(prefix);
    std::vector<std::string> ignored;
    std::vector<std::string> conditional;
    for (std::size_t i = 0; i < root.Exports().size() && status; ++i) {
        if (root.ObjectName(root.Exports()[i].type, status) == "MFWorldComposition") {
            const auto props = root.Properties(root.ExportData(i, status), status);
            ignored = PathFilters(FindProperty(props, "ClientLevelPathIgnores"), status);
            conditional = PathFilters(FindProperty(props, "ClientLevelPathConsider"), status);
            break;
        }
    }
    std::erase_if(candidates, [&](const std::string &candidate) {
        if (candidate == root.Path()) {
            return false;
        }
        const auto relative = FoldPath(std::string_view(candidate).substr(prefix.size()));
        const auto matches = [&](const std::vector<std::string> &filters) {
            return std::any_of(filters.begin(), filters.end(), [&](const std::string &filter) {
                return !filter.empty() && relative.find(filter) != relative.npos;
            });
        };
        return relative.ends_with("_hlod") || matches(ignored) || matches(conditional) ||
               (relative.ends_with("_far") &&
                directory.Contains(candidate.substr(0, candidate.size() - 4) + ".umap"));
    });
    return candidates;
}

}

SceneBuilder::SceneBuilder(CookedDirectory &directory, Region region)
    : directory_(directory), region_(region) {}

std::optional<GamePackage> SceneBuilder::LoadPackage(const std::string &path, bool level,
                                                     std::string &error) {
    std::string headerPath = path + (level ? ".umap" : ".uasset");
    if (!level && !directory_.Contains(headerPath) && directory_.Contains(path + ".umap")) {
        headerPath = path + ".umap";
    }
    std::vector<std::uint8_t> header;
    std::vector<std::uint8_t> data;
    if (!directory_.Read(headerPath, header, error) ||
        !directory_.Read(path + ".uexp", data, error)) {
        return std::nullopt;
    }
    ModelReadStatus status;
    auto package = GamePackage::TryLoad(path, std::move(header), std::move(data), status);
    if (!package) {
        error = path + ": " + (status.error ? status.error : "Invalid cooked package");
    }
    return package;
}

bool SceneBuilder::ReserveGeometry(const Geometry &geometry) {
    const auto bytes =
        geometry.vertices.size() * sizeof(Point) + geometry.indices.size() * sizeof(std::uint32_t);
    if (bytes > kMaximumGeometryBytes - geometryBytes_) {
        return false;
    }
    geometryBytes_ += bytes;
    return true;
}

const SceneBuilder::Mesh &SceneBuilder::LoadMesh(const std::string &path) {
    const auto key = FoldPath(path);
    auto [entry, inserted] = meshes_.try_emplace(key);
    auto &mesh = entry->second;
    if (!inserted) {
        return mesh;
    }

    const auto dot = path.find_last_of('.');
    const auto package = LoadPackage(path.substr(0, dot), false, mesh.error);
    if (!package) {
        return mesh;
    }

    ModelReadStatus status;
    std::optional<std::size_t> meshIndex;
    for (std::size_t i = 0; i < package->Exports().size() && status; ++i) {
        if (package->ObjectName(package->Exports()[i].type, status) != "StaticMesh" ||
            (dot != path.npos &&
             FoldPath(package->ObjectPath(static_cast<std::int32_t>(i + 1), status)) != key)) {
            continue;
        }
        if (meshIndex) {
            status.Fail("Ambiguous static mesh export");
            break;
        }
        meshIndex = i;
    }
    if (!meshIndex) {
        status.Fail("Static mesh export is missing");
    }
    if (status) {
        const auto body = StaticMeshBodyReference(*package, *meshIndex, status);
        if (status && body == 0) {
            mesh.response = CollisionResponse::Ignore;
            return mesh;
        }
        if (body < 0) {
            status.Fail("External BodySetup reference is unsupported");
        }
        if (status) {
            const auto index = static_cast<std::size_t>(body) - 1;
            const auto properties = package->Properties(package->ExportData(index, status), status);
            mesh.response = ReadWeaponResponse(*package, properties, "DefaultInstance", status,
                                               region_, CollisionResponse::Block);
            auto geometry = DecodeBodyCollision(*package, index, status);
            if (status && !ReserveGeometry(geometry)) {
                status.Fail("Scene geometry exceeds the export limit");
            }
            if (status) {
                mesh.geometry = std::make_shared<Geometry>(std::move(geometry));
            }
        }
    }
    if (!status) {
        mesh.error = path + ": " + status.error;
    }
    return mesh;
}

void SceneBuilder::ReadComponents(const GamePackage &package, StaticScene &scene) {
    const auto &exports = package.Exports();
    std::vector<std::optional<std::vector<Property>>> properties(exports.size());
    std::vector<Matrix> transforms(exports.size());
    std::vector<std::uint8_t> transformState(exports.size());
    const std::vector<Property> empty;
    ModelReadStatus status;
    const auto readProperties = [&](std::size_t index) -> const std::vector<Property> & {
        if (!status || index >= exports.size()) {
            status.Fail("Scene property owner is outside the export table");
            return empty;
        }
        auto &props = properties[index];
        if (!props) {
            auto parsed = package.Properties(package.ExportData(index, status), status);
            if (!status) {
                return empty;
            }
            props.emplace(std::move(parsed));
        }
        return *props;
    };

    const auto transform = [&](auto &&self, std::size_t index, unsigned depth) -> Matrix {
        if (!status || index >= exports.size() || depth > 64 || transformState[index] == 1) {
            status.Fail("Invalid scene attachment graph");
            return {};
        }
        if (transformState[index] == 2) {
            return transforms[index];
        }
        transformState[index] = 1;
        const auto &p = readProperties(index);
        Matrix matrix =
            Transform(Value<Point>(FindProperty(p, "RelativeLocation"), status),
                      Value<Point>(FindProperty(p, "RelativeRotation"), status),
                      Value<Point>(FindProperty(p, "RelativeScale3D"), status, {1, 1, 1}), status);
        const auto parent = Value<std::int32_t>(FindProperty(p, "AttachParent"), status);
        if (parent && status) {
            if (parent < 0 || Enabled(p, "bAbsoluteLocation") || Enabled(p, "bAbsoluteRotation") ||
                Enabled(p, "bAbsoluteScale")) {
                status.Fail("Unsupported scene attachment transform");
            }
            if (const auto *socket = FindProperty(p, "AttachSocketName");
                socket && package.Name(socket->value, status) != "None") {
                status.Fail("Unsupported scene attachment socket");
            }
            if (status) {
                matrix =
                    Multiply(self(self, static_cast<std::size_t>(parent) - 1, depth + 1), matrix);
            }
        }
        transformState[index] = status ? 2 : 0;
        if (status) {
            transforms[index] = matrix;
        }
        return matrix;
    };

    for (std::size_t i = 0; i < exports.size() && !directory_.Cancelled(); ++i) {
        status = {};
        std::vector<Instance> instances;
        std::string error;
        const auto &entry = exports[i];
        const auto build = [&] {
            const auto type = package.ObjectName(entry.type, status);
            if (!type.ends_with("Component") || entry.name.starts_with("Default__")) {
                return;
            }
            const auto &props = readProperties(i);
            const auto *meshProperty = FindProperty(props, "StaticMesh");
            if (!meshProperty && type != "LandscapeHeightfieldCollisionComponent" &&
                type != "BrushComponent") {
                return;
            }
            const auto &owner =
                entry.outer > 0 ? readProperties(static_cast<std::size_t>(entry.outer) - 1) : empty;
            if (const auto *enabled = FindProperty(owner, "bActorEnableCollision");
                !status || (enabled && !enabled->boolean)) {
                return;
            }
            const auto *visible = FindProperty(props, "bVisible");
            const bool drawable = !Enabled(props, "bHiddenInGame") &&
                                  (!visible || visible->boolean) && !Enabled(owner, "bHidden");
            const auto origin = [&](const std::string &asset, InstanceKind kind) {
                return std::make_shared<const InstanceSource>(InstanceSource{
                    package.Path(), package.ObjectPath(static_cast<std::int32_t>(i + 1), status),
                    asset, kind});
            };
            const auto placement = [&] { return transform(transform, i, 0); };

            if (meshProperty) {
                if (meshProperty->type != "ObjectProperty") {
                    status.Fail("Invalid static mesh reference property");
                    return;
                }
                const auto reference = Value<std::int32_t>(meshProperty, status);
                if (!reference || package.ObjectClassName(reference, status) != "StaticMesh") {
                    return;
                }
                const auto asset = package.ObjectPath(reference, status);
                if (!asset.starts_with("/Game/") && !asset.starts_with("/Engine/")) {
                    status.Fail("Invalid static mesh resource name");
                    return;
                }
                const auto component =
                    ReadWeaponResponse(package, props, "BodyInstance", status, region_);
                if (!status || component == CollisionResponse::Ignore) {
                    return;
                }
                const auto &mesh = LoadMesh(asset);
                if (!mesh.error.empty()) {
                    error = mesh.error;
                    return;
                }
                const auto response = ReadWeaponResponse(package, props, "BodyInstance", status,
                                                         region_, mesh.response);
                if (response == CollisionResponse::Unknown) {
                    status.Fail("Unresolved static mesh collision response");
                    return;
                }
                if (response == CollisionResponse::Ignore || !mesh.geometry ||
                    mesh.geometry->indices.empty()) {
                    return;
                }

                const auto world = placement();
                const bool instanced = type.find("Instanced") != type.npos;
                const auto source =
                    origin(asset, instanced ? InstanceKind::InstancedMesh : InstanceKind::Mesh);
                if (instanced) {
                    for (const auto &local : DecodeInstanceTransforms(package, i, status)) {
                        instances.push_back(
                            {mesh.geometry, Multiply(world, local), source, drawable});
                    }
                } else {
                    instances.push_back({mesh.geometry, world, source, drawable});
                }
                return;
            }

            if (type == "LandscapeHeightfieldCollisionComponent") {
                const auto world = placement();
                const auto &m = world.values;
                const auto determinant = m[0] * (m[5] * m[10] - m[6] * m[9]) -
                                         m[1] * (m[4] * m[10] - m[6] * m[8]) +
                                         m[2] * (m[4] * m[9] - m[5] * m[8]);
                const auto scale = Value<float>(FindProperty(props, "CollisionScale"), status, 1);
                auto geometry =
                    DecodeLandscapeCollision(package, i, scale, status, determinant < 0);
                if (status && !geometry.indices.empty()) {
                    instances.push_back({std::make_shared<Geometry>(std::move(geometry)), world,
                                         origin({}, InstanceKind::Landscape), drawable});
                }
                return;
            }

            const auto fallback =
                entry.outer > 0 && package.ObjectClassName(entry.outer, status) == "BlockingVolume"
                    ? CollisionResponse::Block
                    : CollisionResponse::Ignore;
            const auto response =
                ReadWeaponResponse(package, props, "BodyInstance", status, region_, fallback);
            if (!status || response == CollisionResponse::Ignore) {
                return;
            }
            if (response == CollisionResponse::Unknown) {
                status.Fail("Unresolved brush collision response");
                return;
            }
            const auto body = Value<std::int32_t>(FindProperty(props, "BrushBodySetup"), status);
            if (body <= 0) {
                status.Fail("Brush BodySetup is missing");
                return;
            }
            auto geometry =
                DecodeBodyCollision(package, static_cast<std::size_t>(body) - 1, status);
            if (status && !geometry.indices.empty()) {
                instances.push_back({std::make_shared<Geometry>(std::move(geometry)), placement(),
                                     origin({}, InstanceKind::Brush), false});
            }
        };

        build();
        if (directory_.Cancelled()) {
            return;
        }
        if (instances.size() > kMaximumInstances - scene.instances.size()) {
            status.Fail("Scene instance count exceeds the export limit");
        }
        for (const auto &item : instances) {
            if (!std::all_of(item.transform.values.begin(), item.transform.values.end(),
                             [](float value) { return std::isfinite(value); })) {
                status.Fail("Nonfinite instance transform");
                break;
            }
        }
        if (status && error.empty() && !instances.empty()) {
            const auto kind = instances.front().source->kind;
            if ((kind == InstanceKind::Landscape || kind == InstanceKind::Brush) &&
                !ReserveGeometry(*instances.front().geometry)) {
                status.Fail("Scene geometry exceeds the export limit");
            }
        }
        if (!status || !error.empty()) {
            Record(scene, package.Path(), entry.name, status ? std::move(error) : status.error);
            continue;
        }
        scene.instances.insert(scene.instances.end(), std::make_move_iterator(instances.begin()),
                               std::make_move_iterator(instances.end()));
    }
}

bool SceneBuilder::Build(const std::string &mainLevel, bool singleLevel, StaticScene &scene,
                         std::string &error) {
    const auto root = LoadPackage(mainLevel, true, error);
    if (!root) {
        return false;
    }
    ModelReadStatus status;
    const auto levels =
        singleLevel ? std::vector<std::string>{mainLevel} : SelectLevels(*root, directory_, status);
    if (!status) {
        error = status.error;
        return false;
    }
    for (const auto &level : levels) {
        if (directory_.Cancelled()) {
            error = "Export cancelled";
            return false;
        }
        const auto start = scene.instances.size();
        if (level == mainLevel) {
            ReadComponents(*root, scene);
        } else if (const auto package = LoadPackage(level, true, error)) {
            ReadComponents(*package, scene);
        } else {
            Record(scene, level, {}, error);
        }
        scene.levels.push_back({level, scene.instances.size() - start});
    }
    if (directory_.Cancelled()) {
        error = "Export cancelled";
        return false;
    }
    error.clear();
    return true;
}

}
