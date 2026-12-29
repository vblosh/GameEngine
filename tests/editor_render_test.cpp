#include "Engine.hpp"

#include <windows.h>

#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {

constexpr int width = 128, height = 96;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void positionIs(ge::Vec actual, ge::Vec expected, const char* message) {
    require((actual - expected).length() < 0.001f, message);
}

struct Capture {
    ge::Path path = std::filesystem::current_path() / "standalone-editor-render-test.bmp";
    BITMAPINFOHEADER info{};
    std::vector<unsigned char> data;

    ~Capture() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }

    void read(const ge::Renderer& renderer, int w, int h) {
        require(renderer.captureBmp(path), "Could not capture editor viewport");
        std::ifstream bmp(path, std::ios::binary);
        bmp.seekg(sizeof(BITMAPFILEHEADER));
        bmp.read(reinterpret_cast<char*>(&info), sizeof(info));
        require(info.biWidth == w && info.biHeight == -h && info.biBitCount == 32,
                "Captured viewport did not use the current size");
        data.resize(static_cast<size_t>(w) * h * 4);
        require(static_cast<bool>(bmp.read(reinterpret_cast<char*>(data.data()), data.size())),
                "Could not read viewport pixels");
    }

    std::array<int, 3> pixel(int x, int y) const {
        const auto i = (static_cast<size_t>(y) * info.biWidth + x) * 4;
        return {data[i + 2], data[i + 1], data[i]};
    }
};

struct Window {
    HWND handle;
    ~Window() { DestroyWindow(handle); }
};

void checkBorrowedWindow(const ge::Path& assets, const ge::World& world, const ge::View& view,
                         Capture& capture) {
    const Window parent{CreateWindowExW(0, L"STATIC", L"Editor render test", WS_OVERLAPPEDWINDOW,
        0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr)};
    require(parent.handle != nullptr, "Could not create the test viewport parent");
    const Window child{CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | WS_VISIBLE,
        0, 0, width, height, parent.handle, nullptr, GetModuleHandleW(nullptr), nullptr)};
    require(child.handle != nullptr, "Could not create the test viewport child");

    {
        ge::Renderer renderer;
        renderer.attach(assets, child.handle);
        renderer.drawView(world, view, {});
        capture.read(renderer, width, height);

        constexpr UINT editorMessage = WM_APP + 1;
        require(PostMessageW(child.handle, editorMessage, 0, 0) != FALSE,
                "Could not post a test message to the borrowed viewport");
        ge::Input input;
        renderer.poll(input);
        MSG pending{};
        require(PeekMessageW(&pending, child.handle, editorMessage, editorMessage, PM_REMOVE) != FALSE,
                "Renderer drained the message queue for its borrowed window");

        require(SetWindowPos(child.handle, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOZORDER) != FALSE,
                "Could not collapse the test viewport");
        renderer.drawView(world, view, {});

        constexpr int resizedWidth = 212, resizedHeight = 120;
        require(SetWindowPos(child.handle, nullptr, 0, 0, resizedWidth, resizedHeight,
                             SWP_NOMOVE | SWP_NOZORDER) != FALSE, "Could not resize the test viewport");
        renderer.drawView(world, view, {});
        capture.read(renderer, resizedWidth, resizedHeight);
    }
    require(IsWindow(child.handle) != FALSE, "Renderer destroyed its borrowed window");
}

}

int main() try {
    const ge::View top{{{0, 0, 10}, 0, -90, 80}, {1, 0, 0}, 16};
    const ge::Vec center{3, 4, 0};
    const ge::Vec projected = ge::project(top, center, width, height);
    positionIs(projected, {96, 24, 10}, "Top view projected to the wrong orientation or scale");
    positionIs(ge::project(top, {3, 4, 2}, width, height), {96, 24, 8},
               "Top view pitch must point exactly down");
    positionIs(ge::unproject(top, projected, width, height), center, "Top view did not round-trip");

    const ge::View perspective{{{-2, 3, 1}, -37, 17, 74}};
    const ge::Vec point{7, -3, 4};
    positionIs(ge::unproject(perspective, ge::project(perspective, point, width, height), width, height),
               point, "Perspective did not round-trip");

    ge::World world;
    world.background = {0, 0, 0, 1};
    ge::Entity box;
    box.position = center;
    box.size = {2, 2, 1};
    box.color = {0, 1, 0, 1};
    world.entities.emplace(1, box);
    box.mesh = "missing-editor-model.gltf";
    box.color = {0, 0, 0, 1};
    box.position = {-2, -3, 0};
    world.entities.emplace(2, box);
    box.mesh.clear();
    box.texture = "missing-editor-texture.png";
    box.position = {0, 0, 0};
    world.entities.emplace(3, box);

    const auto assets = ge::Path(__FILE__).parent_path() / "assets";
    ge::Renderer renderer;
    renderer.open(assets, "Editor render test", width, height, true);
    const std::vector<ge::Draw> overlay{
        {ge::Draw::Image, 3, 3, 10, 10, 1, {}, box.texture}};
    renderer.drawView(world, top, overlay);
    Capture capture;
    capture.read(renderer, width, height);
    require(capture.pixel(96, 24)[1] > 100, "Top view projection did not match rendered geometry");
    const auto visible = [&](int x, int y) { return capture.pixel(x, y) != std::array{0, 0, 0}; };
    require(visible(40, 64), "Missing mesh did not render a placeholder");
    require(visible(64, 48), "Missing texture did not render a placeholder");
    require(visible(5, 5), "Missing overlay image did not render a placeholder");
    require(renderer.warnings().size() == 2, "Missing asset warnings are absent or duplicated");

    bool threw = false;
    try {
        renderer.draw(world, {});
    } catch (const std::exception&) {
        threw = true;
    }
    require(threw, "Gameplay rendering did not report the missing asset as an error");

    world.entities.erase(2);
    world.entities.erase(3);
    renderer.drawView(world, top, {});
    require(renderer.warnings().empty(), "Warnings survived after the invalid asset references were removed");
    checkBorrowedWindow(assets, world, top, capture);
    return 0;
} catch (const std::exception& exception) {
    std::cerr << exception.what() << '\n';
    return 1;
}
