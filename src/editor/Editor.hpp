#pragma once
#include "Engine.hpp"
#include <nlohmann/json.hpp>
#include <optional>

namespace editor {
using Json = nlohmann::ordered_json;
using ge::Path;
using ge::Vec;
enum class Kind { Scene, Camera, Entity, Light, Waypoint, Edge };
struct Ref {
    Kind kind = Kind::Scene;
    size_t index = 0; // zero based
    bool operator==(const Ref&) const = default;
};
using Selection = std::vector<Ref>;
struct Document {
    Path root, file; // absolute paths, empty file means new
    Json data = Json::object();
    ge::World world;
    Selection selection;
    void open(const Path& game, const Path& scene = {}); // empty reads manifest, or relative/absolute within game
    void create(const Path& game);
    void save(const Path& target = {}, bool overwriteExternal = false);
    void setStartup();
    void refreshAssets();
    bool dirty() const;
    void apply(Json next, Selection selected); // validated atomic edit, throws on error
    void undo();
    void redo();
    void erase();
    void copy();
    void paste();
    void duplicate();
private:
    struct State { Json data; Selection selection; };
    std::vector<State> past, future;
    State clipboard;
    bool clipboardFromCurrentScene = false;
    Json saved;
    std::string disk;
    ge::World validate(const Json&) const;
};
struct Hooks {
    std::function<void()> changed; // refresh after doc edit or selection
    std::function<void(const std::string&)> message; // diagnostics (UTF8)
};
}
