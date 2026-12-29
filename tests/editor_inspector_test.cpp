#include "Inspector.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <tuple>

namespace {
int failures;

void check(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    ++failures;
}

template<class Action>
void rejects(Action action, const char* message) {
    try {
        action();
        check(false, message);
    } catch (const std::exception&) {
    }
}

std::vector<HWND> edits(HWND panel) {
    std::vector<HWND> result;
    EnumChildWindows(panel, [](HWND window, LPARAM data) -> BOOL {
        wchar_t type[16]{};
        GetClassNameW(window, type, 16);
        if (std::wstring_view(type) == L"Edit")
            reinterpret_cast<std::vector<HWND>*>(data)->push_back(window);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    std::sort(result.begin(), result.end(), [](HWND a, HWND b) {
        RECT first{}, second{};
        GetWindowRect(a, &first);
        GetWindowRect(b, &second);
        return std::tie(first.top, first.left) < std::tie(second.top, second.left);
    });
    return result;
}

void enter(HWND field, const wchar_t* value, WPARAM key = VK_RETURN) {
    SetWindowTextW(field, value);
    SendMessageW(field, WM_KEYDOWN, key, 0);
}

void exercisePanel(const editor::Path& assets) {
    using namespace editor;
    struct Window {
        HWND handle = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 400, 600,
                                      nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~Window() { DestroyWindow(handle); }
    } parent;
    check(parent.handle != nullptr, "create a parent for the inspector");
    if (!parent.handle) return;

    Document doc;
    doc.create(assets);
    Json data = {{"entities", {{{"position", {1, 2, 3}}}, {{"position", {4, 5, 6}}}}},
                 {"background", {0.1, 0.2, 0.3}}};
    doc.apply(data, {{Kind::Entity, 0}, {Kind::Entity, 1}});
    std::string diagnostic;
    int updates = 0;
    Inspector panel;
    panel.create(parent.handle, doc, { [&] { ++updates; }, [&](const std::string& value) {
        diagnostic = value;
    }});
    MoveWindow(panel.hwnd(), 0, 0, 400, 600, FALSE);

    auto fields = edits(panel.hwnd());
    check(fields.size() >= 4, "multi-selection exposes the entity transform fields");
    if (fields.size() < 4) return;
    check(GetWindowTextLengthW(fields[0]) == 0, "different X values share a mixed-value field");
    enter(fields[0], L"9");
    check(doc.data["entities"][0]["position"] == Json({9, 2, 3}) &&
          doc.data["entities"][1]["position"] == Json({9, 5, 6}) && updates == 1,
          "editing one mixed component preserves both entities' other coordinates");
    enter(fields[1], L"99", VK_ESCAPE);
    check(doc.data["entities"][0]["position"][1] == 2 && updates == 1,
          "Escape discards the edited value");
    enter(fields[3], L"-1");
    check(diagnostic.find("Size") != std::string::npos && updates == 1,
          "reject a negative size and report the field without changing the document");

    doc.selection.clear();
    panel.refresh();
    fields = edits(panel.hwnd());
    check(fields.size() == 4, "scene background exposes RGBA channels");
    if (fields.size() != 4) return;
    enter(fields[0], L"0.6");
    check(doc.data["background"] == Json({0.6, 0.2, 0.3}), "preserve an RGB array when editing its red channel");
    enter(fields[3], L"0.5");
    check(doc.data["background"] == Json({0.6, 0.2, 0.3, 0.5}), "editing alpha extends existing RGB to RGBA");

    doc.selection = {{Kind::Camera, 0}};
    panel.refresh();
    fields = edits(panel.hwnd());
    check(fields.size() == 6, "camera exposes XYZ, yaw, pitch and FOV");
    if (fields.size() != 6) return;
    enter(fields.back(), L"180");
    check(!doc.data.contains("camera") && diagnostic.find("Field of view") != std::string::npos,
          "reject invalid FOV without creating an omitted camera object");
    enter(fields.back(), L"95");
    check(doc.data["camera"]["fov"] == 95, "editing an omitted camera creates its property");
}
}

int main(int argc, char** argv) {
    using namespace editor::inspector;
    const auto assets = std::filesystem::canonical(argc > 1 ? argv[1] : "../tests/assets");

    check(readDecimal(L" +1.25e2 ") == 125, "accept signed finite decimal with exponent");
    rejects([] { readDecimal(L""); }, "reject empty numeric field");
    rejects([] { readDecimal(L"45deg"); }, "reject trailing text after a number");
    rejects([] { readDecimal(L"nan"); }, "reject NaN");
    rejects([] { readDecimal(L"1e80"); }, "reject values outside the engine float range");
    check(readIndex(L" 4294967295 ") == 4294967295u, "accept the largest unsigned entity ID");
    rejects([] { readIndex(L"-1"); }, "reject negative entity IDs");
    rejects([] { readIndex(L"1.0"); }, "reject a fractional ID spelling");
    rejects([] { readIndex(L"4294967296"); }, "reject an ID above the unsigned limit");

    check(assetPath(assets, assets / "triangle.gltf") == "triangle.gltf",
          "convert a picked asset to a game-relative path");
    check(assetPath(assets, "triangle.gltf") == "triangle.gltf",
          "accept a typed game-relative path");
    rejects([&] { assetPath(assets, "../world_test.cpp"); }, "reject traversal to an existing outside file");
    rejects([&] { assetPath(assets, assets.parent_path() / "world_test.cpp"); },
            "reject a picked file outside the game folder");
    rejects([&] { assetPath(assets, "missing.png"); }, "reject a missing asset");
    rejects([&] { assetPath(assets, "."); }, "reject a directory as an asset");

    exercisePanel(assets);
    return failures == 0 ? 0 : 1;
}
