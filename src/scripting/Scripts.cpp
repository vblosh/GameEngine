#include "Engine.hpp"

#include <lua.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace ge {
namespace {

float number(lua_State* lua, int index) {
    int valid = 0;
    const auto value = lua_tonumberx(lua, index, &valid);
    if (!valid || !std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        throw std::runtime_error("expected a finite number");
    return static_cast<float>(value);
}

lua_Integer integer(lua_State* lua, int index) {
    int valid = 0;
    const auto value = lua_tointegerx(lua, index, &valid);
    if (!valid) throw std::runtime_error("expected an integer");
    return value;
}

std::string string(lua_State* lua, int index) {
    if (lua_type(lua, index) != LUA_TSTRING) throw std::runtime_error("expected a string");
    std::size_t length = 0;
    const char* value = lua_tolstring(lua, index, &length);
    return {value, length};
}

std::string networkPayload(lua_State* lua, int index, std::size_t limit, const char* name) {
    if (lua_type(lua, index) != LUA_TSTRING)
        throw std::runtime_error(std::string(name) + " requires a binary string");
    std::size_t length = 0;
    const char* data = lua_tolstring(lua, index, &length);
    if (length > limit)
        throw std::runtime_error(std::string(name) + " exceeds " + std::to_string(limit) + " bytes");
    return {data, length};
}

bool boolean(lua_State* lua, int index) {
    if (!lua_isboolean(lua, index)) throw std::runtime_error("expected a boolean");
    return lua_toboolean(lua, index) != 0;
}

Id id(lua_State* lua, int index) {
    const auto value = integer(lua, index);
    if (value < 0 || value > std::numeric_limits<Id>::max()) throw std::runtime_error("invalid entity ID");
    return static_cast<Id>(value);
}

void named(lua_State* lua, int table, const char* key) {
    table = lua_absindex(lua, table);
    lua_pushstring(lua, key);
    lua_rawget(lua, table);
}

template<class T>
T field(lua_State* lua, int table, const char* key, T fallback, T (*read)(lua_State*, int)) {
    named(lua, table, key);
    T value = lua_isnil(lua, -1) ? std::move(fallback) : read(lua, -1);
    lua_pop(lua, 1);
    return value;
}

float component(lua_State* lua, int table, int index, const char* key, float fallback) {
    table = lua_absindex(lua, table);
    named(lua, table, key);
    if (lua_isnil(lua, -1)) {
        lua_pop(lua, 1);
        lua_rawgeti(lua, table, index);
    }
    const float value = lua_isnil(lua, -1) ? fallback : number(lua, -1);
    lua_pop(lua, 1);
    return value;
}

Vec vector(lua_State* lua, int index) {
    if (!lua_istable(lua, index)) throw std::runtime_error("expected a vector table");
    return {component(lua, index, 1, "x", 0), component(lua, index, 2, "y", 0), component(lua, index, 3, "z", 0)};
}

Vec rotation(lua_State* lua, int index) {
    if (!lua_istable(lua, index)) return {0, number(lua, index), 0};
    const Vec value = vector(lua, index);
    return {field(lua, index, "pitch", value.x, number), field(lua, index, "yaw", value.y, number),
            field(lua, index, "roll", value.z, number)};
}

Color color(lua_State* lua, int index) {
    if (!lua_istable(lua, index)) throw std::runtime_error("expected a color table");
    return {component(lua, index, 1, "r", 1), component(lua, index, 2, "g", 1),
            component(lua, index, 3, "b", 1), component(lua, index, 4, "a", 1)};
}

template<class T>
T optional(lua_State* lua, int index, T fallback, T (*read)(lua_State*, int)) {
    return lua_isnoneornil(lua, index) ? fallback : read(lua, index);
}

void push(lua_State* lua, const std::string& value) {
    lua_pushlstring(lua, value.data(), value.size());
}

void push(lua_State* lua, lua_Integer value) { lua_pushinteger(lua, value); }

void push(lua_State* lua, std::nullptr_t) { lua_pushnil(lua); }

void push(lua_State* lua, Vec value) {
    lua_createtable(lua, 3, 3);
    const float values[] = {value.x, value.y, value.z};
    const char* keys[] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i) {
        lua_pushnumber(lua, values[i]);
        lua_rawseti(lua, -2, i + 1);
        lua_pushnumber(lua, values[i]);
        lua_setfield(lua, -2, keys[i]);
    }
}

Path relativePath(const std::string& name) {
    const Path path(std::u8string(name.begin(), name.end()));
    if (path.empty() || path.has_root_path() || name.find('\0') != std::string::npos || name.find(':') != std::string::npos)
        throw std::runtime_error("expected a game-relative path");
    for (const auto& part : path)
        if (part == "..") throw std::runtime_error("expected a game-relative path");
    return path;
}

std::string utf8(const Path& path) {
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

std::string readScript(const Path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) throw std::runtime_error("cannot open Lua script " + utf8(file));
    std::string source(std::istreambuf_iterator<char>{stream}, {});
    if (stream.bad()) throw std::runtime_error("cannot read Lua script " + utf8(file));
    if (source.starts_with("\xef\xbb\xbf")) source.erase(0, 3);
    return source;
}

int traceback(lua_State* lua) {
    const char* message = lua_tostring(lua, 1);
    luaL_traceback(lua, lua, message ? message : luaL_typename(lua, 1), 1);
    return 1;
}

void protectedCall(lua_State* lua, int args, int results, const char* callback) {
    const int base = lua_gettop(lua) - args;
    lua_pushcfunction(lua, traceback);
    lua_insert(lua, base);
    const int status = lua_pcall(lua, args, results, base);
    lua_remove(lua, base);
    if (status != LUA_OK) {
        const auto message = std::string(callback) + ": " + string(lua, -1);
        lua_pop(lua, 1);
        throw std::runtime_error(message);
    }
}

} // namespace

struct Scripts::Impl {
    struct Timer { double due; int callback; };

    Context& ctx;
    Path entry;
    lua_State* lua;
    int callbacks = LUA_NOREF;
    lua_Integer nextTimer = 1;
    std::map<lua_Integer, Timer> timers;

    Impl(Context& context, const Path& file) : ctx(context), entry(file), lua(luaL_newstate()) {
        if (!lua) throw std::runtime_error("cannot initialize Lua");
    }

    ~Impl() { lua_close(lua); }

    Entity& entity(int index = 1) {
        const Id key = id(lua, index);
        if (auto* object = ctx.world.get(key)) return *object;
        throw std::runtime_error("unknown entity ID " + std::to_string(key));
    }

    template<int (Impl::*call)()>
    static int invoke(lua_State* state) {
        auto* instance = static_cast<Impl*>(lua_touserdata(state, lua_upvalueindex(1)));
        try {
            return (instance->*call)();
        } catch (const std::exception& exception) {
            lua_pushstring(state, exception.what());
        }
        return lua_error(state);
    }

    void closure(lua_CFunction function) {
        lua_pushlightuserdata(lua, this);
        lua_pushcclosure(lua, function, 1);
    }

    void module(const char* name, std::initializer_list<luaL_Reg> operations) {
        lua_createtable(lua, 0, static_cast<int>(operations.size()));
        for (const auto& operation : operations) {
            closure(operation.func);
            lua_setfield(lua, -2, operation.name);
        }
        lua_setglobal(lua, name);
    }

    int searchModule() {
        auto name = string(lua, 1);
        std::replace(name.begin(), name.end(), '.', '/');
        const auto relative = relativePath(name);
        auto moduleFile = relative;
        moduleFile += ".lua";
        for (const auto& parent : {entry.parent_path(), ctx.root}) {
            for (const auto& candidate : {parent / moduleFile, parent / relative / "init.lua"}) {
                if (!std::filesystem::is_regular_file(candidate)) continue;
                const auto source = readScript(candidate);
                const auto filename = utf8(candidate);
                if (luaL_loadbufferx(lua, source.data(), source.size(), ("@" + filename).c_str(), "t") != LUA_OK)
                    throw std::runtime_error(string(lua, -1));
                push(lua, filename);
                return 2;
            }
        }
        push(lua, "\n\tno Lua module '" + string(lua, 1) + "' in the game directory");
        return 1;
    }

    int spawn() {
        if (!lua_istable(lua, 1)) throw std::runtime_error("expected an entity table");
        Entity value;
        value.name = field(lua, 1, "name", std::string{}, string);
        value.tag = field(lua, 1, "tag", std::string{}, string);
        value.position = field(lua, 1, "position", value.position, vector);
        value.size = field(lua, 1, "size", value.size, vector);
        value.velocity = field(lua, 1, "velocity", value.velocity, vector);
        value.rotation = field(lua, 1, "rotation", value.rotation, rotation);
        value.rotation.y = field(lua, 1, "yaw", value.rotation.y, number);
        value.color = field(lua, 1, "color", value.color, color);
        value.mesh = field(lua, 1, "mesh", std::string{}, string);
        value.texture = field(lua, 1, "texture", std::string{}, string);
        value.visible = field(lua, 1, "visible", value.visible, boolean);
        value.solid = field(lua, 1, "solid", value.solid, boolean);
        value.trigger = field(lua, 1, "trigger", value.trigger, boolean);
        value.dynamic = field(lua, 1, "dynamic", value.dynamic, boolean);
        value.gravity = field(lua, 1, "gravity", value.gravity, number);
        value.owner = field(lua, 1, "owner", value.owner, id);
        named(lua, 1, "animation");
        if (!lua_isnil(lua, -1)) {
            if (!lua_istable(lua, -1)) throw std::runtime_error("animation must be a table");
            value.animation.clip = field(lua, -1, "clip", std::string{}, string);
            if (value.animation.clip.empty())
                throw std::runtime_error("animation.clip must be a nonempty string");
            value.animation.loop = field(lua, -1, "loop", value.animation.loop, boolean);
            value.animation.speed = field(lua, -1, "speed", value.animation.speed, number);
        }
        lua_pop(lua, 1);
        lua_pushinteger(lua, ctx.world.spawn(std::move(value)));
        return 1;
    }

    int find() {
        const Id value = ctx.world.find(string(lua, 1));
        if (value) lua_pushinteger(lua, value);
        else lua_pushnil(lua);
        return 1;
    }

    int destroy() { ctx.world.destroy(id(lua, 1)); return 0; }
    int exists() { lua_pushboolean(lua, ctx.world.get(id(lua, 1)) != nullptr); return 1; }
    int position() { push(lua, entity().position); return 1; }
    int velocity() { push(lua, entity().velocity); return 1; }
    int name() { push(lua, entity().name); return 1; }
    int tag() { push(lua, entity().tag); return 1; }
    int setPosition() { entity().position = vector(lua, 2); return 0; }
    int translate() { entity().position += vector(lua, 2); return 0; }
    int setVelocity() { entity().velocity = vector(lua, 2); return 0; }
    int setRotation() { entity().rotation = rotation(lua, 2); return 0; }
    int setVisible() { entity().visible = boolean(lua, 2); return 0; }
    int setColor() { entity().color = color(lua, 2); return 0; }

    Animator& animator(Entity& object) {
        if (object.animator) return *object.animator;
        throw std::runtime_error("animation requires an animated mesh on entity " + std::to_string(object.id));
    }

    int animationClips() {
        const auto& rig = entity().animator;
        lua_newtable(lua);
        if (rig) {
            lua_Integer index = 1;
            for (const auto& clip : rig->mesh().clips) {
                push(lua, clip.name);
                lua_rawseti(lua, -2, index++);
            }
        }
        return 1;
    }

    int animationPlay() {
        auto& rig = animator(entity());
        Playback playback;
        playback.clip = string(lua, 2);
        if (!lua_isnoneornil(lua, 3)) {
            if (!lua_istable(lua, 3)) throw std::runtime_error("animation play options must be a table");
            playback.loop = field(lua, 3, "loop", playback.loop, boolean);
            playback.fade = field(lua, 3, "fade", playback.fade, number);
            playback.speed = field(lua, 3, "speed", playback.speed, number);
            playback.restart = field(lua, 3, "restart", playback.restart, boolean);
        }
        rig.play(playback);
        return 0;
    }

    int animationStop() { animator(entity()).stop(); return 0; }
    int animationPause() { animator(entity()).pause(boolean(lua, 2)); return 0; }
    int animationSpeed() { animator(entity()).setSpeed(number(lua, 2)); return 0; }

    int animationCurrent() {
        const auto& rig = entity().animator;
        const auto current = rig ? rig->current() : std::string{};
        if (current.empty()) lua_pushnil(lua);
        else push(lua, current);
        return 1;
    }

    int animationFinished() {
        const auto& rig = entity().animator;
        lua_pushboolean(lua, rig && rig->finished());
        return 1;
    }

    int animationOverlay() {
        auto& rig = animator(entity());
        const auto clip = string(lua, 2);
        std::string root = "Spine";
        float fade = 0.05f;
        if (!lua_isnoneornil(lua, 3)) {
            if (!lua_istable(lua, 3)) throw std::runtime_error("animation overlay options must be a table");
            root = field(lua, 3, "root", std::move(root), string);
            fade = field(lua, 3, "fade", fade, number);
        }
        rig.overlay(clip, root, fade);
        return 0;
    }

    int animationBonePosition() {
        auto& object = entity();
        push(lua, animator(object).bonePosition(object, string(lua, 2)));
        return 1;
    }

    int move() { ctx.world.move(id(lua, 1), vector(lua, 2)); return 0; }
    int jump() { ctx.world.jump(id(lua, 1), number(lua, 2)); return 0; }
    int grounded() { lua_pushboolean(lua, entity().grounded); return 1; }

    int raycast() {
        const auto hit = ctx.world.raycast(vector(lua, 1), vector(lua, 2), number(lua, 3), optional(lua, 4, Id{}, id));
        if (!hit.id) {
            lua_pushnil(lua);
            return 1;
        }
        lua_createtable(lua, 0, 4);
        lua_pushinteger(lua, hit.id);
        lua_setfield(lua, -2, "entity");
        lua_pushnumber(lua, hit.distance);
        lua_setfield(lua, -2, "distance");
        push(lua, hit.point);
        lua_setfield(lua, -2, "position");
        push(lua, hit.normal);
        lua_setfield(lua, -2, "normal");
        return 1;
    }

    int path() {
        const auto result = ctx.world.path(vector(lua, 1), vector(lua, 2));
        lua_createtable(lua, static_cast<int>(result.size()), 0);
        lua_Integer index = 1;
        for (const Vec point : result) {
            push(lua, point);
            lua_rawseti(lua, -2, index++);
        }
        return 1;
    }

    int key(const std::set<std::string>& keys) {
        auto value = string(lua, 1);
        for (char& ch : value) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (value == "lmb") value = "mouse1";
        if (value == "rmb") value = "mouse2";
        if (value == "mmb") value = "mouse3";
        if (value == "esc") value = "escape";
        lua_pushboolean(lua, keys.contains(value));
        return 1;
    }

    int down() { return key(ctx.input.down); }
    int pressed() { return key(ctx.input.pressed); }
    int released() { return key(ctx.input.released); }

    int mouseDelta() {
        lua_pushnumber(lua, ctx.input.dx);
        lua_pushnumber(lua, ctx.input.dy);
        return 2;
    }

    int canvasSize() {
        lua_pushinteger(lua, ctx.input.width);
        lua_pushinteger(lua, ctx.input.height);
        return 2;
    }

    int text() {
        Draw value;
        value.kind = Draw::Text;
        value.text = string(lua, 1);
        value.x = number(lua, 2);
        value.y = number(lua, 3);
        value.scale = optional(lua, 4, 1.0f, number);
        value.color = optional(lua, 5, Color{}, color);
        ctx.ui.push_back(std::move(value));
        return 0;
    }

    int shape(Draw::Kind kind, int offset = 0) {
        Draw value;
        value.kind = kind;
        value.x = number(lua, 1 + offset);
        value.y = number(lua, 2 + offset);
        value.w = number(lua, 3 + offset);
        value.h = kind == Draw::Crosshair ? value.w : number(lua, 4 + offset);
        value.color = optional(lua, (kind == Draw::Crosshair ? 4 : 5) + offset, Color{}, color);
        if (kind == Draw::Image) value.text = string(lua, 1);
        ctx.ui.push_back(std::move(value));
        return 0;
    }

    int rect() { return shape(Draw::Rect); }
    int image() { return shape(Draw::Image, 1); }
    int line() { return shape(Draw::Line); }
    int crosshair() { return shape(Draw::Crosshair); }

    int audioPlay() {
        const auto file = string(lua, 1);
        const float volume = optional(lua, 2, 1.0f, number);
        const bool loop = optional(lua, 3, false, boolean);
        const bool positional = !lua_isnoneornil(lua, 4);
        const Vec position = positional ? vector(lua, 4) : Vec{};
        lua_pushinteger(lua, ctx.audio ? ctx.audio->play(file, volume, loop, positional ? &position : nullptr) : 0);
        return 1;
    }

    int audioStop() {
        const auto handle = optional(lua, 1, lua_Integer{0}, integer);
        if (handle < 0 || handle > std::numeric_limits<int>::max()) throw std::runtime_error("invalid audio handle");
        if (ctx.audio) ctx.audio->stop(static_cast<int>(handle));
        return 0;
    }

    int cameraPosition() { ctx.world.camera.position = vector(lua, 1); return 0; }
    int cameraRotation() {
        const auto yaw = number(lua, 1);
        const auto pitch = number(lua, 2);
        ctx.world.camera.yaw = yaw;
        ctx.world.camera.pitch = pitch;
        return 0;
    }
    int cameraFov() { ctx.world.camera.fov = number(lua, 1); return 0; }

    int restart() { ctx.nextScene.clear(); ctx.restart = true; return 0; }
    int changeScene() { ctx.nextScene = utf8(relativePath(string(lua, 1))); ctx.restart = false; return 0; }
    int quit() { ctx.quit = true; return 0; }
    int time() { lua_pushnumber(lua, ctx.time); return 1; }
    int headless() { lua_pushboolean(lua, ctx.headless); return 1; }
    int seed() { lua_pushinteger(lua, ctx.seed); return 1; }
    int log() { std::cout << string(lua, 1) << '\n'; return 0; }

    Network::Mode mode() const {
        return ctx.network ? ctx.network->mode() : Network::Mode::Offline;
    }

    int networkMode() {
        const char* name = "offline";
        switch (mode()) {
            case Network::Mode::Offline: break;
            case Network::Mode::Hosting: name = "host"; break;
            case Network::Mode::Connecting: name = "connecting"; break;
            case Network::Mode::Client: name = "client"; break;
        }
        lua_pushstring(lua, name);
        return 1;
    }

    int networkLocalPlayer() {
        const auto player = ctx.network ? ctx.network->localPlayer() : 0;
        lua_pushinteger(lua, player == 0 ? 1 : player);
        return 1;
    }

    int networkPlayers() {
        const auto players = mode() == Network::Mode::Offline ? std::array{true, false, false, false}
                                                            : ctx.network->players();
        lua_createtable(lua, static_cast<int>(players.size()), 0);
        for (std::size_t i = 0; i < players.size(); ++i) {
            lua_pushboolean(lua, players[i]);
            lua_rawseti(lua, -2, static_cast<lua_Integer>(i + 1));
        }
        return 1;
    }

    int networkSendInput() {
        if (mode() != Network::Mode::Client) throw std::runtime_error("Network.sendInput requires client mode");
        const auto data = networkPayload(lua, 1, 256, "Network.sendInput");
        lua_pushinteger(lua, ctx.network->sendInput(data));
        return 1;
    }

    int networkSendEvent() {
        if (mode() != Network::Mode::Hosting) throw std::runtime_error("Network.sendEvent requires host mode");
        ctx.network->sendEvent(networkPayload(lua, 1, 768, "Network.sendEvent"));
        return 0;
    }

    void requireNetworkStart() const {
        if (!ctx.network || !ctx.networkEnabled) throw std::runtime_error("networking is disabled for this game");
        if (mode() != Network::Mode::Offline) throw std::runtime_error("leave the current network session first");
    }

    uint16_t networkPort(int index) const {
        if (!lua_isinteger(lua, index)) throw std::runtime_error("expected an integer network port");
        const auto port = lua_tointeger(lua, index);
        if (port < 1 || port > std::numeric_limits<uint16_t>::max())
            throw std::runtime_error("network port must be between 1 and 65535");
        return static_cast<uint16_t>(port);
    }

    int networkHost() {
        requireNetworkStart();
        ctx.network->host(networkPort(1), ctx.content);
        return 0;
    }

    int networkJoin() {
        requireNetworkStart();
        const auto address = networkPayload(lua, 1, 15, "Network.join");
        if (address.empty() || address.find('\0') != std::string::npos)
            throw std::runtime_error("expected a numeric IPv4 address");
        ctx.network->join(address, networkPort(2), ctx.content);
        return 0;
    }

    int networkLeave() {
        if (ctx.network) ctx.network->leave();
        return 0;
    }

    int after() {
        const float delay = number(lua, 1);
        if (delay < 0 || !lua_isfunction(lua, 2)) throw std::runtime_error("expected non-negative delay and timer callback");
        lua_pushvalue(lua, 2);
        const int callback = luaL_ref(lua, LUA_REGISTRYINDEX);
        const auto handle = nextTimer++;
        timers.emplace(handle, Timer{ctx.time + delay, callback});
        lua_pushinteger(lua, handle);
        return 1;
    }

    int cancel() {
        const auto timer = timers.find(integer(lua, 1));
        const bool found = timer != timers.end();
        if (found) {
            luaL_unref(lua, LUA_REGISTRYINDEX, timer->second.callback);
            timers.erase(timer);
        }
        lua_pushboolean(lua, found);
        return 1;
    }

    void runTimers() {
        std::vector<lua_Integer> ready;
        for (const auto& [key, timer] : timers)
            if (timer.due <= ctx.time) ready.push_back(key);
        for (const auto key : ready) {
            const auto timer = timers.find(key);
            if (timer == timers.end()) continue;
            lua_rawgeti(lua, LUA_REGISTRYINDEX, timer->second.callback);
            luaL_unref(lua, LUA_REGISTRYINDEX, timer->second.callback);
            timers.erase(timer);
            protectedCall(lua, 0, 0, "Game.after callback");
        }
    }

    void open() {
        const luaL_Reg libraries[] = {
            {LUA_GNAME, luaopen_base}, {LUA_LOADLIBNAME, luaopen_package}, {LUA_COLIBNAME, luaopen_coroutine},
            {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
            {LUA_UTF8LIBNAME, luaopen_utf8},
        };
        for (const auto& library : libraries) {
            luaL_requiref(lua, library.name, library.func, 1);
            lua_pop(lua, 1);
        }
        for (const char* name : {"dofile", "loadfile"}) {
            lua_pushnil(lua);
            lua_setglobal(lua, name);
        }
        lua_getglobal(lua, "package");
        lua_pushnil(lua);
        lua_setfield(lua, -2, "loadlib");
        lua_getfield(lua, -1, "searchers");
        closure(invoke<&Impl::searchModule>);
        lua_rawseti(lua, -2, 2);
        for (int i : {3, 4}) {
            lua_pushnil(lua);
            lua_rawseti(lua, -2, i);
        }
        lua_pop(lua, 2);

        module("World", {{"spawn", invoke<&Impl::spawn>}, {"find", invoke<&Impl::find>},
                         {"destroy", invoke<&Impl::destroy>}});
        module("Entity", {{"exists", invoke<&Impl::exists>}, {"name", invoke<&Impl::name>}, {"tag", invoke<&Impl::tag>},
                          {"position", invoke<&Impl::position>}, {"setPosition", invoke<&Impl::setPosition>},
                          {"move", invoke<&Impl::translate>}, {"velocity", invoke<&Impl::velocity>},
                          {"setVelocity", invoke<&Impl::setVelocity>}, {"setRotation", invoke<&Impl::setRotation>},
                          {"setVisible", invoke<&Impl::setVisible>}, {"setColor", invoke<&Impl::setColor>}});
        module("Animation", {{"clips", invoke<&Impl::animationClips>}, {"play", invoke<&Impl::animationPlay>},
                             {"stop", invoke<&Impl::animationStop>}, {"pause", invoke<&Impl::animationPause>},
                             {"setSpeed", invoke<&Impl::animationSpeed>}, {"current", invoke<&Impl::animationCurrent>},
                             {"finished", invoke<&Impl::animationFinished>}, {"overlay", invoke<&Impl::animationOverlay>},
                             {"bonePosition", invoke<&Impl::animationBonePosition>}});
        module("Physics", {{"move", invoke<&Impl::move>}, {"jump", invoke<&Impl::jump>},
                           {"grounded", invoke<&Impl::grounded>}, {"raycast", invoke<&Impl::raycast>}, {"path", invoke<&Impl::path>}});
        module("Input", {{"down", invoke<&Impl::down>}, {"pressed", invoke<&Impl::pressed>},
                         {"released", invoke<&Impl::released>}, {"mouseDelta", invoke<&Impl::mouseDelta>}});
        module("UI", {{"canvasSize", invoke<&Impl::canvasSize>}, {"text", invoke<&Impl::text>}, {"rect", invoke<&Impl::rect>},
                      {"image", invoke<&Impl::image>}, {"line", invoke<&Impl::line>}, {"crosshair", invoke<&Impl::crosshair>}});
        module("Audio", {{"play", invoke<&Impl::audioPlay>}, {"stop", invoke<&Impl::audioStop>}});
        module("Camera", {{"setPosition", invoke<&Impl::cameraPosition>}, {"setRotation", invoke<&Impl::cameraRotation>},
                          {"setFov", invoke<&Impl::cameraFov>}});
        module("Game", {{"restart", invoke<&Impl::restart>}, {"changeScene", invoke<&Impl::changeScene>},
                        {"quit", invoke<&Impl::quit>}, {"time", invoke<&Impl::time>}, {"seed", invoke<&Impl::seed>},
                        {"headless", invoke<&Impl::headless>}, {"log", invoke<&Impl::log>}, {"after", invoke<&Impl::after>},
                        {"cancel", invoke<&Impl::cancel>}});
        module("Network", {{"mode", invoke<&Impl::networkMode>}, {"localPlayer", invoke<&Impl::networkLocalPlayer>},
                           {"players", invoke<&Impl::networkPlayers>}, {"sendInput", invoke<&Impl::networkSendInput>},
                           {"sendEvent", invoke<&Impl::networkSendEvent>}, {"host", invoke<&Impl::networkHost>},
                           {"join", invoke<&Impl::networkJoin>}, {"leave", invoke<&Impl::networkLeave>}});

        const auto source = readScript(entry);
        const auto filename = "@" + utf8(entry);
        if (luaL_loadbufferx(lua, source.data(), source.size(), filename.c_str(), "t") != LUA_OK)
            throw std::runtime_error(string(lua, -1));
        protectedCall(lua, 0, 1, "Lua entry script");
        if (lua_istable(lua, -1)) callbacks = luaL_ref(lua, LUA_REGISTRYINDEX);
        else if (lua_isnil(lua, -1)) lua_pop(lua, 1);
        else throw std::runtime_error("Lua entry script must return a callback table or nil");
    }

    bool callback(const char* name) {
        if (callbacks == LUA_NOREF) lua_pushglobaltable(lua);
        else lua_rawgeti(lua, LUA_REGISTRYINDEX, callbacks);
        named(lua, -1, name);
        lua_remove(lua, -2);
        if (lua_isfunction(lua, -1)) return true;
        if (!lua_isnil(lua, -1)) throw std::runtime_error(std::string(name) + " must be a Lua function");
        lua_pop(lua, 1);
        return false;
    }

    void call(const char* name) {
        if (callback(name)) protectedCall(lua, 0, 0, name);
    }

    template<class... Args>
    void networkCallback(const char* name, const Args&... args) {
        if (!callback(name)) return;
        (push(lua, args), ...);
        protectedCall(lua, sizeof...(Args), 0, name);
    }
};

Scripts::Scripts() = default;
Scripts::~Scripts() = default;

void Scripts::start(Context& ctx, const Path& entry) {
    stop();
    auto session = std::make_unique<Impl>(ctx, entry);
    session->open();
    session->call("OnStart");
    p = std::move(session);
}

void Scripts::update(float dt) {
    if (!p) return;
    p->runTimers();
    if (!p->callback("OnUpdate")) return;
    lua_pushnumber(p->lua, dt);
    protectedCall(p->lua, 1, 0, "OnUpdate");
}

void Scripts::collision(Id a, Id b) {
    if (!p || !p->callback("OnCollision")) return;
    lua_pushinteger(p->lua, a);
    lua_pushinteger(p->lua, b);
    protectedCall(p->lua, 2, 0, "OnCollision");
}

void Scripts::networkMessage(const Network::Message& message) {
    if (!p) return;
    switch (message.kind) {
        case Network::Kind::Connected: p->networkCallback("OnConnected", message.slot); break;
        case Network::Kind::Joined: p->networkCallback("OnPlayerJoined", message.slot); break;
        case Network::Kind::Left: p->networkCallback("OnPlayerLeft", message.slot); break;
        case Network::Kind::Disconnected: p->networkCallback("OnDisconnected", message.data); break;
        case Network::Kind::Input: p->networkCallback("OnNetworkInput", message.slot, message.data, message.sequence); break;
        case Network::Kind::Stale:
            p->networkCallback("OnNetworkInput", message.slot, nullptr, message.sequence);
            break;
        case Network::Kind::Snapshot: p->networkCallback("OnLoadSnapshot", message.data, message.sequence); break;
        case Network::Kind::Event: p->networkCallback("OnNetworkEvent", message.data); break;
        case Network::Kind::Restart: break;
    }
}

std::string Scripts::snapshot() {
    constexpr const char* name = "OnSaveSnapshot";
    if (!p || p->mode() != Network::Mode::Hosting || !p->callback(name)) return {};
    protectedCall(p->lua, 0, 1, name);
    try {
        auto data = networkPayload(p->lua, -1, 32768, name);
        lua_pop(p->lua, 1);
        return data;
    } catch (...) {
        lua_pop(p->lua, 1);
        throw;
    }
}

void Scripts::draw() {
    if (p) p->call("OnDraw");
}

void Scripts::stop() {
    auto session = std::move(p);
    if (session) session->call("OnStop");
}

} // namespace ge
