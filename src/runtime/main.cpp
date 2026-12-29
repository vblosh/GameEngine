#include "Engine.hpp"
#include <windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <fcntl.h>
#include <iostream>
#include <io.h>
#include <optional>
#include <stdexcept>

namespace {
using namespace ge;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
constexpr double tick = 1.0 / 60;

std::string utf8(const Path& path) {
    auto chars = path.u8string();
    return {chars.begin(), chars.end()};
}

Path executableFolder() {
    std::wstring name(32768, L'\0');
    auto length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!length || length == name.size()) throw std::runtime_error("Cannot locate executable");
    name.resize(length);
    return Path(name).parent_path();
}

Json readJson(const Path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + utf8(path));
    try { return Json::parse(in); }
    catch (const std::exception& e) { throw std::runtime_error(utf8(path) + ": " + e.what()); }
}

struct Options {
    Path game, capture, input;
    unsigned frames = 0, seed = 1;
    bool headless = false, help = false, previewStdin = false;
};

Options parse(int argc, wchar_t** argv) {
    Options opts;
    for (int i = 1; i < argc; ++i) {
        std::wstring key = argv[i];
        auto argument = [&]() -> std::wstring {
            if (++i == argc) throw std::runtime_error("Missing argument to " + utf8(key));
            return argv[i];
        };
        auto number = [&]() {
            auto value = argument();
            if (value.empty() || value.find_first_not_of(L"0123456789") != std::wstring::npos)
                throw std::runtime_error("Expected unsigned integer for " + utf8(key));
            return static_cast<unsigned>(std::stoul(value));
        };
        if (key == L"--game") opts.game = std::filesystem::absolute(argument());
        else if (key == L"--frames") {
            opts.frames = number();
            if (!opts.frames) throw std::runtime_error("--frames must be positive");
        } else if (key == L"--seed") opts.seed = number();
        else if (key == L"--capture") opts.capture = argument();
        else if (key == L"--input") opts.input = argument();
        else if (key == L"--headless") opts.headless = true;
        else if (key == L"--preview-stdin") opts.previewStdin = true;
        else if (key == L"--help") opts.help = true;
        else throw std::runtime_error("Unknown option " + utf8(key));
    }
    if (opts.game.empty()) {
        opts.game = executableFolder();
        if (!exists(opts.game / "game.json") && exists(opts.game / "games/Arena/game.json"))
            opts.game /= "games/Arena";
    }
    if (!opts.capture.empty() && !opts.frames) opts.frames = 1;
    if (opts.headless && !opts.frames) opts.frames = 36000;
    return opts;
}

std::string readPreviewScene() {
    if (_setmode(_fileno(stdin), _O_BINARY) == -1)
        throw std::runtime_error("Cannot open preview scene from stdin");
    std::string scene;
    char buffer[8192];
    do {
        std::cin.read(buffer, sizeof(buffer));
        scene.append(buffer, static_cast<size_t>(std::cin.gcount()));
    } while (std::cin);
    if (std::cin.bad() || !std::cin.eof())
        throw std::runtime_error("Cannot read preview scene from stdin");
    return scene;
}

struct Manifest {
    std::string name, scene, script;
    int width, height;

    explicit Manifest(const Path& game) {
        auto json = readJson(game / "game.json");
        try {
            name = json.at("name");
            scene = json.at("scene");
            script = json.at("script");
            width = json.value("width", 1280);
            height = json.value("height", 720);
            if (name.empty() || scene.empty() || script.empty())
                throw std::runtime_error("Provide a name, scene and script");
            if (width < 1 || height < 1 || width > 16384 || height > 16384)
                throw std::runtime_error("Invalid window dimensions");
        } catch (const std::exception& error) {
            throw std::runtime_error("game.json: " + std::string(error.what()));
        }
    }
};

// One event per object. Preserve file order among events on the same tick.
class Replay {
    Json events = Json::array();
    size_t cursor = 0;
public:
    explicit Replay(const Path& file) {
        if (file.empty()) return;
        events = readJson(file);
        if (!events.is_array()) throw std::runtime_error("Input recording must be an array");
        unsigned previous = 0;
        for (const auto& event : events) {
            const auto& frame = event.at("frame");
            if (!frame.is_number_unsigned() || frame < previous || frame > UINT_MAX)
                throw std::runtime_error("Input frames must be sorted unsigned integers");
            previous = frame.get<unsigned>();
        }
    }
    void apply(Input& input, unsigned frame) {
        while (cursor < events.size() && events[cursor]["frame"] == frame) {
            const auto& e = events[cursor++];
            if (e.contains("press")) {
                auto key = e.at("press").get<std::string>();
                if (input.down.insert(key).second) input.pressed.insert(key);
            }
            if (e.contains("release")) {
                auto key = e.at("release").get<std::string>();
                input.down.erase(key);
                input.released.insert(key);
            }
            input.dx += e.value("dx", 0.0f);
            input.dy += e.value("dy", 0.0f);
        }
    }
};

class Session {
    const Options& opts;
    Manifest config;
    Replay replay;
    Audio audio;
    Renderer renderer;
    Context ctx;
    std::unique_ptr<Scripts> scripts;
    std::string scene;
    std::optional<std::string> previewScene;

    void load(std::string next) {
        if (scripts) {
            scripts->stop();
            scripts.reset();
            audio.stop(0);
        }
        ctx.nextScene.clear();
        ctx.restart = false;
        ctx.time = 0;
        ctx.ui.clear();
        scene = std::move(next);
        if (previewScene) {
            try { ctx.world.loadJson(*previewScene); }
            catch (const std::exception& error) {
                throw std::runtime_error("preview scene: " + std::string(error.what()));
            }
        } else {
            ctx.world.load(ctx.root / std::u8string(scene.begin(), scene.end()));
        }
        scripts = std::make_unique<Scripts>();
        scripts->start(ctx, ctx.root / std::u8string(config.script.begin(), config.script.end()));
    }

    void update(unsigned frame) {
        if (!ctx.nextScene.empty()) {
            previewScene.reset();
            load(ctx.nextScene);
        } else if (ctx.restart) {
            load(scene);
        }
        replay.apply(ctx.input, frame);
        ctx.ui.clear();
        ctx.time += tick;
        scripts->update(static_cast<float>(tick));
        ctx.input.pressed.clear();
        ctx.input.released.clear();
        ctx.input.dx = ctx.input.dy = 0;
        ctx.world.step(static_cast<float>(tick));
        // A callback may destroy a participant in subsequent contacts.
        auto contacts = ctx.world.contacts;
        for (auto [a,b] : contacts) {
            if (ctx.world.get(a) && ctx.world.get(b)) scripts->collision(a, b);
        }
        audio.listener(ctx.world.camera.position, ctx.world.camera.yaw);
        if (ctx.headless || !opts.capture.empty()) audio.mix(48000 / 60);
    }

public:
    explicit Session(const Options& options)
        : opts(options), config(opts.game), replay(opts.input) {
        ctx.root = opts.game;
        ctx.world.meshes = std::make_shared<MeshCache>(ctx.root);
        ctx.headless = opts.headless;
        ctx.seed = opts.seed;
        ctx.input.width = config.width;
        ctx.input.height = config.height;
        if (opts.previewStdin) previewScene = readPreviewScene();
        bool offscreen = !opts.capture.empty();
        if (!ctx.headless || offscreen)
            renderer.open(ctx.root, config.name, config.width, config.height, offscreen);
        audio.open(ctx.root, ctx.headless || offscreen);
        ctx.audio = &audio;
        load(config.scene);
    }

    void run() {
        auto last = Clock::now();
        double backlog = tick;
        unsigned frame = 0;
        const bool offline = ctx.headless || !opts.capture.empty();
        size_t updateCommands = ctx.ui.size();
        while (!ctx.quit && (!opts.frames || frame < opts.frames)) {
            if (offline) backlog = tick;
            else {
                if (!renderer.poll(ctx.input)) break;
                auto now = Clock::now();
                backlog += std::min(0.25, std::chrono::duration<double>(now - last).count());
                last = now;
            }
            while (backlog >= tick && !ctx.quit && (!opts.frames || frame < opts.frames)) {
                update(frame++);
                updateCommands = ctx.ui.size();
                backlog -= tick;
            }
            // Keep update-time HUD commands across faster render frames.
            ctx.ui.resize(updateCommands);
            scripts->draw();
            if (!offline || (!opts.capture.empty() && (ctx.quit || frame == opts.frames)))
                renderer.draw(ctx.world, ctx.ui);
        }
        if (!opts.capture.empty() && !renderer.captureBmp(opts.capture))
            throw std::runtime_error("Cannot save " + utf8(opts.capture));
        scripts->stop();
        std::cout << "Finished " << config.name << " after " << frame << " ticks\n";
    }
};
}

int wmain(int argc, wchar_t** argv) {
    try {
        const auto opts = parse(argc, argv);
        if (opts.help) {
            std::cout << "GameEngine [--game FOLDER] [--headless] [--frames N] [--seed N]\n"
                         "           [--input events.json] [--capture frame.bmp] [--preview-stdin]\n"
                         "Defaults to game.json beside the executable or the packaged Arena.\n"
                         "Headless runs stop after 36000 ticks unless --frames is supplied.\n"
                         "--preview-stdin reads the initial scene JSON from stdin until EOF.\n";
            return 0;
        }
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        Session(opts).run();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "GameEngine: " << error.what() << '\n';
        return 2;
    }
}
