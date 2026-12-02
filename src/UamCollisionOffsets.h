#pragma once
#include "UamCollisionExport.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace uam::collision::offsets {
struct CollisionPreset final {
    bool queryEnabled;
    std::uint8_t weaponResponse;
};
std::optional<CollisionPreset> ResolveCollisionPreset(Region region,
                                                      std::string_view name) noexcept;
std::string_view WeaponTraceChannel() noexcept;
std::string_view LegacyWeaponTraceChannel() noexcept;
struct CookedPackageLayout final {
    bool templateIndex{}, serial64{};
    std::uint32_t exportBytes{};
};
std::optional<CookedPackageLayout> CookedLayout(std::int32_t legacyVersion,
                                                std::int32_t fileVersion,
                                                std::int32_t licenseeVersion) noexcept;
struct PhysXTriangleLayout final {
    bool midphaseId{}, edgeThreshold{};
};
std::optional<PhysXTriangleLayout> PhysXTriangleLayoutFor(std::uint32_t version) noexcept;
bool SupportsPhysXConvexVersion(std::uint32_t version) noexcept;
struct PhysXConvexHullLayout final {
    bool nestedHeader{}, normalFlag{};
};
std::optional<PhysXConvexHullLayout> PhysXConvexHullLayoutFor(std::uint32_t version) noexcept;
}
