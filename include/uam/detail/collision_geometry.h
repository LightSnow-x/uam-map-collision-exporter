#pragma once
#include "uam/detail/game_package.h"
#include "uam/exporter.h"
#include <array>
#include <memory>

namespace uam::collision {
struct Point final {
    float x{}, y{}, z{};
};
struct Matrix final {
    std::array<float, 12> values{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    bool operator==(const Matrix &) const = default;
};
struct Geometry final {
    std::vector<Point> vertices;
    std::vector<std::uint32_t> indices;
    bool heightfield{};
};
enum class InstanceKind { Mesh, InstancedMesh, Landscape, Brush };
struct InstanceSource final {
    std::string level, component, asset;
    InstanceKind kind{InstanceKind::Mesh};
};
struct Instance final {
    std::shared_ptr<const Geometry> geometry;
    Matrix transform;
    std::shared_ptr<const InstanceSource> source{};
    bool drawable = true;
    std::uint64_t key{};
    bool enabled = true;
};
Matrix Multiply(const Matrix &parent, const Matrix &local);
Matrix Transform(Point position, Point rotation, Point scale, ModelReadStatus &status);
Point TransformPoint(const Matrix &transform, Point point);

Geometry DecodeBodyCollision(const GamePackage &package, std::size_t exportIndex,
                             ModelReadStatus &status);
std::int32_t StaticMeshBodyReference(const GamePackage &package, std::size_t exportIndex,
                                     ModelReadStatus &status);
Geometry DecodeLandscapeCollision(const GamePackage &package, std::size_t exportIndex,
                                  float collisionScale, ModelReadStatus &status,
                                  bool mirrored = false);
std::vector<Matrix> DecodeInstanceTransforms(const GamePackage &package, std::size_t exportIndex,
                                             ModelReadStatus &status);

enum class CollisionResponse { Block, Ignore, Unknown };
CollisionResponse ReadWeaponResponse(const GamePackage &package,
                                     const std::vector<Property> &properties,
                                     const char *instanceField, ModelReadStatus &status,
                                     Region region,
                                     CollisionResponse fallback = CollisionResponse::Unknown);
}
