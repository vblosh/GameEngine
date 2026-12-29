#include "Engine.hpp"
#include "Menu.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <charconv>
#include <thread>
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
    enum Start { Automatic, Offline, Host, Join } start = Automatic;
    std::string address;
    uint16_t port = 7777;
    Path game, capture, input;
    unsigned frames = 0, seed = 1;
    bool headless = false, help = false, previewStdin = false;
};

Options parse(int argc, wchar_t** argv) {
    Options opts;
    bool explicitPort = false;
    auto port = [&](std::string value) {
        if (explicitPort) throw std::runtime_error("conflicting port options");
        explicitPort = true;
        auto [end, error] = std::from_chars(value.data(), value.data()+value.size(), opts.port);
        if (error != std::errc{} || end != value.data()+value.size() || !opts.port)
            throw std::runtime_error("Expected port 1-65535");
    };
    auto start = [&](Options::Start mode) {
        if (opts.start != Options::Automatic) throw std::runtime_error("conflicting launch modes");
        opts.start = mode;
    };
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
        else if (key == L"--host") start(Options::Host);
        else if (key == L"--offline") start(Options::Offline);
        else if (key == L"--port") port(utf8(argument()));
        else if (key == L"--join") {
            start(Options::Join);
            auto endpoint = utf8(argument());
            const auto colon = endpoint.find(':');
            opts.address = endpoint.substr(0, colon);
            IN_ADDR addr{};
            if (InetPtonA(AF_INET, opts.address.c_str(), &addr) != 1)
                throw std::runtime_error("Expected an IPv4 address");
            if (colon != std::string::npos) port(endpoint.substr(colon + 1));
        }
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
    if (opts.previewStdin) {
        if (opts.start == Options::Host || opts.start == Options::Join)
            throw std::runtime_error("--preview-stdin conflicts with network modes");
        opts.start = Options::Offline;
    }
    if (explicitPort && opts.start != Options::Host && opts.start != Options::Join)
        throw std::runtime_error("--port requires --host or --join");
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
    bool multiplayer, menu;
    int width, height;

    explicit Manifest(const Path& game) {
        auto json = readJson(game / "game.json");
        try {
            name = json.at("name");
            scene = json.at("scene");
            script = json.at("script");
            multiplayer = json.value("multiplayer", false);
            menu = multiplayer && json.value("menu", false);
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

// Deterministic compatibility check, independent of install location and directory order.
uint64_t contentId(const Path& root) {
    std::vector<Path> paths;
    for (auto it = std::filesystem::recursive_directory_iterator(root);
         it != std::filesystem::recursive_directory_iterator(); ++it) {
        if (it->path().filename().native().starts_with(L".") || it->is_symlink()) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file()) paths.push_back(it->path().lexically_relative(root));
    }
    std::sort(paths.begin(), paths.end());
    uint64_t hash = 14695981039346656037ull;
    auto add = [&](const char* bytes, size_t count) {
        for (size_t i = 0; i < count; ++i)
            hash = (hash ^ static_cast<unsigned char>(bytes[i])) * 1099511628211ull;
    };
    char buffer[32768];
    for (const auto& path : paths) {
        auto name = utf8(path);
        add(name.c_str(), name.size()+1);
        auto length = std::filesystem::file_size(root / path);
        add(reinterpret_cast<const char*>(&length), sizeof(length));
        std::ifstream in(root / path, std::ios::binary);
        while (in) {
            in.read(buffer, sizeof(buffer));
            add(buffer, static_cast<size_t>(in.gcount()));
        }
        if (!in.eof() || in.bad()) throw std::runtime_error("Cannot read game file " + name);
    }
    return hash;
}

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
    Network net;
    Menu menu;
    using Mode = Network::Mode;
    using Kind = Network::Kind;
    enum class Screen { Main, Connecting, Play, Pause } screen = Screen::Play;
    std::vector<std::string> addresses;
    unsigned snapshotTicks = 0;
    bool interactive() const { return !opts.headless && opts.capture.empty(); }
    Context ctx;
    std::unique_ptr<Scripts> scripts;
    std::string scene;
    std::optional<std::string> previewScene;

    void unload() {
        if (scripts) {
            scripts->stop();
            scripts.reset();
            audio.stop(0);
        }
        ctx.ui.clear();
    }

    void load(std::string next) {
        unload();
        snapshotTicks = 0;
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

    void back(std::string reason = {}) {
        unload();
        net.leave();
        ctx.world = {};
        ctx.world.meshes = std::make_shared<MeshCache>(ctx.root);
        screen = Screen::Main;
        menu.main(reason);
    }

    void start(Options::Start mode, uint16_t port, const std::string& address) {
        if (mode == Options::Join) {
            net.join(address, port, ctx.content);
            if (config.menu) {
                menu.connecting(address + ":" + std::to_string(port));
                screen = Screen::Connecting;
            }
            return;
        }
        if (mode == Options::Host) {
            net.host(port, ctx.content);
            addresses = Network::addresses();
            menu.setPort(port);
            menu.setAddresses(addresses);
        }
        screen = Screen::Play;
        load(config.scene);
        if (mode == Options::Host) std::cout << "NET_HOST port=" << net.port() << std::endl;
    }

    void menuInput(const Input& input) {
        using Action = Menu::Action;
        if (screen == Screen::Play) {
            if (net.mode() != Mode::Offline && config.menu && input.pressed.contains("escape")) {
                screen = Screen::Pause;
                menu.pause(net.mode() == Mode::Hosting);
            }
            return;
        }
        auto action = menu.update(input);
        try {
            switch (action) {
            case Action::Offline: start(Options::Offline, 0, {}); break;
            case Action::Host: start(Options::Host, menu.port(), {}); break;
            case Action::Join: start(Options::Join, menu.port(), menu.address()); break;
            case Action::Resume: screen = Screen::Play; break;
            case Action::Leave: back(); break;
            case Action::Exit: ctx.quit = true; break;
            default: break;
            }
        } catch (const std::exception& e) {
            std::cerr << "GameEngine: " << e.what() << std::endl;
            back(e.what());
        }
    }

    void receive() {
        const auto generation = net.generation();
        for (const auto& message : net.poll()) {
            // A callback can leave the old session and start a different one.
            if (net.generation() != generation) break;
            if (net.mode() == Mode::Offline && message.kind != Kind::Disconnected) continue;
            switch (message.kind) {
            case Kind::Connected:
                if (!scripts) load(config.scene);
                screen = Screen::Play;
                std::cout << "NET_CONNECTED slot=" << message.slot << std::endl;
                break;
            case Kind::Disconnected:
                std::cout << "NET_DISCONNECTED " << message.data << std::endl;
                if (scripts) scripts->networkMessage(message);
                if (config.menu && interactive() && !opts.frames) back(message.data);
                else if (opts.start == Options::Join) throw std::runtime_error(message.data);
                return;
            case Kind::Joined: std::cout << "NET_JOIN slot=" << message.slot << std::endl; break;
            case Kind::Left: std::cout << "NET_LEAVE slot=" << message.slot << std::endl; break;
            case Kind::Restart:
                load(config.scene);
                std::cout << "NET_RESTART" << std::endl;
                continue;
            default: break;
            }
            if (scripts) scripts->networkMessage(message);
        }
    }

    void update() {
        if (net.mode() == Mode::Offline && (ctx.restart || !ctx.nextScene.empty())) {
            if (!ctx.nextScene.empty()) previewScene.reset();
            load(ctx.nextScene.empty() ? scene : ctx.nextScene);
        } else if (ctx.restart && net.mode() == Mode::Hosting) {
            net.restart();
            load(config.scene);
            std::cout << "NET_RESTART" << std::endl;
        }
        ctx.restart = false;
        ctx.nextScene.clear();
        ctx.ui.clear();
        ctx.time += tick;
        scripts->update(static_cast<float>(tick));
        ctx.world.step(static_cast<float>(tick));
        // A callback may destroy a participant in subsequent contacts.
        auto contacts = ctx.world.contacts;
        for (auto [a,b] : contacts) {
            if (ctx.world.get(a) && ctx.world.get(b)) scripts->collision(a, b);
        }
        if (net.mode() == Mode::Hosting && ++snapshotTicks == 3) {
            snapshotTicks = 0;
            auto state = scripts->snapshot();
            if (!state.empty()) net.snapshot(state);
        }
        audio.listener(ctx.world.camera.position, ctx.world.camera.yaw);
        if (ctx.headless || !opts.capture.empty()) audio.mix(48000 / 60);
    }

public:
    explicit Session(const Options& options)
        : opts(options), config(opts.game), replay(opts.input) {
        ctx.root = opts.game;
        if (!config.multiplayer && (opts.start == Options::Host || opts.start == Options::Join))
            throw std::runtime_error("This game does not enable multiplayer");
        ctx.network = &net;
        // Preview remains offline even after Game.changeScene releases the stdin snapshot.
        ctx.networkEnabled = config.multiplayer && !opts.previewStdin;
        if (config.multiplayer) std::cout << std::unitbuf;
        if (ctx.networkEnabled) ctx.content = contentId(ctx.root);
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
        if (config.menu && interactive() && opts.start == Options::Automatic &&
            !opts.frames && opts.input.empty()) {
            screen = Screen::Main;
            menu.main();
        } else start(opts.start, opts.port, opts.address);
    }

    void run() {
        auto last = Clock::now();
        double backlog = tick;
        unsigned frame = 0;
        // The renderer needs the physical held state across polls. Scripts see
        // only gameplay input, including in OnDraw between simulation ticks.
        Input raw = ctx.input;
        bool suppressMenuClick = false;
        size_t updateCommands = ctx.ui.size();
        while (!ctx.quit && (!opts.frames || frame < opts.frames)) {
            if (interactive()) {
                raw.pointer = screen != Screen::Play;
                if (!renderer.poll(raw)) break;
            }
            if (!interactive() && net.mode() == Mode::Offline) backlog = tick;
            else {
                auto now = Clock::now();
                backlog += std::min(0.25, std::chrono::duration<double>(now - last).count());
                last = now;
                if (!interactive() && backlog < tick) {
                    std::this_thread::sleep_for(std::chrono::duration<double>(tick - backlog));
                    continue;
                }
            }
            while (backlog >= tick && !ctx.quit && (!opts.frames || frame < opts.frames)) {
                if (ctx.networkEnabled) receive(); // continue processing graceful leave acknowledgements
                if (scripts) replay.apply(raw, frame);
                const bool wasMenu = screen != Screen::Play;
                if (wasMenu && raw.pressed.contains("mouse1")) suppressMenuClick = true;
                if (interactive() && config.menu) menuInput(raw);
                if (!interactive() && net.mode() != Mode::Offline && raw.pressed.contains("escape"))
                    ctx.quit = true;
                if (wasMenu || screen != Screen::Play) {
                    // Simulation continues while a network participant is in the menu.
                    ctx.input = {};
                    ctx.input.width = raw.width;
                    ctx.input.height = raw.height;
                } else {
                    ctx.input = raw;
                    if (suppressMenuClick) {
                        ctx.input.down.erase("mouse1");
                        ctx.input.pressed.erase("mouse1");
                        ctx.input.released.erase("mouse1");
                    }
                }
                if (!raw.down.contains("mouse1")) suppressMenuClick = false;
                raw.pressed.clear();
                raw.released.clear();
                raw.text.clear();
                raw.dx = raw.dy = 0;
                if (scripts) {
                    update();
                    ++frame;
                } else ctx.ui.clear();
                ctx.input.pressed.clear();
                ctx.input.released.clear();
                ctx.input.text.clear();
                ctx.input.dx = ctx.input.dy = 0;
                updateCommands = ctx.ui.size();
                backlog -= tick;
            }
            // Keep update-time HUD commands across faster render frames.
            ctx.ui.resize(updateCommands);
            if (scripts) scripts->draw();
            if (screen != Screen::Play) menu.draw(ctx.ui, ctx.input.width, ctx.input.height);
            else if (net.mode() == Mode::Hosting && (ctx.time < 8 || ctx.input.down.contains("tab"))) {
                float y = 80;
                for (const auto& ip : addresses) {
                    ctx.ui.push_back({Draw::Text, 18, y, 0, 0, 1, {0.4f,1,0.9f,1},
                                      "HOST  " + ip + ":" + std::to_string(net.port())});
                    y += 14;
                }
            }
            if (interactive() || (!opts.capture.empty() && (ctx.quit || frame == opts.frames)))
                renderer.draw(ctx.world, ctx.ui);
        }
        if (!opts.capture.empty() && !renderer.captureBmp(opts.capture))
            throw std::runtime_error("Cannot save " + utf8(opts.capture));
        unload();
        net.leave();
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
                         "           [--offline | --host | --join IPv4[:port]] [--port N]\n"
                         "Network games use UDP port 7777 by default.\n"
                         "Defaults to game.json beside the executable or the packaged Arena.\n"
                         "Headless runs stop after 36000 ticks unless --frames is supplied.\n"
                         "--preview-stdin reads an offline scene from stdin until EOF.\n";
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
