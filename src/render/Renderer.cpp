#include "Canvas2D.hpp"
#include "Engine.hpp"

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <numbers>
#include <stdexcept>
#include <unordered_map>

namespace ge {

namespace {

using DirectX::XMFLOAT4X4;
using DirectX::XMMATRIX;
using standalone::render::Canvas2D;
using standalone::render::ComPtr;
using standalone::render::D3D11RenderDevice;
using standalone::render::check;
using standalone::render::compileShader;
using standalone::render::createTexture;
using standalone::render::makeAlphaBlend;

constexpr unsigned lightLimit = 32;
constexpr unsigned boneLimit = 128;
constexpr std::string_view sceneShader = R"(
struct Light {
    float3 position;
    float radius;
    float3 color;
    float intensity;
};
cbuffer Scene : register(b0) {
    row_major float4x4 viewProjection;
    float4 camera;
    float4 background;
    uint lightCount;
    float3 padding;
    Light lights[32];
};
cbuffer Object : register(b1) {
    row_major float4x4 world;
    row_major float4x4 normals;
    float4 materialColor;
};
cbuffer Skin : register(b2) {
    row_major float4x4 bonePositions[128];
    row_major float4x4 boneNormals[128];
};
struct Vertex {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
};
struct SkinnedVertex {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    uint4 joints : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
};
struct Fragment {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};
Texture2D baseTexture : register(t0);
SamplerState filtering : register(s0);

Fragment projectVertex(float4 localPosition, float3 localNormal, float2 uv) {
    Fragment output;
    float4 position = mul(localPosition, world);
    output.position = mul(position, viewProjection);
    output.worldPosition = position.xyz;
    output.normal = mul(float4(localNormal, 0), normals).xyz;
    output.uv = uv;
    return output;
}

Fragment vsMain(Vertex vertex) {
    return projectVertex(float4(vertex.position, 1), vertex.normal, vertex.uv);
}

Fragment vsSkinned(SkinnedVertex vertex) {
    float4 position = 0;
    float3 normal = 0;
    [unroll]
    for (uint i = 0; i < 4; ++i) {
        float weight = vertex.weights[i];
        if (weight > 0) {
            uint joint = vertex.joints[i];
            position += weight * mul(float4(vertex.position, 1), bonePositions[joint]);
            normal += weight * mul(float4(vertex.normal, 0), boneNormals[joint]).xyz;
        }
    }
    return projectVertex(position, normal, vertex.uv);
}

float4 psMain(Fragment fragment) : SV_Target {
    float4 base = baseTexture.Sample(filtering, fragment.uv) * materialColor;
    float3 normal = normalize(fragment.normal);
    float hemi = normal.z * 0.5 + 0.5;
    float fill = saturate(dot(normal, normalize(float3(-0.65, -0.46, 1.0))));
    float3 irradiance = lerp(float3(0.39, 0.42, 0.48), float3(0.63, 0.67, 0.73), hemi) + 0.19 * fill;
    [loop]
    for (uint i = 0; i < lightCount; ++i) {
        float3 delta = lights[i].position - fragment.worldPosition;
        float distanceSquared = dot(delta, delta);
        float radiusSquared = lights[i].radius * lights[i].radius;
        float falloff = saturate(1.0 - distanceSquared / radiusSquared);
        float facing = saturate(dot(normal, delta * rsqrt(max(distanceSquared, 0.0001))));
        irradiance += lights[i].color * (lights[i].intensity * falloff * falloff * (0.15 + 0.85 * facing));
    }
    float3 rgb = saturate(base.rgb * irradiance);
    float distanceFromCamera = length(fragment.worldPosition - camera.xyz);
    float haze = camera.w * smoothstep(25.0, 85.0, distanceFromCamera);
    return float4(lerp(rgb, background.rgb, haze), saturate(base.a));
}
)";

struct SceneLight {
    Vec position;
    float radius;
    Vec color;
    float intensity;
};

struct SceneConstants {
    XMFLOAT4X4 viewProjection;
    Vec camera;
    float haze = 0;
    Color background;
    unsigned lightCount = 0;
    float lightPadding[3]{};
    std::array<SceneLight, lightLimit> lights{};
};

struct ObjectConstants {
    XMFLOAT4X4 world;
    XMFLOAT4X4 normals;
    Color color;
};

struct SkinConstants {
    std::array<XMFLOAT4X4, boneLimit> positions;
    std::array<XMFLOAT4X4, boneLimit> normals;
};

static_assert(sizeof(Vertex) == 32);
static_assert(sizeof(Influence) == 24);
static_assert(offsetof(Influence, weights) == 8);
static_assert(sizeof(SceneLight) == 32);
static_assert(offsetof(SceneConstants, lights) == 112);
static_assert(sizeof(SceneConstants) % 16 == 0);
static_assert(sizeof(ObjectConstants) == 144);
static_assert(sizeof(SkinConstants) == 16384);

struct Texture {
    ComPtr<ID3D11ShaderResourceView> view;
    bool transparent = false;
};

struct Geometry {
    ComPtr<ID3D11Buffer> vertices;
    ComPtr<ID3D11Buffer> indices;
    ComPtr<ID3D11Buffer> influences;
    UINT indexCount = 0;
    int skin = -1;
    Vec center;
    Texture texture;
    Color color;
};

struct Job {
    const Geometry* geometry;
    const Texture* texture;
    const std::vector<Mat4>* palette;
    ObjectConstants object;
    float sortDepth;
    bool mirrored;
};

struct KeyBinding { const char* name; unsigned code; };
constexpr KeyBinding keys[]{
    {"space", VK_SPACE}, {"shift", VK_SHIFT}, {"ctrl", VK_CONTROL}, {"alt", VK_MENU},
    {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
    {"escape", VK_ESCAPE}, {"tab", VK_TAB}, {"enter", VK_RETURN}, {"backspace", VK_BACK},
    {"mouse1", VK_LBUTTON}, {"mouse2", VK_RBUTTON}, {"mouse3", VK_MBUTTON},
    {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4},
    {"f5", VK_F5}, {"f6", VK_F6}, {"f7", VK_F7}, {"f8", VK_F8},
    {"f9", VK_F9}, {"f10", VK_F10}, {"f11", VK_F11}, {"f12", VK_F12}};

constexpr float radians(float degrees) { return degrees * std::numbers::pi_v<float> / 180.0f; }

Vec forward(float yaw, float pitch) {
    return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}

struct ViewBasis {
    Vec forward, right, up;
    float breadth;
    bool orthographic;
};

ViewBasis viewBasis(const View& view) {
    const auto& camera = view.camera;
    Vec direction = camera.pitch == 90 || camera.pitch == -90
        ? Vec{0, 0, std::copysign(1.0f, camera.pitch)}
        : forward(radians(camera.yaw), radians(camera.pitch)).normalized();
    auto right = view.up.normalized().cross(direction).normalized();
    if (right.length() == 0) {
        const Vec reference = std::abs(direction.z) > 0.9f ? Vec{1, 0, 0} : Vec{0, 0, 1};
        right = reference.cross(direction).normalized();
    }
    const bool orthographic = view.orthoWidth > 0;
    const auto breadth = orthographic ? view.orthoWidth
        : 2 * std::tan(radians(std::clamp(camera.fov, 20.0f, 150.0f)) * 0.5f);
    return {direction, right, direction.cross(right), breadth, orthographic};
}

XMMATRIX rotation(Vec angles) {
    using namespace DirectX;
    return XMMatrixRotationX(radians(angles.z)) *
           XMMatrixRotationY(-radians(angles.x)) *
           XMMatrixRotationZ(radians(angles.y));
}

SceneConstants makeScene(const World& world, const Camera& camera, const ViewBasis& basis,
                         float aspect, bool editor) {
    using namespace DirectX;
    const auto& [forward, right, up, breadth, orthographic] = basis;
    const auto view = XMMatrixSet(
        right.x, up.x, forward.x, 0,
        right.y, up.y, forward.y, 0,
        right.z, up.z, forward.z, 0,
        -right.dot(camera.position), -up.dot(camera.position), -forward.dot(camera.position), 1);
    constexpr float nearPlane = 0.035f;
    const float farPlane = editor ? 10000.0f : 600.0f;
    const auto projection = orthographic
        ? XMMatrixOrthographicLH(breadth, breadth / aspect, nearPlane, farPlane)
        : XMMatrixPerspectiveLH(breadth * nearPlane, breadth * nearPlane / aspect, nearPlane, farPlane);
    SceneConstants scene{};
    XMStoreFloat4x4(&scene.viewProjection, view * projection);
    scene.camera = camera.position;
    scene.haze = editor ? 0.0f : 0.60f;
    scene.background = world.background;
    for (const auto& light : world.lights) {
        if (light.radius <= 0 || light.intensity <= 0 || light.color.a <= 0) continue;
        scene.lights[scene.lightCount++] = {
            light.position, light.radius, {light.color.r, light.color.g, light.color.b},
            light.intensity * light.color.a};
        if (scene.lightCount == lightLimit) break;
    }
    return scene;
}

Primitive box() {
    Primitive cube;
    const auto face = [&](Vec normal, Vec right, Vec up) {
        const auto first = static_cast<uint32_t>(cube.vertices.size());
        const Vec middle = normal * 0.5f;
        right = right * 0.5f;
        up = up * 0.5f;
        cube.vertices.insert(cube.vertices.end(), {
            {middle - right + up, normal, 0, 0}, {middle + right + up, normal, 1, 0},
            {middle + right - up, normal, 1, 1}, {middle - right - up, normal, 0, 1}});
        cube.indices.insert(cube.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    };
    face({-1, 0, 0}, {0, 1, 0}, {0, 0, 1});
    face({1, 0, 0}, {0, -1, 0}, {0, 0, 1});
    face({0, -1, 0}, {-1, 0, 0}, {0, 0, 1});
    face({0, 1, 0}, {1, 0, 0}, {0, 0, 1});
    face({0, 0, -1}, {0, 1, 0}, {-1, 0, 0});
    face({0, 0, 1}, {0, 1, 0}, {1, 0, 0});
    return cube;
}

ComPtr<ID3D11Buffer> immutableBuffer(ID3D11Device* device, const void* data, size_t byteCount, UINT bind) {
    if (byteCount == 0 || byteCount > UINT_MAX) throw std::runtime_error("Invalid geometry buffer size");
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(byteCount);
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = bind;
    const D3D11_SUBRESOURCE_DATA content{data, 0, 0};
    ComPtr<ID3D11Buffer> buffer;
    check(device->CreateBuffer(&desc, &content, buffer.GetAddressOf()), "Create static geometry buffer");
    return buffer;
}

ComPtr<ID3D11Buffer> constants(ID3D11Device* device, UINT bytes) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = bytes;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> buffer;
    check(device->CreateBuffer(&desc, nullptr, buffer.GetAddressOf()), "Create scene constant buffer");
    return buffer;
}

SkinConstants skinConstants(const std::vector<Mat4>& palette) {
    using namespace DirectX;
    if (palette.empty() || palette.size() > boneLimit) throw std::runtime_error("Invalid render bone palette size");
    SkinConstants skin{};
    for (size_t i = 0; i < palette.size(); ++i) {
        // Column-major storage already has the row ordering of the equivalent row-vector matrix.
        skin.positions[i] = XMFLOAT4X4(palette[i].data());
        auto linear = XMLoadFloat4x4(&skin.positions[i]);
        linear.r[3] = XMVectorSet(0, 0, 0, 1);
        XMVECTOR determinant;
        const auto inverse = XMMatrixInverse(&determinant, linear);
        const auto normal = XMVectorGetX(determinant) != 0 ? XMMatrixTranspose(inverse) : linear;
        XMStoreFloat4x4(&skin.normals[i], normal);
    }
    return skin;
}

}

Vec project(const View& view, Vec point, int width, int height) {
    const auto basis = viewBasis(view);
    const auto offset = point - view.camera.position;
    const auto depth = offset.dot(basis.forward);
    const auto scale = width / (basis.breadth * (basis.orthographic ? 1 : depth));
    return {width * 0.5f + offset.dot(basis.right) * scale,
            height * 0.5f - offset.dot(basis.up) * scale, depth};
}

Vec unproject(const View& view, Vec pixelDepth, int width, int height) {
    const auto basis = viewBasis(view);
    const auto scale = basis.breadth * (basis.orthographic ? 1 : pixelDepth.z) / width;
    return view.camera.position + basis.forward * pixelDepth.z
        + basis.right * ((pixelDepth.x - width * 0.5f) * scale)
        + basis.up * ((height * 0.5f - pixelDepth.y) * scale);
}

struct Renderer::Impl {
    D3D11RenderDevice surface;
    std::unique_ptr<Canvas2D> canvas;
    Path root;
    bool offscreen = false;
    ComPtr<ID3D11VertexShader> vs, skinnedVs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout, skinnedLayout;
    ComPtr<ID3D11Buffer> sceneBuffer, objectBuffer, skinBuffer;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11DepthStencilState> writeDepth, readDepth;
    ComPtr<ID3D11RasterizerState> raster, mirroredRaster;
    ComPtr<ID3D11BlendState> blend;
    Texture white, missingAsset;
    Geometry cube;
    std::unordered_map<std::string, Texture> textures;
    std::unordered_map<std::string, std::vector<Geometry>> meshes;
    std::vector<Job> opaque, transparent;
    std::vector<std::string> warnings;

    void setup();
    Path assetPath(const std::string& path) const;
    Texture uploadTexture(const Image& image);
    Geometry uploadGeometry(const Primitive& primitive);
    const Texture& texture(const std::string& path);
    const std::vector<Geometry>& mesh(const Entity& entity, MeshCache* assetCache);
    const Texture& frameTexture(const std::string& path, bool editor);
    const std::vector<Geometry>* frameMesh(const Entity& entity, MeshCache* assetCache, bool editor);
    void warn(const std::string& message);
    void buildJobs(const World& world, const Camera& camera, Vec viewDirection, bool editor);
    void drawJobs(const std::vector<Job>& jobs);
    void drawFrame(const World& world, const View& view, const std::vector<Draw>& ui, bool editor);
};

Path Renderer::Impl::assetPath(const std::string& path) const {
    const Path relative = std::u8string(path.begin(), path.end());
    const auto candidate = std::filesystem::weakly_canonical(root / relative);
    const auto remaining = candidate.lexically_relative(root);
    if (relative.has_root_path() || remaining.empty() || *remaining.begin() == "..") {
        throw std::runtime_error("Render asset path is outside the game directory: " + path);
    }
    return candidate;
}

Texture Renderer::Impl::uploadTexture(const Image& image) {
    Texture result;
    result.view = createTexture(surface.device(), surface.context(), image.width, image.height, image.rgba, true);
    for (size_t i = 3; i < image.rgba.size(); i += 4) {
        if (image.rgba[i] == 255) continue;
        result.transparent = true;
        break;
    }
    return result;
}

Geometry Renderer::Impl::uploadGeometry(const Primitive& primitive) {
    Geometry geometry;
    auto* device = surface.device();
    geometry.vertices = immutableBuffer(device, primitive.vertices.data(),
                                        primitive.vertices.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);
    geometry.indices = immutableBuffer(device, primitive.indices.data(),
                                       primitive.indices.size() * sizeof(uint32_t), D3D11_BIND_INDEX_BUFFER);
    geometry.skin = primitive.skin;
    if (geometry.skin >= 0) {
        if (primitive.influences.size() != primitive.vertices.size()) {
            throw std::runtime_error("Invalid render bone influence count");
        }
        geometry.influences = immutableBuffer(device, primitive.influences.data(),
            primitive.influences.size() * sizeof(Influence), D3D11_BIND_VERTEX_BUFFER);
    }
    geometry.indexCount = static_cast<UINT>(primitive.indices.size());
    geometry.color = primitive.color;
    if (primitive.texture) geometry.texture = uploadTexture(*primitive.texture);

    Vec minimum = primitive.vertices.front().position;
    Vec maximum = minimum;
    for (const auto& v : primitive.vertices) {
        minimum.x = std::min(minimum.x, v.position.x);
        minimum.y = std::min(minimum.y, v.position.y);
        minimum.z = std::min(minimum.z, v.position.z);
        maximum.x = std::max(maximum.x, v.position.x);
        maximum.y = std::max(maximum.y, v.position.y);
        maximum.z = std::max(maximum.z, v.position.z);
    }
    geometry.center = (minimum + maximum) * 0.5f;
    return geometry;
}

const Texture& Renderer::Impl::texture(const std::string& path) {
    if (const auto found = textures.find(path); found != textures.end()) return found->second;
    return textures.emplace(path, uploadTexture(loadImage(assetPath(path)))).first->second;
}

const std::vector<Geometry>& Renderer::Impl::mesh(const Entity& entity, MeshCache* assetCache) {
    if (const auto found = meshes.find(entity.mesh); found != meshes.end()) return found->second;
    std::shared_ptr<const Mesh> asset;
    if (!entity.animator) {
        asset = assetCache ? assetCache->get(entity.mesh) : std::make_shared<Mesh>(loadMesh(assetPath(entity.mesh), root));
    }
    const Mesh& source = entity.animator ? entity.animator->mesh() : *asset;
    std::vector<Geometry> geometry;
    for (const auto& primitive : source.primitives) {
        if (!primitive.vertices.empty() && !primitive.indices.empty()) {
            geometry.push_back(uploadGeometry(primitive));
        }
    }
    return meshes.emplace(entity.mesh, std::move(geometry)).first->second;
}

const Texture& Renderer::Impl::frameTexture(const std::string& path, bool editor) {
    if (!editor) return texture(path);
    try {
        return texture(path);
    } catch (const std::exception& error) {
        warn("Texture " + path + ": " + error.what());
        return missingAsset;
    }
}

const std::vector<Geometry>* Renderer::Impl::frameMesh(const Entity& entity, MeshCache* cache, bool editor) {
    if (!editor) return &mesh(entity, cache);
    try {
        const auto& geometry = mesh(entity, cache);
        if (!geometry.empty()) return &geometry;
        throw std::runtime_error("No renderable geometry");
    } catch (const std::exception& error) {
        warn("Mesh " + entity.mesh + ": " + error.what());
        return nullptr;
    }
}

void Renderer::Impl::warn(const std::string& message) {
    if (std::find(warnings.begin(), warnings.end(), message) == warnings.end()) {
        warnings.push_back(message);
    }
}

void Renderer::Impl::setup() {
    auto* device = surface.device();
    const auto vertexShader = compileShader(sceneShader, "vsMain", "vs_4_0");
    const auto skinShader = compileShader(sceneShader, "vsSkinned", "vs_4_0");
    const auto pixelShader = compileShader(sceneShader, "psMain", "ps_4_0");
    check(device->CreateVertexShader(vertexShader->GetBufferPointer(), vertexShader->GetBufferSize(),
          nullptr, vs.GetAddressOf()), "Create scene vertex shader");
    check(device->CreateVertexShader(skinShader->GetBufferPointer(), skinShader->GetBufferSize(),
          nullptr, skinnedVs.GetAddressOf()), "Create skinned scene vertex shader");
    check(device->CreatePixelShader(pixelShader->GetBufferPointer(), pixelShader->GetBufferSize(),
          nullptr, ps.GetAddressOf()), "Create scene pixel shader");
    constexpr D3D11_INPUT_ELEMENT_DESC descriptions[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, u), D3D11_INPUT_PER_VERTEX_DATA, 0}};
    check(device->CreateInputLayout(descriptions, ARRAYSIZE(descriptions), vertexShader->GetBufferPointer(),
          vertexShader->GetBufferSize(), layout.GetAddressOf()), "Create scene input layout");
    constexpr D3D11_INPUT_ELEMENT_DESC skinnedDescriptions[]{
        descriptions[0], descriptions[1], descriptions[2],
        {"BLENDINDICES", 0, DXGI_FORMAT_R16G16B16A16_UINT, 1, offsetof(Influence, joints), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, offsetof(Influence, weights), D3D11_INPUT_PER_VERTEX_DATA, 0}};
    check(device->CreateInputLayout(skinnedDescriptions, ARRAYSIZE(skinnedDescriptions), skinShader->GetBufferPointer(),
          skinShader->GetBufferSize(), skinnedLayout.GetAddressOf()), "Create skinned scene input layout");
    sceneBuffer = constants(device, sizeof(SceneConstants));
    objectBuffer = constants(device, sizeof(ObjectConstants));
    skinBuffer = constants(device, sizeof(SkinConstants));

    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    check(device->CreateDepthStencilState(&depth, writeDepth.GetAddressOf()), "Create scene depth state");
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    check(device->CreateDepthStencilState(&depth, readDepth.GetAddressOf()), "Create transparent depth state");
    blend = makeAlphaBlend(device);

    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_BACK;
    rasterDesc.DepthClipEnable = TRUE;
    check(device->CreateRasterizerState(&rasterDesc, raster.GetAddressOf()), "Create scene raster state");
    rasterDesc.FrontCounterClockwise = TRUE;
    check(device->CreateRasterizerState(&rasterDesc, mirroredRaster.GetAddressOf()),
          "Create mirrored scene raster state");

    D3D11_SAMPLER_DESC filter{};
    filter.Filter = D3D11_FILTER_ANISOTROPIC;
    filter.AddressU = filter.AddressV = filter.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    filter.MaxAnisotropy = 8;
    filter.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&filter, sampler.GetAddressOf()), "Create scene texture sampler");
    constexpr unsigned char rgba[]{255, 255, 255, 255};
    white.view = createTexture(device, surface.context(), 1, 1, rgba, false);
    constexpr unsigned char pink = 255, dark = 60;
    constexpr unsigned char checker[]{
        pink, 0, pink, 255, dark, 0, dark, 255,
        dark, 0, dark, 255, pink, 0, pink, 255};
    missingAsset.view = createTexture(device, surface.context(), 2, 2, checker, false);
    cube = uploadGeometry(box());
    canvas = std::make_unique<Canvas2D>(surface);
}

void Renderer::Impl::buildJobs(const World& world, const Camera& camera, Vec viewDirection, bool editor) {
    using namespace DirectX;
    opaque.clear();
    transparent.clear();
    for (const auto& [id, entity] : world.entities) {
        if (!entity.visible || entity.color.a <= 0 || entity.size.x == 0 || entity.size.y == 0 ||
            entity.size.z == 0) continue;
        const Texture* overrideTexture = entity.texture.empty() ? nullptr : &frameTexture(entity.texture, editor);
        const auto spin = rotation(entity.rotation);
        const auto transform = XMMatrixScaling(entity.size.x, entity.size.y, entity.size.z) * spin *
            XMMatrixTranslation(entity.position.x, entity.position.y, entity.position.z);
        const auto normalTransform = XMMatrixScaling(1.0f / entity.size.x, 1.0f / entity.size.y,
                                                     1.0f / entity.size.z) * spin;
        ObjectConstants constants{};
        XMStoreFloat4x4(&constants.world, transform);
        XMStoreFloat4x4(&constants.normals, normalTransform);
        const auto enqueue = [&](const Geometry& geometry) {
            const auto* material = overrideTexture ? overrideTexture :
                geometry.texture.view ? &geometry.texture : &white;
            constants.color = material == &missingAsset ? Color{} : Color{
                entity.color.r * geometry.color.r, entity.color.g * geometry.color.g,
                entity.color.b * geometry.color.b, entity.color.a * geometry.color.a};
            XMFLOAT3 center;
            XMStoreFloat3(&center, XMVector3TransformCoord(
                XMVectorSet(geometry.center.x, geometry.center.y, geometry.center.z, 1), transform));
            const Vec fromCamera = Vec{center.x, center.y, center.z} - camera.position;
            auto& target = constants.color.a < 1 || material->transparent ? transparent : opaque;
            const auto* palette = geometry.skin >= 0 && entity.animator ?
                &entity.animator->palette(static_cast<unsigned>(geometry.skin)) : nullptr;
            target.push_back({&geometry, material, palette, constants, fromCamera.dot(viewDirection),
                              entity.size.x * entity.size.y * entity.size.z < 0});
        };
        if (entity.mesh.empty()) {
            enqueue(cube);
        } else if (const auto* geometry = frameMesh(entity, world.meshes.get(), editor)) {
            for (const auto& primitive : *geometry) enqueue(primitive);
        } else {
            overrideTexture = &missingAsset;
            enqueue(cube);
        }
    }
    std::stable_sort(transparent.begin(), transparent.end(),
                     [](const Job& a, const Job& b) { return a.sortDepth > b.sortDepth; });
}

void Renderer::Impl::drawJobs(const std::vector<Job>& jobs) {
    auto* ctx = surface.context();
    constexpr UINT strides[]{sizeof(Vertex), sizeof(Influence)};
    constexpr UINT offsets[]{0, 0};
    const Geometry* last = nullptr;
    const std::vector<Mat4>* lastPalette = nullptr;
    bool skinned = false;
    for (const auto& job : jobs) {
        const bool usesSkin = job.palette != nullptr;
        if (!last || usesSkin != skinned) {
            ctx->IASetInputLayout(usesSkin ? skinnedLayout.Get() : layout.Get());
            ctx->VSSetShader(usesSkin ? skinnedVs.Get() : vs.Get(), nullptr, 0);
            skinned = usesSkin;
        }
        if (job.geometry != last) {
            ID3D11Buffer* buffers[]{job.geometry->vertices.Get(), job.geometry->influences.Get()};
            ctx->IASetVertexBuffers(0, ARRAYSIZE(buffers), buffers, strides, offsets);
            ctx->IASetIndexBuffer(job.geometry->indices.Get(), DXGI_FORMAT_R32_UINT, 0);
            last = job.geometry;
        }
        if (usesSkin && job.palette != lastPalette) {
            const auto skin = skinConstants(*job.palette);
            ctx->UpdateSubresource(skinBuffer.Get(), 0, nullptr, &skin, 0, 0);
            ctx->VSSetConstantBuffers(2, 1, skinBuffer.GetAddressOf());
            lastPalette = job.palette;
        }
        ctx->UpdateSubresource(objectBuffer.Get(), 0, nullptr, &job.object, 0, 0);
        ctx->PSSetShaderResources(0, 1, job.texture->view.GetAddressOf());
        ctx->RSSetState(job.mirrored ? mirroredRaster.Get() : raster.Get());
        ctx->DrawIndexed(job.geometry->indexCount, 0, 0);
    }
}

Renderer::Renderer() = default;
Renderer::~Renderer() = default;

void Renderer::open(const Path& root, const std::string& title, int width, int height, bool offscreen) {
    p.reset();
    auto next = std::make_unique<Impl>();
    next->root = std::filesystem::canonical(root);
    next->offscreen = offscreen;
    std::string error;
    if (!next->surface.initialize(title, width, height, offscreen, error)) throw std::runtime_error(error);
    next->setup();
    p = std::move(next);
}

void Renderer::attach(const Path& root, void* hwnd) {
    if (!hwnd) throw std::runtime_error("Invalid editor viewport window");
    p.reset();
    auto next = std::make_unique<Impl>();
    next->root = std::filesystem::canonical(root);
    std::string error;
    if (!next->surface.initialize({}, 0, 0, false, error, static_cast<HWND>(hwnd))) {
        throw std::runtime_error(error);
    }
    next->setup();
    p = std::move(next);
}

bool Renderer::poll(Input& input) {
    if (!p || p->surface.attached()) return false;
    auto& surface = p->surface;
    if (input.pointer) surface.setRelativeMouse(false);
    if (!p->offscreen && !surface.pollEvents()) return false;
    surface.setRelativeMouse(!input.pointer && surface.focused());
    const auto delta = surface.takeMouseDelta();
    const auto position = surface.mousePosition();
    input.dx += static_cast<float>(delta.x);
    input.dy += static_cast<float>(delta.y);
    input.mouseX = static_cast<float>(position.x);
    input.mouseY = static_cast<float>(position.y);
    input.text += surface.takeText();
    input.width = static_cast<int>(surface.width());
    input.height = static_cast<int>(surface.height());
    auto previous = std::move(input.down);
    input.down.clear();
    const auto update = [&](const std::string& name, unsigned code) {
        const bool held = surface.key(code);
        const bool tapped = surface.takePress(code);
        const bool wasHeld = previous.contains(name);
        if (held) input.down.insert(name);
        if (tapped || (held && !wasHeld)) input.pressed.insert(name);
        if (!held && (wasHeld || tapped)) input.released.insert(name);
    };
    for (unsigned code = 'A'; code <= 'Z'; ++code) {
        update(std::string(1, static_cast<char>(code - 'A' + 'a')), code);
    }
    for (unsigned code = '0'; code <= '9'; ++code) update(std::string(1, static_cast<char>(code)), code);
    for (const auto& key : keys) update(key.name, key.code);
    return true;
}

void Renderer::draw(const World& world, const std::vector<Draw>& ui) {
    if (!p) throw std::runtime_error("Renderer has not been opened");
    View view{world.camera};
    view.camera.pitch = std::clamp(view.camera.pitch, -89.9f, 89.9f);
    p->drawFrame(world, view, ui, false);
}

void Renderer::drawView(const World& world, const View& view, const std::vector<Draw>& ui) {
    if (!p) throw std::runtime_error("Renderer has not been opened");
    p->drawFrame(world, view, ui, true);
}

const std::vector<std::string>& Renderer::warnings() const {
    static const std::vector<std::string> empty;
    return p ? p->warnings : empty;
}

void Renderer::Impl::drawFrame(const World& world, const View& view, const std::vector<Draw>& ui,
                               bool editor) {
    warnings.clear();
    auto* ctx = surface.context();
    const float clear[]{world.background.r, world.background.g, world.background.b, world.background.a};
    if (!surface.beginFrame(clear)) return;

    const auto basis = viewBasis(view);
    const auto scene = makeScene(world, view.camera, basis,
                                 static_cast<float>(surface.width()) / surface.height(), editor);
    const auto sortDirection = editor ? basis.forward
        : forward(radians(world.camera.yaw), radians(world.camera.pitch));
    buildJobs(world, view.camera, sortDirection, editor);
    ctx->UpdateSubresource(sceneBuffer.Get(), 0, nullptr, &scene, 0, 0);
    ID3D11Buffer* buffers[]{sceneBuffer.Get(), objectBuffer.Get()};
    ctx->VSSetConstantBuffers(0, ARRAYSIZE(buffers), buffers);
    ctx->PSSetConstantBuffers(0, ARRAYSIZE(buffers), buffers);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->PSSetSamplers(0, 1, sampler.GetAddressOf());
    ctx->OMSetDepthStencilState(writeDepth.Get(), 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
    drawJobs(opaque);
    if (!transparent.empty()) {
        ctx->OMSetDepthStencilState(readDepth.Get(), 0);
        ctx->OMSetBlendState(blend.Get(), nullptr, 0xffffffffu);
        drawJobs(transparent);
    }
    canvas->begin();
    for (const auto& draw : ui) {
        if (draw.kind != Draw::Image) {
            canvas->draw(draw);
            continue;
        }
        const auto& image = frameTexture(draw.text, editor);
        if (&image == &missingAsset) {
            auto placeholder = draw;
            placeholder.color = {};
            canvas->draw(placeholder, image.view.Get());
        } else {
            canvas->draw(draw, image.view.Get());
        }
    }
    canvas->end();
    surface.present();
}

bool Renderer::captureBmp(const Path& file) const {
    return p && p->surface.captureBmp(file);
}

}
