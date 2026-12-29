#include "Engine.hpp"

#include <fstream>
#include <limits>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace ge {
namespace {
using Json = nlohmann::json;

float number(const Json& value) {
    if (!value.is_number()) throw std::runtime_error("expected a number");
    const float result = value.get<float>();
    if (!std::isfinite(result)) throw std::runtime_error("number is out of float range");
    return result;
}

Vec vector(const Json& value) {
    if (!value.is_array() || value.size() != 3)
        throw std::runtime_error("expected an array with three coordinates");
    return {number(value[0]), number(value[1]), number(value[2])};
}

Color color(const Json& value) {
    if (!value.is_array() || (value.size() != 3 && value.size() != 4))
        throw std::runtime_error("expected an RGB or RGBA array");
    return {number(value[0]), number(value[1]), number(value[2]),
            value.size() == 4 ? number(value[3]) : 1.0f};
}

float numberOr(const Json& object, const char* key, float fallback) {
    const auto value = object.find(key);
    return value == object.end() ? fallback : number(*value);
}

Vec vectorOr(const Json& object, const char* key, Vec fallback = {}) {
    const auto value = object.find(key);
    return value == object.end() ? fallback : vector(*value);
}

Color colorOr(const Json& object, const char* key, Color fallback = {}) {
    const auto value = object.find(key);
    return value == object.end() ? fallback : color(*value);
}

unsigned index(const Json& value) {
    if (!value.is_number_integer() || value < 0 ||
        value > std::numeric_limits<unsigned>::max())
        throw std::runtime_error("expected a nonnegative integer index");
    return value.get<unsigned>();
}

const Json& arrayOrEmpty(const Json& object, const char* key) {
    static const Json empty = Json::array();
    const auto value = object.find(key);
    if (value == object.end()) return empty;
    if (!value->is_array()) throw std::runtime_error(std::string(key) + " must be an array");
    return *value;
}

Entity readEntity(const Json& value) {
    if (!value.is_object()) throw std::runtime_error("entity must be an object");
    Entity entity;
    entity.name = value.value("name", entity.name);
    entity.tag = value.value("tag", entity.tag);
    entity.position = vectorOr(value, "position");
    entity.size = vectorOr(value, "size", entity.size);
    entity.velocity = vectorOr(value, "velocity");
    entity.rotation = vectorOr(value, "rotation");
    entity.color = colorOr(value, "color");
    entity.mesh = value.value("mesh", entity.mesh);
    entity.texture = value.value("texture", entity.texture);
    entity.visible = value.value("visible", entity.visible);
    entity.solid = value.value("solid", entity.solid);
    entity.trigger = value.value("trigger", entity.trigger);
    entity.dynamic = value.value("dynamic", entity.dynamic);
    entity.gravity = numberOr(value, "gravity", entity.gravity);
    if (value.contains("owner")) entity.owner = index(value["owner"]);
    if (const auto animation = value.find("animation"); animation != value.end()) {
        if (!animation->is_object()) throw std::runtime_error("animation must be an object");
        const auto clip = animation->find("clip");
        if (clip == animation->end() || !clip->is_string() || clip->get_ref<const std::string&>().empty())
            throw std::runtime_error("animation.clip must be a nonempty string");
        entity.animation.clip = clip->get<std::string>();
        entity.animation.loop = animation->value("loop", entity.animation.loop);
        entity.animation.speed = numberOr(*animation, "speed", entity.animation.speed);
    }
    if (entity.size.x <= 0 || entity.size.y <= 0 || entity.size.z <= 0)
        throw std::runtime_error("entity size components must be positive");
    return entity;
}
World readWorld(const Json& data, const std::shared_ptr<MeshCache>& meshes) {
    if (!data.is_object()) throw std::runtime_error("scene root must be an object");

    World loaded;
    loaded.meshes = meshes;
    if (data.contains("camera")) {
        const auto& cameraData = data["camera"];
        if (!cameraData.is_object()) throw std::runtime_error("camera must be an object");
        loaded.camera.position = vectorOr(cameraData, "position");
        loaded.camera.pitch = numberOr(cameraData, "pitch", loaded.camera.pitch);
        loaded.camera.yaw = numberOr(cameraData, "yaw", loaded.camera.yaw);
        loaded.camera.fov = numberOr(cameraData, "fov", loaded.camera.fov);
        if (loaded.camera.fov <= 0 || loaded.camera.fov >= 180)
            throw std::runtime_error("camera field of view must be between 0 and 180 degrees");
    }
    loaded.background = colorOr(data, "background", loaded.background);

    for (const auto& value : arrayOrEmpty(data, "lights")) {
        if (!value.is_object()) throw std::runtime_error("light must be an object");
        Light light;
        light.position = vectorOr(value, "position");
        light.color = colorOr(value, "color");
        light.radius = numberOr(value, "radius", light.radius);
        light.intensity = numberOr(value, "intensity", light.intensity);
        if (light.radius <= 0) throw std::runtime_error("light radius must be positive");
        loaded.lights.push_back(light);
    }
    for (const auto& value : arrayOrEmpty(data, "entities")) {
        try {
            loaded.spawn(readEntity(value));
        } catch (const std::exception& error) {
            throw std::runtime_error("entity " + std::to_string(loaded.entities.size()) + ": " + error.what());
        }
    }
    for (const auto& value : arrayOrEmpty(data, "waypoints"))
        loaded.waypoints.push_back(vector(value));
    for (const auto& value : arrayOrEmpty(data, "edges")) {
        if (!value.is_array() || value.size() != 2)
            throw std::runtime_error("edge must contain two waypoint indices");
        const auto a = index(value[0]);
        const auto b = index(value[1]);
        if (a >= loaded.waypoints.size() || b >= loaded.waypoints.size())
            throw std::runtime_error("edge references a missing waypoint");
        loaded.edges.emplace_back(a, b);
    }
    return loaded;
}
} // namespace

void World::load(const Path& scene) {
    try {
        std::ifstream input(scene);
        if (!input) throw std::runtime_error("unable to open scene file");
        *this = readWorld(Json::parse(input), meshes);
    } catch (const std::exception& error) {
        throw std::runtime_error("scene " + scene.string() + ": " + error.what());
    }
}

void World::loadJson(std::string_view text) {
    *this = readWorld(Json::parse(text), meshes);
}

Id World::spawn(Entity entity) {
    if (!nextId || entities.contains(nextId))
        throw std::overflow_error("unable to allocate entity ID");
    if (meshes && !entity.mesh.empty()) entity.animator = meshes->create(entity.mesh);
    if (!entity.animation.clip.empty()) {
        if (!entity.animator)
            throw std::runtime_error("initial animation requires an animated mesh");
        entity.animator->play(entity.animation);
    }
    entity.id = nextId;
    entities.emplace(nextId, std::move(entity));
    return nextId++;
}

void World::destroy(Id id) {
    entities.erase(id);
}

Entity* World::get(Id id) {
    const auto found = entities.find(id);
    return found == entities.end() ? nullptr : &found->second;
}

Id World::find(const std::string& name) const {
    if (name.empty()) return 0;
    for (const auto& [id, entity] : entities)
        if (entity.name == name) return id;
    return 0;
}
} // namespace ge
