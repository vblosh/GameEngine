#include "Preview.hpp"

#include <windows.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void write(const ge::Path& path, const std::string& text) {
    std::ofstream out(path);
    out << text;
    require(static_cast<bool>(out), "Could not write preview test data");
}

struct TestGame {
    std::string name = "Preview test " + std::to_string(GetCurrentProcessId()) + " " +
                       std::to_string(Clock::now().time_since_epoch().count());
    ge::Path path = std::filesystem::temp_directory_path() / (L"Grünes Spiel " +
                    std::wstring(name.begin(), name.end()));

    TestGame() {
        require(std::filesystem::create_directory(path), "Could not create preview test game");
    }

    ~TestGame() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

struct ProcessHandle {
    HANDLE handle = nullptr;
    ~ProcessHandle() { if (handle) CloseHandle(handle); }
};

std::string collect(editor::Preview& preview, std::string_view until = {}) {
    const auto deadline = Clock::now() + 15s;
    std::string log;
    while (preview.running() && Clock::now() < deadline) {
        log += preview.poll();
        if (!until.empty() && log.find(until) != std::string::npos) break;
        std::this_thread::sleep_for(5ms);
    }
    return log;
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc != 0, "Could not locate the preview test executable");
        const auto player = std::filesystem::absolute(argv[0]).parent_path() / L"GameEngine.exe";
        require(std::filesystem::is_regular_file(player), "Could not locate GameEngine.exe");
        const TestGame game;
        write(game.path / "game.json", "{\"name\":\"" + game.name +
              "\",\"scene\":\"missing.json\",\"script\":\"main.lua\",\"width\":240,\"height\":180}");
        write(game.path / "main.lua", R"(
            function OnStart()
                assert(World.find('unsaved scène'))
                print(string.rep('p', 384 * 1024))
                print('snapshot loaded')
                Game.quit()
            end
        )");
        const auto snapshot = std::string("{\"entities\":[{\"name\":\"unsaved scène\"}],\"padding\":\"") +
                              std::string(256 * 1024, 's') + "\"}";

        editor::Preview preview;
        preview.start(player, game.path / L"", snapshot);
        const auto success = collect(preview);
        require(!preview.running(), "Preview did not exit after Game.quit()");
        require(success.starts_with(std::string(384 * 1024, 'p')) &&
                success.find("snapshot loaded") != std::string::npos &&
                success.find("Finished " + game.name) != std::string::npos &&
                success.find("Preview exited with code") == std::string::npos,
                "Preview did not load the unsaved scene or return all player output: " +
                success.substr(success.size() > 2000 ? success.size() - 2000 : 0));
        require(!std::filesystem::exists(game.path / "missing.json"), "Preview created a scene file");

        preview.start(player, game.path, "[]");
        const auto error = collect(preview);
        require(!preview.running() && error.find("scene root must be an object") != std::string::npos &&
                error.find("Preview exited with code 2") != std::string::npos,
                "Preview did not report the player validation error: " + error);

        write(game.path / "main.lua", R"(
            function OnStart() print('active playtest') end
        )");
        ProcessHandle child;
        {
            editor::Preview active;
            active.start(player, game.path, snapshot);
            const auto running = collect(active, "active playtest");
            require(active.running() && running.find("active playtest") != std::string::npos,
                    "Preview did not stay open: " + running);
            const std::wstring caption(game.name.begin(), game.name.end());
            const auto window = FindWindowW(nullptr, caption.c_str());
            DWORD processId = 0;
            require(window && GetWindowThreadProcessId(window, &processId),
                    "Could not locate the separate playtest window");
            child.handle = OpenProcess(SYNCHRONIZE, FALSE, processId);
            require(child.handle != nullptr, "Could not monitor playtest process cleanup");
        }
        require(WaitForSingleObject(child.handle, 0) == WAIT_OBJECT_0,
                "Destroying Preview left the playtest process running");
        std::cout << "Editor launched a separate playtest, sent and captured large payloads, "
                     "reported a validation error, and cleaned up the active player.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "editor_preview_test: " << error.what() << '\n';
        return 1;
    }
}
