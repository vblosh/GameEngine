#include "Engine.hpp"
#include <stdexcept>

namespace ge {
std::shared_ptr<const Mesh> MeshCache::get(const std::string& path) {
    if (auto it = assets.find(path); it != assets.end()) return it->second;
    const Path relative = std::u8string(path.begin(), path.end());
    const auto file = std::filesystem::weakly_canonical(root / relative);
    const auto within = file.lexically_relative(root);
    if (relative.has_root_path() || within.empty() || *within.begin() == "..")
        throw std::runtime_error("Mesh path is outside the game directory: " + path);
    auto asset = std::make_shared<const Mesh>(loadMesh(file, root));
    assets.emplace(path, asset);
    return asset;
}

std::shared_ptr<Animator> MeshCache::create(const std::string& path) {
    auto asset = get(path);
    if (asset->skins.empty()) return {};
    return std::make_shared<Animator>(std::move(asset));
}
}
