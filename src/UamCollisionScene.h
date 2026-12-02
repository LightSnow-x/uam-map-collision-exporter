#pragma once
#include "UamCollisionGeometry.h"
#include <memory>

namespace uam::collision {

enum class InstanceKind { Mesh, InstancedMesh, Landscape, Brush };

struct InstanceSource {
    std::string level, component, asset;
    InstanceKind kind;
};

struct ScenePlacement {
    std::shared_ptr<const CollisionMesh> geometry;
    AffineTransform transform;
    std::shared_ptr<const InstanceSource> source;
    bool drawable;
};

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
    std::vector<ScenePlacement> instances;
    std::vector<LevelSummary> levels;
    std::vector<BuildIssue> issues;
    std::uint64_t skipped = 0;
};

ExportResult SceneFailure(const CookedDirectory &directory, ExportStatus status,
                          std::string detail);

ExportResult WriteScene(const std::filesystem::path &output, const std::string &level,
                        const ExportOptions &options, StaticScene &scene,
                        const CookedDirectory &directory);

}
