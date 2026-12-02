#pragma once
#include "UamCookedPackage.h"
#include "UamCollisionExport.h"
#include "UamCollisionFile.h"
#include <array>

namespace uam::collision {
using CollisionVertex = file::Vertex;
struct AffineTransform final {
    std::array<float, 12> values{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
};
using CollisionMesh = file::Mesh;
AffineTransform Multiply(const AffineTransform &parent, const AffineTransform &local);
AffineTransform Transform(CollisionVertex position, CollisionVertex rotation, CollisionVertex scale,
                          ReadStatus &status);

CollisionMesh DecodeBodyCollision(const CookedPackage &package, std::size_t exportIndex,
                                  ReadStatus &status);
std::int32_t StaticMeshBodyReference(const CookedPackage &package, std::size_t exportIndex,
                                     ReadStatus &status);
CollisionMesh DecodeLandscapeCollision(const CookedPackage &package, std::size_t exportIndex,
                                       float collisionScale, ReadStatus &status,
                                       bool mirrored = false);
std::vector<AffineTransform> DecodeInstanceTransforms(const CookedPackage &package,
                                                      std::size_t exportIndex, ReadStatus &status);

enum class CollisionResponse { Block, Ignore, Unknown };
CollisionResponse ReadWeaponResponse(const CookedPackage &package,
                                     const std::vector<Property> &properties,
                                     const char *instanceField, ReadStatus &status, Region region,
                                     CollisionResponse fallback = CollisionResponse::Unknown);
}
