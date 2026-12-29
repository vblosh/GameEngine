#include "Viewport.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace editor;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool closeVector(Vec a, Vec b) { return (a - b).length() < 0.001f; }

void interaction(const Path& game) {
    struct TestWindow {
        HWND handle = CreateWindowExW(0, L"STATIC", L"Viewport test", WS_OVERLAPPEDWINDOW,
                                      0, 0, 630, 640, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~TestWindow() { if (handle) DestroyWindow(handle); }
    } parent;
    check(parent.handle != nullptr, "create test parent window");

    Document doc;
    doc.create(game);
    doc.apply(Json::parse(R"({
        "entities":[{"name":"south","position":[-2,0,0]},{"name":"north","position":[2,0,0]}],
        "waypoints":[[0,-2,0],[0,2,0]]
    })"), {});
    const Json original = doc.data;
    Viewport view;
    std::string message;
    unsigned updates = 0;
    view.create(parent.handle, doc, {[&] { ++updates; }, [&](const std::string& value) { message = value; }});
    MoveWindow(view.hwnd(), 0, 0, 600, 600, FALSE);
    view.setView(1);
    view.focusSelection();
    const auto mouse = [&](UINT event, int x, int y, WPARAM buttons = 0) {
        SendMessageW(view.hwnd(), event, buttons, MAKELPARAM(x, y));
    };
    const auto click = [&](int x, int y, WPARAM buttons = 0) {
        mouse(WM_LBUTTONDOWN, x, y, MK_LBUTTON | buttons);
        mouse(WM_LBUTTONUP, x, y, buttons);
    };
    click(300, 492);
    click(300, 108, MK_CONTROL);
    check(doc.selection == Selection{{Kind::Entity, 0}, {Kind::Entity, 1}}, "viewport Ctrl-click adds a second entity");

    view.setTool(1);
    const unsigned beforeDrag = updates;
    mouse(WM_LBUTTONDOWN, 350, 300, MK_LBUTTON);
    mouse(WM_MOUSEMOVE, 430, 300, MK_LBUTTON);
    view.refresh();
    check(doc.data == original && updates == beforeDrag, "move preview stays outside the document through refresh");
    mouse(WM_LBUTTONUP, 446, 300);
    check(closeVector(doc.world.entities.at(1).position, {-2, 1, 0}) &&
          closeVector(doc.world.entities.at(2).position, {2, 1, 0}) && updates == beforeDrag + 1,
          "move gizmo applies one snapped offset to both selected entities");
    doc.undo();
    check(doc.data == original, "undo reverts a complete move drag in one step");

    view.setTool(2);
    mouse(WM_LBUTTONDOWN, 349, 251, MK_LBUTTON);
    mouse(WM_MOUSEMOVE, 349, 349, MK_LBUTTON);
    mouse(WM_LBUTTONUP, 349, 349);
    check(closeVector(doc.world.entities.at(1).position, {0, -2, 0}) &&
          closeVector(doc.world.entities.at(2).position, {0, 2, 0}) &&
          closeVector(doc.world.entities.at(2).rotation, {0, 90, 0}), "rotate gizmo uses the group pivot and rotates entity faces");
    doc.undo();
    check(doc.data == original, "undo reverts a complete rotate drag in one step");

    view.setTool(3);
    view.setSnap(0, 15);
    mouse(WM_LBUTTONDOWN, 300, 250, MK_LBUTTON);
    mouse(WM_MOUSEMOVE, 300, 180, MK_LBUTTON);
    mouse(WM_LBUTTONUP, 300, 180);
    check(closeVector(doc.world.entities.at(1).position, {-4, 0, 0}) &&
          closeVector(doc.world.entities.at(2).position, {4, 0, 0}) &&
          closeVector(doc.world.entities.at(2).size, {2, 1, 1}), "scale gizmo adjusts sizes and the group's positions");
    doc.undo();
    check(doc.data == original, "undo reverts a complete scale drag in one step");

    auto rotated = original;
    rotated["entities"][0]["rotation"] = {0, 90, 0};
    doc.apply(rotated, {{Kind::Entity, 0}, {Kind::Entity, 1}});
    // Primary local Y points along negative world X (down on screen).
    mouse(WM_LBUTTONDOWN, 300, 350, MK_LBUTTON);
    mouse(WM_LBUTTONUP, 300, 420);
    check(closeVector(doc.world.entities.at(1).size, {1, 2, 1}) &&
          closeVector(doc.world.entities.at(2).size, {2, 1, 1}) &&
          closeVector(doc.world.entities.at(1).position, {-4, 0, 0}) &&
          closeVector(doc.world.entities.at(2).position, {4, 0, 0}),
          "rotated scale handle must scale group spacing and both boxes along the displayed axis");
    doc.undo();
    check(doc.data == rotated, "rotated group scale is one undo step");
    doc.undo();

    view.setTool(4);
    view.setSnap(1, 15);
    mouse(WM_LBUTTONDOWN, 370, 370, MK_LBUTTON);
    mouse(WM_MOUSEMOVE, 530, 530, MK_LBUTTON);
    mouse(WM_LBUTTONUP, 530, 530);
    mouse(WM_MOUSEMOVE, 530, 430);
    view.refresh();
    check(doc.data == original, "box footprint and height previews preserve the scene until the final click");
    click(530, 430);
    check(doc.world.entities.size() == 3 && closeVector(doc.world.entities.at(3).size, {1, 1, 2}) &&
          closeVector(doc.world.entities.at(3).position, {-1.5f, 1.5f, 1}), "drawing commits a snapped box with extrusion");
    doc.undo();
    check(doc.data == original, "undo removes the drawn box in one step");

    view.setTool(5);
    click(108, 300);
    click(492, 300);
    check(doc.world.edges == std::vector<std::pair<unsigned, unsigned>>{{0, 1}}, "link tool joins the two clicked waypoints");
    click(492, 300);
    click(108, 300);
    check(doc.world.edges.size() == 1 && message == "These waypoints are already linked.", "link tool rejects a reversed duplicate");
    doc.undo();
    check(doc.data == original, "undo removes the waypoint link in one step");
}
}

int main(int argc, char** argv) {
    try {
        using namespace viewport;
        const auto raised = drawBox({3, 5, 1}, {-1, 2, 1}, 4);
        check(closeVector(raised.position, {1, 3.5f, 3}) && closeVector(raised.size, {4, 3, 4}),
              "box drag handles either footprint direction and centers the extrusion");
        const auto lowered = drawBox({0, 0, 2}, {2, 2, 2}, -3);
        check(closeVector(lowered.position, {1, 1, 0.5f}) && closeVector(lowered.size, {2, 2, 3}),
              "negative extrusion keeps dimensions positive and extends below the work plane");

        check(std::abs(snap(-1.6f, 1) + 2.0f) < 0.001f && std::abs(snap(1.6f, 0) - 1.6f) < 0.001f,
              "snapping is symmetric and zero disables it");

        const Vec pivot{2, 2, 3};
        check(closeVector(rotateAround({4, 2, 3}, pivot, {0, 0, 1}, 90), {2, 4, 3}),
              "group yaw rotates positions around the selection pivot");
        check(closeVector(scaleAround({4, 1, 3}, pivot, {2, 1, 1}), {6, 1, 3}),
              "group axis scaling preserves other coordinates");

        ge::Entity box;
        box.size = {5, 1, 2};
        box.rotation = {0, 90, 0};
        check(rayBox({-4, 2, 0}, {1, 0, 0}, box, true).has_value(),
              "visual box picking respects entity yaw");
        check(!rayBox({-4, 2, 0}, {1, 0, 0}, box, false).has_value(),
              "collision box picking uses axis-aligned bounds");
        check(!rayBox({4, 2, 0}, {1, 0, 0}, box, true).has_value(),
              "picking rejects boxes behind the ray origin");
        check(argc == 2, "expected the test assets directory");
        interaction(argv[1]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
