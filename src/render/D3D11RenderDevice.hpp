#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace standalone::render {

using Microsoft::WRL::ComPtr;

void check(HRESULT result, const char* operation);
ComPtr<ID3DBlob> compileShader(std::string_view source, const char* entry, const char* profile);
ComPtr<ID3D11ShaderResourceView> createTexture(ID3D11Device* device, ID3D11DeviceContext* context,
    unsigned width, unsigned height, std::span<const unsigned char> pixels, bool mipmaps);

class D3D11RenderDevice {
public:
    D3D11RenderDevice() = default;
    ~D3D11RenderDevice();
    D3D11RenderDevice(const D3D11RenderDevice&) = delete;
    D3D11RenderDevice& operator=(const D3D11RenderDevice&) = delete;

    bool initialize(std::string_view title, unsigned width, unsigned height,
                    bool offscreen, std::string& error, HWND borrowedWindow = nullptr);
    bool attached() const { return borrowed_; }
    bool pollEvents();
    bool key(unsigned virtualKey) const;
    bool takePress(unsigned virtualKey);
    POINT takeMouseDelta();
    POINT mousePosition() const;
    std::string takeText();
    bool focused() const;
    void setRelativeMouse(bool enabled);
    bool beginFrame(const float clear[4]);
    void present();
    bool captureBmp(const std::filesystem::path& path) const;

    unsigned width() const { return width_; }
    unsigned height() const { return height_; }
    ID3D11Device* device() const { return device_.Get(); }
    ID3D11DeviceContext* context() const { return context_.Get(); }

private:
    static LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void createWindow(std::string_view title);
    void createTargets();
    void resize(unsigned width, unsigned height);
    void accumulateMouse(HRAWINPUT handle);
    bool clipMouse() const;

    HWND window_ = nullptr;
    unsigned width_ = 0;
    unsigned height_ = 0;
    unsigned requestedWidth_ = 0;
    unsigned requestedHeight_ = 0;
    bool close_ = false;
    bool borrowed_ = false;
    bool rawMouse_ = false;
    bool relativeMouse_ = false;
    std::array<bool, 256> keys_{};
    std::array<bool, 256> presses_{};
    POINT mouseDelta_{};
    std::string text_;
    std::unordered_map<HANDLE, POINT> absoluteMousePositions_;

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain> swapChain_;
    ComPtr<ID3D11Texture2D> backBuffer_;
    ComPtr<ID3D11RenderTargetView> target_;
    ComPtr<ID3D11DepthStencilView> depth_;
};

}
