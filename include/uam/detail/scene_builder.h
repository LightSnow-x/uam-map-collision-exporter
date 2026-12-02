#pragma once

#include "uam/detail/collision_geometry.h"
#include "uam/detail/cooked_directory.h"

#include <unordered_map>

namespace uam::collision {

struct LevelSummary {
    std::string level;
    std::size_t instances;
};

struct BuildIssue {
    std::string level;
    std::string component;
    std::string detail;
};

struct StaticScene {
    std::vector<Instance> instances;
    std::vector<LevelSummary> levels;
    std::vector<BuildIssue> issues;
    std::uint64_t skipped = 0;
};

class SceneBuilder {
  public:
    SceneBuilder(CookedDirectory &directory, Region region);

    bool Build(const std::string &mainLevel, bool singleLevel, StaticScene &scene,
               std::string &error);

  private:
    struct Mesh {
        std::shared_ptr<const Geometry> geometry;
        CollisionResponse response = CollisionResponse::Unknown;
        std::string error;
    };

    std::optional<GamePackage> LoadPackage(const std::string &path, bool level, std::string &error);
    const Mesh &LoadMesh(const std::string &path);
    void ReadComponents(const GamePackage &package, StaticScene &scene);
    bool ReserveGeometry(const Geometry &geometry);

    CookedDirectory &directory_;
    Region region_;
    std::unordered_map<std::string, Mesh> meshes_;
    std::size_t geometryBytes_ = 0;
};

}
