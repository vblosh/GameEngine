#include "Editor.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using ge::Path;
using namespace editor;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Operation>
void rejects(Operation operation, const char* message) {
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

void write(const Path& path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    output << contents;
    output.close();
    check(static_cast<bool>(output), "write fixture");
}

std::string read(const Path& path) {
    std::ifstream input(path, std::ios::binary);
    check(static_cast<bool>(input), "read fixture");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

struct Fixtures {
    Path root = std::filesystem::temp_directory_path() /
        ("editor-document-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Path game = root / "game";

    Fixtures() {
        check(std::filesystem::create_directory(root), "create unique fixture directory");
        std::filesystem::create_directories(game / "levels");
        write(game / "game.json", R"({
            "unknown": {"a": 1},
            "name": "Fixture",
            "scene": "levels/start.scene.json",
            "script": "script.json"
        })");
        write(game / "script.json", "print('The manifest can name a Lua script with any extension')");
        write(game / "levels/start.scene.json", R"({
            "future": {"z": [4, 2], "a": true},
            "entities": [
                {"custom": true, "name": "carrier", "owner": 2},
                {"name": "passenger", "owner": 1},
                {"name": "spectator", "owner": 2}
            ],
            "waypoints": [[0, 0, 0], [1, 0, 0], [2, 0, 0]],
            "edges": [[0, 1], [1, 2], [0, 2]],
            "camera": {"custom": "keep", "yaw": 17}
        })");
        write(root / "outside.scene.json", "{}");
    }

    ~Fixtures() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

constexpr auto startupScene = "levels/start.scene.json";

void historyAndReferences(const Fixtures& fixture) {
    Document doc;
    doc.open(fixture.game);
    check(doc.file == std::filesystem::canonical(fixture.game / startupScene), "open manifest scene");
    check(!doc.dirty() && doc.world.entities.size() == 3, "open a clean validated scene");
    check(bool(doc.world.meshes), "game-scoped asset cache available for picking static meshes");
    const Json original = doc.data;
    doc.selection = {{Kind::Entity, 0}, {Kind::Entity, 1}};
    doc.duplicate();
    check(doc.data["entities"].size() == 5 && doc.dirty(), "duplicate both selected entities");
    const auto& carrier = doc.data["entities"][3];
    const auto& passenger = doc.data["entities"][4];
    check(carrier["owner"] == 5 && passenger["owner"] == 4, "remap owners inside duplication");
    check(carrier["custom"] == true && carrier["name"] != original["entities"][0]["name"],
          "preserve extensions and assign a unique duplicate name");
    check(doc.selection == Selection{{Kind::Entity, 3}, {Kind::Entity, 4}}, "select duplicates");
    doc.undo();
    check(doc.data == original && !doc.dirty(), "undo returns to saved data");
    check(doc.selection == Selection{{Kind::Entity, 0}, {Kind::Entity, 1}}, "undo restores selection");
    doc.redo();
    check(doc.selection == Selection{{Kind::Entity, 3}, {Kind::Entity, 4}}, "redo restores selection");
    doc.undo();
    doc.selection = {{Kind::Entity, 0}, {Kind::Waypoint, 1}};
    doc.erase();
    const auto& entities = doc.data["entities"];
    check(entities.size() == 2 && entities[0].value("owner", 0) == 0 && entities[1]["owner"] == 1,
          "delete clears removed owner and shifts retained owner IDs");
    check(doc.data["waypoints"].size() == 2 && doc.data["edges"] == Json({{0, 1}}),
          "delete drops adjoining edges and shifts surviving endpoints");
    const Json afterErase = doc.data;
    doc.redo();
    check(doc.data == afterErase, "an edit discards redo history");
    Json invalid = doc.data;
    invalid["edges"].push_back({0, 10});
    rejects([&] { doc.apply(invalid, {}); }, "apply rejects invalid links");
    check(doc.data == afterErase && doc.world.waypoints.size() == 2, "invalid edit leaves scene intact");
}

void persistence(const Fixtures& fixture) {
    Document doc;
    doc.open(fixture.game);
    const Json startData = doc.data;
    rejects([&] { doc.open(fixture.game, "../outside.scene.json"); }, "open rejects paths outside the game");
    check(doc.data == startData && !doc.dirty(), "failed open leaves current scene intact");
    Json edited = startData;
    edited["camera"]["yaw"] = 42;
    doc.apply(edited, {});
    rejects([&] { doc.save("../outside.scene.json"); }, "save rejects paths outside the game");
    rejects([&] { doc.save("script.json", true); }, "save cannot replace manifest script with a JSON extension");
    rejects([&] { doc.save("game.json", true); }, "save cannot replace game manifest");
    rejects([&] { doc.save("levels/start.scene.json:stream.json", true); }, "save refuses alternate data streams");
    check(read(fixture.root / "outside.scene.json") == "{}", "outside file remains intact");
    const std::string originalBytes = read(fixture.game / startupScene);
    write(fixture.game / startupScene, originalBytes + "\n");
    rejects([&] { doc.save(); }, "save detects an external byte change");
    check(doc.dirty() && read(fixture.game / startupScene) == originalBytes + "\n", "save conflict preserves both versions");
    doc.save({}, true);
    check(!doc.dirty() && Json::parse(read(fixture.game / startupScene)) == edited, "explicit overwrite preserves field order and extensions");
    doc.undo();
    check(doc.dirty(), "undo after save compares against saved data");
    doc.redo();
    check(!doc.dirty(), "redo to saved data is clean");

    doc.create(fixture.game);
    check(doc.file.empty() && doc.dirty(), "new document needs a filename and a first save");
    rejects([&] { doc.setStartup(); }, "unsaved document cannot become startup");
    doc.save("levels/new.scene.json");
    const auto manifestFile = fixture.game / "game.json";
    Json manifest = Json::parse(read(manifestFile));
    manifest["newField"] = 7;
    write(manifestFile, manifest.dump());
    doc.setStartup();
    manifest["scene"] = "levels/new.scene.json";
    check(Json::parse(read(manifestFile)) == manifest, "startup updates only manifest scene");
    Document reopened;
    reopened.open(fixture.game);
    check(reopened.data == doc.data, "startup scene reopens");
}

void clipboardAndAssets(const Fixtures& fixture) {
    Document doc;
    doc.open(fixture.game, startupScene);
    doc.selection = {{Kind::Entity, 0}, {Kind::Waypoint, 0}, {Kind::Waypoint, 1}};
    doc.copy();
    doc.create(fixture.game);
    doc.paste();
    check(doc.data["entities"].size() == 1 && doc.data["entities"][0]["owner"] == 0,
          "cross-scene paste clears an owner outside the copied selection");
    check(doc.data["waypoints"].size() == 2 && doc.data["edges"] == Json({{0, 1}}),
          "cross-scene paste copies an edge between the copied waypoints");
    doc.paste();
    check(doc.data["edges"] == Json({{0, 1}, {2, 3}}) &&
          doc.data["entities"][0]["name"] != doc.data["entities"][1]["name"],
          "repeated paste uses new endpoints and unique names");

    Json next = doc.data;
    next["entities"][0]["mesh"] = "missing.glb";
    next["entities"][0]["animation"] = {{"clip", "Idle"}, {"private", "keep"}};
    doc.apply(next, {});
    check(doc.data == next && doc.world.entities.at(1).mesh == "missing.glb", "missing assets remain editable");
    next["entities"][0]["animation"]["speed"] = false;
    rejects([&] { doc.apply(next, {}); }, "missing mesh still requires valid animation settings");
}
} // namespace

int main() {
    try {
        Fixtures fixture;
        for (auto sample : {"Arena", "Sandbox"}) {
            Document game;
            game.open(Path(__FILE__).parent_path().parent_path() / "games" / sample);
            const auto source = game.data;
            const auto names = game.world.entities.size();
            game.create(fixture.game);
            game.apply(source, {});
            game.save(std::string(sample) + ".json");
            game.open(fixture.game, game.file);
            check(game.data == source && game.world.entities.size() == names, "sample round trip");
            check(game.world.find(std::string(sample) == "Arena" ? "spawn-1" : "marker-1") != 0,
                  "preserve script markers in sample scenes");
        }
        Document rig;
        rig.create(Path(__FILE__).parent_path().parent_path() / "games" / "Arena");
        rig.apply(Json::parse(R"({"entities":[{"mesh":"models/soldier.glb"},{"mesh":"absent.glb"}]})"), {});
        const auto& actor = rig.world.entities.at(1);
        check(actor.animator && actor.animator->current().empty() && !actor.animator->palette(0).empty(),
              "skinned mesh without a clip needs a bind-pose palette");
        check(!rig.world.entities.at(2).animator && rig.world.entities.at(2).mesh == "absent.glb",
              "missing unanimated mesh remains editable");
        historyAndReferences(fixture);
        persistence(fixture);
        clipboardAndAssets(fixture);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
