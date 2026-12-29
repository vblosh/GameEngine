#include "Browser.hpp"

#include <commctrl.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <algorithm>
#include <stdexcept>

namespace editor {
namespace {
constexpr COLORREF background = RGB(31, 35, 43);
constexpr COLORREF field = RGB(22, 26, 33);
constexpr COLORREF foreground = RGB(224, 230, 240);
constexpr COLORREF accent = RGB(72, 210, 187);
constexpr COLORREF highlight = RGB(40, 67, 68);

enum class Group { Entities, Lights, Waypoints, Edges };
struct Row {
    std::wstring label;
    std::optional<Ref> ref;
    std::optional<Group> group;
    bool operator==(const Row&) const = default;
};

struct Asset {
    Path relative;
    bool mesh = false;
    bool operator==(const Asset&) const = default;
};

std::wstring wide(std::string_view input) {
    if (input.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
                                          static_cast<int>(input.size()), nullptr, 0);
    if (!count) return {};
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()),
                        result.data(), count);
    return result;
}

std::string utf8(const Path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

std::wstring textOf(HWND window) {
    const int length = GetWindowTextLengthW(window);
    std::wstring text(length + 1, L'\0');
    text.resize(GetWindowTextW(window, text.data(), length + 1));
    return text;
}

bool matches(std::wstring_view label, std::wstring_view query) {
    return query.empty() || FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
                                            label.data(), static_cast<int>(label.size()), query.data(),
                                            static_cast<int>(query.size()), nullptr, nullptr, nullptr, 0) >= 0;
}

bool reparsePoint(const Path& path) {
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

std::vector<Asset> readAssets(const Path& root) {
    std::vector<Asset> assets;
    if (root.empty()) return assets;
    std::error_code error;
    const auto options = std::filesystem::directory_options::skip_permission_denied;
    for (std::filesystem::recursive_directory_iterator item(root, options, error), end;
         !error && item != end; item.increment(error)) {
        const auto& path = item->path();
        if (reparsePoint(path)) {
            item.disable_recursion_pending();
            continue;
        }
        std::error_code status;
        if (!item->is_regular_file(status)) continue;
        auto extension = path.extension().wstring();
        for (auto& ch : extension) {
            if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        }
        const bool mesh = extension == L".gltf" || extension == L".glb";
        static constexpr std::wstring_view textures[] = {
            L".png", L".jpg", L".jpeg", L".jpe", L".bmp", L".gif", L".tif", L".tiff",
            L".ico", L".wdp", L".jxr", L".dds", L".heif", L".heic", L".webp"
        };
        if (mesh || std::ranges::find(textures, extension) != std::end(textures))
            assets.push_back({path.lexically_relative(root), mesh});
    }
    std::ranges::sort(assets, [](const Asset& left, const Asset& right) {
        const auto& a = left.relative.native();
        const auto& b = right.relative.native();
        const int cmp = CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
        return cmp == CSTR_EQUAL ? a < b : cmp == CSTR_LESS_THAN;
    });
    return assets;
}

std::wstring numbered(const wchar_t* name, size_t index) {
    return name + std::to_wstring(index);
}

int scaled(HWND window, int units) {
    return MulDiv(units, static_cast<int>(GetDpiForWindow(window)), 96);
}

HWND child(HWND parent, const wchar_t* type, const wchar_t* title, DWORD style) {
    HWND window = CreateWindowExW(0, type, title, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                                  parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) throw std::runtime_error("Cannot create browser control");
    return window;
}
}

struct Browser::State {
    Document& doc;
    Hooks hooks;
    std::function<void()> focusSelection;
    std::function<Vec()> placement;
    HWND treePanel = nullptr, assetPanel = nullptr;
    HWND sceneTitle = nullptr, assetTitle = nullptr, treeFilter = nullptr, assetFilter = nullptr;
    HWND treeView = nullptr, assetList = nullptr, refreshButton = nullptr;
    HFONT font = nullptr, titleFont = nullptr;
    UINT fontDpi = 0;
    HBRUSH paneBrush = CreateSolidBrush(background), fieldBrush = CreateSolidBrush(field);
    HBRUSH selectedBrush = CreateSolidBrush(highlight);
    bool syncingTree = false, sceneExpanded = true;
    std::array<bool, 4> expanded{true, true, true, true};
    std::vector<Row> rows;
    std::vector<HTREEITEM> handles;
    std::wstring sceneQuery;
    Path gameRoot;
    std::vector<Asset> allAssets, visibleAssets;

    State(Document& doc, Hooks hooks, std::function<void()> focus, std::function<Vec()> place)
        : doc(doc), hooks(std::move(hooks)), focusSelection(std::move(focus)), placement(std::move(place)) {}

    ~State() {
        if (treePanel) DestroyWindow(treePanel);
        if (assetPanel) DestroyWindow(assetPanel);
        DeleteObject(font);
        DeleteObject(titleFont);
        DeleteObject(paneBrush);
        DeleteObject(fieldBrush);
        DeleteObject(selectedBrush);
    }

    void create(HWND parent) {
        INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX), ICC_TREEVIEW_CLASSES};
        InitCommonControlsEx(&controls);
        treePanel = child(parent, L"STATIC", L"", WS_CLIPCHILDREN);
        assetPanel = child(parent, L"STATIC", L"", WS_CLIPCHILDREN);
        if (!SetWindowSubclass(treePanel, panelProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(assetPanel, panelProc, 1, reinterpret_cast<DWORD_PTR>(this)))
            throw std::runtime_error("Cannot initialize browser panes");

        sceneTitle = child(treePanel, L"STATIC", L"SCENE", SS_LEFT | SS_CENTERIMAGE);
        treeFilter = child(treePanel, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL);
        SendMessageW(treeFilter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search scene"));
        treeView = child(treePanel, WC_TREEVIEWW, L"", WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES |
                         TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_DISABLEDRAGDROP);
        TreeView_SetBkColor(treeView, background);
        TreeView_SetTextColor(treeView, foreground);
        TreeView_SetLineColor(treeView, RGB(107, 120, 134));
        SetWindowTheme(treeView, L"DarkMode_Explorer", nullptr);
        if (!SetWindowSubclass(treeView, treeProc, 1, reinterpret_cast<DWORD_PTR>(this)))
            throw std::runtime_error("Cannot initialize scene selection");

        assetTitle = child(assetPanel, L"STATIC", L"ASSETS", SS_LEFT | SS_CENTERIMAGE);
        refreshButton = child(assetPanel, L"BUTTON", L"Refresh", WS_TABSTOP | BS_OWNERDRAW);
        assetFilter = child(assetPanel, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL);
        SendMessageW(assetFilter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Filter meshes and textures"));
        assetList = child(assetPanel, L"LISTBOX", L"", WS_VSCROLL | WS_HSCROLL | WS_TABSTOP |
                          LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS);
        SetWindowTheme(assetList, L"DarkMode_Explorer", nullptr);
        if (!SetWindowSubclass(assetList, assetProc, 1, reinterpret_cast<DWORD_PTR>(this)))
            throw std::runtime_error("Cannot initialize asset activation");

        updateFonts();
        layout(treePanel);
        layout(assetPanel);
        refresh();
    }

    void updateFonts() {
        const UINT dpi = GetDpiForWindow(treePanel);
        if (!dpi || fontDpi == dpi) return;
        const int height = -MulDiv(9, dpi, 72);
        auto make = [&](int weight) {
            return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, L"Segoe UI");
        };
        const HFONT oldFont = font, oldTitle = titleFont;
        font = make(FW_NORMAL);
        titleFont = make(FW_SEMIBOLD);
        fontDpi = dpi;
        for (auto window : {treeFilter, treeView, assetFilter, assetList, refreshButton})
            SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        for (auto window : {sceneTitle, assetTitle})
            SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
        TreeView_SetItemHeight(treeView, scaled(treeView, 23));
        TreeView_SetIndent(treeView, scaled(treeView, 17));
        SendMessageW(assetList, LB_SETITEMHEIGHT, 0, scaled(assetList, 23));
        updateAssetExtent();
        for (auto window : {treeFilter, assetFilter})
            SendMessageW(window, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                         MAKELPARAM(scaled(window, 6), scaled(window, 6)));
        DeleteObject(oldFont);
        DeleteObject(oldTitle);
    }

    void layout(HWND pane) {
        RECT client{};
        GetClientRect(pane, &client);
        auto place = [&](HWND part, int x, int y, int width, int height) {
            MoveWindow(part, x, y, std::max(width, 0), std::max(height, 0), TRUE);
        };
        const int margin = scaled(pane, 10), gap = scaled(pane, 7);
        const int line = scaled(pane, 24), width = client.right - margin * 2;
        if (pane == treePanel) {
            place(sceneTitle, margin, gap, width, line);
            place(treeFilter, margin, gap + line, width, line);
            const int top = (gap + line) * 2;
            place(treeView, margin, top, width, client.bottom - top - margin);
        } else {
            const int titleWidth = scaled(pane, 63), buttonWidth = scaled(pane, 76);
            place(assetTitle, margin, gap, titleWidth, line);
            place(assetFilter, margin + titleWidth + gap, gap, width - titleWidth - buttonWidth - gap * 2, line);
            place(refreshButton, std::max(margin, static_cast<int>(client.right) - margin - buttonWidth),
                  gap, buttonWidth, line);
            const int top = gap * 2 + line;
            place(assetList, margin, top, width, client.bottom - top - margin);
        }
    }

    std::vector<Row> sceneRows(std::wstring_view query) const {
        std::vector<Row> result{{L"Scene", Ref{Kind::Scene}, {}}};
        if (matches(L"Camera", query)) result.push_back({L"Camera", Ref{Kind::Camera}, {}});
        auto group = [&](Group category, const wchar_t* name, Kind kind, size_t count, auto labelOf) {
            const size_t start = result.size();
            const bool showGroup = matches(name, query);
            result.push_back({name, {}, category});
            for (size_t index = 0; index < count; ++index) {
                auto label = labelOf(index);
                if (showGroup || matches(label, query))
                    result.push_back({std::move(label), Ref{kind, index}, {}});
            }
            if (!showGroup && result.size() == start + 1) result.pop_back();
        };
        group(Group::Entities, L"Entities", Kind::Entity, doc.world.entities.size(), [&](size_t index) {
            const auto found = doc.world.entities.find(static_cast<ge::Id>(index + 1));
            if (found != doc.world.entities.end() && !found->second.name.empty()) return wide(found->second.name);
            return numbered(L"Entity ", index + 1);
        });
        group(Group::Lights, L"Lights", Kind::Light, doc.world.lights.size(),
              [](size_t index) { return numbered(L"Light ", index); });
        group(Group::Waypoints, L"Waypoints", Kind::Waypoint, doc.world.waypoints.size(),
              [](size_t index) { return numbered(L"Waypoint ", index); });
        group(Group::Edges, L"Edges", Kind::Edge, doc.world.edges.size(), [&](size_t index) {
            const auto [from, to] = doc.world.edges[index];
            return numbered(L"Edge ", index) + L"  (" + std::to_wstring(from) + L" → " +
                   std::to_wstring(to) + L")";
        });
        return result;
    }

    const Row* rowOf(HTREEITEM item) const {
        if (!item) return nullptr;
        TVITEMW info{};
        info.mask = TVIF_PARAM;
        info.hItem = item;
        if (!TreeView_GetItem(treeView, &info) || info.lParam < 0 ||
            static_cast<size_t>(info.lParam) >= rows.size()) return nullptr;
        return &rows[static_cast<size_t>(info.lParam)];
    }

    HTREEITEM handleFor(const Row& row) const {
        const auto found = std::ranges::find_if(rows, [&](const Row& candidate) {
            return candidate.ref == row.ref && candidate.group == row.group;
        });
        if (found == rows.end()) return nullptr;
        const auto handle = handles[found - rows.begin()];
        for (auto node = TreeView_GetParent(treeView, handle); node; node = TreeView_GetParent(treeView, node)) {
            if (!(TreeView_GetItemState(treeView, node, TVIS_EXPANDED) & TVIS_EXPANDED)) return nullptr;
        }
        return handle;
    }

    void updateTree() {
        std::wstring query = textOf(treeFilter);
        auto next = sceneRows(query);
        const bool queryChanged = query != sceneQuery;
        if (next != rows || queryChanged) {
            if (sceneQuery.empty() && !handles.empty()) {
                auto isExpanded = [&](HTREEITEM item) {
                    return (TreeView_GetItemState(treeView, item, TVIS_EXPANDED) & TVIS_EXPANDED) != 0;
                };
                sceneExpanded = isExpanded(handles.front());
                for (size_t index = 1; index < rows.size(); ++index) {
                    if (const auto group = rows[index].group;
                        group && TreeView_GetChild(treeView, handles[index]))
                        expanded[static_cast<size_t>(*group)] = isExpanded(handles[index]);
                }
            }
            const auto topRow = rowOf(TreeView_GetFirstVisible(treeView));
            const auto caretRow = rowOf(TreeView_GetSelection(treeView));
            const auto top = topRow ? std::optional<Row>(*topRow) : std::nullopt;
            const auto caret = caretRow ? std::optional<Row>(*caretRow) : std::nullopt;
            syncingTree = true;
            SendMessageW(treeView, WM_SETREDRAW, FALSE, 0);
            TreeView_DeleteAllItems(treeView);
            sceneQuery = std::move(query);
            rows = std::move(next);
            handles.clear();
            HTREEITEM root = nullptr, parent = nullptr;
            for (size_t index = 0; index < rows.size(); ++index) {
                auto& row = rows[index];
                TVINSERTSTRUCTW entry{};
                entry.hParent = index == 0 ? TVI_ROOT : (row.group || row.ref->kind == Kind::Camera ? root : parent);
                entry.hInsertAfter = TVI_LAST;
                entry.item.mask = TVIF_TEXT | TVIF_PARAM;
                entry.item.pszText = row.label.data();
                entry.item.lParam = static_cast<LPARAM>(index);
                const auto handle = TreeView_InsertItem(treeView, &entry);
                handles.push_back(handle);
                if (index == 0) root = parent = handle;
                else if (row.group) parent = handle;
            }
            for (size_t index = 1; index < rows.size(); ++index) {
                if (const auto group = rows[index].group;
                    group && (!sceneQuery.empty() || expanded[static_cast<size_t>(*group)]))
                    TreeView_Expand(treeView, handles[index], TVE_EXPAND);
            }
            if (sceneExpanded || !sceneQuery.empty()) TreeView_Expand(treeView, root, TVE_EXPAND);
            if (caret) {
                if (const auto handle = handleFor(*caret)) TreeView_SelectItem(treeView, handle);
            }
            if (top) {
                if (const auto handle = handleFor(*top))
                    SendMessageW(treeView, TVM_SELECTITEM, TVGN_FIRSTVISIBLE, reinterpret_cast<LPARAM>(handle));
            }
            SendMessageW(treeView, WM_SETREDRAW, TRUE, 0);
            syncingTree = false;
        }
        InvalidateRect(treeView, nullptr, TRUE);
    }

    void select(HTREEITEM item, bool toggle) {
        const auto row = rowOf(item);
        if (!row || !row->ref) return;
        Selection next;
        if (toggle) {
            next = doc.selection;
            const auto found = std::ranges::find(next, *row->ref);
            if (found == next.end()) next.push_back(*row->ref);
            else next.erase(found);
        } else {
            next.push_back(*row->ref);
        }
        if (next != doc.selection) {
            doc.selection = std::move(next);
            InvalidateRect(treeView, nullptr, TRUE);
            if (hooks.changed) hooks.changed();
        }
    }

    void updateAssetExtent() const {
        if (!assetList) return;
        const HDC dc = GetDC(assetList);
        if (!dc) return;
        const HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
        int widest = 0;
        for (const auto& asset : visibleAssets) {
            const auto label = asset.relative.generic_wstring();
            SIZE length{};
            if (GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &length))
                widest = std::max(widest, static_cast<int>(length.cx));
        }
        if (oldFont) SelectObject(dc, oldFont);
        ReleaseDC(assetList, dc);
        SendMessageW(assetList, LB_SETHORIZONTALEXTENT, widest + scaled(assetList, 12), 0);
    }

    void updateAssetList() {
        const auto query = textOf(assetFilter);
        std::vector<Asset> next;
        for (const auto& asset : allAssets) {
            if (matches(asset.relative.generic_wstring(), query)) next.push_back(asset);
        }
        if (next == visibleAssets) return;
        const auto selected = SendMessageW(assetList, LB_GETCURSEL, 0, 0);
        const auto top = SendMessageW(assetList, LB_GETTOPINDEX, 0, 0);
        auto indexInNext = [&](LRESULT previous) -> LRESULT {
            if (previous < 0 || static_cast<size_t>(previous) >= visibleAssets.size()) return LB_ERR;
            const auto found = std::ranges::find(next, visibleAssets[previous]);
            return found == next.end() ? LB_ERR : found - next.begin();
        };
        const auto nextSelected = indexInNext(selected), nextTop = indexInNext(top);
        SendMessageW(assetList, WM_SETREDRAW, FALSE, 0);
        SendMessageW(assetList, LB_RESETCONTENT, 0, 0);
        visibleAssets = std::move(next);
        for (const auto& asset : visibleAssets)
            SendMessageW(assetList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(asset.relative.generic_wstring().c_str()));
        if (nextSelected != LB_ERR) SendMessageW(assetList, LB_SETCURSEL, nextSelected, 0);
        if (nextTop != LB_ERR) SendMessageW(assetList, LB_SETTOPINDEX, nextTop, 0);
        updateAssetExtent();
        SendMessageW(assetList, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(assetList, nullptr, TRUE);
    }

    void scan() {
        auto assets = readAssets(doc.root);
        gameRoot = doc.root;
        allAssets = std::move(assets);
        updateAssetList();
    }

    void refresh() {
        updateTree();
        if (gameRoot != doc.root) scan();
    }

    void activateAsset() {
        const auto selected = SendMessageW(assetList, LB_GETCURSEL, 0, 0);
        if (selected < 0 || static_cast<size_t>(selected) >= visibleAssets.size() || doc.root != gameRoot) return;
        const auto& asset = visibleAssets[selected];
        auto next = doc.data;
        auto selection = doc.selection;
        if (asset.mesh) {
            auto& entities = next["entities"];
            if (entities.is_null()) entities = Json::array();
            const auto index = entities.size();
            const Vec position = placement ? placement() : Vec{};
            entities.push_back({{"name", utf8(asset.relative.stem())}, {"mesh", utf8(asset.relative)},
                                {"position", {position.x, position.y, position.z}}});
            selection = {{Kind::Entity, index}};
        } else {
            const auto entities = next.find("entities");
            bool assigned = false;
            if (entities != next.end()) {
                for (const auto& ref : selection) {
                    if (ref.kind != Kind::Entity || ref.index >= entities->size()) continue;
                    (*entities)[ref.index]["texture"] = utf8(asset.relative);
                    assigned = true;
                }
            }
            if (!assigned) {
                if (hooks.message) hooks.message("Select one or more entities before assigning a texture.");
                return;
            }
        }
        doc.apply(std::move(next), std::move(selection));
        if (hooks.changed) hooks.changed();
    }

    void drawItem(const DRAWITEMSTRUCT& item) const {
        const bool button = item.hwndItem == refreshButton;
        const bool selected = (item.itemState & ODS_SELECTED) != 0;
        RECT rect = item.rcItem;
        FillRect(item.hDC, &rect, selected ? selectedBrush : fieldBrush);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, selected ? accent : foreground);
        const auto oldFont = SelectObject(item.hDC, font);
        if (button) {
            DrawTextW(item.hDC, L"Refresh", -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (item.itemID < visibleAssets.size()) {
            rect.left += scaled(item.hwndItem, 6);
            const auto label = visibleAssets[item.itemID].relative.generic_wstring();
            DrawTextW(item.hDC, label.c_str(), static_cast<int>(label.size()), &rect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        SelectObject(item.hDC, oldFont);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT))
            DrawFocusRect(item.hDC, &item.rcItem);
    }

    void paintBackground(HWND pane, HDC dc) const {
        RECT rect{};
        GetClientRect(pane, &rect);
        FillRect(dc, &rect, paneBrush);
    }

    void printPane(HWND pane, HDC dc, LPARAM flags) const {
        if ((flags & PRF_CHECKVISIBLE) && !IsWindowVisible(pane)) return;
        if (flags & (PRF_CLIENT | PRF_ERASEBKGND)) paintBackground(pane, dc);
        if (!(flags & PRF_CHILDREN)) return;
        for (auto part = GetWindow(pane, GW_CHILD); part; part = GetWindow(part, GW_HWNDNEXT)) {
            if (!(GetWindowLongPtrW(part, GWL_STYLE) & WS_VISIBLE)) continue;
            RECT rect{};
            GetWindowRect(part, &rect);
            MapWindowPoints(HWND_DESKTOP, pane, reinterpret_cast<POINT*>(&rect), 2);
            const int saved = SaveDC(dc);
            if (!saved) continue;
            IntersectClipRect(dc, rect.left, rect.top, rect.right, rect.bottom);
            OffsetViewportOrgEx(dc, rect.left, rect.top, nullptr);
            SendMessageW(part, WM_PRINT, reinterpret_cast<WPARAM>(dc),
                         PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND);
            RestoreDC(dc, saved);
        }
    }

    LRESULT notify(NMHDR& header) {
        if (header.hwndFrom != treeView) return 0;
        if (header.code == TVN_SELCHANGEDW && !syncingTree) {
            const auto& change = reinterpret_cast<const NMTREEVIEWW&>(header);
            if (change.action != TVC_BYKEYBOARD || !(GetKeyState(VK_CONTROL) & 0x8000))
                select(change.itemNew.hItem, false);
        }
        if (header.code == NM_CUSTOMDRAW) {
            auto& draw = reinterpret_cast<NMTVCUSTOMDRAW&>(header);
            if (draw.nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw.nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                const auto row = rowOf(reinterpret_cast<HTREEITEM>(draw.nmcd.dwItemSpec));
                const bool selected = row && row->ref &&
                    std::ranges::find(doc.selection, *row->ref) != doc.selection.end();
                draw.clrText = selected ? accent : foreground;
                draw.clrTextBk = selected ? highlight : background;
                draw.nmcd.uItemState &= ~CDIS_SELECTED;
                return CDRF_NEWFONT;
            }
        }
        return 0;
    }

    static LRESULT CALLBACK panelProc(HWND pane, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<State*>(data);
        try {
            switch (msg) {
            case WM_NCDESTROY:
                if (pane == self.treePanel) self.treePanel = nullptr;
                if (pane == self.assetPanel) self.assetPanel = nullptr;
                RemoveWindowSubclass(pane, panelProc, id);
                break;
            case WM_ERASEBKGND:
            case WM_PRINTCLIENT:
                self.paintBackground(pane, reinterpret_cast<HDC>(wParam));
                return TRUE;
            case WM_PRINT:
                self.printPane(pane, reinterpret_cast<HDC>(wParam), lParam);
                return 0;
            case WM_DPICHANGED_AFTERPARENT:
                self.updateFonts();
                self.layout(pane);
                return 0;
            case WM_SIZE:
                self.layout(pane);
                return 0;
            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX:
            case WM_CTLCOLORSTATIC: {
                const auto dc = reinterpret_cast<HDC>(wParam);
                const bool title = reinterpret_cast<HWND>(lParam) == self.sceneTitle ||
                                   reinterpret_cast<HWND>(lParam) == self.assetTitle;
                SetTextColor(dc, title ? accent : foreground);
                SetBkColor(dc, title ? background : field);
                return reinterpret_cast<LRESULT>(title ? self.paneBrush : self.fieldBrush);
            }
            case WM_COMMAND: {
                const HWND control = reinterpret_cast<HWND>(lParam);
                const WORD code = HIWORD(wParam);
                if (control == self.treeFilter && code == EN_CHANGE) self.updateTree();
                if (control == self.assetFilter && code == EN_CHANGE) self.updateAssetList();
                if (control == self.refreshButton && code == BN_CLICKED) {
                    self.scan();
                    self.doc.refreshAssets();
                    if (self.hooks.changed) self.hooks.changed();
                }
                if (control == self.assetList && code == LBN_DBLCLK) self.activateAsset();
                return 0;
            }
            case WM_DRAWITEM:
                self.drawItem(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
                return TRUE;
            case WM_NOTIFY:
                return self.notify(*reinterpret_cast<NMHDR*>(lParam));
            }
        } catch (const std::exception& error) {
            if (self.hooks.message) self.hooks.message(error.what());
            return 0;
        }
        return DefSubclassProc(pane, msg, wParam, lParam);
    }

    static LRESULT CALLBACK treeProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<State*>(data);
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(window, treeProc, id);
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            TVHITTESTINFO hit{{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}, 0, nullptr};
            TreeView_HitTest(window, &hit);
            const auto row = self.rowOf(hit.hItem);
            if (row && row->ref && (hit.flags & TVHT_ONITEM)) {
                if (msg == WM_LBUTTONDBLCLK) {
                    if (self.focusSelection) self.focusSelection();
                    return 0;
                }
                SetFocus(window);
                const bool toggle = (wParam & MK_CONTROL) != 0;
                self.syncingTree = true;
                TreeView_SelectItem(window, hit.hItem);
                self.syncingTree = false;
                self.select(hit.hItem, toggle);
                return 0;
            }
        }
        if (msg == WM_KEYDOWN && wParam == VK_SPACE && (GetKeyState(VK_CONTROL) & 0x8000)) {
            self.select(TreeView_GetSelection(window), true);
            return 0;
        }
        if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
            if (self.focusSelection) self.focusSelection();
            return 0;
        }
        return DefSubclassProc(window, msg, wParam, lParam);
    }

    static LRESULT CALLBACK assetProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto& self = *reinterpret_cast<State*>(data);
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(window, assetProc, id);
        if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
            SendMessageW(self.assetPanel, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(window), LBN_DBLCLK),
                         reinterpret_cast<LPARAM>(window));
            return 0;
        }
        return DefSubclassProc(window, msg, wParam, lParam);
    }
};

Browser::Browser() = default;
Browser::~Browser() = default;
void Browser::create(HWND parent, Document& doc, Hooks hooks, std::function<void()> focus, std::function<Vec()> place) {
    state = std::make_unique<State>(doc, std::move(hooks), std::move(focus), std::move(place));
    state->create(parent);
}
HWND Browser::tree() const { return state ? state->treePanel : nullptr; }
HWND Browser::assets() const { return state ? state->assetPanel : nullptr; }
void Browser::refresh() { if (state) state->refresh(); }
}
