#include "uam/detail/offsets.h"

namespace uam::collision::offsets {
std::optional<CollisionPreset> ResolveCollisionPreset(Region region,
                                                      std::string_view name) noexcept {

    struct Entry {
        std::string_view name;
        bool query;
        std::uint8_t response;
    };
    if (region == Region::Global) {

        static const Entry global[]{{"NoCollision", false, 0},
                                    {"BlockAll", true, 2},
                                    {"OverlapAll", true, 1},
                                    {"BlockAllDynamic", true, 2},
                                    {"IgnoreOnlyPawn", true, 2},
                                    {"OverlapOnlyPawn", true, 2},
                                    {"Pawn", true, 2},
                                    {"CharacterMesh", true, 2},
                                    {"PhysicsActor", true, 2},
                                    {"Destructible", true, 2},
                                    {"InvisibleWallDynamic", true, 0},
                                    {"Trigger", true, 0},
                                    {"Ragdoll", true, 0},
                                    {"Vehicle", true, 2},
                                    {"OverlapAllDynamic", true, 1},
                                    {"Spectator", false, 0},
                                    {"UI", true, 0},
                                    {"InvisibleWall", true, 0},
                                    {"DestructibleProxy", false, 2},
                                    {"DestructibleSeperate", true, 2},
                                    {"AISight", true, 0},
                                    {"DeadBody", true, 0},
                                    {"TranslucentGlass", true, 2},
                                    {"OpaqueGlass", true, 0},
                                    {"Fence", true, 0},
                                    {"DestructibleCover", true, 2},
                                    {"ThrowableProjectile", true, 2},
                                    {"AirWall", true, 0},
                                    {"DestructibleGlass_Before", true, 2},
                                    {"DestructibleGlass_After", true, 0},
                                    {"StairsBlockingVolume", true, 0},
                                    {"SmallObjectVehicle", true, 2},
                                    {"CharacterBase", true, 0},
                                    {"OnlyOverlapPawn", true, 0},
                                    {"WaterBodyCollision", true, 2}};
        for (const auto &entry : global)
            if (entry.name == name)
                return CollisionPreset{entry.query, entry.response};
        return std::nullopt;
    }
    static const Entry entries[]{{"NoCollision", false, 0},
                                 {"BlockAll", true, 2},
                                 {"OverlapAll", true, 1},
                                 {"BlockAllDynamic", true, 2},
                                 {"IgnoreOnlyPawn", true, 2},
                                 {"OverlapOnlyPawn", true, 2},
                                 {"Pawn", true, 2},
                                 {"CharacterMesh", true, 2},
                                 {"PhysicsActor", true, 2},
                                 {"Destructible", true, 2},
                                 {"InvisibleWallDynamic", true, 0},
                                 {"Trigger", true, 0},
                                 {"Ragdoll", true, 2},
                                 {"Vehicle", true, 2},
                                 {"OverlapAllDynamic", true, 1},
                                 {"Spectator", false, 0},
                                 {"UI", true, 0},
                                 {"InvisibleWall", true, 0},
                                 {"InvisibleWallMob", true, 0},
                                 {"AISight", true, 0},
                                 {"DeadBody", true, 0},
                                 {"TranslucentGlass", true, 2},
                                 {"OpaqueGlass", true, 0},
                                 {"Fence", true, 0},
                                 {"DestructibleCover", true, 2},
                                 {"ThrowableProjectile", true, 2},
                                 {"DestructibleGlass_Before", true, 2},
                                 {"DestructibleGlass_After", true, 0},
                                 {"StairsBlockingVolume", true, 0},
                                 {"SmallObjectVehicle", true, 2},
                                 {"CharacterBase", true, 0},
                                 {"OnlyOverlapPawn", true, 0},
                                 {"WaterBodyCollision", true, 2},
                                 {"MobPawn", true, 0},
                                 {"MobPawnMesh", true, 2},
                                 {"Drone", true, 2},
                                 {"ZombieOverlapPawn", true, 0},
                                 {"DoorSetting", true, 2},
                                 {"DualPilot", true, 2},
                                 {"ScanAndMark", true, 2},
                                 {"AIDroneCharacterCapsule", true, 0},
                                 {"AIDroneCharacter", true, 2}};
    for (const auto &entry : entries)
        if (entry.name == name)
            return CollisionPreset{entry.query, entry.response};
    return std::nullopt;
}

std::string_view WeaponTraceChannel() noexcept { return "Weapon"; }
std::string_view LegacyWeaponTraceChannel() noexcept { return "WeaponTrace"; }
std::optional<CookedPackageLayout> CookedLayout(std::int32_t legacy, std::int32_t version,
                                                std::int32_t licensee) noexcept {
    if ((legacy != -6 && legacy != -7) || licensee < 0 || licensee > 65535)
        return {};
    if (!version && !licensee)
        return legacy == -7 ? std::optional<CookedPackageLayout>{{true, true, 104}} : std::nullopt;

    if (version < 504 || version > 522)
        return {};
    const bool templateIndex = version >= 508, serial64 = version >= 511,
               dependencies = version >= 507;
    return CookedPackageLayout{templateIndex, serial64,
                               72U + (templateIndex ? 4U : 0U) + (serial64 ? 8U : 0U) +
                                   (dependencies ? 20U : 0U)};
}
std::optional<PhysXTriangleLayout> PhysXTriangleLayoutFor(std::uint32_t version) noexcept {

    if (version < 10 || version > 15)
        return {};
    return PhysXTriangleLayout{version >= 14, version <= 12};
}
bool SupportsPhysXConvexVersion(std::uint32_t version) noexcept {
    return version == 13 || version == 14;
}
std::optional<PhysXConvexHullLayout> PhysXConvexHullLayoutFor(std::uint32_t version) noexcept {
    if (version < 5 || version > 9)
        return {};
    return PhysXConvexHullLayout{version <= 8, version <= 6};
}
}
