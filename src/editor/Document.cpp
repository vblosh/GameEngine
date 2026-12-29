#include "Editor.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>

namespace editor {
namespace {
namespace fs = std::filesystem;

std::string utf8(const Path& path) {
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

Path pathFromUtf8(const std::string& value) {
    return std::u8string(value.begin(), value.end());
}

bool inside(const Path& root, const Path& file) {
    const auto relative = file.lexically_relative(root);
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}

Path withinGame(const Path& root, const Path& requested) {
    if (root.empty() || requested.empty() || (requested.has_root_path() && !requested.is_absolute()))
        throw std::runtime_error("Choose a path inside the game folder");
    const auto absolute = requested.is_absolute() ? requested : root / requested;
    for (const auto& part : absolute.relative_path()) {
        const auto& text = part.native();
        if (part != "." && part != ".." && (text.empty() || text.back() == L'.' ||
                text.back() == L' ' || text.find(L':') != std::wstring::npos ||
                text.find(L'\0') != std::wstring::npos))
            throw std::runtime_error("Invalid path inside the game folder");
    }
    std::error_code statusError;
    const auto status = fs::symlink_status(absolute, statusError);
    if (statusError && status.type() != fs::file_type::not_found)
        throw fs::filesystem_error("Cannot check scene path", absolute, statusError);
    const auto resolved = fs::exists(status) ? fs::canonical(absolute) :
        fs::canonical(absolute.parent_path()) / absolute.filename();
    if (!inside(root, resolved))
        throw std::runtime_error("Path is outside the game folder: " + utf8(requested));
    return resolved;
}

Path scenePath(const Path& root, const Path& requested) {
    const Path file = withinGame(root, requested);
    if (_wcsicmp(file.extension().c_str(), L".json") != 0 ||
        _wcsicmp(file.filename().c_str(), L"game.json") == 0)
        throw std::runtime_error("Choose a scene JSON file: " + utf8(requested));
    const auto manifest = withinGame(root, "game.json");
    if (fs::exists(manifest) && fs::exists(file) && fs::equivalent(manifest, file))
        throw std::runtime_error("The game manifest is not a scene file");
    return file;
}

std::optional<std::string> bytesAt(const Path& file) {
    if (!fs::exists(file)) return std::nullopt;
    if (!fs::is_regular_file(file))
        throw std::runtime_error("Expected a file: " + utf8(file));
    std::ifstream input(file, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read " + utf8(file));
    std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (input.bad()) throw std::runtime_error("Cannot read " + utf8(file));
    return bytes;
}

std::string readRequired(const Path& file) {
    auto bytes = bytesAt(file);
    if (!bytes) throw std::runtime_error("File does not exist: " + utf8(file));
    return std::move(*bytes);
}

void protectScript(const Path& root, const Path& file) {
    const auto bytes = bytesAt(withinGame(root, "game.json"));
    if (!bytes) return;
    const auto manifest = Json::parse(*bytes, nullptr, false);
    const auto script = manifest.find("script");
    if (script == manifest.end() || !script->is_string()) return;
    const auto path = pathFromUtf8(script->get<std::string>());
    if (path.empty()) return;
    const auto scriptPath = root / path;
    std::error_code error;
    if (fs::equivalent(file, scriptPath, error))
        throw std::runtime_error("The game script cannot be overwritten by a scene");
}

Json parseObject(const std::string& bytes, const Path& file) {
    try {
        auto value = Json::parse(bytes);
        if (!value.is_object()) throw std::runtime_error("Expected a JSON object");
        return value;
    } catch (const std::exception& error) {
        throw std::runtime_error(utf8(file) + ": " + error.what());
    }
}

struct TempFile {
    Path path;
    HANDLE handle = INVALID_HANDLE_VALUE;

    ~TempFile() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        if (!path.empty()) DeleteFileW(path.c_str());
    }
};

void checkDisk(const Path& file, const std::optional<std::string>& expected) {
    if (bytesAt(file) != expected)
        throw std::runtime_error("File changed externally: " + utf8(file));
}

void replaceFile(const Path& root, const Path& file, std::string_view contents,
                 const std::optional<std::string>& expected) {
    checkDisk(file, expected);
    static std::atomic_uint sequence = 0;
    TempFile temp;
    for (unsigned attempt = 0; attempt < 16; ++attempt) {
        const auto candidate = file.parent_path() / (L".level-editor-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(sequence++) + L".tmp");
        temp.handle = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (temp.handle != INVALID_HANDLE_VALUE) {
            temp.path = candidate;
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (temp.handle == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot create a temporary file beside " + utf8(file));
    while (!contents.empty()) {
        const auto amount = static_cast<DWORD>(std::min<size_t>(contents.size(), 1u << 20));
        DWORD written = 0;
        if (!WriteFile(temp.handle, contents.data(), amount, &written, nullptr) || written != amount)
            throw std::runtime_error("Cannot write " + utf8(file));
        contents.remove_prefix(written);
    }
    if (!FlushFileBuffers(temp.handle))
        throw std::runtime_error("Cannot flush " + utf8(file));
    CloseHandle(temp.handle);
    temp.handle = INVALID_HANDLE_VALUE;

    if (withinGame(root, file) != file)
        throw std::runtime_error("File location changed externally: " + utf8(file));
    checkDisk(file, expected);
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (expected ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(temp.path.c_str(), file.c_str(), flags)) {
        checkDisk(file, expected);
        throw std::runtime_error("Cannot replace " + utf8(file));
    }
    temp.path.clear();
}

const char* arrayKey(Kind kind) {
    switch (kind) {
    case Kind::Entity: return "entities";
    case Kind::Light: return "lights";
    case Kind::Waypoint: return "waypoints";
    case Kind::Edge: return "edges";
    default: return nullptr;
    }
}

const Json& items(const Json& data, Kind kind) {
    static const Json empty = Json::array();
    const auto* key = arrayKey(kind);
    if (!key) return empty;
    const auto array = data.find(key);
    return array == data.end() ? empty : *array;
}

Json& appendTo(Json& data, Kind kind) {
    const auto* key = arrayKey(kind);
    if (!data.contains(key)) data[key] = Json::array();
    return data[key];
}

Selection validSelection(const Json& data, Selection refs) {
    Selection result;
    for (const auto ref : refs) {
        const bool valid = arrayKey(ref.kind) ? ref.index < items(data, ref.kind).size() : ref.index == 0;
        if (valid && std::find(result.begin(), result.end(), ref) == result.end())
            result.push_back(ref);
    }
    return result;
}

constexpr auto missing = std::numeric_limits<size_t>::max();

std::vector<size_t> removeItems(Json& next, Kind kind, const Selection& refs) {
    const auto& original = items(next, kind);
    std::vector<size_t> indices(original.size(), missing);
    Json retained = Json::array();
    for (size_t index = 0; index < original.size(); ++index) {
        if (std::find(refs.begin(), refs.end(), Ref{kind, index}) == refs.end()) {
            indices[index] = retained.size();
            retained.push_back(original[index]);
        }
    }
    if (retained.size() != original.size()) next[arrayKey(kind)] = std::move(retained);
    return indices;
}

void repairOwners(Json& entities, const std::vector<size_t>& indices) {
    for (auto& entity : entities) {
        const auto owner = entity.value("owner", size_t{0});
        if (owner == 0) continue;
        entity["owner"] = owner <= indices.size() && indices[owner - 1] != missing ?
            indices[owner - 1] + 1 : 0;
    }
}

void repairEdges(Json& edges, const std::vector<size_t>& indices) {
    Json retained = Json::array();
    for (const auto& edge : edges) {
        const auto first = indices[edge[0].get<size_t>()];
        const auto second = indices[edge[1].get<size_t>()];
        if (first != missing && second != missing) retained.push_back({first, second});
    }
    edges = std::move(retained);
}

bool sameItem(const Json& current, const Json& original, size_t index) {
    return index < current.size() && index < original.size() && current[index] == original[index];
}

std::string uniqueName(const Json& entity, std::set<std::string>& names) {
    auto name = entity.value("name", std::string{});
    if (name.empty()) name = "Entity";
    if (names.insert(name).second) return name;
    const auto base = name + " copy";
    name = base;
    for (unsigned suffix = 2; !names.insert(name).second; ++suffix)
        name = base + " " + std::to_string(suffix);
    return name;
}

Selection insertCopies(Json& next, const Json& source, const Selection& refs, bool sameScene) {
    Selection inserted;
    const auto& sourceEntities = items(source, Kind::Entity);
    const auto& sourceWaypoints = items(source, Kind::Waypoint);
    std::vector<size_t> entityIndices(sourceEntities.size(), missing);
    std::vector<size_t> waypointIndices(sourceWaypoints.size(), missing);
    const size_t existingEntities = items(next, Kind::Entity).size();
    const size_t existingWaypoints = items(next, Kind::Waypoint).size();
    std::set<std::string> names;
    for (const auto& entity : items(next, Kind::Entity)) names.insert(entity.value("name", std::string{}));

    for (const auto ref : refs) {
        if (ref.kind != Kind::Entity && ref.kind != Kind::Waypoint && ref.kind != Kind::Light) continue;
        Json object = items(source, ref.kind)[ref.index];
        auto& destination = appendTo(next, ref.kind);
        if (ref.kind == Kind::Entity) {
            entityIndices[ref.index] = destination.size();
            object["name"] = uniqueName(object, names);
        }
        if (ref.kind == Kind::Waypoint) waypointIndices[ref.index] = destination.size();
        inserted.push_back({ref.kind, destination.size()});
        destination.push_back(std::move(object));
    }

    for (const auto ref : inserted) {
        if (ref.kind != Kind::Entity) continue;
        auto& entities = next["entities"];
        auto& object = entities[ref.index];
        const auto owner = object.value("owner", size_t{0});
        if (owner == 0) continue;
        if (owner <= entityIndices.size() && entityIndices[owner - 1] != missing)
            object["owner"] = entityIndices[owner - 1] + 1;
        else if (!sameScene || owner > existingEntities || !sameItem(entities, sourceEntities, owner - 1))
            object["owner"] = 0;
    }

    const auto& sourceEdges = items(source, Kind::Edge);
    const auto endpoint = [&](size_t index) {
        if (waypointIndices[index] != missing) return waypointIndices[index];
        if (sameScene && index < existingWaypoints && sameItem(items(next, Kind::Waypoint), sourceWaypoints, index))
            return index;
        return missing;
    };
    for (size_t index = 0; index < sourceEdges.size(); ++index) {
        const auto first = sourceEdges[index][0].get<size_t>();
        const auto second = sourceEdges[index][1].get<size_t>();
        if ((waypointIndices[first] == missing || waypointIndices[second] == missing) &&
            std::find(refs.begin(), refs.end(), Ref{Kind::Edge, index}) == refs.end()) continue;
        const auto newFirst = endpoint(first);
        const auto newSecond = endpoint(second);
        if (newFirst != missing && newSecond != missing) {
            auto& destination = appendTo(next, Kind::Edge);
            inserted.push_back({Kind::Edge, destination.size()});
            destination.push_back({newFirst, newSecond});
        }
    }
    return inserted;
}

ge::Playback readPlayback(const Json& value) {
    if (!value.is_object()) throw std::runtime_error("animation must be an object");
    ge::Playback playback;
    playback.clip = value.value("clip", std::string{});
    if (playback.clip.empty()) throw std::runtime_error("animation.clip must be a nonempty string");
    playback.loop = value.value("loop", playback.loop);
    if (value.contains("speed") && !value["speed"].is_number())
        throw std::runtime_error("animation.speed must be a number");
    playback.speed = value.value("speed", playback.speed);
    if (!std::isfinite(playback.speed)) throw std::runtime_error("animation.speed must be finite");
    return playback;
}

ge::World validateScene(const Json& data, const Path& root,
                        const std::shared_ptr<ge::MeshCache>& cache = {}) {
    Json preview = data;
    std::vector<std::pair<ge::Id, ge::Playback>> animated;
    if (auto entities = preview.find("entities"); entities != preview.end() && entities->is_array()) {
        ge::Id id = 1;
        for (auto& entity : *entities) {
            if (entity.contains("animation")) {
                animated.emplace_back(id, readPlayback(entity["animation"]));
                entity.erase("animation");
            }
            ++id;
        }
    }
    ge::World world;
    world.loadJson(preview.dump());
    world.meshes = cache ? cache : std::make_shared<ge::MeshCache>(root);
    for (auto& [id, playback] : animated)
        world.entities.at(id).animation = std::move(playback);
    for (auto& [id, entity] : world.entities) {
        if (entity.mesh.empty()) continue;
        try {
            // Even the bind pose needs the skin palette for rigid attachments.
            entity.animator = world.meshes->create(entity.mesh);
            if (entity.animator && !entity.animation.clip.empty())
                entity.animator->play(entity.animation);
        } catch (const std::runtime_error&) {
            // Keep broken references editable and let the renderer show placeholders.
        }
    }
    return world;
}

Path gamePath(const Path& game) {
    const auto root = fs::canonical(game);
    if (!fs::is_directory(root)) throw std::runtime_error("Choose a game folder");
    return root;
}
} // namespace

void Document::open(const Path& game, const Path& scene) {
    auto nextRoot = gamePath(game);
    Path requested = scene;
    if (requested.empty()) {
        const auto manifest = withinGame(nextRoot, "game.json");
        requested = pathFromUtf8(parseObject(readRequired(manifest), manifest).at("scene").get<std::string>());
        if (requested.has_root_path()) throw std::runtime_error("The startup scene path must be relative to the game");
    }
    auto nextFile = scenePath(nextRoot, requested);
    auto nextDisk = readRequired(nextFile);
    auto nextData = parseObject(nextDisk, nextFile);
    auto nextWorld = validateScene(nextData, nextRoot);
    saved = nextData;
    root = std::move(nextRoot);
    file = std::move(nextFile);
    disk = std::move(nextDisk);
    data = std::move(nextData);
    world = std::move(nextWorld);
    selection.clear();
    past.clear();
    future.clear();
    clipboardFromCurrentScene = false;
}

void Document::create(const Path& game) {
    auto nextRoot = gamePath(game);
    Json next = {{"camera", {{"position", {-6, 0, 3}}, {"yaw", 0}, {"pitch", -15}}},
                 {"entities", Json::array()}, {"lights", Json::array()},
                 {"waypoints", Json::array()}, {"edges", Json::array()}};
    auto nextWorld = validateScene(next, nextRoot);
    root = std::move(nextRoot);
    file.clear();
    disk.clear();
    saved = nullptr;
    data = std::move(next);
    world = std::move(nextWorld);
    selection.clear();
    past.clear();
    future.clear();
    clipboardFromCurrentScene = false;
}

void Document::save(const Path& target, bool overwriteExternal) {
    auto destination = scenePath(root, target.empty() ? file : target);
    const auto expected = bytesAt(destination);
    if (expected) protectScript(root, destination);
    if (!overwriteExternal) {
        if (destination == file && expected != std::optional<std::string>(disk))
            throw std::runtime_error("Scene changed externally: " + utf8(destination));
        if (destination != file && expected)
            throw std::runtime_error("The selected scene file already exists externally: " + utf8(destination));
    }
    Json snapshot = data;
    std::string output = snapshot.dump(2) + "\n";
    replaceFile(root, destination, output, expected);
    file = std::move(destination);
    disk = std::move(output);
    saved = std::move(snapshot);
}

void Document::setStartup() {
    if (file.empty() || dirty()) throw std::runtime_error("Save the scene before making it the startup scene");
    const auto scene = scenePath(root, file);
    checkDisk(scene, disk);
    const auto manifest = withinGame(root, "game.json");
    const auto expected = readRequired(manifest);
    auto manifestData = parseObject(expected, manifest);
    const auto relative = utf8(scene.lexically_relative(root));
    if (manifestData.contains("scene") && manifestData["scene"] == relative) return;
    manifestData["scene"] = relative;
    replaceFile(root, manifest, manifestData.dump(2) + "\n", expected);
}

bool Document::dirty() const {
    return !root.empty() && (file.empty() || data != saved);
}

ge::World Document::validate(const Json& next) const {
    return validateScene(next, root, world.meshes);
}

void Document::refreshAssets() {
    world = validateScene(data, root);
}

void Document::apply(Json next, Selection selected) {
    if (next == data) {
        selection = validSelection(data, std::move(selected));
        return;
    }
    auto nextWorld = validate(next);
    selected = validSelection(next, std::move(selected));
    past.push_back({data, selection});
    future.clear();
    data = std::move(next);
    selection = std::move(selected);
    world = std::move(nextWorld);
}

void Document::undo() {
    if (past.empty()) return;
    auto nextWorld = validate(past.back().data);
    future.push_back({data, selection});
    data = std::move(past.back().data);
    selection = std::move(past.back().selection);
    world = std::move(nextWorld);
    past.pop_back();
}

void Document::redo() {
    if (future.empty()) return;
    auto nextWorld = validate(future.back().data);
    past.push_back({data, selection});
    data = std::move(future.back().data);
    selection = std::move(future.back().selection);
    world = std::move(nextWorld);
    future.pop_back();
}

void Document::erase() {
    const auto refs = validSelection(data, selection);
    Json next = data;
    const auto entities = removeItems(next, Kind::Entity, refs);
    removeItems(next, Kind::Light, refs);
    const auto waypoints = removeItems(next, Kind::Waypoint, refs);
    removeItems(next, Kind::Edge, refs);
    if (next == data) return;
    if (std::find(entities.begin(), entities.end(), missing) != entities.end())
        repairOwners(next["entities"], entities);
    if (next.contains("edges") && std::find(waypoints.begin(), waypoints.end(), missing) != waypoints.end())
        repairEdges(next["edges"], waypoints);
    apply(std::move(next), {});
}

void Document::copy() {
    clipboard = {data, validSelection(data, selection)};
    clipboardFromCurrentScene = true;
}

void Document::paste() {
    if (clipboard.selection.empty()) return;
    Json next = data;
    auto selected = insertCopies(next, clipboard.data, clipboard.selection, clipboardFromCurrentScene);
    if (!selected.empty()) apply(std::move(next), std::move(selected));
}

void Document::duplicate() {
    Json next = data;
    auto selected = insertCopies(next, data, validSelection(data, selection), true);
    if (!selected.empty()) apply(std::move(next), std::move(selected));
}
} // namespace editor
