#pragma once

#include "Editor.hpp"

#include <windows.h>

namespace editor {

namespace viewport {
float snap(float value, float step);
ge::Entity drawBox(Vec begin, Vec end, float height);
Vec rotateAround(Vec point, Vec pivot, Vec axis, float degrees);
Vec scaleAround(Vec point, Vec pivot, Vec scale);
std::optional<float> rayBox(Vec origin, Vec direction, const ge::Entity& box, bool rotated);
}

class Viewport {
    struct Impl;
    std::unique_ptr<Impl> p;
public:
    Viewport();
    ~Viewport();
    void create(HWND parent, Document& doc, Hooks hooks);
    HWND hwnd() const;
    void refresh();
    bool capture(const Path& bmp);
    void focusSelection();
    Vec placement() const;
    void setView(int mode); // perspective, top, front, side
    void setTool(int mode); // select, move, rotate, scale, box, link
    void setSnap(float distance, float angle); // zero disables snapping
    void overlay(int index, bool on); // grid, collision, lights, helpers, navigation
};

}
