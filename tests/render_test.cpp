#include "Engine.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {

constexpr int width = 128, height = 96;
struct Pixel { int r, g, b; };

struct Capture {
    std::filesystem::path path = std::filesystem::current_path() / "standalone-render-test.bmp";
    std::array<unsigned char, width * height * 4> bytes{};

    ~Capture() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }

    void read(const ge::Renderer& renderer) {
        if (!renderer.captureBmp(path)) throw std::runtime_error("Could not capture offscreen frame");
        std::ifstream bmp(path, std::ios::binary);
        bmp.seekg(54);
        if (!bmp.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
            throw std::runtime_error("Could not read captured pixels");
        }
    }

    Pixel at(size_t x, size_t y) const {
        const auto i = (y * width + x) * 4;
        return {bytes[i + 2], bytes[i + 1], bytes[i]};
    }
};

void require(bool condition, const char* message, Pixel pixel) {
    if (condition) return;
    std::cerr << "Pixel RGB = " << pixel.r << ", " << pixel.g << ", " << pixel.b << '\n';
    throw std::runtime_error(message);
}

std::shared_ptr<const ge::Mesh> skinnedTriangle() {
    auto mesh = std::make_shared<ge::Mesh>();
    auto& primitive = mesh->primitives.emplace_back();
    primitive.vertices = {{{0, 0, 0.7f}, {-1, 0, 0}},
                          {{0, 0.55f, -0.5f}, {-1, 0, 0}},
                          {{0, -0.55f, -0.5f}, {-1, 0, 0}}};
    primitive.indices = {0, 1, 2};
    primitive.skin = 0;
    constexpr ge::Influence influence{{0, 32, 63, 127}, {0.25f, 0.25f, 0.25f, 0.25f}};
    primitive.influences.assign(primitive.vertices.size(), influence);
    mesh->nodes.resize(129);
    auto& skin = mesh->skins.emplace_back();
    for (unsigned index = 0; index < 128; ++index) {
        mesh->nodes[index].parent = 128;
        skin.joints.push_back(index);
        skin.inverseBind.push_back(ge::identity4);
    }

    ge::Clip shift;
    shift.name = "Shift";
    shift.duration = 2;
    constexpr std::array distances{1.2f, 1.8f, 3.2f, 3.8f};
    for (size_t i = 0; i < influence.joints.size(); ++i) {
        auto& track = shift.tracks.emplace_back();
        track.node = influence.joints[i];
        track.times = {0, 2};
        const auto distance = distances[i];
        track.values = {{distance, 0, 0, 0}, {-distance, 0, 0, 0}};
    }
    mesh->clips.push_back(std::move(shift));

    ge::Clip tilt;
    tilt.name = "Tilt";
    tilt.duration = 1;
    auto& track = tilt.tracks.emplace_back();
    track.node = 128;
    track.target = ge::Track::Rotation;
    track.times = {0, 1};
    track.values = {{0, 0, 0, 1}, {0.5f, 0, 0, std::sqrt(0.75f)}};
    mesh->clips.push_back(std::move(tilt));
    return mesh;
}

void checkSkinning(ge::Renderer& renderer, Capture& capture) {
    ge::World world;
    world.background = {0.04f, 0.06f, 0.08f, 1};
    const auto mesh = skinnedTriangle();
    ge::Entity left;
    left.mesh = "triangle.gltf";
    left.position = {6, 0, 0};
    left.color = {1, 0, 0, 1};
    left.animator = std::make_shared<ge::Animator>(mesh);
    left.animator->play({"Shift", false});
    ge::Entity right = left;
    right.color = {0, 1, 0, 1};
    right.animator = std::make_shared<ge::Animator>(mesh);
    right.animator->play({"Shift", false});
    right.animator->advance(2);
    ge::Entity box;
    box.position = {6, 0, -1.7f};
    box.color = {0, 0, 1, 1};
    world.entities = {{1, left}, {2, right}, {3, box}};

    renderer.draw(world, {});
    capture.read(renderer);
    auto sample = capture.at(32, 48);
    require(sample.r > 100 && sample.g < 5 && sample.b < 5,
            "The first vertex palette did not translate all four weighted influences", sample);
    sample = capture.at(95, 48);
    require(sample.r < 5 && sample.g > 100 && sample.b < 5,
            "The second instance reused the first instance's palette", sample);
    int firstRed = width, lastRed = 0;
    for (int x = 0; x < width; ++x) {
        const auto pixel = capture.at(x, 48);
        if (pixel.r > 100 && pixel.g < 5 && pixel.b < 5) {
            firstRed = std::min(firstRed, x);
            lastRed = std::max(lastRed, x);
        }
    }
    const auto center = (firstRed + lastRed + 1) * 0.5f;
    require(std::abs(center - 32.2f) < 1.5f,
            "The four bone weights produced the wrong projected position", sample);
    sample = capture.at(64, 48);
    require(sample.r == 10 && sample.g == 15 && sample.b == 20,
            "A skinned instance remained at its bind position", sample);
    sample = capture.at(64, 70);
    require(sample.r < 5 && sample.g < 5 && sample.b > 100,
            "Static geometry stopped rendering after skinned draws", sample);

    world.entities.erase(2);
    auto& lit = world.entities.at(1);
    lit.color = {};
    lit.animator->play({"Tilt", false});
    world.lights.push_back({{6, 0, 3}, {1, 1, 1, 1}, 10, 0.5f});
    renderer.draw(world, {});
    capture.read(renderer);
    const auto before = capture.at(64, 48);
    require(before.r > 100, "The bind-pose triangle did not render", before);
    lit.animator->advance(1);
    renderer.draw(world, {});
    capture.read(renderer);
    sample = capture.at(64, 48);
    require(sample.r > before.r + 55, "Bone rotation did not update the lit normal", sample);
}

}

int main() try {
    ge::Renderer renderer;
    const auto assets = std::filesystem::path(__FILE__).parent_path() / "assets";
    renderer.open(assets, "Render test", width, height, true);
    ge::Input input;
    input.pressed.insert("space");
    input.released.insert("mouse2");
    input.dx = 4;
    input.dy = -1;
    if (!renderer.poll(input) || input.width != width || input.height != height ||
        !input.pressed.contains("space") || !input.released.contains("mouse2") ||
        input.dx != 4 || input.dy != -1) {
        throw std::runtime_error("Renderer polling discarded pending input");
    }

    ge::World world;
    world.background = {0.04f, 0.06f, 0.08f, 1};
    ge::Entity back;
    back.position = {7, 0, 0};
    back.size = {1, 4, 4};
    back.color = {0, 0, 1, 1};
    world.entities.emplace(1, back);
    ge::Entity glass;
    glass.position = {4, 0, 0};
    glass.size = {1, 1.8f, 1.8f};
    glass.color = {0, 1, 0, 0.5f};
    world.entities.emplace(2, glass);
    ge::Entity occluded = glass;
    occluded.position = {8, 0, 0};
    occluded.color = {1, 0, 0, 1};
    world.entities.emplace(3, occluded);

    const std::vector<ge::Draw> hud{
        {ge::Draw::Rect, 4, 4, 16, 16, 1, {1, 0, 0, 1}, ""},
        {ge::Draw::Text, 4, 30, 0, 0, 2, {1, 1, 1, 1}, "F"},
        {ge::Draw::Image, 100, 4, 22, 16, 1, {1, 1, 1, 1}, "red.png"}};
    Capture capture;
    renderer.draw(world, hud);
    capture.read(renderer);
    auto sample = capture.at(120, 85);
    require(sample.r == 10 && sample.g == 15 && sample.b == 20, "Wrong clear color", sample);
    sample = capture.at(64, 48);
    require(sample.r < 5 && sample.g > 35 && sample.b > 35,
            "Expected transparent green over the nearer opaque blue box", sample);
    sample = capture.at(8, 8);
    require(sample.r == 255 && sample.g == 0 && sample.b == 0, "Canvas rectangle did not render", sample);
    sample = capture.at(8, 41);
    require(sample.r == 255 && sample.g == 255 && sample.b == 255, "Canvas glyph stem is missing", sample);
    sample = capture.at(15, 41);
    require(sample.r == 10 && sample.g == 15 && sample.b == 20, "Canvas glyph is mirrored", sample);
    sample = capture.at(112, 12);
    require(sample.r > 120 && sample.r < 150 && sample.g < 15 && sample.b < 20,
            "Canvas image did not blend over the clear color", sample);

    const auto unlit = capture.at(64, 48);
    world.lights.push_back({{2, 0, 0}, {0, 1, 0, 1}, 5, 1});
    renderer.draw(world, {});
    capture.read(renderer);
    sample = capture.at(64, 48);
    require(sample.g > unlit.g + 30 && sample.b == unlit.b, "Point light did not shade the box", sample);

    world.entities.clear();
    world.lights.clear();
    world.camera.position = {6, -1.5f, 2.5f};
    world.camera.yaw = 180;
    ge::Entity imported;
    imported.mesh = "triangle.gltf";
    world.entities.emplace(1, imported);
    renderer.draw(world, {});
    capture.read(renderer);
    sample = capture.at(64, 48);
    require(sample.r > 16 && sample.g < 15 && sample.b < 20, "Textured glTF primitive did not render", sample);

    renderer.open(assets, "GPU skinning test", width, height, true);
    checkSkinning(renderer, capture);
    return 0;
} catch (const std::exception& exception) {
    std::cerr << exception.what() << '\n';
    return 1;
}
