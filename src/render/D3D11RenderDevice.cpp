#include "D3D11RenderDevice.hpp"

#include <hidusage.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace standalone::render {

void check(HRESULT result, const char* operation) {
    if (SUCCEEDED(result)) return;
    char code[16]{};
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(operation) + " failed (" + code + ")");
}

ComPtr<ID3DBlob> compileShader(std::string_view source, const char* entry, const char* profile) {
    ComPtr<ID3DBlob> shader, diagnostics;
    const auto hr = D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, entry, profile,
                               D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
                               0, shader.GetAddressOf(), diagnostics.GetAddressOf());
    if (FAILED(hr) && diagnostics) {
        throw std::runtime_error(std::string(static_cast<const char*>(diagnostics->GetBufferPointer()),
                                             diagnostics->GetBufferSize()));
    }
    check(hr, "D3DCompile");
    return shader;
}

ComPtr<ID3D11ShaderResourceView> createTexture(ID3D11Device* device, ID3D11DeviceContext* context,
        unsigned width, unsigned height, std::span<const unsigned char> pixels, bool mipmaps) {
    if (width == 0 || height == 0 || width > 16384 || height > 16384 ||
        pixels.size() != static_cast<size_t>(width) * height * 4) {
        throw std::runtime_error("Invalid RGBA texture size");
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.ArraySize = 1;
    desc.MipLevels = mipmaps ? 0 : 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = mipmaps ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (mipmaps) {
        desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    }
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    check(device->CreateTexture2D(&desc, mipmaps ? nullptr : &data, texture.GetAddressOf()),
          "Create color texture");
    ComPtr<ID3D11ShaderResourceView> view;
    check(device->CreateShaderResourceView(texture.Get(), nullptr, view.GetAddressOf()),
          "Create color texture view");
    if (mipmaps) {
        context->UpdateSubresource(texture.Get(), 0, nullptr, pixels.data(), width * 4, 0);
        context->GenerateMips(view.Get());
    }
    return view;
}

D3D11RenderDevice::~D3D11RenderDevice() {
    setRelativeMouse(false);
    if (rawMouse_) {
        const RAWINPUTDEVICE mouse{HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_MOUSE, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
    }
    if (context_) context_->ClearState();
    swapChain_.Reset();
    if (window_ && !borrowed_) DestroyWindow(window_);
}

void D3D11RenderDevice::createWindow(std::string_view title) {
    constexpr wchar_t className[] = L"StandaloneEngineD3D11";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = windowProcedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = className;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        throw std::runtime_error("Could not register the game window class");
    }
    const auto titleSize = static_cast<int>(title.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title.data(), titleSize, nullptr, 0);
    std::wstring caption(static_cast<size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title.data(), titleSize, caption.data(), count);
    RECT rect{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    constexpr DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&rect, style, FALSE);
    window_ = CreateWindowExW(0, className, caption.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, this);
    if (!window_) throw std::runtime_error("Could not create the game window");
    const RAWINPUTDEVICE mouse{HID_USAGE_PAGE_GENERIC, HID_USAGE_GENERIC_MOUSE, 0, window_};
    rawMouse_ = RegisterRawInputDevices(&mouse, 1, sizeof(mouse)) != FALSE;
}

bool D3D11RenderDevice::initialize(std::string_view title, unsigned width, unsigned height,
        bool offscreen, std::string& error, HWND borrowedWindow) {
    try {
        if (borrowedWindow) {
            RECT client{};
            if (!GetClientRect(borrowedWindow, &client)) {
                throw std::runtime_error("Invalid editor viewport window");
            }
            width = static_cast<unsigned>(std::max(1L, client.right));
            height = static_cast<unsigned>(std::max(1L, client.bottom));
            window_ = borrowedWindow;
            borrowed_ = true;
        }
        if (width == 0 || height == 0 || width > 16384 || height > 16384) {
            throw std::runtime_error("Invalid renderer dimensions");
        }
        width_ = requestedWidth_ = width;
        height_ = requestedHeight_ = height;
        if (!offscreen && !borrowed_) createWindow(title);

        constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                            D3D_FEATURE_LEVEL_10_0};
        constexpr auto flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        const auto makeDevice = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(nullptr, driver, nullptr, flags, levels, ARRAYSIZE(levels),
                D3D11_SDK_VERSION, device_.ReleaseAndGetAddressOf(), nullptr,
                context_.ReleaseAndGetAddressOf());
        };
        HRESULT hr = makeDevice(D3D_DRIVER_TYPE_HARDWARE);
        if (FAILED(hr)) hr = makeDevice(D3D_DRIVER_TYPE_WARP);
        check(hr, "Create D3D11 device");

        if (window_) {
            ComPtr<IDXGIDevice> dxgiDevice;
            check(device_.As(&dxgiDevice), "Get DXGI device");
            ComPtr<IDXGIAdapter> adapter;
            check(dxgiDevice->GetAdapter(adapter.GetAddressOf()), "Get DXGI adapter");
            ComPtr<IDXGIFactory> factory;
            check(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())), "Get DXGI factory");

            DXGI_SWAP_CHAIN_DESC desc{};
            desc.BufferCount = 1;
            desc.BufferDesc.Width = width_;
            desc.BufferDesc.Height = height_;
            desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.OutputWindow = window_;
            desc.SampleDesc.Count = 1;
            desc.Windowed = TRUE;
            desc.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;
            check(factory->CreateSwapChain(device_.Get(), &desc, swapChain_.GetAddressOf()),
                  "Create window swap chain");
            factory->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER |
                (borrowed_ ? DXGI_MWA_NO_WINDOW_CHANGES : 0));
        }

        createTargets();
        if (window_ && !borrowed_) ShowWindow(window_, SW_SHOW);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

void D3D11RenderDevice::createTargets() {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width_;
    desc.Height = height_;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (swapChain_) {
        check(swapChain_->GetBuffer(0, IID_PPV_ARGS(backBuffer_.GetAddressOf())), "Get back buffer");
    } else {
        check(device_->CreateTexture2D(&desc, nullptr, backBuffer_.GetAddressOf()),
              "Create offscreen color buffer");
    }
    check(device_->CreateRenderTargetView(backBuffer_.Get(), nullptr, target_.GetAddressOf()),
          "Create render target view");

    desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depthTexture;
    check(device_->CreateTexture2D(&desc, nullptr, depthTexture.GetAddressOf()), "Create depth buffer");
    check(device_->CreateDepthStencilView(depthTexture.Get(), nullptr, depth_.GetAddressOf()),
          "Create depth stencil view");
}

void D3D11RenderDevice::resize(unsigned width, unsigned height) {
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    target_.Reset();
    depth_.Reset();
    backBuffer_.Reset();
    check(swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0), "Resize window swap chain");
    width_ = width;
    height_ = height;
    createTargets();
}

LRESULT CALLBACK D3D11RenderDevice::windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* params = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(params->lpCreateParams));
    }
    auto* self = reinterpret_cast<D3D11RenderDevice*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CLOSE:
        self->close_ = true;
        return 0;
    case WM_KILLFOCUS:
    case WM_CANCELMODE:
        self->setRelativeMouse(false);
        self->keys_.fill(false);
        self->presses_.fill(false);
        self->text_.clear();
        break;
    case WM_WINDOWPOSCHANGED:
        if (self->relativeMouse_ && !self->clipMouse()) self->setRelativeMouse(false);
        break;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            self->requestedWidth_ = LOWORD(lParam);
            self->requestedHeight_ = HIWORD(lParam);
        }
        return 0;
    case WM_INPUT:
        if (self->relativeMouse_ && GET_RAWINPUT_CODE_WPARAM(wParam) == RIM_INPUT) {
            self->accumulateMouse(reinterpret_cast<HRAWINPUT>(lParam));
        }
        break; // DefWindowProc cleans up foreground raw input.
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN: {
        const auto button = message == WM_LBUTTONDOWN ? VK_LBUTTON :
                            message == WM_RBUTTONDOWN ? VK_RBUTTON : VK_MBUTTON;
        self->presses_[button] = self->keys_[button] = true;
        break;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP: {
        const auto button = message == WM_LBUTTONUP ? VK_LBUTTON :
                            message == WM_RBUTTONUP ? VK_RBUTTON : VK_MBUTTON;
        self->keys_[button] = false;
        break;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wParam < self->keys_.size()) {
            if ((lParam & (1L << 30)) == 0) self->presses_[wParam] = true;
            self->keys_[wParam] = true;
        }
        if (message == WM_KEYDOWN) return 0;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wParam < self->keys_.size()) self->keys_[wParam] = false;
        if (message == WM_KEYUP) return 0;
        break;
    case WM_CHAR:
        if (!self->relativeMouse_ && self->text_.size() < 128 &&
            (wParam == '\b' || (wParam >= 32 && wParam <= 126))) {
            self->text_.append(std::min<size_t>(LOWORD(lParam), 128 - self->text_.size()),
                               static_cast<char>(wParam));
        }
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool D3D11RenderDevice::pollEvents() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            close_ = true;
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (swapChain_ && requestedWidth_ && requestedHeight_ &&
        (width_ != requestedWidth_ || height_ != requestedHeight_)) {
        resize(requestedWidth_, requestedHeight_);
    }
    return !close_;
}

bool D3D11RenderDevice::key(unsigned virtualKey) const {
    if (virtualKey >= keys_.size()) return false;
    if (virtualKey == VK_LBUTTON || virtualKey == VK_RBUTTON || virtualKey == VK_MBUTTON) {
        return focused() && (GetAsyncKeyState(static_cast<int>(virtualKey)) & 0x8000) != 0;
    }
    return keys_[virtualKey];
}

bool D3D11RenderDevice::takePress(unsigned virtualKey) {
    return virtualKey < presses_.size() && std::exchange(presses_[virtualKey], false);
}

bool D3D11RenderDevice::focused() const {
    return window_ && GetFocus() == window_ && GetForegroundWindow() == window_;
}

POINT D3D11RenderDevice::mousePosition() const {
    POINT position{};
    if (window_ && GetCursorPos(&position) && ScreenToClient(window_, &position)) return position;
    return {-1, -1};
}

std::string D3D11RenderDevice::takeText() {
    return std::exchange(text_, {});
}

void D3D11RenderDevice::accumulateMouse(HRAWINPUT handle) {
    RAWINPUT input{};
    UINT bytes = sizeof(input);
    if (GetRawInputData(handle, RID_INPUT, &input, &bytes, sizeof(RAWINPUTHEADER)) != sizeof(input) ||
        input.header.dwType != RIM_TYPEMOUSE) return;

    const RAWMOUSE& mouse = input.data.mouse;
    if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
        mouseDelta_.x += mouse.lLastX;
        mouseDelta_.y += mouse.lLastY;
        return;
    }
    const bool virtualDesktop = (mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
    const int width = GetSystemMetrics(virtualDesktop ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
    const int height = GetSystemMetrics(virtualDesktop ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
    const POINT point{MulDiv(mouse.lLastX, width, 65535), MulDiv(mouse.lLastY, height, 65535)};
    auto [previous, first] = absoluteMousePositions_.try_emplace(input.header.hDevice, point);
    if (!first) {
        mouseDelta_.x += point.x - previous->second.x;
        mouseDelta_.y += point.y - previous->second.y;
        previous->second = point;
    }
}

bool D3D11RenderDevice::clipMouse() const {
    RECT client{};
    if (!focused() || IsIconic(window_) || !GetClientRect(window_, &client) || IsRectEmpty(&client)) return false;
    POINT first{client.left, client.top}, last{client.right, client.bottom};
    if (!ClientToScreen(window_, &first) || !ClientToScreen(window_, &last)) return false;
    const RECT screen{first.x, first.y, last.x, last.y};
    return ClipCursor(&screen) != FALSE;
}

void D3D11RenderDevice::setRelativeMouse(bool enabled) {
    enabled = enabled && rawMouse_ && focused();
    if (enabled == relativeMouse_) return;
    mouseDelta_ = {};
    absoluteMousePositions_.clear();
    if (enabled) {
        if (!clipMouse()) return;
        ShowCursor(FALSE);
    } else {
        ClipCursor(nullptr);
        ShowCursor(TRUE);
    }
    relativeMouse_ = enabled;
}

POINT D3D11RenderDevice::takeMouseDelta() {
    return std::exchange(mouseDelta_, POINT{});
}

bool D3D11RenderDevice::beginFrame(const float clear[4]) {
    if (borrowed_) {
        RECT client{};
        if (!GetClientRect(window_, &client) || IsRectEmpty(&client)) return false;
        const auto width = static_cast<unsigned>(client.right);
        const auto height = static_cast<unsigned>(client.bottom);
        if (width != width_ || height != height_) resize(width, height);
    }
    context_->ClearRenderTargetView(target_.Get(), clear);
    context_->ClearDepthStencilView(depth_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    context_->OMSetRenderTargets(1, target_.GetAddressOf(), depth_.Get());
    const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width_),
                                  static_cast<float>(height_), 0.0f, 1.0f};
    context_->RSSetViewports(1, &viewport);
    return true;
}

void D3D11RenderDevice::present() {
    if (swapChain_) check(swapChain_->Present(1, 0), "Present frame");
}

bool D3D11RenderDevice::captureBmp(const std::filesystem::path& path) const {
    if (!backBuffer_) return false;
    D3D11_TEXTURE2D_DESC desc{};
    backBuffer_->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return false;
    context_->CopyResource(staging.Get(), backBuffer_.Get());

    const size_t rowSize = static_cast<size_t>(desc.Width) * 4;
    std::vector<unsigned char> bgra(rowSize * desc.Height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
    for (unsigned y = 0; y < desc.Height; ++y) {
        const auto* rgba = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch;
        auto* row = bgra.data() + y * rowSize;
        for (size_t x = 0; x < rowSize; x += 4) {
            row[x] = rgba[x + 2];
            row[x + 1] = rgba[x + 1];
            row[x + 2] = rgba[x];
            row[x + 3] = 255;
        }
    }
    context_->Unmap(staging.Get(), 0);

    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(bgra.size());
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(desc.Width);
    info.biHeight = -static_cast<LONG>(desc.Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(bgra.data()), static_cast<std::streamsize>(bgra.size()));
    return static_cast<bool>(out);
}

}
