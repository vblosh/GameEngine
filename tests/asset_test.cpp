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
    require(mesh.nodes.empty() && mesh.skins.empty() && mesh.clips.empty(), "static glTF has no rig");
    const auto& primitive = mesh.primitives.front();
    require(primitive.skin == -1 && primitive.influences.empty(), "static glTF has no vertex influences");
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
        "scenes": [{"nodes": [0, 4]}],
        "nodes": [
            {"name": "Rig", "matrix": [1,0,0,0, 0,1,0,0, 0,0,1,0, 2,0,0,1], "children": [1]},
            {"name": "Root", "translation": [0, 1, 0], "children": [2]},
            {"name": "Tip", "translation": [0, 0, 1]},
            {"mesh": 0, "skin": 0, "translation": [100, 0, 0]},
            {"translation": [0, 100, 0], "children": [3]}
        ],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}, "indices": 8}]}],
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
        addFloats("VEC3", 4, {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1});
        document["accessors"][0]["min"] = {0, 0, 0};
        document["accessors"][0]["max"] = {1, 1, 1};
        addAccessor("VEC4", 4, 5121, false, {0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0});
        addAccessor("VEC4", 4, 5121, true, {255, 0, 0, 0, 127, 128, 0, 0, 0, 255, 0, 0, 255, 0, 0, 0});
        addFloats("MAT4", 2, {1,0,0,0, 0,1,0,0, 0,0,1,0, -2,-1,-1,1,
                              1,0,0,0, 0,1,0,0, 0,0,1,0, -2,-1,0,1});
        addFloats("SCALAR", 2, {0, 2});
        document["accessors"][4]["min"] = {0};
        document["accessors"][4]["max"] = {2};
        addFloats("VEC3", 2, {0, 1, 0, 3, 4, 5});
        addFloats("VEC4", 2, {0, 0, 0, 1, 0, 1, 0, 0});
        addFloats("VEC3", 6, {0,0,0, 1,1,1, 0,1,0, 0,1,0, 1,2,1, 0,0,0});
        addAccessor("SCALAR", 6, 5121, false, {0, 1, 2, 0, 3, 1});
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
    require(primitive.vertices.at(1).position.y == -1 && primitive.vertices.at(3).position.x == 1,
            "skinned mesh uses engine axes");
    require(primitive.skin == 0 && primitive.influences.size() == 6 && primitive.vertices.size() == 6,
            "skinned flat-normal splits have influences");
    const auto& mixed = primitive.influences.at(1);
    const auto& split = primitive.influences.at(primitive.indices.at(4));
    require(mixed.joints == std::array<uint16_t, 4>{0, 1, 0, 0} && std::abs(mixed.weights[0] - 127.0f / 255) < 0.0001f &&
            std::abs(mixed.weights[0] + mixed.weights[1] - 1) < 0.0001f && mixed.weights == split.weights,
            "glTF normalized weights and joint indices");
    require(mesh.nodes.at(2).parent == 1 && mesh.nodes.at(1).parent == 0 && mesh.nodes.at(0).parent == -1 &&
            mesh.nodes.at(0).matrix[12] == 2 && mesh.nodes.at(2).name == "Tip", "glTF rig hierarchy and ancestor matrix");
    const auto& skin = mesh.skins.at(0);
    require(skin.joints == std::vector<unsigned>{2, 1} && skin.inverseBind.at(0)[14] == -1 &&
            skin.inverseBind.at(1)[14] == 0, "glTF skin joint order and inverse bind matrices");
    const auto& clip = mesh.clips.at(0);
    require(clip.name == "Move" && clip.duration == 2 && clip.tracks.size() == 3, "glTF animation clip");
    const auto& step = clip.tracks.at(0);
    require(step.interpolation == ge::Track::Step && step.target == ge::Track::Translation && step.node == 1 &&
            step.times == std::vector<float>{0, 2} && step.values.at(1) == ge::Float4{3, 4, 5, 0}, "glTF step track");
    const auto& linear = clip.tracks.at(1);
    require(linear.interpolation == ge::Track::Linear && linear.target == ge::Track::Rotation &&
            linear.values.at(1) == ge::Float4{0, 1, 0, 0}, "glTF linear rotation track");
    const auto& cubic = clip.tracks.at(2);
    require(cubic.interpolation == ge::Track::Cubic && cubic.target == ge::Track::Scale && cubic.values.size() == 6 &&
            cubic.values.at(2) == ge::Float4{0, 1, 0, 0} && cubic.values.at(4) == ge::Float4{1, 2, 1, 0},
            "glTF cubic track values and tangents");

    auto defaults = fixture;
    defaults.document["skins"][0].erase("inverseBindMatrices");
    defaults.document["animations"][0].erase("name");
    const size_t quantized = defaults.document["accessors"].size();
    defaults.addAccessor("VEC4", 2, 5120, true, {0, 0, 0, 127, 0, 128, 0, 0});
    defaults.document["animations"][0]["samplers"][1]["output"] = quantized;
    const auto withDefaults = defaults.load(file.path);
    require(withDefaults.skins.at(0).inverseBind == std::vector<ge::Mat4>(2, ge::identity4), "default inverse bind matrices");
    require(withDefaults.clips.at(0).name == "animation_0" &&
            withDefaults.clips.at(0).tracks.at(1).values.at(1) == ge::Float4{0, -1, 0, 0},
            "unnamed clip and signed normalized rotation");

    auto mirrored = fixture;
    mirrored.document["nodes"][0]["matrix"][0] = -1;
    mirrored.document["skins"][0].erase("inverseBindMatrices");
    const auto mirroredMesh = mirrored.load(file.path);
    require(mirroredMesh.primitives.at(0).indices.at(1) == 1 &&
            mirroredMesh.primitives.at(0).vertices.at(0).normal.x == 1, "mirrored skeleton winding and bind normal");
    mirrored.document["nodes"][0]["matrix"][0] = 1;
    mirrored.document["nodes"][1]["scale"] = {-1, 1, 1};
    mirrored.document["skins"][0].erase("skeleton");
    mirrored.document.erase("scenes");
    require(mirrored.load(file.path).primitives.at(0).indices.at(1) == 1,
            "scene-less skin mirrors at its lowest common ancestor");

    auto cancelled = fixture;
    cancelled.document["nodes"][0]["matrix"][0] = -1;
    cancelled.document["skins"][0]["inverseBindMatrices"] = cancelled.document["accessors"].size();
    cancelled.addFloats("MAT4", 2, {-1,0,0,0, 0,1,0,0, 0,0,1,0, 2,-1,-1,1,
                                    -1,0,0,0, 0,1,0,0, 0,0,1,0, 2,-1,0,1});
    const auto restored = cancelled.load(file.path);
    require(restored.primitives.front().indices == primitive.indices,
            "inverse bind did not cancel reflected skeleton winding");

    // Visit the prop before the mesh that introduces the skin.
    auto equipped = fixture;
    equipped.document["nodes"][2]["children"] = {5};
    equipped.document["nodes"].push_back(Json::parse(R"({"name":"Grip","translation":[0,0,0.5],"mesh":1})"));
    equipped.document["meshes"].push_back(Json::parse(R"({"primitives":[{"attributes":{"POSITION":0},"indices":8}]})"));
    auto armed = std::make_shared<ge::Mesh>(equipped.load(file.path));
    const auto& prop = armed->primitives.front();
    require(prop.skin >= 0 && prop.influences.size() == prop.vertices.size(),
            "rigid prop baked at import instead of following animated parent");
    ge::Animator pose(armed);
    pose.play({"Move", false});
    const auto origin = [&]() {
        const auto& m = pose.palette(prop.skin).at(prop.influences.front().joints[0]);
        return ge::Vec{m[12], m[13], m[14]};
    };
    require((origin() - ge::Vec{1.5f,-2,1}).length() < 0.0001f, "prop rest offset");
    pose.advance(2);
    require((origin() - ge::Vec{5.5f,-5,4}).length() < 0.0001f, "prop follows hand rotation and translation");

    auto large = defaults;
    auto& nodes = large.document["nodes"];
    auto& joints = large.document["skins"][0]["joints"];
    const auto addJoint = [&] {
        const auto index = nodes.size();
        nodes[0]["children"].push_back(index);
        nodes.push_back(Json::object());
        joints.push_back(index);
    };
    while (joints.size() < 128) addJoint();
    require(large.load(file.path).skins.at(0).joints.size() == 128, "loads a 128-joint skin");
    addJoint();
    requireError([&] { large.load(file.path); }, "accepted a 129-joint skin");

    auto invalid = fixture;
    invalid.document["meshes"][0]["primitives"][0]["attributes"].erase("WEIGHTS_0");
    requireError([&] { invalid.load(file.path); }, "accepted skin without weights");
    invalid = fixture;
    invalid.binary.at(invalid.document["bufferViews"][1]["byteOffset"].get<size_t>()) = 2;
    requireError([&] { invalid.load(file.path); }, "accepted out-of-range vertex joint");
    invalid = fixture;
    invalid.binary.at(invalid.document["bufferViews"][2]["byteOffset"].get<size_t>()) = 0;
    requireError([&] { invalid.load(file.path); }, "accepted all-zero vertex weights");
    invalid = fixture;
    invalid.document["skins"][0]["joints"] = {1, 1};
    requireError([&] { invalid.load(file.path); }, "accepted duplicated joint nodes");
    invalid = fixture;
    invalid.document["nodes"][2]["children"] = {0};
    requireError([&] { invalid.load(file.path); }, "accepted cyclic rig hierarchy");
    invalid = fixture;
    invalid.document["scenes"][0]["nodes"] = {4};
    requireError([&] { invalid.load(file.path); }, "accepted skin with joints outside the active scene");
    invalid = fixture;
    invalid.document["animations"][0]["samplers"][0]["interpolation"] = "CUBICSPLINE";
    requireError([&] { invalid.load(file.path); }, "accepted cubic track without tangents");
    invalid = fixture;
    const auto timeOffset = invalid.document["bufferViews"][4]["byteOffset"].get<size_t>();
    invalid.binary.at(timeOffset + 7) = 0;
    requireError([&] { invalid.load(file.path); }, "accepted duplicate animation timestamps");
    invalid = fixture;
    const auto animation = invalid.document["animations"][0];
    invalid.document["animations"].push_back(animation);
    requireError([&] { invalid.load(file.path); }, "accepted ambiguous clip names");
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
