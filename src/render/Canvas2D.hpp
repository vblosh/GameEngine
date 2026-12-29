#pragma once

#include "D3D11RenderDevice.hpp"
#include "Engine.hpp"

#include <vector>

namespace standalone::render {

class Canvas2D {
public:
    explicit Canvas2D(D3D11RenderDevice& surface);
    void begin();
    void draw(const ge::Draw& draw, ID3D11ShaderResourceView* image = nullptr);
    void end();

private:
    struct Vertex {
        float x, y, u, v;
        ge::Color color;
    };
    struct Batch {
        ID3D11ShaderResourceView* texture;
        UINT start, count;
    };

    void quad(Vertex a, Vertex b, Vertex c, Vertex d, ID3D11ShaderResourceView* texture);
    void rect(float x, float y, float w, float h, ge::Color color,
              ID3D11ShaderResourceView* texture = nullptr,
              float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1);
    void line(float x, float y, float x2, float y2, float thickness, ge::Color color);
    void text(std::string_view text, float x, float y, float scale, ge::Color color);

    D3D11RenderDevice& surface_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11Buffer> buffer_;
    ComPtr<ID3D11SamplerState> point_;
    ComPtr<ID3D11SamplerState> linear_;
    ComPtr<ID3D11BlendState> blend_;
    ComPtr<ID3D11DepthStencilState> depth_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11ShaderResourceView> white_;
    ComPtr<ID3D11ShaderResourceView> font_;
    UINT capacity_ = 0;
    std::vector<Vertex> vertices_;
    std::vector<Batch> batches_;
};

ComPtr<ID3D11BlendState> makeAlphaBlend(ID3D11Device* device);

}
