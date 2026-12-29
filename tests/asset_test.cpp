#include "Engine.hpp"

#include <nlohmann/json.hpp>

#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Function>
void requireError(Function operation, const char* message) {
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

void checkPng(const ge::Image& image) {
    require(image.width == 2 && image.height == 1, "PNG dimensions");
    require(image.rgba == std::vector<uint8_t>{255, 0, 0, 128, 255, 0, 0, 128}, "PNG RGBA");
}

void checkMesh(const ge::Mesh& mesh) {
    require(mesh.primitives.size() == 1, "active glTF scene");
    const auto& primitive = mesh.primitives.front();
    require(primitive.vertices.size() == 3, "glTF vertex count");
    require(primitive.indices == std::vector<uint32_t>{0, 2, 1}, "glTF index winding");
    const auto& a = primitive.vertices[0];
    const auto& b = primitive.vertices[1];
    const auto& c = primitive.vertices[2];
    require((a.position - ge::Vec{3, -1, 2}).length() < 0.0001f, "parent translation");
    require((b.position - ge::Vec{3, -3, 2}).length() < 0.0001f, "child scale");
    require((c.position - ge::Vec{3, -1, 4}).length() < 0.0001f, "glTF up axis");
    require((a.normal - ge::Vec{1, 0, 0}).length() < 0.0001f, "generated normal");
    require(b.u == 1 && b.v == 0 && c.u == 0 && c.v == 1, "interleaved glTF UVs");
    require(primitive.color.r == 0.25f && primitive.color.g == 0.5f &&
            primitive.color.b == 0.75f && primitive.color.a == 1, "glTF material tint");
    require(primitive.texture != nullptr, "glTF texture");
    checkPng(*primitive.texture);
}

using Json = nlohmann::json;
using Bytes = std::vector<uint8_t>;

void appendWord(Bytes& bytes, uint32_t word) {
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<uint8_t>(word >> shift));
}

struct SkinFixture {
    Json document = Json::parse(R"({
        "asset": {"version": "2.0"},
        "scenes": [{"nodes": [0, 3]}],
        "nodes": [
            {"matrix": [1,0,0,0, 0,1,0,0, 0,0,1,0, 2,0,0,1], "children": [1]},
            {"translation": [0, 1, 0], "children": [2]},
            {"translation": [0, 0, 1]},
            {"mesh": 0, "skin": 0, "translation": [100, 0, 0]}
        ],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}}]}],
        "skins": [{"joints": [2, 1], "skeleton": 0, "inverseBindMatrices": 3}],
        "animations": [{"name": "Move", "samplers": [
            {"input": 4, "output": 5, "interpolation": "STEP"},
            {"input": 4, "output": 6},
            {"input": 4, "output": 7, "interpolation": "CUBICSPLINE"}
        ], "channels": [
            {"sampler": 0, "target": {"node": 1, "path": "translation"}},
            {"sampler": 1, "target": {"node": 2, "path": "rotation"}},
            {"sampler": 2, "target": {"node": 2, "path": "scale"}}
        ]}],
        "bufferViews": [], "accessors": []
    })");
    Bytes binary;

    void addAccessor(const char* type, size_t count, unsigned component, bool normalized, const Bytes& values) {
        while (binary.size() % 4) binary.push_back(0);
        const auto view = document["bufferViews"].size();
        document["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", binary.size()}, {"byteLength", values.size()}});
        document["accessors"].push_back({{"bufferView", view}, {"componentType", component}, {"count", count}, {"type", type}});
        if (normalized) document["accessors"].back()["normalized"] = true;
        binary.insert(binary.end(), values.begin(), values.end());
    }

    void addFloats(const char* type, size_t count, std::initializer_list<float> values) {
        Bytes bytes;
        for (auto value : values) appendWord(bytes, std::bit_cast<uint32_t>(value));
        addAccessor(type, count, 5126, false, bytes);
    }

    SkinFixture() {
        addFloats("VEC3", 3, {0, 0, 0, 1, 0, 0, 0, 1, 0});
        addAccessor("VEC4", 3, 5121, false, {0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0});
        addAccessor("VEC4", 3, 5121, true, {255, 0, 0, 0, 127, 128, 0, 0, 0, 255, 0, 0});
        addFloats("MAT4", 2, {1,0,0,0, 0,1,0,0, 0,0,1,0, -2,-1,-1,1,
                              1,0,0,0, 0,1,0,0, 0,0,1,0, -2,-1,0,1});
        addFloats("SCALAR", 2, {0, 2});
        addFloats("VEC3", 2, {0, 1, 0, 3, 4, 5});
        addFloats("VEC4", 2, {0, 0, 0, 1, 0, 1, 0, 0});
        addFloats("VEC3", 6, {0,0,0, 1,1,1, 0,1,0, 0,1,0, 1,2,1, 0,0,0});
    }

    ge::Mesh load(const ge::Path& path) const {
        auto manifest = document;
        manifest["buffers"] = Json::array({{{"byteLength", binary.size()}}});
        auto json = manifest.dump();
        while (json.size() % 4) json.push_back(' ');
        auto bytes = binary;
        while (bytes.size() % 4) bytes.push_back(0);
        Bytes headers;
        appendWord(headers, 0x46546c67);
        appendWord(headers, 2);
        appendWord(headers, static_cast<uint32_t>(28 + json.size() + bytes.size()));
        appendWord(headers, static_cast<uint32_t>(json.size()));
        appendWord(headers, 0x4e4f534a);
        headers.insert(headers.end(), json.begin(), json.end());
        appendWord(headers, static_cast<uint32_t>(bytes.size()));
        appendWord(headers, 0x004e4942);
        headers.insert(headers.end(), bytes.begin(), bytes.end());
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(headers.data()), headers.size());
        out.close();
        require(static_cast<bool>(out), "write skeletal GLB fixture");
        return ge::loadMesh(path);
    }
};

void checkSkin() {
    struct FixtureFile {
        ge::Path path = std::filesystem::current_path() / "asset_test_skin.glb";
        ~FixtureFile() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } file;
    const SkinFixture fixture;
    const auto mesh = fixture.load(file.path);
    const auto& primitive = mesh.primitives.at(0);
    require(primitive.vertices.at(0).position.length() < 0.0001f, "skinned mesh uses bind-local vertices");
}
}

int main(int argc, char** argv) {
    try {
        require(argc == 2, "asset directory argument");
        const ge::Path assets = argv[1];
        checkPng(ge::loadImage(assets / "red.png"));
        const auto jpeg = ge::loadImage(assets / "blue.jpg");
        require(jpeg.width == 2 && jpeg.height == 1 && jpeg.rgba.size() == 8, "JPEG dimensions");
        require(jpeg.rgba[0] < jpeg.rgba[1] && jpeg.rgba[1] < jpeg.rgba[2] && jpeg.rgba[3] == 255, "JPEG RGBA");
        checkMesh(ge::loadMesh(assets / "triangle.gltf"));
        checkMesh(ge::loadMesh(assets / "triangle.glb"));
        const auto corner = ge::loadMesh(assets / "corner.gltf");
        const auto& faces = corner.primitives.at(0);
        const auto firstNormal = faces.vertices.at(faces.indices.at(0)).normal;
        const auto secondNormal = faces.vertices.at(faces.indices.at(3)).normal;
        require((firstNormal - ge::Vec{1, 0, 0}).length() < 0.0001f &&
                (secondNormal - ge::Vec{0, 0, 1}).length() < 0.0001f, "flat normals at shared vertices");
        requireError([&] { ge::loadMesh(assets / "truncated.gltf"); }, "accepted truncated buffer");
        requireError([&] { ge::loadImage(assets / "triangle.glb"); }, "accepted invalid image");
        requireError([&] { ge::loadMesh(assets / "missing.gltf"); }, "accepted missing file");
        checkSkin();
        std::cout << "Asset tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
