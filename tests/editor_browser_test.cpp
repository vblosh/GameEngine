#include "Browser.hpp"
#include "Viewport.hpp"

#include <commctrl.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace editor;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixtures {
    Path root = std::filesystem::temp_directory_path() /
        ("editor-browser-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 640, 480,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

    Fixtures() {
        check(parent != nullptr, "create test parent window");
        std::filesystem::create_directories(root / "assets");
        const auto files = Path(__FILE__).parent_path() / "assets";
        std::filesystem::copy_file(files / "triangle.glb", root / "assets" / "triangle.GLB");
        std::filesystem::copy_file(files / "red.png", root / "assets" / L"écran.png");
        std::ofstream(root / "assets" / "ignore.lua") << "";
    }

    ~Fixtures() {
        DestroyWindow(parent);
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

std::wstring itemText(HWND list, int index) {
    const LRESULT length = SendMessageW(list, LB_GETTEXTLEN, index, 0);
    check(length != LB_ERR, "read asset label length");
    std::wstring name(static_cast<size_t>(length) + 1, L'\0');
    SendMessageW(list, LB_GETTEXT, index, reinterpret_cast<LPARAM>(name.data()));
    name.resize(static_cast<size_t>(length));
    return name;
}

void activate(HWND panel, HWND list, int index) {
    SendMessageW(list, LB_SETCURSEL, index, 0);
    SendMessageW(panel, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(list), LBN_DBLCLK),
                 reinterpret_cast<LPARAM>(list));
}

LPARAM itemPoint(HWND tree, HTREEITEM item) {
    RECT rect{};
    check(TreeView_GetItemRect(tree, item, &rect, TRUE) != FALSE, "locate scene tree item");
    return MAKELPARAM((rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
}

void checkPrint(HWND pane) {
    constexpr int width = 400, height = 280;
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(bitmap.bmiHeader);
    bitmap.bmiHeader.biWidth = width;
    bitmap.bmiHeader.biHeight = -height;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    const HDC dc = CreateCompatibleDC(nullptr);
    const HBITMAP image = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &bits, nullptr, 0);
    check(dc && image && bits, "create browser capture bitmap");
    const auto previous = SelectObject(dc, image);
    SendMessageW(pane, WM_PRINT, reinterpret_cast<WPARAM>(dc),
                 PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
    const bool backgroundPainted = GetPixel(dc, 1, 5) == RGB(31, 35, 43);
    bool headerPainted = false, rowsPainted = false;
    for (int y = 8; y < 31; ++y) {
        for (int x = 10; x < 60; ++x) {
            const auto color = GetPixel(dc, x, y);
            headerPainted |= color != CLR_INVALID && GetGValue(color) >= 120 && GetBValue(color) > GetRValue(color);
        }
    }
    for (int y = 38; y < 145; ++y) {
        for (int x = 30; x < 90; ++x) {
            const auto color = GetPixel(dc, x, y);
            rowsPainted |= color != CLR_INVALID && GetRValue(color) >= 150 && GetGValue(color) >= 150;
        }
    }
    SelectObject(dc, previous);
    DeleteObject(image);
    DeleteDC(dc);
    check(backgroundPainted, "WM_PRINT paints pane background");
    check(headerPainted, "WM_PRINT paints browser header");
    check(rowsPainted, "WM_PRINT paints browser rows");
}

void refreshViewport(const Fixtures& fixture) {
    const auto files = Path(__FILE__).parent_path() / "assets";
    const auto dir = fixture.root / "replacement";
    std::filesystem::create_directories(dir);
    std::filesystem::copy_file(files / "red.png", dir / "red.png");
    std::filesystem::copy_file(files / "triangle.gltf", dir / "object.gltf");
    std::ofstream(dir / "scene.json") << R"({
        "camera":{"position":[0,0,0]},
        "entities":[{"texture":"red.png","position":[0,0,0],"size":[3,3,1]},
                    {"mesh":"object.gltf","position":[-5,2,-3]}]})";
    Document doc;
    doc.open(dir, "scene.json");
    Viewport view;
    Browser browser;
    view.create(fixture.parent, doc, {});
    MoveWindow(view.hwnd(), 0, 0, 400, 400, FALSE);
    view.setView(1);
    view.overlay(0, false);
    view.focusSelection();
    browser.create(fixture.parent, doc, {[&]{ view.refresh(); }, {}}, []{}, []{return Vec{};});
    const auto button = FindWindowExW(browser.assets(), nullptr, L"BUTTON", L"Refresh");
    const auto capture = [&] {
        check(view.capture(dir / "frame.bmp"), "capture asset refresh");
        std::ifstream input(dir / "frame.bmp", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    const auto red = capture();
    std::filesystem::copy_file(files / "blue.jpg", dir / "red.png", std::filesystem::copy_options::overwrite_existing);
    SendMessageW(button, BM_CLICK, 0, 0);
    const auto blue = capture();
    const size_t sample = 54 + 4 * (230 * 400 + 230);
    check(red.size() > sample + 2 && blue.size() == red.size() &&
          (unsigned char)red[sample + 2] > (unsigned char)red[sample] &&
          (unsigned char)blue[sample] > (unsigned char)blue[sample + 2],
          "Refresh must update the rendered texture at an unchanged path");
    std::filesystem::copy_file(files / "red.png", dir / "red.png", std::filesystem::copy_options::overwrite_existing);
    doc.open(dir, "scene.json");
    view.refresh();
    check(capture() == red, "same-path reopen must reload textures");
    view.setView(2);
    view.focusSelection();
    const auto pick = [&] {
        SendMessageW(view.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(240, 180));
        SendMessageW(view.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(240, 180));
    };
    pick();
    check(doc.selection == Selection{{Kind::Entity, 1}}, "pick original mesh bounds");
    Json model = Json::parse(std::ifstream(dir / "object.gltf"));
    model["nodes"][0]["translation"][0] = 10;
    std::ofstream(dir / "object.gltf") << model.dump();
    SendMessageW(button, BM_CLICK, 0, 0);
    pick();
    check(doc.selection == Selection{{Kind::Entity, 0}}, "pick through the old bounds after replacing geometry");
    check(!doc.dirty(), "asset refresh does not edit the scene");
}

void exerciseBrowser(const Fixtures& fixture) {
    Browser browser;
    Document doc;
    doc.root = fixture.root;
    int calls = 0;
    int focusCalls = 0;
    std::string diagnostic;
    browser.create(fixture.parent, doc, {[&] { ++calls; }, [&](const std::string& msg) { diagnostic = msg; }},
                   [&] { ++focusCalls; }, [] { return Vec{3, 5, 7}; });
    check(browser.tree() && browser.assets(), "create both browser panes");
    MoveWindow(browser.tree(), 0, 0, 220, 280, FALSE);
    MoveWindow(browser.assets(), 220, 0, 400, 180, FALSE);

    const HWND list = FindWindowExW(browser.assets(), nullptr, L"LISTBOX", nullptr);
    const HWND assetFilter = FindWindowExW(browser.assets(), nullptr, L"EDIT", nullptr);
    check(list && assetFilter, "create asset list and search");
    check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 2, "scan supported assets recursively");
    const auto meshIndex = itemText(list, 0).find(L"triangle.GLB") != std::wstring::npos ? 0 : 1;
    activate(browser.assets(), list, meshIndex);
    check(diagnostic.empty(), diagnostic.c_str());
    check(calls == 1 && doc.selection == Selection{{Kind::Entity, 0}}, "add and select mesh entity");
    check(doc.data["entities"][0]["position"] == Json({3, 5, 7}), "place the new mesh at supplied position");
    check(doc.data["entities"][0]["mesh"] == "assets/triangle.GLB", "store mesh game-relative path");

    SetWindowTextW(assetFilter, L"ÉCRAN");
    check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 1 && itemText(list, 0).find(L"écran.png") != std::wstring::npos,
          "filter assets without case sensitivity");
    activate(browser.assets(), list, 0);
    check(diagnostic.empty(), diagnostic.c_str());
    check(calls == 2 && doc.data["entities"][0]["texture"] == "assets/écran.png",
          "assign selected texture with UTF-8 path");
    doc.undo();
    check(!doc.data["entities"][0].contains("texture"), "undo texture assignment");
    browser.refresh();
    check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 1, "preserve filter during scene refresh");

    const HWND tree = FindWindowExW(browser.tree(), nullptr, WC_TREEVIEWW, nullptr);
    const HWND sceneFilter = FindWindowExW(browser.tree(), nullptr, L"EDIT", nullptr);
    check(tree && sceneFilter, "create scene tree and search");
    const auto root = TreeView_GetRoot(tree);
    const auto camera = TreeView_GetChild(tree, root);
    check(root && camera, "display scene root and camera");
    const auto entities = TreeView_GetNextSibling(tree, camera);
    check(entities && TreeView_GetChild(tree, entities), "display entities as a scene branch");
    check((TreeView_GetItemState(tree, entities, TVIS_EXPANDED) & TVIS_EXPANDED) != 0,
          "expand populated scene branch by default");
    TreeView_Expand(tree, entities, TVE_COLLAPSE);
    check(!(TreeView_GetItemState(tree, entities, TVIS_EXPANDED) & TVIS_EXPANDED),
          "collapse scene branch");
    SetWindowTextW(sceneFilter, L"no matching object");
    check(TreeView_GetCount(tree) == 1, "scene search hides unmatched branches");
    SetWindowTextW(sceneFilter, L"");
    const auto newCamera = TreeView_GetChild(tree, TreeView_GetRoot(tree));
    const auto newEntities = TreeView_GetNextSibling(tree, newCamera);
    check(!(TreeView_GetItemState(tree, newEntities, TVIS_EXPANDED) & TVIS_EXPANDED),
          "restore group expansion after search");
    TreeView_SelectItem(tree, newCamera);
    check(doc.selection == Selection{{Kind::Camera, 0}}, "tree selection updates document");
    TreeView_Expand(tree, newEntities, TVE_EXPAND);
    const auto entity = TreeView_GetChild(tree, newEntities);
    const LPARAM point = itemPoint(tree, entity);
    SendMessageW(tree, WM_LBUTTONDOWN, MK_CONTROL, point);
    check(doc.selection == Selection{{Kind::Camera, 0}, {Kind::Entity, 0}}, "Ctrl-click adds to selection");
    SendMessageW(tree, WM_LBUTTONDOWN, MK_CONTROL, point);
    check(doc.selection == Selection{{Kind::Camera, 0}}, "Ctrl-click removes from selection");
    SendMessageW(tree, WM_LBUTTONDOWN, 0, point);
    SendMessageW(tree, WM_LBUTTONDBLCLK, 0, point);
    check(focusCalls == 1 && doc.selection == Selection{{Kind::Entity, 0}}, "double-click focuses the entity");

    SetWindowTextW(assetFilter, L"");
    std::filesystem::copy_file(fixture.root / "assets" / L"écran.png", fixture.root / "added.png");
    const HWND button = FindWindowExW(browser.assets(), nullptr, L"BUTTON", L"Refresh");
    check(button != nullptr, "create asset refresh button");
    const auto cache = doc.world.meshes;
    const auto original = doc.data;
    const auto selection = doc.selection;
    const auto mesh = cache->get("assets/triangle.GLB");
    std::filesystem::copy_file(Path(__FILE__).parent_path().parent_path() / "games/Arena/models/soldier.glb",
        fixture.root / "assets/triangle.GLB", std::filesystem::copy_options::overwrite_existing);
    SendMessageW(button, BM_CLICK, 0, 0);
    check(doc.world.meshes != cache, "Refresh must discard cached assets, even when filenames are unchanged");
    check(doc.data == original && doc.selection == selection, "asset refresh keeps edits and selection");
    check(doc.world.entities.at(1).animator && doc.world.meshes->get("assets/triangle.GLB") != mesh,
          "refresh must rebuild the bind pose for the replaced asset");
    check(SendMessageW(list, LB_GETCOUNT, 0, 0) == 3, "refresh discovers newly added assets");
    auto scene = doc.data;
    scene["lights"] = Json::array({Json::object()});
    scene["waypoints"] = {{0, 0, 0}, {1, 0, 0}};
    scene["edges"] = {{0, 1}};
    doc.apply(scene, {});
    browser.refresh();
    for (auto query : {L"Waypoint 0", L"Edge 0  (0 → 1)", L"Light 0"}) {
        SetWindowTextW(sceneFilter, query);
        check(TreeView_GetCount(tree) == 3, "tree labels must match zero-based inspector and edge indices");
    }
    SetWindowTextW(sceneFilter, L"");
    checkPrint(browser.tree());
    checkPrint(browser.assets());
}
}

int main() {
    try {
        const Fixtures fixture;
        refreshViewport(Fixtures{});
        exerciseBrowser(fixture);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
