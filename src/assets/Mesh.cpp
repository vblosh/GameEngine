#include "AssetsInternal.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace ge {
namespace {
using Json = nlohmann::json;
using Bytes = std::vector<uint8_t>;
using ByteView = std::span<const uint8_t>;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

size_t number(const Json& value) {
    require(value.is_number_integer() && (value.is_number_unsigned() || value.get<int64_t>() >= 0),
            "Expected a nonnegative glTF integer");
    const auto index = value.get<uint64_t>();
    require(index <= std::numeric_limits<size_t>::max(), "glTF integer exceeds supported range");
    return static_cast<size_t>(index);
}

size_t number(const Json& object, const char* key, size_t fallback) {
    const auto value = object.find(key);
    return value == object.end() ? fallback : number(*value);
}

const Json& arrayAt(const Json& array, size_t index) {
    require(array.is_array(), "Expected an array in glTF");
    return array.at(index);
}

Bytes readFile(const Path& file) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Cannot open " + file.string());
    const auto length = input.tellg();
    require(length >= 0 && static_cast<uintmax_t>(length) <= std::numeric_limits<size_t>::max(),
            "Invalid glTF file length");
    Bytes bytes(static_cast<size_t>(length));
    input.seekg(0);
    require(static_cast<bool>(input.read(reinterpret_cast<char*>(bytes.data()), length)), "Cannot read glTF file");
    return bytes;
}

uint32_t littleEndian(const uint8_t* bytes, size_t width) {
    uint32_t value = 0;
    for (size_t i = 0; i < width; ++i) value |= uint32_t{bytes[i]} << (i * 8);
    return value;
}

ByteView slice(ByteView data, size_t offset, size_t length) {
    require(offset <= data.size() && length <= data.size() - offset, "glTF buffer range exceeds data");
    return data.subspan(offset, length);
}

int digit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    throw std::runtime_error("Invalid percent escape in glTF URI");
}

std::string percentDecode(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            result.push_back(text[i]);
            continue;
        }
        require(text.size() - i >= 3, "Incomplete percent escape in glTF URI");
        result.push_back(static_cast<char>(digit(text[i + 1]) * 16 + digit(text[i + 2])));
        i += 2;
    }
    return result;
}

Bytes base64Decode(std::string_view text) {
    constexpr std::string_view symbols = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    require(text.size() % 4 == 0, "Invalid base64 length in glTF URI");
    Bytes result;
    result.reserve(text.size() / 4 * 3);
    for (size_t i = 0; i < text.size(); i += 4) {
        uint32_t bits = 0;
        size_t padding = 0;
        for (size_t digit = 0; digit < 4; ++digit) {
            bits <<= 6;
            if (text[i + digit] == '=') {
                require(digit >= 2 && i + 4 == text.size(), "Invalid base64 padding in glTF URI");
                ++padding;
                continue;
            }
            const auto code = symbols.find(text[i + digit]);
            require(code != std::string_view::npos && padding == 0, "Invalid base64 data in glTF URI");
            bits |= static_cast<uint32_t>(code);
        }
        result.push_back(static_cast<uint8_t>(bits >> 16));
        if (padding < 2) result.push_back(static_cast<uint8_t>(bits >> 8));
        if (padding == 0) result.push_back(static_cast<uint8_t>(bits));
    }
    return result;
}

Bytes readUri(const Path& folder, const Path& root, std::string_view uri) {
    if (uri.starts_with("data:")) {
        const auto separator = uri.find(',');
        require(separator != std::string_view::npos, "Malformed glTF data URI");
        const auto data = percentDecode(uri.substr(separator + 1));
        if (uri.substr(0, separator).ends_with(";base64")) return base64Decode(data);
        return Bytes(data.begin(), data.end());
    }
    require(uri.find_first_of("?#") == std::string_view::npos, "Expected a local glTF file URI");
    const auto name = percentDecode(uri);
    require(!name.empty() && name.find_first_of(std::string_view(":\0", 2)) == std::string::npos,
            "Expected a local glTF file URI");
    const Path path(std::u8string(name.begin(), name.end()));
    require(!path.has_root_path(), "Expected a relative glTF file URI");
    const auto file = std::filesystem::weakly_canonical(folder / path);
    const auto relative = file.lexically_relative(root);
    require(!relative.empty() && *relative.begin() != "..", "glTF URI is outside the game directory");
    return readFile(file);
}

struct Document {
    Json json;
    ByteView binary;
};

Document readDocument(ByteView data) {
    if (data.size() < 4 || littleEndian(data.data(), 4) != 0x46546c67) {
        return {Json::parse(data.begin(), data.end()), {}};
    }
    const auto header = slice(data, 0, 12);
    require(littleEndian(header.data() + 4, 4) == 2, "Unsupported GLB version");
    require(littleEndian(header.data() + 8, 4) == data.size(), "Invalid GLB length");
    Document document;
    size_t i = 12;
    bool foundBinary = false;
    while (i < data.size()) {
        const auto chunkHeader = slice(data, i, 8);
        const auto length = littleEndian(chunkHeader.data(), 4);
        const auto type = littleEndian(chunkHeader.data() + 4, 4);
        require(length % 4 == 0, "Unaligned GLB chunk");
        const auto chunk = slice(data, i + 8, length);
        if (i == 12) {
            require(type == 0x4e4f534a, "GLB must start with a JSON chunk");
            document.json = Json::parse(chunk.begin(), chunk.end());
        } else if (type == 0x004e4942) {
            require(!foundBinary, "Duplicate GLB binary chunk");
            document.binary = chunk;
            foundBinary = true;
        } else {
            require(type != 0x4e4f534a, "Duplicate GLB JSON chunk");
        }
        i += 8 + static_cast<size_t>(length);
    }
    require(document.json.is_object(), "Missing GLB manifest");
    return document;
}

struct Transform {
    Vec x{1, 0, 0};
    Vec y{0, 1, 0};
    Vec z{0, 0, 1};
    Vec translation;

    Vec vector(Vec value) const { return x * value.x + y * value.y + z * value.z; }
    Vec point(Vec value) const { return vector(value) + translation; }

    Transform operator*(const Transform& b) const {
        return {vector(b.x), vector(b.y), vector(b.z), point(b.translation)};
    }

    float determinant() const { return x.dot(y.cross(z)); }

    Vec normal(Vec value) const {
        const auto cofactors = y.cross(z) * value.x + z.cross(x) * value.y + x.cross(y) * value.z;
        return determinant() < 0 ? cofactors * -1 : cofactors;
    }
};

float finiteFloat(const Json& value) {
    require(value.is_number(), "Expected a numeric glTF value");
    const auto result = value.get<float>();
    require(std::isfinite(result), "Invalid floating-point value in glTF");
    return result;
}

template<size_t N>
std::array<float, N> floats(const Json& value) {
    require(value.is_array() && value.size() == N, "Invalid glTF vector size");
    std::array<float, N> result{};
    for (size_t i = 0; i < N; ++i) result[i] = finiteFloat(value[i]);
    return result;
}

Vec vec3(const Json& value) {
    const auto [x, y, z] = floats<3>(value);
    return {x, y, z};
}

void requireAffine(const Mat4& m) {
    require(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1, "Non-affine glTF matrix");
}

void normalizeRotation(Float4& rotation, float tolerance = 0.001f) {
    float squaredLength = 0;
    for (auto component : rotation) squaredLength += component * component;
    const auto length = std::sqrt(squaredLength);
    require(std::abs(length - 1) <= tolerance, "Invalid glTF rotation quaternion");
    for (auto& component : rotation) component /= length;
}

Transform affineTransform(const Mat4& m) {
    return {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}, {m[12], m[13], m[14]}};
}

Transform getTransform(const Json& node) {
    if (node.contains("matrix")) {
        const auto m = floats<16>(node.at("matrix"));
        requireAffine(m);
        return affineTransform(m);
    }

    Transform transform;
    if (node.contains("translation")) transform.translation = vec3(node.at("translation"));
    if (node.contains("rotation")) {
        const auto [x, y, z, w] = floats<4>(node.at("rotation"));
        const Vec axis{x, y, z};
        const auto rotate = [&](Vec v) {
            const Vec doubledCross = axis.cross(v) * 2;
            return v + doubledCross * w + axis.cross(doubledCross);
        };
        transform.x = rotate(transform.x);
        transform.y = rotate(transform.y);
        transform.z = rotate(transform.z);
    }
    if (node.contains("scale")) {
        const auto [x, y, z] = vec3(node.at("scale"));
        transform.x = transform.x * x;
        transform.y = transform.y * y;
        transform.z = transform.z * z;
    }
    return transform;
}

Vec toEngine(Vec vector) {
    // glTF has +Z forward, -X right and +Y up.
    return {vector.z, -vector.x, vector.y};
}

Vec unitNormal(Vec vector) {
    const auto scale = std::max({std::abs(vector.x), std::abs(vector.y), std::abs(vector.z)});
    if (scale == 0) return {};
    return Vec{vector.x / scale, vector.y / scale, vector.z / scale}.normalized();
}

size_t componentBytes(size_t type) {
    switch (type) {
    case 5120:
    case 5121: return 1;
    case 5122:
    case 5123: return 2;
    case 5125:
    case 5126: return 4;
    default: throw std::runtime_error("Unsupported glTF accessor component type");
    }
}

struct Accessor {
    ByteView dense;
    std::vector<std::pair<size_t, ByteView>> sparse;
    size_t count = 0, componentType = 0, stride = 0, width = 0;
    bool normalized = false;

    bool floating() const { return componentType == 5126 && !normalized; }
    bool unsignedSmall() const { return componentType == 5121 || componentType == 5123; }

    const uint8_t* element(size_t index) const {
        const auto override = std::lower_bound(sparse.begin(), sparse.end(), index,
                                               [](const auto& pair, size_t value) { return pair.first < value; });
        if (override != sparse.end() && override->first == index) return override->second.data();
        if (dense.empty()) return nullptr;
        return dense.data() + index * stride;
    }

    uint32_t bits(size_t index, size_t component = 0) const {
        const auto bytes = element(index);
        return bytes ? littleEndian(bytes + component * width, width) : 0;
    }

    float scalar(size_t index, size_t component) const {
        const auto value = bits(index, component);
        if (componentType == 5126) {
            const auto result = std::bit_cast<float>(value);
            require(std::isfinite(result), "Invalid floating-point value in glTF accessor");
            return result;
        }
        if (componentType == 5120) {
            return std::max(-1.0f, std::bit_cast<int8_t>(static_cast<uint8_t>(value)) / 127.0f);
        }
        if (componentType == 5122) {
            return std::max(-1.0f, std::bit_cast<int16_t>(static_cast<uint16_t>(value)) / 32767.0f);
        }
        return static_cast<float>(value) / (componentType == 5121 ? 255.0f : 65535.0f);
    }

    Vec vector(size_t index) const {
        return {scalar(index, 0), scalar(index, 1), scalar(index, 2)};
    }
};

class Importer {
    const Json& json;
    Path folder;
    Path gameRoot;
    std::vector<Bytes> buffers;
    std::map<size_t, std::shared_ptr<Image>> images;
    std::map<size_t, int> skinIndices;
    std::vector<std::vector<Transform>> bindPalettes;
    Mesh mesh;

    const Json& get(const char* table, size_t index) const {
        return arrayAt(json.at(table), index);
    }

    const Json& view(size_t index) const { return get("bufferViews", index); }

    ByteView data(const Json& view) const {
        return slice(buffers.at(number(view.at("buffer"))), number(view, "byteOffset", 0), number(view.at("byteLength")));
    }

    Accessor accessor(size_t index, const char* type, size_t components) const {
        const auto& item = get("accessors", index);
        require(item.at("type") == type, "Unexpected glTF accessor type");
        Accessor result;
        result.count = number(item.at("count"));
        require(result.count > 0 && result.count <= std::numeric_limits<uint32_t>::max(), "Invalid glTF accessor count");
        result.componentType = number(item.at("componentType"));
        result.width = componentBytes(result.componentType);
        result.normalized = item.value("normalized", false);
        const auto elementSize = components * result.width;
        if (item.contains("bufferView")) {
            const auto& storage = view(number(item.at("bufferView")));
            result.stride = number(storage, "byteStride", elementSize);
            require(result.stride >= elementSize, "Invalid glTF buffer stride");
            const auto bytes = data(storage);
            const auto offset = number(item, "byteOffset", 0);
            require(offset <= bytes.size() && elementSize <= bytes.size() - offset &&
                    result.count - 1 <= (bytes.size() - offset - elementSize) / result.stride,
                    "glTF accessor extends past its buffer view");
            result.dense = bytes.subspan(offset);
        }
        if (item.contains("sparse")) {
            const auto& sparse = item.at("sparse");
            const auto count = number(sparse.at("count"));
            const auto& indices = sparse.at("indices");
            const auto& values = sparse.at("values");
            const auto indexType = number(indices.at("componentType"));
            require(count <= result.count && (indexType == 5121 || indexType == 5123 || indexType == 5125),
                    "Invalid sparse glTF accessor");
            const auto indexBytes = componentBytes(indexType);
            const auto indexData = data(view(number(indices.at("bufferView"))));
            const auto valueData = data(view(number(values.at("bufferView"))));
            const auto indexOffset = number(indices, "byteOffset", 0);
            const auto valueOffset = number(values, "byteOffset", 0);
            require(indexOffset <= indexData.size() && count <= (indexData.size() - indexOffset) / indexBytes &&
                    valueOffset <= valueData.size() && count <= (valueData.size() - valueOffset) / elementSize,
                    "Sparse glTF accessor extends past its buffer views");
            result.sparse.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                const auto key = littleEndian(indexData.data() + indexOffset + i * indexBytes, indexBytes);
                require(key < result.count && (result.sparse.empty() || key > result.sparse.back().first),
                        "Invalid sparse glTF index");
                result.sparse.emplace_back(key, valueData.subspan(valueOffset + i * elementSize, elementSize));
            }
        }
        return result;
    }

    void loadNodes() {
        const auto& nodes = json.at("nodes");
        require(nodes.is_array() && nodes.size() <= std::numeric_limits<int>::max(), "Invalid glTF node array");
        mesh.nodes.resize(nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto& item = nodes[i];
            auto& node = mesh.nodes[i];
            node.name = item.value("name", std::string{});
            if (item.contains("matrix")) {
                require(!item.contains("translation") && !item.contains("rotation") && !item.contains("scale"),
                        "glTF node mixes matrix and TRS transforms");
                node.matrix = floats<16>(item.at("matrix"));
                requireAffine(node.matrix);
            } else {
                if (item.contains("translation")) node.translation = vec3(item.at("translation"));
                if (item.contains("scale")) node.scale = vec3(item.at("scale"));
                if (item.contains("rotation")) {
                    node.rotation = floats<4>(item.at("rotation"));
                    normalizeRotation(node.rotation);
                }
            }
            if (!item.contains("children")) continue;
            const auto& children = item.at("children");
            require(children.is_array(), "Expected an array of glTF child nodes");
            for (const auto& child : children) {
                auto& parent = mesh.nodes.at(number(child)).parent;
                require(parent == -1, "glTF node has more than one parent");
                parent = static_cast<int>(i);
            }
        }

        enum Visit : uint8_t { Unvisited, Visiting, Done };
        std::vector<Visit> visited(nodes.size(), Unvisited);
        for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
            auto node = i;
            while (node >= 0 && visited[node] != Done) {
                require(visited[node] == Unvisited, "Cyclic glTF node hierarchy");
                visited[node] = Visiting;
                node = mesh.nodes[node].parent;
            }
            for (node = i; node >= 0 && visited[node] == Visiting; node = mesh.nodes[node].parent) {
                visited[node] = Done;
            }
        }
    }

    std::vector<int> ancestry(int node) const {
        std::vector<int> ancestors;
        for (; node >= 0; node = mesh.nodes[node].parent) ancestors.push_back(node);
        std::reverse(ancestors.begin(), ancestors.end());
        return ancestors;
    }

    int loadSkin(size_t index) {
        const auto existing = skinIndices.find(index);
        if (existing != skinIndices.end()) return existing->second;

        const auto& definition = get("skins", index);
        const auto& joints = definition.at("joints");
        require(joints.is_array() && !joints.empty() && joints.size() <= 128,
                "A glTF skin must contain between 1 and 128 joints");
        if (mesh.nodes.empty()) loadNodes();
        Skin skin;
        std::set<unsigned> unique;
        for (const auto& joint : joints) {
            const auto node = number(joint);
            require(node < mesh.nodes.size(), "glTF skin references an invalid joint node");
            require(unique.insert(static_cast<unsigned>(node)).second, "Duplicate glTF joint in skin");
            skin.joints.push_back(static_cast<unsigned>(node));
        }

        auto common = ancestry(static_cast<int>(skin.joints.front()));
        for (auto joint : skin.joints) {
            const auto ancestors = ancestry(static_cast<int>(joint));
            const auto firstDifference = std::mismatch(common.begin(), common.end(), ancestors.begin(), ancestors.end());
            common.erase(firstDifference.first, common.end());
        }
        require(!common.empty(), "glTF skin joints do not share a skeleton root");
        if (definition.contains("skeleton")) {
            const auto skeleton = number(definition.at("skeleton"));
            require(skeleton < mesh.nodes.size(), "glTF skin references an invalid skeleton node");
            const auto root = std::find(common.begin(), common.end(), static_cast<int>(skeleton));
            require(root != common.end(), "glTF skeleton node is not an ancestor of all joints");
        }

        skin.inverseBind.resize(skin.joints.size(), identity4);
        if (definition.contains("inverseBindMatrices")) {
            const auto matrices = accessor(number(definition.at("inverseBindMatrices")), "MAT4", 16);
            require(matrices.floating() && matrices.count >= skin.joints.size(), "Invalid glTF inverse bind accessor");
            for (size_t i = 0; i < skin.joints.size(); ++i) {
                auto& matrix = skin.inverseBind[i];
                for (size_t j = 0; j < matrix.size(); ++j) matrix[j] = matrices.scalar(i, j);
                requireAffine(matrix);
            }
        }

        require(mesh.skins.size() < std::numeric_limits<int>::max(), "Too many glTF skins");
        const auto skinIndex = static_cast<int>(mesh.skins.size());
        skinIndices.emplace(index, skinIndex);
        mesh.skins.push_back(std::move(skin));
        return skinIndex;
    }

    Track loadTrack(const Json& sampler, unsigned node, Track::Target target) const {
        Track track;
        track.node = node;
        track.target = target;
        const auto mode = sampler.value("interpolation", std::string("LINEAR"));
        if (mode == "STEP") track.interpolation = Track::Step;
        else if (mode == "CUBICSPLINE") track.interpolation = Track::Cubic;
        else require(mode == "LINEAR", "Unknown glTF animation interpolation");

        const auto times = accessor(number(sampler.at("input")), "SCALAR", 1);
        require(times.floating(), "Invalid glTF animation time accessor");
        const bool cubic = track.interpolation == Track::Cubic;
        require(!cubic || times.count >= 2, "Cubic glTF animation requires at least two keys");
        const bool rotation = target == Track::Rotation;
        const size_t components = rotation ? 4 : 3;
        const auto values = accessor(number(sampler.at("output")), rotation ? "VEC4" : "VEC3", components);
        const bool quantizedRotation = rotation && values.normalized && values.componentType >= 5120 &&
                                       values.componentType <= 5123;
        require((values.floating() || quantizedRotation) && values.count == times.count * (cubic ? 3 : 1),
                "Invalid glTF animation output accessor");

        track.times.reserve(times.count);
        for (size_t i = 0; i < times.count; ++i) {
            const auto time = times.scalar(i, 0);
            require(time >= 0 && (track.times.empty() || time > track.times.back()), "Invalid glTF animation timestamp");
            track.times.push_back(time);
        }
        track.values.reserve(values.count);
        for (size_t i = 0; i < values.count; ++i) {
            Float4 value{};
            for (size_t j = 0; j < components; ++j) value[j] = values.scalar(i, j);
            if (rotation && (!cubic || i % 3 == 1)) {
                normalizeRotation(value, quantizedRotation && values.width == 1 ? 0.02f : 0.001f);
            }
            track.values.push_back(value);
        }
        return track;
    }

    void loadClips() {
        if (!json.contains("animations")) return;
        const auto& animations = json.at("animations");
        require(animations.is_array(), "Expected an array of glTF animations");
        std::set<std::string> names;
        for (const auto& animation : animations) {
            const auto name = animation.value("name", std::string{});
            require(name.empty() || names.insert(name).second, "Duplicate glTF animation name");
        }

        for (size_t i = 0; i < animations.size(); ++i) {
            const auto& animation = animations[i];
            Clip clip;
            clip.name = animation.value("name", std::string{});
            if (clip.name.empty()) {
                clip.name = "animation_" + std::to_string(i);
                while (!names.insert(clip.name).second) clip.name += '_';
            }
            const auto& channels = animation.at("channels");
            const auto& samplers = animation.at("samplers");
            require(channels.is_array() && !channels.empty() && samplers.is_array() && !samplers.empty(),
                    "Invalid glTF animation channels or samplers");
            std::set<std::pair<unsigned, Track::Target>> targets;
            for (const auto& channel : channels) {
                const auto& destination = channel.at("target");
                const auto& sampler = arrayAt(samplers, number(channel.at("sampler")));
                if (!destination.contains("node")) continue;
                const auto index = number(destination.at("node"));
                const auto& node = get("nodes", index);
                const auto path = destination.at("path").get<std::string>();
                if (path == "weights") continue;
                require(!node.contains("matrix"), "glTF animation targets a matrix node");
                Track::Target target;
                if (path == "translation") target = Track::Translation;
                else if (path == "rotation") target = Track::Rotation;
                else if (path == "scale") target = Track::Scale;
                else throw std::runtime_error("Unsupported glTF animation target");

                const auto nodeIndex = static_cast<unsigned>(index);
                require(targets.emplace(nodeIndex, target).second, "Duplicate glTF animation target");
                auto track = loadTrack(sampler, nodeIndex, target);
                clip.duration = std::max(clip.duration, track.times.back());
                clip.tracks.push_back(std::move(track));
            }
            if (!clip.tracks.empty()) mesh.clips.push_back(std::move(clip));
        }
    }

    std::shared_ptr<Image> texture(size_t index) {
        const auto& texture = get("textures", index);
        const auto source = number(texture.at("source"));
        const auto existing = images.find(source);
        if (existing != images.end()) return existing->second;

        const auto& image = get("images", source);
        auto decoded = image.contains("uri")
            ? assets::decodeImage(readUri(folder, gameRoot, image.at("uri").get<std::string>()))
            : assets::decodeImage(data(view(number(image.at("bufferView")))));
        return images.emplace(source, std::make_shared<Image>(std::move(decoded))).first->second;
    }

    std::vector<Influence> loadInfluences(const Json& attributes, size_t count, size_t jointCount) const {
        for (auto attr = attributes.begin(); attr != attributes.end(); ++attr) {
            const auto& name = attr.key();
            require(!(name.starts_with("JOINTS_") || name.starts_with("WEIGHTS_")) ||
                    name == "JOINTS_0" || name == "WEIGHTS_0", "glTF skin exceeds four influences per vertex");
        }
        require(attributes.contains("JOINTS_0") && attributes.contains("WEIGHTS_0"),
                "Skinned glTF primitive requires JOINTS_0 and WEIGHTS_0");
        const auto joints = accessor(number(attributes.at("JOINTS_0")), "VEC4", 4);
        const auto weights = accessor(number(attributes.at("WEIGHTS_0")), "VEC4", 4);
        require(joints.count == count && joints.unsignedSmall() && !joints.normalized, "Invalid glTF joint accessor");
        require(weights.count == count && (weights.floating() || (weights.unsignedSmall() && weights.normalized)),
                "Invalid glTF weight accessor");

        std::vector<Influence> influences(count);
        for (size_t i = 0; i < count; ++i) {
            auto& influence = influences[i];
            double sum = 0;
            for (size_t k = 0; k < influence.joints.size(); ++k) {
                const auto joint = joints.bits(i, k);
                const auto weight = weights.scalar(i, k);
                require(joint < jointCount, "glTF vertex joint exceeds skin joint count");
                require(weight >= 0, "Negative glTF joint weight");
                if (weight > 0) {
                    for (size_t prior = 0; prior < k; ++prior) {
                        require(influence.weights[prior] == 0 || influence.joints[prior] != joint,
                                "Duplicate weighted glTF joint on vertex");
                    }
                }
                influence.joints[k] = static_cast<uint16_t>(joint);
                influence.weights[k] = weight;
                sum += weight;
            }
            require(sum > 0, "glTF skin vertex has no positive joint weights");
            for (auto& weight : influence.weights) weight = static_cast<float>(weight / sum);
        }
        return influences;
    }

    // Compare the actual bind-pose face with its skinned normal. A reflected
    // joint can be cancelled by its inverse bind, even within a mixed skin.
    bool reflectedFace(const Primitive& primitive, const Accessor& positions,
                       unsigned a, unsigned b, unsigned c) const {
        const auto& palette = bindPalettes[primitive.skin];
        const auto p = positions.vector(a), q = positions.vector(b), r = positions.vector(c);
        const auto normal = (q - p).cross(r - p);
        Vec facing{};
        const auto deform = [&](unsigned index, Vec point) {
            const auto& influence = primitive.influences[index];
            Vec result{};
            for (size_t i = 0; i < 4; ++i) {
                const float weight = influence.weights[i];
                if (!weight) continue;
                const auto& joint = palette[influence.joints[i]];
                result += joint.point(point) * weight;
                const float det = std::abs(joint.determinant());
                facing += det ? joint.normal(normal) * (weight / det) : joint.vector(normal) * weight;
            }
            return result;
        };
        const Vec u = deform(a, p), v = deform(b, q), w = deform(c, r);
        return (v - u).cross(w - u).dot(facing) < 0;
    }

    void addPrimitive(const Json& item, const Transform& world, int skin, bool rigid) {
        require(number(item, "mode", 4) == 4, "Expected glTF triangle-list primitive");
        const auto& attributes = item.at("attributes");
        const auto positions = accessor(number(attributes.at("POSITION")), "VEC3", 3);
        require(positions.floating(), "Expected floating-point glTF positions");
        std::optional<Accessor> normals;
        if (attributes.contains("NORMAL")) {
            normals = accessor(number(attributes.at("NORMAL")), "VEC3", 3);
            require(normals->count == positions.count && normals->floating(), "Invalid glTF normal accessor");
        }

        Primitive primitive;
        primitive.skin = skin;
        if (rigid) primitive.influences.assign(positions.count, Influence{{}, {1, 0, 0, 0}});
        else if (skin >= 0) primitive.influences = loadInfluences(attributes, positions.count, mesh.skins[skin].joints.size());
        size_t uvChannel = 0;
        if (item.contains("material")) {
            const auto& material = get("materials", number(item.at("material")));
            if (material.contains("pbrMetallicRoughness")) {
                const auto& pbr = material.at("pbrMetallicRoughness");
                if (pbr.contains("baseColorFactor")) {
                    const auto [r, g, b, a] = floats<4>(pbr.at("baseColorFactor"));
                    primitive.color = {r, g, b, a};
                }
                if (pbr.contains("baseColorTexture")) {
                    const auto& baseColor = pbr.at("baseColorTexture");
                    uvChannel = number(baseColor, "texCoord", 0);
                    primitive.texture = texture(number(baseColor.at("index")));
                }
            }
        }
        const auto uvAttribute = "TEXCOORD_" + std::to_string(uvChannel);
        std::optional<Accessor> uv;
        if (attributes.contains(uvAttribute)) {
            uv = accessor(number(attributes.at(uvAttribute)), "VEC2", 2);
            const bool validUv = uv->floating() || (uv->unsignedSmall() && uv->normalized);
            require(uv->count == positions.count && validUv, "Invalid glTF texture coordinate accessor");
        }
        require(!primitive.texture || uv.has_value(), "Textured glTF primitive has no matching texture coordinates");

        primitive.vertices.reserve(positions.count);
        for (size_t i = 0; i < positions.count; ++i) {
            Vertex vertex;
            vertex.position = toEngine(world.point(positions.vector(i)));
            if (normals) vertex.normal = unitNormal(toEngine(world.normal(normals->vector(i))));
            if (uv) {
                vertex.u = uv->scalar(i, 0);
                vertex.v = uv->scalar(i, 1);
            }
            primitive.vertices.push_back(vertex);
        }
        std::optional<Accessor> indices;
        if (item.contains("indices")) {
            indices = accessor(number(item.at("indices")), "SCALAR", 1);
            require((indices->unsignedSmall() || indices->componentType == 5125) && !indices->normalized,
                    "Invalid glTF index accessor");
        }
        const size_t count = indices ? indices->count : positions.count;
        require(count % 3 == 0, "glTF triangle index count is not a multiple of three");
        primitive.indices.reserve(count);
        // The glTF-to-engine axis mapping reflects, unless the node already does.
        const bool reverse = world.determinant() >= 0;
        std::vector<bool> normalAssigned(normals ? 0 : positions.count);
        const auto withFlatNormal = [&](uint32_t index, Vec normal) {
            auto vertex = primitive.vertices[index];
            if (!normalAssigned[index]) {
                normalAssigned[index] = true;
                primitive.vertices[index].normal = normal;
                return index;
            }
            if ((vertex.normal - normal).length() < 0.00001f) return index;
            require(primitive.vertices.size() < std::numeric_limits<uint32_t>::max(), "Too many flat glTF vertices");
            const auto splitIndex = static_cast<uint32_t>(primitive.vertices.size());
            vertex.normal = normal;
            primitive.vertices.push_back(vertex);
            if (skin >= 0) primitive.influences.push_back(primitive.influences[index]);
            return splitIndex;
        };
        for (size_t i = 0; i < count; i += 3) {
            auto a = static_cast<uint32_t>(i), b = a + 1, c = a + 2;
            if (indices) {
                a = indices->bits(i);
                b = indices->bits(i + 1);
                c = indices->bits(i + 2);
            }
            require(a < positions.count && b < positions.count && c < positions.count, "glTF index exceeds vertex count");
            const bool mirroredSkin = skin >= 0 && reflectedFace(primitive, positions, a, b, c);
            if (reverse) std::swap(b, c);
            if (!normals) {
                const auto origin = primitive.vertices[a].position;
                const auto normal = unitNormal((primitive.vertices[b].position - origin).cross(
                                               primitive.vertices[c].position - origin));
                a = withFlatNormal(a, normal);
                b = withFlatNormal(b, normal);
                c = withFlatNormal(c, normal);
            }
            // Correct culling for a reflected skeleton after generating bind-space normals.
            if (mirroredSkin) std::swap(b, c);
            primitive.indices.insert(primitive.indices.end(), {a, b, c});
        }
        mesh.primitives.push_back(std::move(primitive));
    }

    void addMesh(const Json& item, const Transform& world, int skin = -1, bool rigid = false) {
        const auto& primitives = item.at("primitives");
        require(primitives.is_array(), "Expected an array of glTF primitives");
        for (const auto& primitive : primitives) addPrimitive(primitive, world, skin, rigid);
    }

    void addScene(const Json& nodes) {
        struct PendingNode {
            size_t index;
            Transform parent;
        };
        require(nodes.is_array(), "Expected an array of glTF scene roots");
        std::vector<PendingNode> pending;
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) pending.push_back({number(*it), {}});
        std::map<size_t, Transform> globals;
        std::vector<size_t> instances;
        while (!pending.empty()) {
            const auto [index, parent] = pending.back();
            pending.pop_back();
            const auto& node = get("nodes", index);
            const Transform world = parent * getTransform(node);
            require(globals.emplace(index, world).second, "Repeated or cyclic glTF scene node");
            if (node.contains("skin")) {
                require(node.contains("mesh"), "glTF node references a skin without a mesh");
                loadSkin(number(node.at("skin")));
            }
            if (node.contains("mesh")) instances.push_back(index);
            if (node.contains("children")) {
                const auto& children = node.at("children");
                require(children.is_array(), "Expected an array of glTF child nodes");
                for (auto it = children.rbegin(); it != children.rend(); ++it) pending.push_back({number(*it), world});
            }
        }
        std::set<unsigned> animated;
        if (!mesh.skins.empty()) {
            for (const auto& root : nodes) {
                require(mesh.nodes[number(root)].parent == -1, "glTF scene root is also a child node");
            }
            for (const auto& skin : mesh.skins) {
                auto& palette = bindPalettes.emplace_back();
                for (size_t i = 0; i < skin.joints.size(); ++i) {
                    const auto joint = skin.joints[i];
                    require(globals.contains(joint), "glTF skin joint is outside the active scene");
                    palette.push_back(globals.at(joint) * affineTransform(skin.inverseBind[i]));
                }
            }
            loadClips();
            for (const auto& clip : mesh.clips)
                for (const auto& track : clip.tracks) animated.insert(track.node);
        }
        // All skins and channels are known, even if a prop precedes its owner.
        for (const auto index : instances) {
            const auto& node = get("nodes", index);
            const auto& item = get("meshes", number(node.at("mesh")));
            if (node.contains("skin")) {
                addMesh(item, {}, skinIndices.at(number(node.at("skin"))));
                continue;
            }
            const auto& world = globals.at(index);
            int ancestor = animated.empty() ? -1 : static_cast<int>(index);
            while (ancestor >= 0 && !animated.contains(ancestor)) ancestor = mesh.nodes[ancestor].parent;
            if (ancestor < 0) {
                addMesh(item, world);
                continue;
            }
            // A rigid attachment is a single fully weighted joint. Its own
            // node carries the local socket offset, including rotation and scale.
            const auto skin = static_cast<int>(mesh.skins.size());
            mesh.skins.push_back({{static_cast<unsigned>(index)}, {identity4}});
            bindPalettes.push_back({world});
            addMesh(item, {}, skin, true);
        }
    }

public:
    Importer(const Document& document, Path folder, Path root)
        : json(document.json), folder(std::move(folder)), gameRoot(std::move(root)) {
        const auto& asset = json.at("asset");
        require(asset.at("version").get<std::string>().starts_with("2.") &&
                asset.value("minVersion", std::string("2.0")) == "2.0", "Unsupported glTF asset version");
        require(!json.contains("extensionsRequired") || json.at("extensionsRequired").empty(),
                "Unsupported required glTF extension");
        if (!json.contains("buffers")) return;

        const auto& definitions = json.at("buffers");
        require(definitions.is_array(), "Expected an array of glTF buffers");
        buffers.reserve(definitions.size());
        for (const auto& definition : definitions) {
            const auto length = number(definition.at("byteLength"));
            if (definition.contains("uri")) {
                auto bytes = readUri(this->folder, gameRoot, definition.at("uri").get<std::string>());
                require(bytes.size() >= length, "Truncated glTF buffer");
                bytes.resize(length);
                buffers.push_back(std::move(bytes));
            } else {
                require(buffers.empty() && length > 0 && document.binary.size() >= length &&
                        document.binary.size() - length <= 3, "Missing or truncated GLB binary buffer");
                const auto bytes = document.binary.first(length);
                buffers.emplace_back(bytes.begin(), bytes.end());
            }
        }
    }

    Mesh load() {
        if (json.contains("scenes")) {
            const auto& scene = get("scenes", number(json, "scene", 0));
            addScene(scene.value("nodes", Json::array()));
        } else {
            const auto nodes = json.find("nodes");
            const bool hasSkinNodes = nodes != json.end() && nodes->is_array() &&
                std::any_of(nodes->begin(), nodes->end(), [](const auto& node) { return node.contains("skin"); });
            if (hasSkinNodes) {
                loadNodes();
                auto roots = Json::array();
                for (size_t i = 0; i < mesh.nodes.size(); ++i) {
                    if (mesh.nodes[i].parent == -1) roots.push_back(i);
                }
                addScene(roots);
            } else {
                const auto& meshes = json.at("meshes");
                require(meshes.is_array(), "Expected an array of glTF meshes");
                for (const auto& item : meshes) addMesh(item, {});
            }
        }
        require(!mesh.primitives.empty(), "glTF has no triangle primitives");
        return std::move(mesh);
    }
};
}

Mesh loadMesh(const Path& file, const Path& gameRoot) {
    try {
        const auto bytes = readFile(file);
        const auto document = readDocument(bytes);
        const auto folder = std::filesystem::canonical(file).parent_path();
        return Importer(document, folder, gameRoot.empty() ? folder : std::filesystem::canonical(gameRoot)).load();
    } catch (const std::exception& error) {
        throw std::runtime_error(file.string() + ": " + error.what());
    }
}
}
