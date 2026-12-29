#pragma once
#include "Editor.hpp"
#include <windows.h>

namespace editor {
class Browser {
public:
    Browser();
    ~Browser();
    Browser(const Browser&) = delete;
    Browser& operator=(const Browser&) = delete;

    void create(HWND parent, Document& doc, Hooks hooks, std::function<void()> focusSelection,
                std::function<Vec()> placement);
    HWND tree() const;
    HWND assets() const;
    void refresh();

private:
    struct State;
    std::unique_ptr<State> state;
};
}
