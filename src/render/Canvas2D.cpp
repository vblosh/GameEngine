#include "Canvas2D.hpp"
#include "Font8x8.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace standalone::render {

namespace {

constexpr std::string_view shader = R"(
struct Input {
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};
struct Interpolated {
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};
Texture2D tint : register(t0);
SamplerState filtering : register(s0);

Interpolated vsMain(Input input) {
    Interpolated output;
    output.position = float4(input.position, 0, 1);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 psMain(Interpolated input) : SV_Target {
    return tint.Sample(filtering, input.uv) * input.color;
}
)";

constexpr unsigned atlasWidth = 128;
constexpr unsigned atlasHeight = 64;

}

ComPtr<ID3D11BlendState> makeAlphaBlend(ID3D11Device* device) {
    D3D11_BLEND_DESC blend{};
    auto& target = blend.RenderTarget[0];
    target.BlendEnable = TRUE;
    target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOp = D3D11_BLEND_OP_ADD;
    target.SrcBlendAlpha = D3D11_BLEND_ONE;
    target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> state;
    check(device->CreateBlendState(&blend, state.GetAddressOf()), "Create alpha blend state");
    return state;
}

Canvas2D::Canvas2D(D3D11RenderDevice& surface) : surface_(surface) {
    auto* device = surface_.device();
    const auto vs = compileShader(shader, "vsMain", "vs_4_0");
    const auto ps = compileShader(shader, "psMain", "ps_4_0");
    check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
          vs_.GetAddressOf()), "Create Canvas vertex shader");
    check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr,
          ps_.GetAddressOf()), "Create Canvas pixel shader");
    constexpr D3D11_INPUT_ELEMENT_DESC descriptions[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, x), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, u), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, color),
         D3D11_INPUT_PER_VERTEX_DATA, 0}};
    check(device->CreateInputLayout(descriptions, ARRAYSIZE(descriptions), vs->GetBufferPointer(),
          vs->GetBufferSize(), layout_.GetAddressOf()), "Create Canvas input layout");

    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler, point_.GetAddressOf()), "Create Canvas font sampler");
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    check(device->CreateSamplerState(&sampler, linear_.GetAddressOf()), "Create Canvas image sampler");

    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
    check(device->CreateDepthStencilState(&depth, depth_.GetAddressOf()), "Create Canvas depth state");
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    check(device->CreateRasterizerState(&raster, raster_.GetAddressOf()), "Create Canvas raster state");
    blend_ = makeAlphaBlend(device);

    constexpr unsigned char white[]{255, 255, 255, 255};
    white_ = createTexture(device, surface_.context(), 1, 1, white, false);
    std::vector<unsigned char> atlas(atlasWidth * atlasHeight * 4, 255);
    for (size_t glyph = 0; glyph < atlasWidth / 8 * atlasHeight / 8; ++glyph) {
        const auto x0 = glyph % 16 * 8;
        const auto y0 = glyph / 16 * 8;
        for (size_t y = 0; y < 8; ++y) {
            const auto bitmap = glyph < std::size(font8x8) ? font8x8[glyph][y] : 0;
            for (size_t x = 0; x < 8; ++x) {
                atlas[((y0 + y) * atlasWidth + x0 + x) * 4 + 3] =
                    bitmap & (0x80u >> x) ? 255 : 0;
            }
        }
    }
    font_ = createTexture(device, surface_.context(), atlasWidth, atlasHeight, atlas, false);
}

void Canvas2D::begin() {
    vertices_.clear();
    batches_.clear();
}

void Canvas2D::quad(Vertex a, Vertex b, Vertex c, Vertex d, ID3D11ShaderResourceView* texture) {
    Vertex corners[]{a, b, c, a, c, d};
    const float sx = 2.0f / surface_.width();
    const float sy = -2.0f / surface_.height();
    for (auto& vertex : corners) {
        vertex.x = vertex.x * sx - 1.0f;
        vertex.y = vertex.y * sy + 1.0f;
    }
    if (!texture) texture = white_.Get();
    if (batches_.empty() || batches_.back().texture != texture) {
        batches_.push_back({texture, static_cast<UINT>(vertices_.size()), 0});
    }
    batches_.back().count += ARRAYSIZE(corners);
    vertices_.insert(vertices_.end(), std::begin(corners), std::end(corners));
}

void Canvas2D::rect(float x, float y, float w, float h, ge::Color color,
                    ID3D11ShaderResourceView* texture, float u0, float v0, float u1, float v1) {
    if (w == 0 || h == 0 || color.a <= 0) return;
    quad({x, y, u0, v0, color}, {x + w, y, u1, v0, color},
         {x + w, y + h, u1, v1, color}, {x, y + h, u0, v1, color}, texture);
}

void Canvas2D::line(float x, float y, float x2, float y2, float thickness, ge::Color color) {
    const float dx = x2 - x, dy = y2 - y;
    const float distance = std::hypot(dx, dy);
    if (distance < 1e-5f) {
        rect(x - thickness / 2, y - thickness / 2, thickness, thickness, color);
        return;
    }
    const float normalX = -dy / distance * thickness * 0.5f;
    const float normalY = dx / distance * thickness * 0.5f;
    quad({x + normalX, y + normalY, 0, 0, color}, {x2 + normalX, y2 + normalY, 1, 0, color},
         {x2 - normalX, y2 - normalY, 1, 1, color}, {x - normalX, y - normalY, 0, 1, color}, nullptr);
}

void Canvas2D::text(std::string_view value, float x, float y, float scale, ge::Color color) {
    if (scale <= 0) return;
    const float size = scale * 8.0f;
    float left = x;
    for (unsigned char ch : value) {
        if (ch == '\n') {
            left = x;
            y += 10.0f * scale;
            continue;
        }
        if (ch < 32 || ch > 126) ch = '?';
        const auto column = (ch - 32) % 16;
        const auto row = (ch - 32) / 16;
        if (ch != ' ') {
            rect(left, y, size, size, color, font_.Get(),
                 column * 8.0f / atlasWidth, row * 8.0f / atlasHeight,
                 (column + 1) * 8.0f / atlasWidth, (row + 1) * 8.0f / atlasHeight);
        }
        left += size;
    }
}

void Canvas2D::draw(const ge::Draw& d, ID3D11ShaderResourceView* image) {
    switch (d.kind) {
    case ge::Draw::Rect:
        rect(d.x, d.y, d.w, d.h, d.color);
        break;
    case ge::Draw::Text:
        text(d.text, d.x, d.y, d.scale, d.color);
        break;
    case ge::Draw::Image:
        if (image) rect(d.x, d.y, d.w, d.h, d.color, image);
        break;
    case ge::Draw::Line:
        line(d.x, d.y, d.w, d.h, std::max(1.0f, d.scale), d.color);
        break;
    case ge::Draw::Crosshair: {
        const float gap = std::max(2.0f, d.w * 0.18f);
        const float length = std::max(3.0f, d.w * 0.34f);
        const float thickness = std::max(1.0f, d.scale);
        const float half = thickness * 0.5f;
        rect(d.x - gap - length, d.y - half, length, thickness, d.color);
        rect(d.x + gap, d.y - half, length, thickness, d.color);
        rect(d.x - half, d.y - gap - length, thickness, length, d.color);
        rect(d.x - half, d.y + gap, thickness, length, d.color);
        break;
    }
    }
}

void Canvas2D::end() {
    if (vertices_.empty()) return;
    auto* device = surface_.device();
    auto* ctx = surface_.context();
    const auto bytes = vertices_.size() * sizeof(Vertex);
    if (bytes > UINT_MAX / 2) throw std::runtime_error("Canvas vertex limit exceeded");
    if (bytes > capacity_) {
        const auto newCapacity = std::max(32768u, static_cast<UINT>(bytes * 2));
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = newCapacity;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        check(device->CreateBuffer(&desc, nullptr, buffer_.ReleaseAndGetAddressOf()),
              "Create Canvas vertex buffer");
        capacity_ = newCapacity;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(ctx->Map(buffer_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "Map Canvas vertex buffer");
    std::memcpy(mapped.pData, vertices_.data(), bytes);
    ctx->Unmap(buffer_.Get(), 0);

    const UINT stride = sizeof(Vertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, buffer_.GetAddressOf(), &stride, &offset);
    ctx->IASetInputLayout(layout_.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ctx->OMSetDepthStencilState(depth_.Get(), 0);
    ctx->OMSetBlendState(blend_.Get(), nullptr, 0xffffffffu);
    ctx->RSSetState(raster_.Get());
    for (const auto& batch : batches_) {
        auto* sampler = batch.texture == font_.Get() ? point_.Get() : linear_.Get();
        ctx->PSSetSamplers(0, 1, &sampler);
        ctx->PSSetShaderResources(0, 1, &batch.texture);
        ctx->Draw(batch.count, batch.start);
    }
}

}
