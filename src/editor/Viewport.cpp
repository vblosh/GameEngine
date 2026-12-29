#include "Viewport.hpp"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace editor {
namespace {

constexpr float pi = std::numbers::pi_v<float>;
constexpr float minimumSize = 0.02f;
constexpr float nearDepth = 0.04f;
constexpr float rayLength = 10000.0f;
constexpr Vec axes[]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
constexpr ge::Color axisColors[]{{1, 0.3f, 0.32f, 1}, {0.4f, 0.95f, 0.46f, 1}, {0.36f, 0.68f, 1, 1}};
constexpr ge::Color selectedColor{1, 0.73f, 0.25f, 1};
constexpr ge::Color lightColor{1, 0.91f, 0.48f, 1};
constexpr ge::Color navigationColor{0.25f, 0.86f, 0.78f, 1};
constexpr ge::Color cameraColor{0.43f, 0.77f, 1, 1};
constexpr ge::Color ghostColor{0.67f, 0.64f, 0.84f, 0.85f};
constexpr wchar_t windowClass[] = L"StandaloneEngineEditorViewport";

enum class ViewMode { Perspective, Top, Front, Side };
enum class Tool { Select, Translate, Rotate, Scale, Box, Link };
enum class Gesture { None, Look, Pan, Transform, Footprint, Height };

float radians(float degrees) { return degrees * (pi / 180); }
float degrees(float radians) { return radians * (180 / pi); }

Vec direction(float yaw, float pitch) {
    const float h = radians(yaw), v = radians(pitch);
    return {std::cos(v) * std::cos(h), std::cos(v) * std::sin(h), std::sin(v)};
}

Vec rotated(Vec vector, Vec axis, float angle) {
    const float sine = std::sin(angle), cosine = std::cos(angle);
    return vector * cosine + axis.cross(vector) * sine + axis * (axis.dot(vector) * (1 - cosine));
}

Vec visualRotation(Vec v, Vec angles) {
    v = rotated(v, axes[0], radians(angles.z));
    v = rotated(v, axes[1], radians(-angles.x));
    return rotated(v, axes[2], radians(angles.y));
}

Vec combineRotation(Vec angles, Vec axis, float angle) {
    const float rotation = radians(angle);
    const Vec forward = rotated(visualRotation(axes[0], angles), axis, rotation);
    const Vec right = rotated(visualRotation(axes[1], angles), axis, rotation);
    const Vec up = rotated(visualRotation(axes[2], angles), axis, rotation);
    const float horizontal = std::hypot(forward.x, forward.y);
    const float pitch = degrees(std::atan2(forward.z, horizontal));
    if (horizontal < 1e-5f) return {pitch, degrees(std::atan2(-right.x, right.y)), 0};
    return {pitch, degrees(std::atan2(forward.y, forward.x)), degrees(std::atan2(right.z, up.z))};
}

bool differs(Vec a, Vec b) { return a.x != b.x || a.y != b.y || a.z != b.z; }
Json jsonVector(Vec v) { return Json::array({v.x, v.y, v.z}); }

const ge::Entity* entity(const ge::World& world, size_t index) {
    if (index >= world.entities.size()) return nullptr;
    const auto found = world.entities.find(static_cast<ge::Id>(index + 1));
    return found == world.entities.end() ? nullptr : &found->second;
}

std::optional<Vec> position(const ge::World& world, Ref ref) {
    switch (ref.kind) {
    case Kind::Camera: return world.camera.position;
    case Kind::Entity:
        if (const auto* object = entity(world, ref.index)) return object->position;
        break;
    case Kind::Light:
        if (ref.index < world.lights.size()) return world.lights[ref.index].position;
        break;
    case Kind::Waypoint:
        if (ref.index < world.waypoints.size()) return world.waypoints[ref.index];
        break;
    case Kind::Edge:
    case Kind::Scene: break;
    }
    return {};
}

bool contains(const Selection& selection, Ref ref) {
    return std::find(selection.begin(), selection.end(), ref) != selection.end();
}

Vec pixel(Vec v) { return {v.x, v.y, 0}; }

float distanceToSegment(Vec mouse, Vec a, Vec b) {
    const Vec span = pixel(b - a);
    const Vec offset = pixel(mouse - a);
    const float lengthSquared = span.dot(span);
    const float t = lengthSquared > 1e-5f ? std::clamp(offset.dot(span) / lengthSquared, 0.0f, 1.0f) : 0;
    return (offset - span * t).length();
}

struct Ray { Vec origin, direction; };

std::optional<Vec> intersect(Ray ray, Vec point, Vec normal) {
    const float cosine = normal.dot(ray.direction);
    if (std::abs(cosine) < 1e-5f) return {};
    const float distance = normal.dot(point - ray.origin) / cosine;
    if (distance < 0 || distance > rayLength) return {};
    return ray.origin + ray.direction * distance;
}

float component(Vec v, int axis) { return std::array{v.x, v.y, v.z}[axis]; }

std::array<Vec, 8> boxCorners(const ge::Entity& object, bool rotate) {
    std::array<Vec, 8> corners;
    for (size_t i = 0; i < corners.size(); ++i) {
        const Vec offset{object.size.x * (i & 1 ? 0.5f : -0.5f),
                         object.size.y * (i & 2 ? 0.5f : -0.5f),
                         object.size.z * (i & 4 ? 0.5f : -0.5f)};
        corners[i] = object.position + (rotate ? visualRotation(offset, object.rotation) : offset);
    }
    return corners;
}

struct Wire {
    const ge::View& view;
    int width, height;
    std::vector<ge::Draw> draws;

    Vec project(Vec point) const { return ge::project(view, point, width, height); }

    void line(Vec a, Vec b, ge::Color color, float thickness = 1) {
        Vec first = project(a), second = project(b);
        if (first.z < nearDepth && second.z < nearDepth) return;
        if (first.z < nearDepth) first = project(a + (b - a) * ((nearDepth - first.z) / (second.z - first.z)));
        if (second.z < nearDepth) second = project(b + (a - b) * ((nearDepth - second.z) / (first.z - second.z)));
        draws.push_back({ge::Draw::Line, first.x, first.y, second.x, second.y, thickness, color, {}});
    }

    void box(const ge::Entity& object, bool rotate, ge::Color color, float thickness = 1) {
        const auto corners = boxCorners(object, rotate);
        for (size_t i = 0; i < corners.size(); ++i)
            for (const size_t edge : {1, 2, 4})
                if (!(i & edge)) line(corners[i], corners[i | edge], color, thickness);
    }

    void screenLine(Vec a, Vec b, ge::Color color, float thickness = 1) {
        draws.push_back({ge::Draw::Line, a.x, a.y, b.x, b.y, thickness, color, {}});
    }

    void marker(Vec world, ge::Color color, bool diamond, bool selected) {
        const Vec p = project(world);
        if (p.z < nearDepth) return;
        const float radius = selected ? 8.0f : 5.0f;
        if (diamond) {
            const Vec left{p.x - radius, p.y}, right{p.x + radius, p.y};
            const Vec top{p.x, p.y - radius}, bottom{p.x, p.y + radius};
            screenLine(left, top, color, 2);
            screenLine(top, right, color, 2);
            screenLine(right, bottom, color, 2);
            screenLine(bottom, left, color, 2);
        } else {
            screenLine({p.x - radius, p.y}, {p.x + radius, p.y}, color, 2);
            screenLine({p.x, p.y - radius}, {p.x, p.y + radius}, color, 2);
        }
    }
};

template<typename DrawSegment>
void ring(Vec center, Vec u, Vec v, float radius, DrawSegment segment) {
    constexpr int steps = 48;
    Vec last = center + u * radius;
    for (int i = 1; i <= steps; ++i) {
        const float angle = 2 * pi * i / steps;
        const Vec next = center + (u * std::cos(angle) + v * std::sin(angle)) * radius;
        segment(last, next);
        last = next;
    }
}

struct GizmoSegment { Vec a, b; int axis; };

std::vector<GizmoSegment> gizmo(Vec pivot, float size, Tool tool, const Document& doc) {
    // Scale is stored before rotation. Use the first selected entity's local frame
    // for both drawing and hit testing, including mixed selections.
    Vec rotation{};
    if (tool == Tool::Scale) {
        for (auto ref : doc.selection) {
            if (ref.kind != Kind::Entity) continue;
            if (auto* object = entity(doc.world, ref.index)) rotation = object->rotation;
            break;
        }
    }
    std::vector<GizmoSegment> segments;
    for (int i = 0; i < 3; ++i) {
        if (tool == Tool::Rotate) {
            ring(pivot, axes[(i + 1) % 3], axes[(i + 2) % 3], size,
                 [&](Vec a, Vec b) { segments.push_back({a, b, i}); });
        } else {
            segments.push_back({pivot, pivot + visualRotation(axes[i], rotation) * size, i});
        }
    }
    return segments;
}

}

float viewport::snap(float value, float step) {
    return step > 0 ? std::round(value / step) * step : value;
}

ge::Entity viewport::drawBox(Vec begin, Vec end, float height) {
    ge::Entity box;
    box.position = {(begin.x + end.x) * 0.5f, (begin.y + end.y) * 0.5f, begin.z + height * 0.5f};
    box.size = {std::abs(end.x - begin.x), std::abs(end.y - begin.y), std::abs(height)};
    return box;
}

Vec viewport::rotateAround(Vec point, Vec pivot, Vec axis, float angle) {
    return pivot + rotated(point - pivot, axis, radians(angle));
}

Vec viewport::scaleAround(Vec point, Vec pivot, Vec scale) {
    const Vec offset = point - pivot;
    return pivot + Vec{offset.x * scale.x, offset.y * scale.y, offset.z * scale.z};
}

std::optional<float> viewport::rayBox(Vec origin, Vec direction, const ge::Entity& box, bool rotate) {
    origin -= box.position;
    if (rotate) {
        origin = {origin.dot(visualRotation(axes[0], box.rotation)),
                  origin.dot(visualRotation(axes[1], box.rotation)),
                  origin.dot(visualRotation(axes[2], box.rotation))};
        direction = {direction.dot(visualRotation(axes[0], box.rotation)),
                     direction.dot(visualRotation(axes[1], box.rotation)),
                     direction.dot(visualRotation(axes[2], box.rotation))};
    }
    float enter = 0;
    float leave = std::numeric_limits<float>::max();
    for (int i = 0; i < 3; ++i) {
        const float half = component(box.size, i) * 0.5f;
        const float coordinate = component(origin, i);
        const float velocity = component(direction, i);
        if (std::abs(velocity) < 1e-6f) {
            if (std::abs(coordinate) > half) return {};
            continue;
        }
        float a = (-half - coordinate) / velocity, b = (half - coordinate) / velocity;
        if (a > b) std::swap(a, b);
        enter = std::max(enter, a);
        leave = std::min(leave, b);
        if (enter > leave) return {};
    }
    return enter;
}

struct Viewport::Impl {
    struct Transform {
        int axis = 0;
        Vec pivot, screenAxis, start, rotationStart, direction;
        float size = 1, amount = 0;
        bool onPlane = false;
    };

    HWND window = nullptr;
    Document* doc = nullptr;
    Hooks hooks;
    Path game, scene;
    std::unique_ptr<ge::Renderer> renderer;
    std::shared_ptr<ge::MeshCache> assets;
    std::map<std::pair<std::string, std::string>, std::optional<ge::Entity>> meshBounds;
    std::vector<std::string> warnings;
    std::string renderError;
    int width = 1, height = 1;
    bool fitOnResize = false;

    ViewMode mode = ViewMode::Perspective;
    Tool tool = Tool::Select;
    Gesture gesture = Gesture::None;
    ge::Camera perspective{{-12, -9, 8}, 37, -35, 65};
    Vec target{};
    float orthoWidth = 28, frameDistance = 18;
    float distanceSnap = 1, angleSnap = 15;
    std::array<bool, 5> overlays{true, false, true, true, true};
    ULONGLONG lastTick = 0;
    Vec lastMouse{}, mouse{};
    Vec boxBegin{}, boxEnd{};
    float boxHeight = 0, heightStart = 0, heightPerPixel = 0;
    std::optional<size_t> linkStart;
    std::optional<ge::World> preview;
    Json gestureData;
    Selection gestureSelection;
    Transform transform;

    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);
    void invalidate() const { if (window) InvalidateRect(window, nullptr, FALSE); }
    void notify(const std::string& message) const { if (hooks.message) hooks.message(message); }
    void changed() const { if (hooks.changed) hooks.changed(); }
    void refresh();
    void focus(bool selection);
    void cancel();
    bool render();
    void tick();

    ge::View view() const;
    Ray ray(Vec p) const;
    float unitsPerPixel(Vec point) const;
    std::optional<Vec> footprint(Vec p, bool snapped = true) const;
    std::optional<Vec> pivot(const ge::World& world) const;
    ge::Entity visualBounds(const ge::Entity&);
    float gizmoSize(Vec center) const { return unitsPerPixel(center) * 70; }
    void grid(Wire&) const;
    void helpers(Wire&, const ge::World&);
    void drawGizmo(Wire&, const ge::World&) const;
    void drawToolHint(Wire&) const;
    std::optional<Ref> pick(Vec p, bool waypointsOnly = false);
    bool beginTransform(Vec p);
    void previewTransform(Vec p);
    void commitTransform();
    void commitBox();
    void choose(Vec p, bool toggle);
    void clickLink(Vec p);
};

ge::View Viewport::Impl::view() const {
    if (mode == ViewMode::Perspective) return {perspective};
    const float distance = std::clamp(frameDistance * 2, 80.0f, 5000.0f);
    if (mode == ViewMode::Top)
        return {{target + axes[2] * distance, 0, -90, 65}, axes[0], orthoWidth};
    if (mode == ViewMode::Front)
        return {{target - axes[0] * distance, 0, 0, 65}, axes[2], orthoWidth};
    return {{target - axes[1] * distance, 90, 0, 65}, axes[2], orthoWidth};
}

Ray Viewport::Impl::ray(Vec p) const {
    const auto camera = view();
    const Vec begin = ge::unproject(camera, {p.x, p.y, nearDepth}, width, height);
    const Vec end = ge::unproject(camera, {p.x, p.y, nearDepth + 1}, width, height);
    return {begin, (end - begin).normalized()};
}

float Viewport::Impl::unitsPerPixel(Vec point) const {
    const auto camera = view();
    if (camera.orthoWidth > 0) return camera.orthoWidth / width;
    const float depth = ge::project(camera, point, width, height).z;
    return 2 * std::tan(radians(camera.camera.fov * 0.5f)) * std::max(depth, 0.25f) / width;
}

std::optional<Vec> Viewport::Impl::footprint(Vec p, bool snapped) const {
    auto point = intersect(ray(p), {}, axes[2]);
    if (point) {
        point->z = 0;
        if (snapped) {
            point->x = viewport::snap(point->x, distanceSnap);
            point->y = viewport::snap(point->y, distanceSnap);
        }
    }
    return point;
}

std::optional<Vec> Viewport::Impl::pivot(const ge::World& world) const {
    Vec center;
    unsigned count = 0;
    for (const Ref ref : doc->selection) {
        if (const auto p = position(world, ref)) {
            center += *p;
            ++count;
        }
    }
    if (count) return center / static_cast<float>(count);
    return {};
}

ge::Entity Viewport::Impl::visualBounds(const ge::Entity& object) {
    if (object.mesh.empty() || !doc->world.meshes) return object;
    auto [found, inserted] = meshBounds.try_emplace(std::make_pair(object.mesh, object.animation.clip));
    if (inserted) {
        try {
            const auto mesh = doc->world.meshes->get(object.mesh);
            const float limit = std::numeric_limits<float>::max();
            Vec low{limit, limit, limit}, high{-limit, -limit, -limit};
            for (const auto& primitive : mesh->primitives) {
                const auto* palette = object.animator && primitive.skin >= 0
                    ? &object.animator->palette(primitive.skin) : nullptr;
                for (size_t i = 0; i < primitive.vertices.size(); ++i) {
                    const Vec v = primitive.vertices[i].position;
                    Vec p = v;
                    if (palette) {
                        // Match vsSkinned so picking and framing include socket offsets.
                        const auto& blend = primitive.influences.at(i);
                        p = {};
                        for (size_t k = 0; k < 4; ++k) {
                            if (blend.weights[k] <= 0) continue;
                            const auto& m = palette->at(blend.joints[k]);
                            p += Vec{m[0]*v.x + m[4]*v.y + m[8]*v.z + m[12],
                                     m[1]*v.x + m[5]*v.y + m[9]*v.z + m[13],
                                     m[2]*v.x + m[6]*v.y + m[10]*v.z + m[14]} * blend.weights[k];
                        }
                    }
                    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
                }
            }
            if (low.x <= high.x) {
                found->second.emplace();
                found->second->position = (low + high) * 0.5f;
                found->second->size = high - low;
            }
        } catch (const std::exception&) {
            // The renderer reports the asset error and displays its fallback geometry.
        }
    }
    if (!found->second) return object;
    ge::Entity bounds;
    const auto& local = *found->second;
    bounds.position = object.position + visualRotation(viewport::scaleAround(local.position, {}, object.size), object.rotation);
    bounds.rotation = object.rotation;
    bounds.size = viewport::scaleAround(local.size, {}, object.size);
    bounds.size = {std::max(bounds.size.x, minimumSize), std::max(bounds.size.y, minimumSize),
                   std::max(bounds.size.z, minimumSize)};
    return bounds;
}

void Viewport::Impl::focus(bool useSelection) {
    if (!doc) return;
    const auto& world = doc->world;
    std::vector<Vec> points;
    const auto extendEntity = [&](const ge::Entity& object) {
        const auto corners = boxCorners(visualBounds(object), true);
        points.insert(points.end(), corners.begin(), corners.end());
    };
    if (useSelection) {
        for (const Ref ref : doc->selection) {
            if (ref.kind == Kind::Entity) {
                if (const auto* object = entity(world, ref.index)) extendEntity(*object);
            } else if (ref.kind == Kind::Edge && ref.index < world.edges.size()) {
                const auto [a, b] = world.edges[ref.index];
                points.push_back(world.waypoints[a]);
                points.push_back(world.waypoints[b]);
            } else if (const auto point = position(world, ref)) {
                points.push_back(*point);
            }
        }
    }
    if (points.empty()) {
        for (const auto& [id, object] : world.entities) extendEntity(object);
        for (const auto& light : world.lights) points.push_back(light.position);
        points.insert(points.end(), world.waypoints.begin(), world.waypoints.end());
        points.push_back(world.camera.position);
    }

    const float limit = std::numeric_limits<float>::max();
    Vec low{limit, limit, limit}, high{-limit, -limit, -limit};
    for (const Vec point : points) {
        low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
        high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
    }
    target = (low + high) * 0.5f;
    const Vec extent = high - low;
    constexpr float fill = 0.8f;
    const float aspect = static_cast<float>(width) / height;
    const float horizontal = mode == ViewMode::Side ? extent.x : extent.y;
    const float vertical = mode == ViewMode::Front || mode == ViewMode::Side ? extent.z : extent.x;
    orthoWidth = std::clamp(std::max(horizontal, vertical * aspect) / fill, 1.5f, 5000.0f);

    const Vec forward = direction(perspective.yaw, perspective.pitch);
    const Vec right = axes[2].cross(forward).normalized();
    const Vec up = forward.cross(right);
    const float tangent = std::tan(radians(perspective.fov * 0.5f)) * fill;
    frameDistance = 2.5f;
    for (const Vec point : points) {
        const Vec relative = point - target;
        const float depth = forward.dot(relative);
        const float distance = std::max({std::abs(right.dot(relative)) / tangent,
                                         std::abs(up.dot(relative)) * aspect / tangent, 0.1f}) - depth;
        frameDistance = std::max(frameDistance, distance);
    }
    frameDistance = std::min(frameDistance, 9000.0f);
    perspective.position = target - forward * frameDistance;
    invalidate();
}

void Viewport::Impl::refresh() {
    if (!doc) return;
    const bool gameChanged = game != doc->root;
    const bool sceneChanged = gameChanged || scene != doc->file;
    const bool editing = gesture == Gesture::Transform || gesture == Gesture::Footprint || gesture == Gesture::Height;
    if (editing && (sceneChanged || gestureData != doc->data ||
                    (gesture == Gesture::Transform && gestureSelection != doc->selection))) cancel();
    // A new document or explicit Refresh replaces the cache. Ordinary edits reuse it.
    if (gameChanged || assets != doc->world.meshes) {
        cancel();
        assets = doc->world.meshes;
        renderer.reset();
        meshBounds.clear();
        renderError.clear();
        warnings.clear();
        game = doc->root;
    }
    if (sceneChanged) {
        linkStart.reset();
        scene = doc->file;
        fitOnResize = width <= 1 || height <= 1;
        if (!fitOnResize) focus(false);
    }
    if (linkStart && *linkStart >= doc->world.waypoints.size()) linkStart.reset();
    invalidate();
}

void Viewport::Impl::grid(Wire& wire) const {
    const int normal = mode == ViewMode::Front ? 0 : mode == ViewMode::Side ? 1 : 2;
    const int u = (normal + 1) % 3, v = (normal + 2) % 3;
    const auto middle = intersect(ray({width * 0.5f, height * 0.5f}), {}, axes[normal]).value_or(target);
    const float raw = std::max(0.25f, unitsPerPixel(middle) * 24);
    const float base = std::pow(10.0f, std::floor(std::log10(raw)));
    const float step = base * (raw / base < 2 ? 2 : raw / base < 5 ? 5 : 10);
    const float startU = viewport::snap(component(middle, u), step);
    const float startV = viewport::snap(component(middle, v), step);
    const float extent = step * 30;
    for (int i = -30; i <= 30; ++i) {
        const float a = startU + step * i, b = startV + step * i;
        const ge::Color minor{0.51f, 0.64f, 0.77f, 0.19f}, major{0.57f, 0.71f, 0.85f, 0.32f};
        auto uColor = std::abs(b) < step * 0.01f ? axisColors[u] : i % 5 == 0 ? major : minor;
        auto vColor = std::abs(a) < step * 0.01f ? axisColors[v] : i % 5 == 0 ? major : minor;
        uColor.a = std::min(uColor.a, 0.6f);
        vColor.a = std::min(vColor.a, 0.6f);
        wire.line(axes[u] * (startU - extent) + axes[v] * b, axes[u] * (startU + extent) + axes[v] * b, uColor);
        wire.line(axes[v] * (startV - extent) + axes[u] * a, axes[v] * (startV + extent) + axes[u] * a, vColor);
    }
}

void Viewport::Impl::helpers(Wire& wire, const ge::World& world) {
    for (const auto& [id, object] : world.entities) {
        const bool selected = contains(doc->selection, {Kind::Entity, id - 1});
        if (selected) wire.box(visualBounds(object), true, selectedColor, 2);
        if (overlays[3] && (object.trigger || !object.visible || object.color.a <= 0)) {
            const ge::Color color = object.trigger ? ge::Color{0.9f, 0.46f, 0.96f, 0.85f} : ghostColor;
            wire.box(object, false, selected ? selectedColor : color, selected ? 2.0f : 1.0f);
        }
        if (overlays[1] && object.solid && !object.trigger)
            wire.box(object, false, {0.37f, 0.96f, 0.49f, 0.8f});
    }

    const auto& camera = world.camera;
    const bool cameraSelected = contains(doc->selection, {Kind::Camera, 0});
    const ge::Color color = cameraSelected ? selectedColor : cameraColor;
    wire.marker(camera.position, color, true, cameraSelected);
    const Vec forward = direction(camera.yaw, camera.pitch);
    const Vec right = direction(camera.yaw + 90, 0);
    const Vec up = forward.cross(right);
    const float length = std::clamp(unitsPerPixel(camera.position) * 28, 0.45f, 18.0f);
    const float halfWidth = length * std::tan(radians(std::clamp(camera.fov, 20.0f, 150.0f) * 0.5f));
    std::array<Vec, 4> corners;
    for (size_t i = 0; i < corners.size(); ++i) {
        const float x = i == 0 || i == 3 ? -halfWidth : halfWidth;
        const float y = i < 2 ? -halfWidth * 0.56f : halfWidth * 0.56f;
        corners[i] = camera.position + forward * length + right * x + up * y;
        wire.line(camera.position, corners[i], color);
    }
    for (size_t i = 0; i < corners.size(); ++i) wire.line(corners[i], corners[(i + 1) % corners.size()], color);

    for (size_t i = 0; i < world.lights.size(); ++i) {
        const bool selected = contains(doc->selection, {Kind::Light, i});
        if (!overlays[2] && !selected) continue;
        const auto& light = world.lights[i];
        wire.marker(light.position, selected ? selectedColor : lightColor, false, selected);
        if (selected) {
            const Vec facing = direction(wire.view.camera.yaw, wire.view.camera.pitch);
            const Vec horizontal = wire.view.up.cross(facing).normalized();
            ring(light.position, horizontal, facing.cross(horizontal), light.radius,
                 [&](Vec a, Vec b) { wire.line(a, b, {1, 0.82f, 0.35f, 0.5f}); });
        }
    }

    for (size_t i = 0; i < world.edges.size(); ++i) {
        const bool selected = contains(doc->selection, {Kind::Edge, i});
        if (!overlays[4] && !selected) continue;
        const auto [a, b] = world.edges[i];
        wire.line(world.waypoints[a], world.waypoints[b], selected ? selectedColor : navigationColor, selected ? 3.0f : 1.0f);
    }
    for (size_t i = 0; i < world.waypoints.size(); ++i) {
        const bool selected = contains(doc->selection, {Kind::Waypoint, i}) || linkStart == i;
        if (overlays[4] || selected || tool == Tool::Link)
            wire.marker(world.waypoints[i], selected ? selectedColor : navigationColor, true, selected);
    }
    if (linkStart && *linkStart < world.waypoints.size()) {
        const Vec a = wire.project(world.waypoints[*linkStart]);
        if (a.z >= nearDepth) wire.screenLine(a, mouse, selectedColor);
    }
}

void Viewport::Impl::drawGizmo(Wire& wire, const ge::World& world) const {
    if (tool != Tool::Translate && tool != Tool::Rotate && tool != Tool::Scale) return;
    const auto center = pivot(world);
    if (!center) return;
    for (const auto& segment : gizmo(*center, gizmoSize(*center), tool, *doc)) {
        const Vec a = wire.project(segment.a), b = wire.project(segment.b);
        if (a.z < nearDepth || b.z < nearDepth) continue;
        const Vec span = pixel(b - a);
        if (span.length() < 0.1f || (tool != Tool::Rotate && span.length() < 12)) continue;
        const bool active = gesture == Gesture::Transform && segment.axis == transform.axis;
        const auto color = active ? selectedColor : axisColors[segment.axis];
        wire.screenLine(a, b, color, active ? 3.0f : 2.0f);
        if (tool == Tool::Scale) {
            wire.draws.push_back({ge::Draw::Rect, b.x - 4, b.y - 4, 8, 8, 1, color, {}});
        } else if (tool == Tool::Translate) {
            const Vec along = span.normalized(), across{-along.y, along.x};
            wire.screenLine(b, b - along * 10 + across * 4, color, 2);
            wire.screenLine(b, b - along * 10 - across * 4, color, 2);
        }
    }
}

void Viewport::Impl::drawToolHint(Wire& wire) const {
    const std::string label = std::array{"Perspective", "Top", "Front", "Side"}[static_cast<int>(mode)];
    const std::string_view hint = tool == Tool::Box
        ? gesture == Gesture::Height ? "Move mouse up or down for height, then click" : "Drag a box footprint on the grid"
        : tool == Tool::Link ? linkStart ? "Click a second waypoint to link" : "Click the first waypoint"
        : "RMB + WASD   MMB pan   Wheel zoom   F frame";
    const ge::Color textColor{0.88f, 0.92f, 0.98f, 1};
    wire.draws.push_back({ge::Draw::Text, 12, 12, 0, 0, 1.5f, textColor, label});
    wire.draws.push_back({ge::Draw::Text, 12, 30, 0, 0, 1, textColor, std::string(hint)});
}

bool Viewport::Impl::render() {
    if (!doc || game.empty() || width <= 1 || height <= 1) return false;
    try {
        if (!renderer) {
            auto next = std::make_unique<ge::Renderer>();
            next->attach(game, window);
            renderer = std::move(next);
        }
        const auto camera = view();
        Wire wire{camera, width, height, {}};
        const auto& world = preview ? *preview : doc->world;
        if (overlays[0]) grid(wire);
        helpers(wire, world);
        if (gesture == Gesture::Footprint || gesture == Gesture::Height)
            wire.box(viewport::drawBox(boxBegin, boxEnd, boxHeight), false, selectedColor, 2);
        drawGizmo(wire, world);
        drawToolHint(wire);
        renderer->drawView(world, camera, wire.draws);
        renderError.clear();
        if (warnings != renderer->warnings()) {
            warnings = renderer->warnings();
            if (!warnings.empty()) notify(warnings.front());
        }
        return true;
    } catch (const std::exception& error) {
        if (renderError != error.what()) {
            renderError = error.what();
            notify(renderError);
        }
        return false;
    }
}

std::optional<Ref> Viewport::Impl::pick(Vec p, bool waypointsOnly) {
    const auto camera = view();
    const auto& world = doc->world;
    std::optional<Ref> hit;
    float bestDepth = std::numeric_limits<float>::max(), bestDistance = 11;
    const auto marker = [&](Vec point, Ref ref) {
        const Vec screen = ge::project(camera, point, width, height);
        const float distance = pixel(screen - p).length();
        if (screen.z >= nearDepth && (distance < bestDistance || (distance == bestDistance && screen.z < bestDepth))) {
            hit = ref;
            bestDepth = screen.z;
            bestDistance = distance;
        }
    };
    if (overlays[4] || waypointsOnly) {
        for (size_t i = 0; i < world.waypoints.size(); ++i) marker(world.waypoints[i], {Kind::Waypoint, i});
    }
    if (waypointsOnly) return hit;
    if (overlays[2]) {
        for (size_t i = 0; i < world.lights.size(); ++i) marker(world.lights[i].position, {Kind::Light, i});
    }
    marker(world.camera.position, {Kind::Camera, 0});
    if (hit) return hit;
    if (overlays[4]) {
        for (size_t i = 0; i < world.edges.size(); ++i) {
            const auto [a, b] = world.edges[i];
            const Vec first = ge::project(camera, world.waypoints[a], width, height);
            const Vec second = ge::project(camera, world.waypoints[b], width, height);
            if (first.z < nearDepth || second.z < nearDepth) continue;
            const float distance = distanceToSegment(p, first, second);
            if (distance <= 5 && distance < bestDistance) {
                bestDistance = distance;
                hit = Ref{Kind::Edge, i};
            }
        }
    }
    if (hit) return hit;

    const auto cast = ray(p);
    bestDepth = rayLength;
    for (const auto& [id, object] : world.entities) {
        const auto test = [&](const ge::Entity& bounds, bool rotated) {
            const auto distance = viewport::rayBox(cast.origin, cast.direction, bounds, rotated);
            if (distance && *distance < bestDepth) {
                bestDepth = *distance;
                hit = Ref{Kind::Entity, id - 1};
            }
        };
        if (object.visible && object.color.a > 0) test(visualBounds(object), true);
        if (overlays[3] && (object.trigger || !object.visible || object.color.a <= 0)) test(object, false);
        if (overlays[1] && object.solid && !object.trigger) test(object, false);
    }
    return hit;
}

bool Viewport::Impl::beginTransform(Vec p) {
    if (tool != Tool::Translate && tool != Tool::Rotate && tool != Tool::Scale) return false;
    const auto center = pivot(doc->world);
    if (!center) return false;
    const auto camera = view();
    const float size = gizmoSize(*center);
    float best = 8;
    std::optional<GizmoSegment> hit;
    Vec screenAxis;
    for (const auto& segment : gizmo(*center, size, tool, *doc)) {
        const Vec a = ge::project(camera, segment.a, width, height);
        const Vec b = ge::project(camera, segment.b, width, height);
        const Vec axis = pixel(b - a);
        if (a.z < nearDepth || b.z < nearDepth || axis.length() < (tool == Tool::Rotate ? 0.1f : 12)) continue;
        const Vec start = tool == Tool::Rotate ? a : a + axis * 0.16f;
        const float distance = distanceToSegment(p, start, b);
        if (distance < best) {
            best = distance;
            hit = segment;
            screenAxis = axis;
        }
    }
    if (!hit) return false;
    transform = {};
    transform.axis = hit->axis;
    transform.direction = tool == Tool::Scale ? (hit->b - hit->a).normalized() : axes[hit->axis];
    transform.pivot = *center;
    transform.start = p;
    transform.screenAxis = screenAxis;
    transform.size = size;
    if (tool == Tool::Rotate) {
        if (const auto point = intersect(ray(p), *center, axes[hit->axis])) {
            const Vec offset = *point - *center;
            if (offset.length() > size * 0.2f && offset.length() < size * 3) {
                transform.rotationStart = offset.normalized();
                transform.onPlane = true;
            }
        }
    }
    gesture = Gesture::Transform;
    gestureData = doc->data;
    gestureSelection = doc->selection;
    SetCapture(window);
    return true;
}

void Viewport::Impl::previewTransform(Vec p) {
    const Vec axis = transform.direction;
    const Vec pixelDelta = pixel(p - transform.start);
    const float along = pixelDelta.dot(transform.screenAxis.normalized());
    float amount;
    if (tool == Tool::Rotate) {
        amount = degrees(along / 70);
        if (transform.onPlane) {
            if (const auto plane = intersect(ray(p), transform.pivot, axis)) {
                const Vec radial = (*plane - transform.pivot).normalized();
                amount = degrees(std::atan2(axis.dot(transform.rotationStart.cross(radial)),
                                            transform.rotationStart.dot(radial)));
            }
        }
        amount = viewport::snap(amount, angleSnap);
    } else {
        amount = viewport::snap(along * transform.size / transform.screenAxis.length(), distanceSnap);
        if (tool == Tool::Scale) amount = std::clamp(amount / transform.size, -0.98f, 100.0f);
    }
    if (std::abs(amount - transform.amount) < 1e-5f) return;
    transform.amount = amount;
    if (std::abs(amount) < 1e-5f) {
        preview.reset();
        return;
    }
    preview = doc->world;
    const auto transformPosition = [&](Vec point) {
        if (tool == Tool::Translate) return point + axis * amount;
        if (tool == Tool::Rotate) return viewport::rotateAround(point, transform.pivot, axis, amount);
        return point + axis * (amount * (point - transform.pivot).dot(axis));
    };
    for (const Ref ref : doc->selection) {
        const auto before = position(doc->world, ref);
        if (!before) continue;
        const Vec after = transformPosition(*before);
        switch (ref.kind) {
        case Kind::Entity: {
            auto& object = preview->entities.at(static_cast<ge::Id>(ref.index + 1));
            object.position = after;
            if (tool == Tool::Rotate) object.rotation = combineRotation(object.rotation, axis, amount);
            if (tool == Tool::Scale) {
                // Differently oriented group members cannot store shear. Preserve
                // rotation and use the lengths of their scaled local basis vectors.
                const auto stretch = [&](Vec local) {
                    const Vec basis = visualRotation(local, object.rotation);
                    const float alignment = std::abs(axis.dot(basis));
                    if (alignment < 1e-6f) return 1.0f;
                    if (alignment > 1 - 1e-6f) return 1 + amount;
                    return (basis + axis * (amount * basis.dot(axis))).length();
                };
                object.size = viewport::scaleAround(object.size, {},
                    {stretch(axes[0]), stretch(axes[1]), stretch(axes[2])});
            }
            break;
        }
        case Kind::Camera: {
            auto& camera = preview->camera;
            camera.position = after;
            if (tool == Tool::Rotate) {
                const Vec rotation = combineRotation({camera.pitch, camera.yaw, 0}, axis, amount);
                camera.pitch = rotation.x;
                camera.yaw = rotation.y;
            }
            break;
        }
        case Kind::Light:
            preview->lights[ref.index].position = after;
            if (tool == Tool::Scale) preview->lights[ref.index].radius *= 1 + amount;
            break;
        case Kind::Waypoint:
            preview->waypoints[ref.index] = after;
            break;
        case Kind::Edge:
        case Kind::Scene: break;
        }
    }
}

void Viewport::Impl::commitTransform() {
    auto result = std::exchange(preview, {});
    if (!result) return;
    Json next = doc->data;
    for (const Ref ref : doc->selection) {
        const auto before = position(doc->world, ref), after = position(*result, ref);
        if (!before || !after) continue;
        switch (ref.kind) {
        case Kind::Entity: {
            const auto& from = *entity(doc->world, ref.index);
            const auto& to = *entity(*result, ref.index);
            auto& item = next["entities"][ref.index];
            if (differs(*before, *after)) item["position"] = jsonVector(*after);
            if (differs(from.rotation, to.rotation)) item["rotation"] = jsonVector(to.rotation);
            if (differs(from.size, to.size)) item["size"] = jsonVector(to.size);
            break;
        }
        case Kind::Camera:
            if (differs(*before, *after)) next["camera"]["position"] = jsonVector(*after);
            if (doc->world.camera.pitch != result->camera.pitch) next["camera"]["pitch"] = result->camera.pitch;
            if (doc->world.camera.yaw != result->camera.yaw) next["camera"]["yaw"] = result->camera.yaw;
            break;
        case Kind::Light:
            if (differs(*before, *after)) next["lights"][ref.index]["position"] = jsonVector(*after);
            if (doc->world.lights[ref.index].radius != result->lights[ref.index].radius)
                next["lights"][ref.index]["radius"] = result->lights[ref.index].radius;
            break;
        case Kind::Waypoint:
            if (differs(*before, *after)) next["waypoints"][ref.index] = jsonVector(*after);
            break;
        case Kind::Edge:
        case Kind::Scene: break;
        }
    }
    if (next != doc->data) {
        doc->apply(std::move(next), doc->selection);
        changed();
    }
}

void Viewport::Impl::commitBox() {
    const auto object = viewport::drawBox(boxBegin, boxEnd, boxHeight);
    if (std::min({object.size.x, object.size.y, object.size.z}) < minimumSize) {
        notify("Box width, depth and height must be positive.");
        return;
    }
    Json next = doc->data;
    auto& entities = next["entities"];
    const size_t index = entities.size();
    size_t suffix = 1;
    auto name = std::string("Box");
    while (doc->world.find(name)) name = "Box " + std::to_string(++suffix);
    entities.push_back({{"name", name}, {"position", jsonVector(object.position)}, {"size", jsonVector(object.size)}});
    doc->apply(std::move(next), {{Kind::Entity, index}});
    changed();
    notify("Box added.");
}

void Viewport::Impl::choose(Vec p, bool toggle) {
    const auto hit = pick(p);
    Selection next = doc->selection;
    if (!toggle) {
        next.clear();
        if (hit) next.push_back(*hit);
    } else if (hit) {
        const auto selected = std::find(next.begin(), next.end(), *hit);
        if (selected == next.end()) next.push_back(*hit);
        else next.erase(selected);
    }
    if (next != doc->selection) {
        doc->selection = std::move(next);
        changed();
    }
}

void Viewport::Impl::clickLink(Vec p) {
    const auto hit = pick(p, true);
    if (!hit) return;
    if (!linkStart) {
        linkStart = hit->index;
        return;
    }
    const size_t first = *linkStart, second = hit->index;
    if (first == second) return;
    linkStart.reset();
    for (const auto& [a, b] : doc->world.edges) {
        if ((a == first && b == second) || (a == second && b == first)) {
            notify("These waypoints are already linked.");
            return;
        }
    }
    Json next = doc->data;
    auto& edges = next["edges"];
    const size_t index = edges.size();
    edges.push_back(Json::array({first, second}));
    doc->apply(std::move(next), {{Kind::Edge, index}});
    changed();
    notify("Waypoints linked.");
}

void Viewport::Impl::cancel() {
    gesture = Gesture::None;
    preview.reset();
    gestureData = nullptr;
    gestureSelection.clear();
    linkStart.reset();
    if (GetCapture() == window) ReleaseCapture();
    invalidate();
}

void Viewport::Impl::tick() {
    const auto now = GetTickCount64();
    const float dt = std::min(static_cast<float>(now - lastTick) * 0.001f, 0.05f);
    lastTick = now;
    if (gesture != Gesture::Look || GetFocus() != window) return;
    const auto down = [](int vk) { return (GetKeyState(vk) & 0x8000) != 0 ? 1.0f : 0.0f; };
    const float horizontal = down('D') - down('A'), vertical = down('W') - down('S');
    if (!horizontal && !vertical) return;
    const float speed = std::max(3.0f, frameDistance * 0.75f) * (down(VK_SHIFT) ? 3.0f : 1.0f);
    const auto camera = view();
    const Vec forward = direction(camera.camera.yaw, camera.camera.pitch);
    const Vec right = camera.up.cross(forward).normalized();
    const Vec advance = mode == ViewMode::Perspective ? forward : forward.cross(right);
    const Vec delta = (right * horizontal + advance * vertical).normalized() * (dt * speed);
    if (mode == ViewMode::Perspective) perspective.position += delta;
    target += delta;
    invalidate();
}

LRESULT CALLBACK Viewport::Impl::proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* viewport = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        viewport = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(viewport));
        viewport->window = window;
    }
    if (!viewport) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        KillTimer(window, 1);
        viewport->renderer.reset();
        viewport->window = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        return DefWindowProcW(window, message, wParam, lParam);
    }
    try {
        return viewport->handle(message, wParam, lParam);
    } catch (const std::exception& error) {
        viewport->cancel();
        viewport->notify(error.what());
        return 0;
    }
}

LRESULT Viewport::Impl::handle(UINT message, WPARAM wParam, LPARAM lParam) {
    const Vec p{static_cast<float>(GET_X_LPARAM(lParam)), static_cast<float>(GET_Y_LPARAM(lParam)), 0};
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        width = std::max(1, static_cast<int>(LOWORD(lParam)));
        height = std::max(1, static_cast<int>(HIWORD(lParam)));
        if (fitOnResize && width > 1 && height > 1) {
            fitOnResize = false;
            focus(false);
        }
        invalidate();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        if (!render()) {
            RECT area{};
            GetClientRect(window, &area);
            FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(228, 236, 250));
            const auto* label = game.empty() ? L"Open or create a scene" : L"Viewport unavailable";
            DrawTextW(dc, label, -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_TIMER:
        tick();
        return 0;
    case WM_KILLFOCUS:
    case WM_CANCELMODE:
        cancel();
        return 0;
    case WM_CAPTURECHANGED:
        if (gesture != Gesture::Height && gesture != Gesture::None) cancel();
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            cancel();
            return 0;
        }
        if (wParam == 'F' && !(GetKeyState(VK_CONTROL) & 0x8000)) {
            if (gesture == Gesture::None) focus(true);
            return 0;
        }
        break;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (game.empty()) return 0;
        SetFocus(window);
        cancel();
        gesture = message == WM_RBUTTONDOWN ? Gesture::Look : Gesture::Pan;
        lastMouse = p;
        lastTick = GetTickCount64();
        SetCapture(window);
        return 0;
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        if ((message == WM_RBUTTONUP && gesture == Gesture::Look) ||
            (message == WM_MBUTTONUP && gesture == Gesture::Pan)) cancel();
        return 0;
    case WM_MOUSEWHEEL:
        if (game.empty()) return 0;
        if (gesture == Gesture::Transform || gesture == Gesture::Footprint || gesture == Gesture::Height) return 0;
        if (mode == ViewMode::Perspective) {
            const float ticks = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            const float distance = std::max(0.45f, frameDistance * 0.13f) * ticks;
            const Vec delta = direction(perspective.yaw, perspective.pitch) * distance;
            perspective.position += delta;
            target += delta;
        } else {
            POINT client{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(window, &client);
            const Vec at{static_cast<float>(client.x), static_cast<float>(client.y), 50};
            const Vec before = ge::unproject(view(), at, width, height);
            orthoWidth = std::clamp(orthoWidth * std::pow(0.83f, static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA),
                                    0.2f, 1000.0f);
            target += before - ge::unproject(view(), at, width, height);
        }
        invalidate();
        return 0;
    case WM_LBUTTONDOWN:
        if (game.empty()) return 0;
        SetFocus(window);
        mouse = p;
        if (gesture == Gesture::Height) {
            boxHeight = viewport::snap(heightStart + (lastMouse.y - p.y) * heightPerPixel, distanceSnap);
            if (std::abs(boxHeight) >= minimumSize) {
                gesture = Gesture::None;
                commitBox();
            }
        } else if (gesture != Gesture::None) {
            return 0;
        } else if (tool == Tool::Box) {
            if (mode == ViewMode::Front || mode == ViewMode::Side) {
                notify("Switch to Top or Perspective view to draw a box.");
            } else if (const auto point = footprint(p)) {
                boxBegin = boxEnd = *point;
                boxHeight = 0;
                gestureData = doc->data;
                gesture = Gesture::Footprint;
                SetCapture(window);
            } else {
                notify("Aim at the ground grid or switch to Top view to draw a box.");
            }
        } else if (tool == Tool::Link) {
            clickLink(p);
        } else if ((wParam & MK_CONTROL) || !beginTransform(p)) {
            choose(p, (wParam & MK_CONTROL) != 0);
        }
        invalidate();
        return 0;
    case WM_LBUTTONUP:
        if (gesture == Gesture::Transform) {
            previewTransform(p);
            gesture = Gesture::None;
            ReleaseCapture();
            gestureData = nullptr;
            gestureSelection.clear();
            commitTransform();
        } else if (gesture == Gesture::Footprint) {
            if (const auto point = footprint(p)) boxEnd = *point;
            const auto dimensions = viewport::drawBox(boxBegin, boxEnd, 0).size;
            gesture = Gesture::None;
            if (dimensions.x >= minimumSize && dimensions.y >= minimumSize) {
                gesture = Gesture::Height;
                lastMouse = p;
                boxHeight = heightStart = std::max(1.0f, distanceSnap);
                heightPerPixel = std::max(0.004f, unitsPerPixel((boxBegin + boxEnd) * 0.5f));
            }
            ReleaseCapture();
        }
        invalidate();
        return 0;
    case WM_MOUSEMOVE:
        mouse = p;
        if (gesture == Gesture::Transform) {
            previewTransform(p);
        } else if (gesture == Gesture::Footprint) {
            if (const auto point = footprint(p)) boxEnd = *point;
        } else if (gesture == Gesture::Height) {
            boxHeight = viewport::snap(heightStart + (lastMouse.y - p.y) * heightPerPixel, distanceSnap);
        } else if (gesture == Gesture::Look || gesture == Gesture::Pan) {
            const Vec delta = p - lastMouse;
            lastMouse = p;
            if (gesture == Gesture::Look && mode == ViewMode::Perspective) {
                perspective.yaw = std::remainder(perspective.yaw + delta.x * 0.17f, 360.0f);
                perspective.pitch = std::clamp(perspective.pitch - delta.y * 0.17f, -89.0f, 89.0f);
                target = perspective.position + direction(perspective.yaw, perspective.pitch) * frameDistance;
            } else {
                const auto camera = view();
                const Vec forward = direction(camera.camera.yaw, camera.camera.pitch);
                const Vec right = camera.up.cross(forward).normalized();
                const Vec offset = (forward.cross(right) * delta.y - right * delta.x) * unitsPerPixel(target);
                if (mode == ViewMode::Perspective) perspective.position += offset;
                target += offset;
            }
        }
        if (gesture != Gesture::None || linkStart) invalidate();
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

Viewport::Viewport() : p(std::make_unique<Impl>()) {}

Viewport::~Viewport() {
    if (p->window) DestroyWindow(p->window);
}

void Viewport::create(HWND parent, Document& doc, Hooks hooks) {
    const auto instance = GetModuleHandleW(nullptr);
    static const bool registered = [instance] {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Impl::proc;
        cls.hInstance = instance;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = windowClass;
        return RegisterClassW(&cls) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    if (!registered) throw std::runtime_error("Unable to register editor viewport.");
    p->doc = &doc;
    p->hooks = std::move(hooks);
    if (!CreateWindowExW(0, windowClass, L"Scene viewport", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                         0, 0, 0, 0, parent, nullptr, instance, p.get()))
        throw std::runtime_error("Unable to create editor viewport.");
    SetTimer(p->window, 1, 16, nullptr);
    p->refresh();
}

HWND Viewport::hwnd() const { return p->window; }
void Viewport::refresh() { p->refresh(); }
bool Viewport::capture(const Path& bmp) { return p->render() && p->renderer->captureBmp(bmp); }
void Viewport::focusSelection() {
    p->cancel();
    p->focus(true);
}

Vec Viewport::placement() const {
    if (const auto point = p->footprint({p->width * 0.5f, p->height * 0.5f})) return *point;
    return {viewport::snap(p->target.x, p->distanceSnap), viewport::snap(p->target.y, p->distanceSnap), 0};
}

void Viewport::setView(int mode) {
    if (mode < 0 || mode > 3 || static_cast<ViewMode>(mode) == p->mode) return;
    p->cancel();
    p->mode = static_cast<ViewMode>(mode);
    if (p->mode == ViewMode::Perspective)
        p->perspective.position = p->target - direction(p->perspective.yaw, p->perspective.pitch) * p->frameDistance;
    p->invalidate();
}

void Viewport::setTool(int mode) {
    if (mode < 0 || mode > 5 || static_cast<Tool>(mode) == p->tool) return;
    p->cancel();
    p->tool = static_cast<Tool>(mode);
    p->invalidate();
}

void Viewport::setSnap(float distance, float angle) {
    p->distanceSnap = std::isfinite(distance) && distance > 0 ? distance : 0;
    p->angleSnap = std::isfinite(angle) && angle > 0 ? angle : 0;
}

void Viewport::overlay(int index, bool on) {
    if (index >= 0 && static_cast<size_t>(index) < p->overlays.size()) {
        p->overlays[index] = on;
        p->invalidate();
    }
}

}
