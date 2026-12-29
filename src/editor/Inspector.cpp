#include "Inspector.hpp"

#include <commctrl.h>
#include <commdlg.h>
#include <uxtheme.h>

#include <algorithm>
#include <charconv>
#include <limits>
#include <span>
#include <stdexcept>

namespace editor {
namespace {
constexpr COLORREF panelColor = RGB(31,35,43);
constexpr COLORREF headerColor = RGB(37,43,53);
constexpr COLORREF fieldColor = RGB(24,28,36);
constexpr COLORREF borderColor = RGB(58,69,85);
constexpr COLORREF textColor = RGB(224,230,240);
constexpr COLORREF mutedColor = RGB(167,180,199);
constexpr COLORREF accentColor = RGB(72,210,187);
constexpr COLORREF errorColor = RGB(255,154,149);

std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const auto length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length,
                                         nullptr, 0, nullptr, nullptr);
    if (!size) throw std::runtime_error("Invalid Unicode text.");
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length,
                        result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring wide(std::string_view value) {
    if (value.empty()) return {};
    const auto length = static_cast<int>(value.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), length, nullptr, 0);
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), length, result.data(), size);
    return result;
}

std::wstring_view trimmed(std::wstring_view value) {
    constexpr auto space = L" \t\r\n";
    const auto first = value.find_first_not_of(space);
    if (first == std::wstring_view::npos) return {};
    return value.substr(first, value.find_last_not_of(space) - first + 1);
}

std::wstring editText(HWND edit) {
    std::wstring value(GetWindowTextLengthW(edit) + 1, L'\0');
    value.resize(GetWindowTextW(edit, value.data(), static_cast<int>(value.size())));
    return value;
}

void fill(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void label(HDC dc, RECT rect, std::wstring_view value, HFONT font, COLORREF color, UINT flags) {
    const auto oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, value.data(), static_cast<int>(value.size()), &rect, DT_NOPREFIX | flags);
    SelectObject(dc, oldFont);
}

enum class Type { Text, Decimal, Positive, Nonnegative, Fov, Index, Toggle, Vector, Size, Rotation,
                  Color, Mesh, Texture };

struct Field {
    const wchar_t* group;
    const wchar_t* label;
    const char* key;
    Type type;
    Json initial;
    bool animation = false;
};

const Field entityFields[] = {
    {L"Transform", L"Position", "position", Type::Vector, {0, 0, 0}},
    {L"Transform", L"Size", "size", Type::Size, {1, 1, 1}},
    {L"Transform", L"Rotation (°)", "rotation", Type::Rotation, {0, 0, 0}},
    {L"Appearance", L"Visible", "visible", Type::Toggle, true},
    {L"Appearance", L"Tint", "color", Type::Color, {1, 1, 1, 1}},
    {L"Appearance", L"Mesh", "mesh", Type::Mesh, ""},
    {L"Appearance", L"Texture", "texture", Type::Texture, ""},
    {L"Animation", L"Initial clip", "clip", Type::Text, "", true},
    {L"Animation", L"Loop", "loop", Type::Toggle, true, true},
    {L"Animation", L"Speed", "speed", Type::Nonnegative, 1, true},
    {L"Physics", L"Solid", "solid", Type::Toggle, true},
    {L"Physics", L"Trigger", "trigger", Type::Toggle, false},
    {L"Physics", L"Dynamic", "dynamic", Type::Toggle, false},
    {L"Physics", L"Velocity", "velocity", Type::Vector, {0, 0, 0}},
    {L"Physics", L"Gravity", "gravity", Type::Decimal, 0},
    {L"Physics", L"Owner (entity ID)", "owner", Type::Index, 0},
    {L"Identity", L"Name", "name", Type::Text, ""},
    {L"Identity", L"Tag", "tag", Type::Text, ""}
};
const Field sceneFields[] = {
    {L"Appearance", L"Background", "background", Type::Color, {0.06, 0.08, 0.13, 1}}
};
const Field cameraFields[] = {
    {L"Transform", L"Position", "position", Type::Vector, {0, 0, 0}},
    {L"Transform", L"Yaw (°)", "yaw", Type::Decimal, 0},
    {L"Transform", L"Pitch (°)", "pitch", Type::Decimal, 0},
    {L"Lens", L"Field of view (°)", "fov", Type::Fov, 80}
};
const Field lightFields[] = {
    {L"Transform", L"Position", "position", Type::Vector, {0, 0, 0}},
    {L"Light", L"Color", "color", Type::Color, {1, 1, 1, 1}},
    {L"Light", L"Radius", "radius", Type::Positive, 10},
    {L"Light", L"Intensity", "intensity", Type::Decimal, 1}
};
const Field waypointFields[] = {
    {L"Navigation", L"Position", "", Type::Vector, {0, 0, 0}}
};
const Field edgeFields[] = {
    {L"Navigation", L"From waypoint (index)", "", Type::Index, 0},
    {L"Navigation", L"To waypoint (index)", "", Type::Index, 0}
};

std::span<const Field> fields(Kind kind) {
    switch (kind) {
    case Kind::Scene: return sceneFields;
    case Kind::Camera: return cameraFields;
    case Kind::Entity: return entityFields;
    case Kind::Light: return lightFields;
    case Kind::Waypoint: return waypointFields;
    case Kind::Edge: return edgeFields;
    }
    return {};
}

const wchar_t* kindLabel(Kind kind, bool plural) {
    switch (kind) {
    case Kind::Scene: return L"Scene";
    case Kind::Camera: return L"Camera";
    case Kind::Entity: return plural ? L"entities" : L"Entity";
    case Kind::Light: return plural ? L"lights" : L"Light";
    case Kind::Waypoint: return plural ? L"waypoints" : L"Waypoint";
    case Kind::Edge: return plural ? L"edges" : L"Edge";
    }
    return L"";
}

const char* listKey(Kind kind) {
    switch (kind) {
    case Kind::Entity: return "entities";
    case Kind::Light: return "lights";
    case Kind::Waypoint: return "waypoints";
    case Kind::Edge: return "edges";
    default: throw std::logic_error("Invalid scene list.");
    }
}

template<class Value>
Value& object(Value& scene, Ref ref) {
    if (ref.kind == Kind::Scene) return scene;
    if (ref.kind == Kind::Camera) return scene["camera"];
    return scene.at(listKey(ref.kind)).at(ref.index);
}

int components(Type type) {
    switch (type) {
    case Type::Color: return 4;
    case Type::Vector: case Type::Size: case Type::Rotation: return 3;
    default: return 1;
    }
}

bool isAsset(Type type) { return type == Type::Mesh || type == Type::Texture; }

size_t edgeEndpoint(const Field& field) { return &field == &edgeFields[0] ? 0u : 1u; }

Json fieldValue(const Json& scene, Ref ref, const Field& field) {
    if (ref.kind == Kind::Camera && !scene.contains("camera")) return field.initial;
    const Json* target = &object(scene, ref);
    if (ref.kind == Kind::Edge) return target->at(edgeEndpoint(field));
    if (ref.kind == Kind::Waypoint) return *target;
    if (field.animation) {
        if (!target->contains("animation")) return field.initial;
        target = &target->at("animation");
    }
    const auto value = target->find(field.key);
    return value == target->end() ? field.initial : *value;
}

Json componentValue(const Json& value, size_t index) {
    if (!value.is_array()) return value;
    return index < value.size() ? value.at(index) : Json(1);
}

void writeField(Json& scene, Ref ref, const Field& field, const Json& value) {
    auto& target = object(scene, ref);
    if (ref.kind == Kind::Waypoint) target = value;
    else if (ref.kind == Kind::Edge) target.at(edgeEndpoint(field)) = value;
    else if (!field.animation) target[field.key] = value;
    else if (field.type == Type::Text && value == "") target.erase("animation");
    else target["animation"][field.key] = value;
}

std::wstring display(const Json& value) {
    if (value.is_string()) return wide(value.get_ref<const std::string&>());
    if (value.is_number_float()) {
        char buffer[64];
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value.get<double>());
        return wide(std::string_view(buffer, result.ptr));
    }
    return wide(value.dump());
}

Json input(const Path& root, Type type, std::wstring_view text) {
    if (type == Type::Text) return utf8(text);
    if (isAsset(type)) {
        const auto path = trimmed(text);
        return path.empty() ? std::string{} : inspector::assetPath(root, Path(path));
    }
    if (type == Type::Index) return inspector::readIndex(text);
    const auto value = inspector::readDecimal(text);
    if ((type == Type::Positive || type == Type::Size) && static_cast<float>(value) <= 0)
        throw std::runtime_error("Enter a value greater than zero.");
    if (type == Type::Nonnegative && value < 0)
        throw std::runtime_error("Enter a value of zero or greater.");
    if (type == Type::Fov && (static_cast<float>(value) <= 0 || static_cast<float>(value) >= 180))
        throw std::runtime_error("Field of view must be between 0 and 180 degrees.");
    if (type == Type::Color && (value < 0 || value > 1))
        throw std::runtime_error("Color channels must be between 0 and 1.");
    return value;
}

Path fromUtf8(const std::string& value) {
    return std::u8string(value.begin(), value.end());
}

void validateAsset(ge::MeshCache& meshes, const Path& root, const Json& entity,
                   const Field& field) {
    if (field.type == Type::Texture) {
        const auto texture = entity.at("texture").get<std::string>();
        if (!texture.empty()) ge::loadImage(root / fromUtf8(texture));
        return;
    }
    const auto mesh = entity.value("mesh", std::string{});
    const auto animation = entity.value("animation", Json::object());
    const auto clip = animation.value("clip", std::string{});
    if (mesh.empty()) {
        if (!clip.empty()) throw std::runtime_error("An initial clip requires an animated mesh.");
        return;
    }
    const auto asset = meshes.get(mesh);
    if (clip.empty()) return;
    if (asset->skins.empty() || !std::any_of(asset->clips.begin(), asset->clips.end(),
                 [&](const ge::Clip& available) { return available.name == clip; }))
        throw std::runtime_error("The animated mesh has no clip named " + clip + ".");
}
}

namespace inspector {
double readDecimal(std::wstring_view text) {
    auto value = utf8(trimmed(text));
    std::string_view number(value);
    if (number.starts_with('+')) {
        number.remove_prefix(1);
        if (number.starts_with('-')) throw std::runtime_error("Enter a finite number.");
    }
    double result = 0;
    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size() ||
        !std::isfinite(result) || std::abs(result) > std::numeric_limits<float>::max())
        throw std::runtime_error("Enter a finite number in the engine's range.");
    return result;
}

unsigned readIndex(std::wstring_view text) {
    const auto value = utf8(trimmed(text));
    unsigned result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        throw std::runtime_error("Enter a nonnegative whole number.");
    return result;
}

std::string assetPath(const Path& root, const Path& file) {
    if (root.empty() || file.empty() || (file.has_root_path() && !file.is_absolute()))
        throw std::runtime_error("Choose a file inside the game folder.");
    for (const auto& part : file.relative_path()) {
        const auto& text = part.native();
        if (part != L"." && part != L".." && (text.find(L':') != std::wstring::npos ||
                                             text.find(L'\0') != std::wstring::npos))
            throw std::runtime_error("Choose an asset file.");
    }
    std::error_code error;
    const Path base = std::filesystem::canonical(root, error);
    if (error) throw std::runtime_error("The game folder is unavailable.");
    const Path candidate = std::filesystem::canonical(file.is_absolute() ? file : base / file, error);
    if (error) throw std::runtime_error("The asset file could not be found.");
    const auto relative = candidate.lexically_relative(base);
    if (relative.empty() || *relative.begin() == L"..")
        throw std::runtime_error("Choose a file inside the game folder.");
    if (!std::filesystem::is_regular_file(candidate, error))
        throw std::runtime_error("Choose an asset file.");
    const auto bytes = relative.generic_u8string();
    return {bytes.begin(), bytes.end()};
}
}

struct Inspector::Impl {
    struct Row {
        const Field* field;
        std::array<HWND, 4> edits{};
        std::array<bool, 4> changed{};
        std::array<bool, 4> mixed{};
        HWND button = nullptr;
        std::optional<bool> checked;
        std::optional<COLORREF> swatch;
        bool available = true;
        bool section = false;
        int y = 0;
    };

    struct Update {
        bool& flag;
        bool previous;
        explicit Update(bool& value) : flag(value), previous(std::exchange(value, true)) {}
        ~Update() { flag = previous; }
    };

    HWND panel = nullptr, view = nullptr;
    Document* doc = nullptr;
    Hooks hooks;
    HBRUSH fieldBrush = CreateSolidBrush(fieldColor);
    HFONT font = nullptr, headingFont = nullptr, sectionFont = nullptr;
    UINT dpi = 96;
    std::vector<Row> rows;
    Selection shown;
    Path game, file;
    std::wstring caption, notice;
    int offset = 0, extent = 0, wheelDelta = 0;
    bool updating = false;

    ~Impl() {
        updating = true;
        if (IsWindow(panel)) DestroyWindow(panel);
        if (font) DeleteObject(font);
        if (headingFont) DeleteObject(headingFont);
        if (sectionFont) DeleteObject(sectionFont);
        DeleteObject(fieldBrush);
    }

    int px(int dip) const { return MulDiv(dip, dpi, 96); }
    int headerHeight() const { return px(62); }
    int footerHeight() const { return px(48); }
    int rowHeight(const Row& row) const {
        return px(row.field->type == Type::Toggle ? 33 : components(row.field->type) > 1 ? 66 : 53);
    }
    int editTop(const Row& row) const { return row.y + px(components(row.field->type) > 1 ? 33 : 19); }
    bool multi() const { return shown.size() > 1; }

    Selection selection() const {
        if (doc->root.empty()) return {};
        return doc->selection.empty() ? Selection{{Kind::Scene, 0}} : doc->selection;
    }

    bool stillSelected() const { return game == doc->root && file == doc->file && shown == selection(); }

    void updateFonts() {
        const auto nextDpi = GetDpiForWindow(panel);
        if (font && dpi == nextDpi) return;
        dpi = nextDpi ? nextDpi : 96;
        const auto make = [&](int points, int weight) {
            return CreateFontW(-MulDiv(points, dpi, 72), 0, 0, 0, weight,
                               FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        };
        const auto oldFont = font, oldHeading = headingFont, oldSection = sectionFont;
        font = make(9, FW_NORMAL);
        headingFont = make(14, FW_SEMIBOLD);
        sectionFont = make(9, FW_SEMIBOLD);
        for (auto& row : rows)
            for (const auto edit : row.edits)
                if (edit) SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        if (oldFont) DeleteObject(oldFont);
        if (oldHeading) DeleteObject(oldHeading);
        if (oldSection) DeleteObject(oldSection);
    }

    HWND control(const wchar_t* type, DWORD style, const wchar_t* name) {
        const auto window = CreateWindowExW(0, type, name, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                                            0, 0, 1, 1, view, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) throw std::runtime_error("Could not create an inspector control.");
        SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        SetWindowTheme(window, L"DarkMode_Explorer", nullptr);
        const UINT_PTR subclass = std::wstring_view(type) == L"EDIT" ? 1 : 2;
        SetWindowSubclass(window, controlProc, subclass, reinterpret_cast<DWORD_PTR>(this));
        return window;
    }

    void buildRows() {
        for (auto& row : rows) {
            for (const auto edit : row.edits)
                if (edit) DestroyWindow(edit);
            if (row.button) DestroyWindow(row.button);
        }
        rows.clear();
        offset = 0;
        wheelDelta = 0;
        if (shown.empty()) return;
        const auto kind = shown.front().kind;
        if (!std::all_of(shown.begin(), shown.end(), [kind](Ref ref) { return ref.kind == kind; }))
            return;
        std::wstring_view group;
        for (const auto& field : fields(kind)) {
            auto& row = rows.emplace_back(Row{&field});
            row.section = group != field.group;
            group = field.group;
            if (field.type != Type::Toggle) {
                for (int i = 0; i < components(field.type); ++i) {
                    const auto edit = control(L"EDIT", ES_AUTOHSCROLL, L"");
                    row.edits[i] = edit;
                    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                                 MAKELPARAM(px(6), px(6)));
                }
            }
            if (field.type == Type::Toggle || isAsset(field.type) || field.type == Type::Color)
                row.button = control(L"BUTTON", BS_OWNERDRAW | BS_NOTIFY, field.label);
        }
    }

    void sync() {
        caption.clear();
        if (shown.empty()) caption = L"No game open";
        else if (rows.empty()) caption = std::to_wstring(shown.size()) + L" selected";
        else {
            const Ref first = shown.front();
            if (multi()) caption = std::to_wstring(shown.size()) + L" " + kindLabel(first.kind, true);
            else {
                caption = kindLabel(first.kind, false);
                if (first.kind == Kind::Entity) {
                    const auto& entity = object(doc->data, first);
                    const auto name = entity.value("name", std::string{});
                    if (!name.empty()) caption += L"  ·  " + wide(name);
                    else caption += L" " + std::to_wstring(first.index + 1);
                } else if (first.kind == Kind::Waypoint || first.kind == Kind::Edge ||
                           first.kind == Kind::Light) {
                    caption += L" " + std::to_wstring(first.index);
                }
            }
        }
        for (auto& row : rows) {
            const auto& field = *row.field;
            const auto type = field.type;
            auto common = [&](size_t index) -> std::optional<Json> {
                const auto initial = componentValue(fieldValue(doc->data, shown.front(), field), index);
                for (auto it = shown.begin() + 1; it != shown.end(); ++it)
                    if (componentValue(fieldValue(doc->data, *it, field), index) != initial)
                        return std::nullopt;
                return initial;
            };
            row.available = !(multi() && std::string_view(field.key) == "name");
            if (field.animation && type != Type::Text)
                row.available = std::all_of(shown.begin(), shown.end(), [&](Ref ref) {
                    return object(doc->data, ref).contains("animation");
                });
            for (int i = 0; i < components(type); ++i) {
                if (!row.edits[i] || row.changed[i]) continue;
                const auto value = common(i);
                row.mixed[i] = !value;
                const std::wstring displayValue = value ? display(*value) : L"";
                if (editText(row.edits[i]) != displayValue)
                    SetWindowTextW(row.edits[i], displayValue.c_str());
                const auto hint = !value ? L"Mixed" : field.animation && type == Type::Text ? L"No clip" : L"";
                SendMessageW(row.edits[i], EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(hint));
                EnableWindow(row.edits[i], row.available);
            }
            if (type == Type::Toggle) {
                const auto value = common(0);
                row.checked = value ? std::optional(value->get<bool>()) : std::nullopt;
            }
            if (type == Type::Color) {
                const auto r = common(0), g = common(1), b = common(2);
                const auto channel = [](const Json& value) {
                    return static_cast<int>(std::lround(255 * std::clamp(value.get<double>(), 0.0, 1.0)));
                };
                row.swatch = r && g && b ? std::optional(RGB(channel(*r), channel(*g), channel(*b)))
                                          : std::nullopt;
            }
            if (row.button) {
                EnableWindow(row.button, row.available);
                InvalidateRect(row.button, nullptr, FALSE);
            }
        }
        InvalidateRect(panel, nullptr, FALSE);
    }

    void refresh() {
        if (!panel) return;
        const auto next = selection();
        const Update lock(updating);
        if (game != doc->root || file != doc->file || shown != next) {
            game = doc->root;
            file = doc->file;
            shown = next;
            notice.clear();
            buildRows();
        }
        sync();
        arrange();
    }

    void arrange() {
        RECT client{};
        GetClientRect(panel, &client);
        MoveWindow(view, 0, headerHeight(), client.right,
                   std::max(0L, client.bottom - headerHeight() - footerHeight()), TRUE);
        layout();
    }

    void layout() {
        if (!view) return;
        int y = px(10);
        for (auto& row : rows) {
            if (row.section) y += px(30);
            row.y = y;
            y += rowHeight(row);
        }
        extent = y + px(6);

        RECT area{};
        GetClientRect(view, &area);
        offset = std::clamp(offset, 0, std::max(0, extent - static_cast<int>(area.bottom)));
        SCROLLINFO scroll{sizeof(scroll), SIF_RANGE | SIF_PAGE | SIF_POS};
        scroll.nMax = extent - 1;
        scroll.nPage = static_cast<UINT>(area.bottom);
        scroll.nPos = offset;
        SetScrollInfo(view, SB_VERT, &scroll, TRUE);
        GetClientRect(view, &area);

        const int pad = px(16), gap = px(5), editHeight = px(25);
        const int usable = std::max(px(65), static_cast<int>(area.right) - 2 * pad);
        for (const auto& row : rows) {
            const auto type = row.field->type;
            const int buttonWidth = type == Type::Toggle ? px(62) :
                                    type == Type::Color ? px(30) : px(66);
            const int top = editTop(row) - offset;
            if (row.button)
                MoveWindow(row.button, pad + usable - buttonWidth,
                           type == Type::Toggle ? row.y - offset : top,
                           buttonWidth, editHeight, TRUE);
            const int count = components(type);
            const int region = usable - (row.button ? buttonWidth + gap : 0);
            for (int i = 0; i < count; ++i) {
                if (!row.edits[i]) continue;
                const int start = pad + region * i / count;
                const int end = pad + region * (i + 1) / count - (i + 1 < count ? gap : 0);
                MoveWindow(row.edits[i], start + 1, top + 1, std::max(1, end - start - 2),
                           editHeight - 2, TRUE);
            }
        }
        InvalidateRect(view, nullptr, FALSE);
    }

    void scrollTo(int value) {
        RECT rect{};
        GetClientRect(view, &rect);
        const int next = std::clamp(value, 0, std::max(0, extent - static_cast<int>(rect.bottom)));
        if (next == offset) return;
        offset = next;
        layout();
    }

    void ensureVisible(const Row& row) {
        RECT rect{};
        GetClientRect(view, &rect);
        if (row.y < offset) scrollTo(row.y - px(2));
        else if (row.y + rowHeight(row) > offset + rect.bottom)
            scrollTo(row.y + rowHeight(row) - rect.bottom + px(2));
    }

    void wheel(int delta) {
        wheelDelta += delta;
        const int ticks = wheelDelta / WHEEL_DELTA;
        wheelDelta %= WHEEL_DELTA;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        RECT rect{};
        GetClientRect(view, &rect);
        const int step = lines == WHEEL_PAGESCROLL ? rect.bottom : px(static_cast<int>(lines) * 18);
        scrollTo(offset - ticks * step);
    }

    void scroll(int code) {
        SCROLLINFO info{sizeof(info), SIF_TRACKPOS | SIF_PAGE};
        GetScrollInfo(view, SB_VERT, &info);
        int next = offset;
        switch (code) {
        case SB_LINEUP: next -= px(20); break;
        case SB_LINEDOWN: next += px(20); break;
        case SB_PAGEUP: next -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: next += static_cast<int>(info.nPage); break;
        case SB_THUMBTRACK: next = info.nTrackPos; break;
        case SB_TOP: next = 0; break;
        case SB_BOTTOM: next = extent; break;
        }
        scrollTo(next);
    }

    void report(std::string message) {
        notice = wide(message);
        InvalidateRect(panel, nullptr, FALSE);
        if (hooks.message) hooks.message(message);
    }

    void apply(const Field& field, size_t index, std::span<const Json> values) {
        if (!stillSelected()) return;
        Json next = doc->data;
        bool changed = false;
        std::optional<ge::MeshCache> meshes;
        if (isAsset(field.type) || (field.animation && field.type == Type::Text))
            meshes.emplace(game);
        for (const auto ref : shown) {
            auto value = fieldValue(next, ref, field);
            bool edited = false;
            for (size_t i = 0; i < values.size(); ++i) {
                const auto component = index + i;
                if (componentValue(value, component) == values[i]) continue;
                if (value.is_array()) value[component] = values[i];
                else value = values[i];
                edited = true;
            }
            if (!edited) continue;
            writeField(next, ref, field, value);
            if (meshes && !(field.animation && value == ""))
                validateAsset(*meshes, game, object(next, ref), field);
            changed = true;
        }
        if (!changed) return;
        if (std::string_view(field.key) == "name") {
            const auto oldName = fieldValue(doc->data, shown.front(), field).get<std::string>();
            if (!oldName.empty() &&
                MessageBoxW(panel, L"Lua scripts may look up this entity by name. Rename it?",
                            L"Rename entity", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                return;
        }
        doc->apply(std::move(next), doc->selection);
        if (hooks.changed) hooks.changed();
    }

    void commit(Row& row, size_t index, bool save) {
        if (updating || !row.changed[index]) return;
        const Update lock(updating);
        row.changed[index] = false;
        if (!stillSelected()) return;
        notice.clear();
        if (save && row.available) {
            try {
                const auto value = input(game, row.field->type, editText(row.edits[index]));
                apply(*row.field, index, std::span(&value, 1));
            } catch (const std::exception& e) {
                report(utf8(row.field->label) + " — " + e.what());
            }
        }
        sync();
    }

    void click(Row& row) {
        if (updating || !row.available || !stillSelected()) return;
        const Update lock(updating);
        notice.clear();
        try {
            const auto type = row.field->type;
            if (type == Type::Toggle) {
                const Json value = !row.checked.value_or(false);
                apply(*row.field, 0, std::span(&value, 1));
            } else if (type == Type::Color) {
                CHOOSECOLORW dialog{sizeof(dialog)};
                static std::array<COLORREF, 16> customColors{};
                dialog.hwndOwner = panel;
                dialog.rgbResult = row.swatch.value_or(RGB(255,255,255));
                dialog.lpCustColors = customColors.data();
                dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
                if (ChooseColorW(&dialog)) {
                    const auto rgb = dialog.rgbResult;
                    const Json channels[] = {GetRValue(rgb) / 255.0, GetGValue(rgb) / 255.0,
                                             GetBValue(rgb) / 255.0};
                    apply(*row.field, 0, channels);
                }
            } else {
                std::vector<wchar_t> filename(32768);
                OPENFILENAMEW dialog{sizeof(dialog)};
                dialog.hwndOwner = panel;
                dialog.lpstrFilter = type == Type::Mesh ?
                    L"glTF meshes\0*.glb;*.gltf\0All files\0*.*\0" :
                    L"Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tiff;*.ico;*.webp\0All files\0*.*\0";
                dialog.lpstrFile = filename.data();
                dialog.nMaxFile = static_cast<DWORD>(filename.size());
                dialog.lpstrInitialDir = game.c_str();
                dialog.lpstrTitle = type == Type::Mesh ? L"Choose a mesh inside the game folder"
                                                      : L"Choose a texture inside the game folder";
                dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                               OFN_EXPLORER | OFN_HIDEREADONLY;
                if (GetOpenFileNameW(&dialog)) {
                    const Json value = inspector::assetPath(game, Path(filename.data()));
                    apply(*row.field, 0, std::span(&value, 1));
                } else if (CommDlgExtendedError()) {
                    throw std::runtime_error("Could not open the asset picker.");
                }
            }
        } catch (const std::exception& e) {
            report(utf8(row.field->label) + " — " + e.what());
        }
        sync();
    }

    void command(HWND control, unsigned code) {
        if (updating || !control) return;
        for (auto& row : rows) {
            if (control == row.button) {
                if (code == BN_CLICKED) click(row);
                if (code == BN_SETFOCUS) ensureVisible(row);
                return;
            }
            const auto it = std::find(row.edits.begin(), row.edits.end(), control);
            if (it == row.edits.end()) continue;
            const auto index = static_cast<size_t>(it - row.edits.begin());
            if (code == EN_CHANGE) row.changed[index] = true;
            if (code == EN_KILLFOCUS) commit(row, index, true);
            if (code == EN_SETFOCUS) ensureVisible(row);
            return;
        }
    }

    bool key(HWND control, WPARAM key) {
        if (key != VK_RETURN && key != VK_ESCAPE && key != VK_DELETE && key != VK_BACK) return false;
        for (auto& row : rows) {
            if (control == row.button) return false;
            const auto it = std::find(row.edits.begin(), row.edits.end(), control);
            if (it == row.edits.end()) continue;
            const auto index = static_cast<size_t>(it - row.edits.begin());
            if (key == VK_DELETE || key == VK_BACK) {
                if (row.mixed[index] && (row.field->type == Type::Text || isAsset(row.field->type)))
                    row.changed[index] = true;
                return false;
            }
            commit(row, index, key == VK_RETURN);
            if (key == VK_ESCAPE) SendMessageW(control, EM_SETSEL, 0, -1);
            return true;
        }
        return false;
    }

    static LRESULT CALLBACK controlProc(HWND control, UINT message, WPARAM wp, LPARAM lp,
                                        UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Impl*>(data);
        switch (message) {
        case WM_GETDLGCODE:
            if (id == 1 && lp && (wp == VK_RETURN || wp == VK_ESCAPE))
                return DefSubclassProc(control, message, wp, lp) | DLGC_WANTMESSAGE;
            break;
        case WM_KEYDOWN:
            if (self.key(control, wp)) return 0;
            break;
        case WM_CHAR:
            if (id == 1 && (wp == L'\r' || wp == VK_ESCAPE)) return 0;
            break;
        case WM_MOUSEWHEEL:
            self.wheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        case WM_NCDESTROY:
            RemoveWindowSubclass(control, controlProc, id);
            break;
        }
        return DefSubclassProc(control, message, wp, lp);
    }

    void paintPanel(HDC dc, RECT client) const {
        fill(dc, client, panelColor);
        const RECT header{0, 0, client.right, headerHeight()};
        fill(dc, header, headerColor);
        fill(dc, RECT{0, header.bottom - 1, client.right, header.bottom}, borderColor);
        fill(dc, RECT{px(16), px(14), px(19), px(32)}, accentColor);
        label(dc, RECT{px(27), px(8), client.right - px(12), px(37)}, L"Inspector",
              headingFont, textColor, DT_SINGLELINE | DT_VCENTER);
        label(dc, RECT{px(16), px(34), client.right - px(12), px(57)}, caption,
              font, mutedColor, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        const LONG footerTop = client.bottom - footerHeight();
        fill(dc, RECT{0, footerTop, client.right, client.bottom}, headerColor);
        fill(dc, RECT{0, footerTop, client.right, footerTop + 1}, borderColor);
        if (!notice.empty()) {
            label(dc, RECT{px(16), footerTop + px(6), client.right - px(12), client.bottom - px(3)},
                  notice, font, errorColor, DT_WORDBREAK | DT_END_ELLIPSIS);
        } else if (!rows.empty()) {
            label(dc, RECT{px(16), footerTop, client.right - px(12), client.bottom},
                  L"Enter applies  ·  Esc resets", font, mutedColor, DT_SINGLELINE | DT_VCENTER);
        }
    }

    void paintView(HDC dc, RECT client) const {
        fill(dc, client, panelColor);
        const int pad = px(16);
        const LONG right = client.right - pad;
        if (rows.empty() && !shown.empty())
            label(dc, RECT{pad, px(16), right, px(96)},
                  L"Select items of one type to edit them together.", font, mutedColor, DT_WORDBREAK);
        for (const auto& row : rows) {
            const auto type = row.field->type;
            const int y = row.y - offset;
            if (row.section) {
                fill(dc, RECT{pad, y - px(28), right, y - px(27)}, borderColor);
                label(dc, RECT{pad, y - px(25), right, y - px(5)}, row.field->group,
                      sectionFont, accentColor, DT_SINGLELINE | DT_VCENTER);
            }
            if (type == Type::Toggle) {
                label(dc, RECT{pad, y, right - px(68), y + px(25)}, row.field->label,
                      font, row.available ? textColor : mutedColor, DT_SINGLELINE | DT_VCENTER);
                continue;
            }

            std::wstring name = row.field->label;
            if (!row.available) name += row.field->animation ? L" (set a clip first)" : L" (single selection)";
            label(dc, RECT{pad, y, right, y + px(18)}, name, font, textColor,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            const int count = components(type);
            const std::array<std::wstring_view, 4> axis =
                type == Type::Color ? std::array<std::wstring_view, 4>{L"R", L"G", L"B", L"A"} :
                type == Type::Rotation ? std::array<std::wstring_view, 4>{L"Pitch", L"Yaw", L"Roll", L""} :
                                         std::array<std::wstring_view, 4>{L"X", L"Y", L"Z", L""};
            for (int i = 0; i < count; ++i) {
                RECT edit{};
                GetWindowRect(row.edits[i], &edit);
                MapWindowPoints(nullptr, view, reinterpret_cast<POINT*>(&edit), 2);
                if (count > 1)
                    label(dc, RECT{edit.left + px(2), y + px(17), edit.right, y + px(33)},
                          axis[i], font, mutedColor, DT_SINGLELINE | DT_VCENTER);
                InflateRect(&edit, 1, 1);
                const auto brush = CreateSolidBrush(GetFocus() == row.edits[i] ? accentColor : borderColor);
                FrameRect(dc, &edit, brush);
                DeleteObject(brush);
            }
        }
    }

    void button(const DRAWITEMSTRUCT& item) const {
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const Row& candidate) {
            return candidate.button == item.hwndItem;
        });
        if (row == rows.end()) return;
        const auto type = row->field->type;
        const auto background = item.itemState & ODS_SELECTED ? borderColor : headerColor;
        auto rect = item.rcItem;
        fill(item.hDC, rect, background);
        const auto line = item.itemState & ODS_FOCUS ? accentColor : borderColor;
        const auto brush = CreateSolidBrush(line);
        FrameRect(item.hDC, &rect, brush);
        DeleteObject(brush);
        if (type == Type::Color && row->swatch) {
            InflateRect(&rect, -px(5), -px(5));
            fill(item.hDC, rect, *row->swatch);
            return;
        }
        const wchar_t* captionText = type == Type::Toggle ?
            (row->checked ? (*row->checked ? L"On" : L"Off") : L"Mixed") :
            type == Type::Color ? L"…" : L"Browse";
        const COLORREF color = item.itemState & ODS_DISABLED ? mutedColor :
                               row->checked.value_or(false) ? accentColor : textColor;
        label(item.hDC, rect, captionText, font, color, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }

    LRESULT message(HWND window, UINT id, WPARAM wp, LPARAM lp) {
        const bool content = window == view;
        switch (id) {
        case WM_SIZE:
            if (window == panel) {
                updateFonts();
                arrange();
            }
            return 0;
        case WM_DPICHANGED_AFTERPARENT:
            if (window == panel) {
                updateFonts();
                arrange();
                InvalidateRect(panel, nullptr, FALSE);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PRINTCLIENT: {
            RECT rect{};
            GetClientRect(window, &rect);
            if (content) paintView(reinterpret_cast<HDC>(wp), rect);
            else paintPanel(reinterpret_cast<HDC>(wp), rect);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(window, &paint);
            RECT rect{};
            GetClientRect(window, &rect);
            if (content) paintView(dc, rect);
            else paintPanel(dc, rect);
            EndPaint(window, &paint);
            return 0;
        }
        case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC:
            SetTextColor(reinterpret_cast<HDC>(wp), IsWindowEnabled(reinterpret_cast<HWND>(lp))
                         ? textColor : mutedColor);
            SetBkColor(reinterpret_cast<HDC>(wp), fieldColor);
            return reinterpret_cast<LRESULT>(fieldBrush);
        case WM_DRAWITEM:
            button(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_COMMAND:
            command(reinterpret_cast<HWND>(lp), HIWORD(wp));
            InvalidateRect(view, nullptr, FALSE);
            return 0;
        case WM_VSCROLL:
            scroll(LOWORD(wp));
            return 0;
        case WM_MOUSEWHEEL:
            wheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        case WM_NCDESTROY:
            if (window == view) view = nullptr;
            if (window == panel) panel = nullptr;
            break;
        }
        return DefWindowProcW(window, id, wp, lp);
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_NCCREATE) {
            const auto create = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self) return DefWindowProcW(window, message, wp, lp);
        try {
            return self->message(window, message, wp, lp);
        } catch (const std::exception& e) {
            self->report(e.what());
            return 0;
        }
    }
};

Inspector::Inspector() : p(std::make_unique<Impl>()) {}
Inspector::~Inspector() = default;

void Inspector::create(HWND parent, Document& doc, Hooks hooks) {
    p->doc = &doc;
    p->hooks = std::move(hooks);
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW cls{sizeof(cls)};
    cls.style = CS_HREDRAW | CS_VREDRAW;
    cls.lpfnWndProc = Impl::windowProc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"StandaloneEngineInspector";
    if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("Could not register the inspector window.");
    p->panel = CreateWindowExW(WS_EX_CONTROLPARENT, cls.lpszClassName, L"Inspector",
                               WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 1, 1,
                               parent, nullptr, instance, p.get());
    if (!p->panel) throw std::runtime_error("Could not create the inspector window.");
    p->view = CreateWindowExW(WS_EX_CONTROLPARENT, cls.lpszClassName, L"Inspector fields",
                              WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_VSCROLL, 0, 0, 1, 1,
                              p->panel, nullptr, instance, p.get());
    if (!p->view) throw std::runtime_error("Could not create the inspector fields.");
    SetWindowTheme(p->view, L"DarkMode_Explorer", nullptr);
    p->updateFonts();
    p->refresh();
}

HWND Inspector::hwnd() const { return p->panel; }

void Inspector::refresh() { p->refresh(); }
}
