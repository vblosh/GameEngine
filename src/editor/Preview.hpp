#pragma once

#include "Engine.hpp"

#include <memory>
#include <string>

namespace editor {
class Preview {
public:
    Preview();
    ~Preview();

    bool running() const;
    void start(const ge::Path& exe, const ge::Path& game, const std::string& json);
    std::string poll();

private:
    struct Process;
    std::unique_ptr<Process> process;
};
}
