#include "Engine.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ge;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(float actual, float expected) {
    return std::abs(actual - expected) < 0.002f;
}

Id box(World& world, Vec position, Vec size) {
    Entity entity;
    entity.position = position;
    entity.size = size;
    return world.spawn(entity);
}

bool touched(const World& world, Id first, Id second) {
    return std::find(world.contacts.begin(), world.contacts.end(),
                     std::pair{first, second}) != world.contacts.end();
}

void collisionAndJump() {
    World world;
    const Id floor = box(world, {0, 0, -0.5f}, {20, 20, 1});
    const Id wall = box(world, {2.5f, 0, 2}, {1, 20, 4});

    Entity actor;
    actor.position = {0, 0, 0.5f};
    actor.dynamic = true;
    actor.gravity = 10;
    const Id pawn = world.spawn(actor);

    world.move(pawn, {20, 3, 10});
    world.step(0.25f);
    auto* player = world.get(pawn);
    check(near(player->position.x, 1.5f) && near(player->position.y, 0.75f),
          "fast pawn stops at wall and slides sideways");
    check(player->grounded && near(player->position.z, 0.5f), "floor supports pawn");
    check(touched(world, pawn, wall) && touched(world, pawn, floor), "world reports blocking contacts");

    world.move(pawn, {-2, 0, 0});
    world.jump(pawn, 5);
    world.step(0.1f);
    check(!player->grounded && near(player->position.z, 0.9f), "jump clears floor while leaving wall");
    world.jump(pawn, 20);
    world.step(0.1f);
    check(near(player->velocity.z, 3), "airborne jump is ignored");
    for (int i = 0; i != 20; ++i) world.step(0.05f);
    check(player->grounded && near(player->position.z, 0.5f), "gravity returns pawn to floor");
}

void triggerAndProjectile() {
    World world;
    const Id owner = box(world, {0, 0, 0}, {1, 1, 1});
    const Id wall = box(world, {5, 0, 0}, {0.5f, 2, 2});
    Entity marker;
    marker.position = {2, 0, 0};
    marker.size = {0.2f, 2, 2};
    marker.trigger = true;
    const Id trigger = world.spawn(marker);

    const auto hit = world.raycast({0, 0, 0}, {4, 0, 0}, 10, owner);
    check(hit.id == wall && near(hit.distance, 4.75f) && near(hit.normal.x, -1),
          "raycast normalizes direction, skips ignored IDs and skips triggers");
    check(!world.raycast({0, 0, 0}, {1, 0, 0}, 4, owner).id, "ray range is respected");

    Entity projectile;
    projectile.size = {0.2f, 0.2f, 0.2f};
    projectile.dynamic = true;
    projectile.solid = false;
    projectile.owner = owner;
    projectile.velocity = {100, 0, 0};
    const Id shot = world.spawn(projectile);
    world.step(0.2f);
    check(near(world.get(shot)->position.x, 4.65f), "fast projectile stops at thin wall");
    check(touched(world, shot, trigger) && touched(world, shot, wall) && !touched(world, shot, owner),
          "swept projectile reports trigger crossing and wall impact while skipping its owner");
}

void pathAndSceneLoad() {
    const Path file = "world_test_scene.json";
    struct RemoveScene {
        Path file;
        ~RemoveScene() {
            std::error_code error;
            std::filesystem::remove(file, error);
        }
    } cleanup{file};
    {
        std::ofstream out(file);
        out << R"({
            "camera":{"position":[0,0,2],"yaw":30},
            "background":[0.05,0.07,0.2,1],
            "lights":[{"position":[1,2,3],"radius":4}],
            "entities":[{"name":"wall","position":[0,0,0],"size":[1,4,4]}],
            "waypoints":[[-2,3,0],[2,3,0],[-2.2,-3.2,0],[2.2,-3.2,0]],
            "edges":[[0,1],[2,3]]
        })";
    }

    World world;
    world.load(file);
    check(world.find("wall") && world.lights.size() == 1 && near(world.camera.yaw, 30) &&
          near(world.background.b, 0.2f), "scene loads geometry, camera and lighting");
    const auto route = world.path({-4, 0, 0}, {4, 0, 0});
    check(route.size() == 3 && near(route.front().y, 3) && near(route.back().x, 4),
          "A* takes the shorter waypoint detour around geometry");
    world.edges.clear();
    check(world.path({-4, 0, 0}, {4, 0, 0}).empty(), "disconnected graph gives no path through wall");

    {
        std::ofstream out(file);
        out << R"({"waypoints":[[0,0,0]],"edges":[[0,5]]})";
    }
    bool rejected = false;
    try {
        world.load(file);
    } catch (const std::exception&) {
        rejected = true;
    }
    check(rejected && world.find("wall"), "invalid scene preserves the previous world");

    {
        std::ofstream out(file);
        out << R"({"entities":[{"name":"invalid","animation":{"clip":"Idle"}}]})";
    }
    std::string animationError;
    try {
        world.load(file);
    } catch (const std::exception& error) {
        animationError = error.what();
    }
    check(animationError.find("animated mesh") != std::string::npos && world.find("wall"),
          "initial animation requires an animated mesh and invalid scene preserves the previous world");
}
} // namespace

int main() {
    try {
        collisionAndJump();
        triggerAndProjectile();
        pathAndSceneLoad();
        std::cout << "World collision, projectile, raycast, scene loading and pathfinding checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
