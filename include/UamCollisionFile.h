#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <string>
#include <vector>

namespace uam::collision::file {
struct Vertex {
    float x{}, y{}, z{};
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    bool heightfield{};
};
struct Instance {
    std::uint32_t mesh{};
    std::uint32_t flags{};
    std::uint64_t key{};

    std::array<float, 12> transform{};
};
struct Scene {
    std::vector<Mesh> meshes;
    std::vector<Instance> instances;
    std::uint32_t formatVersion{1};

    std::string comment;
};

bool Load(const std::filesystem::path &filename, Scene &output, std::string &error,
          const std::function<bool()> &cancelled = {});
}
