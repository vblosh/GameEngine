#pragma once

#include "Editor.hpp"

#include <windows.h>
#include <memory>

namespace editor {
namespace inspector {
double readDecimal(std::wstring_view);
unsigned readIndex(std::wstring_view);
std::string assetPath(const Path& root, const Path& file);
}

class Inspector {
public:
    Inspector();
    ~Inspector();
    Inspector(const Inspector&) = delete;
    Inspector& operator=(const Inspector&) = delete;

    void create(HWND parent, Document& doc, Hooks hooks);
    HWND hwnd() const;
    void refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> p;
};
}
