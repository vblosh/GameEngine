#pragma once
#include "Network.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace ge {

using Path = std::filesystem::path;
using Id = uint32_t;

struct Vec {
    float x = 0, y = 0, z = 0;
    Vec operator+(Vec b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec operator-(Vec b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec operator/(float s) const { return *this * (1 / s); }
    Vec& operator+=(Vec b) { return *this = *this + b; }
    Vec& operator-=(Vec b) { return *this = *this - b; }
    float dot(Vec b) const { return x * b.x + y * b.y + z * b.z; }
    Vec cross(Vec b) const { return {y * b.z - z * b.y, z * b.x - x * b.z, x * b.y - y * b.x}; }
    float length() const { return std::sqrt(dot(*this)); }
    Vec normalized() const {
        float n = length();
        return n > 1e-6f ? *this / n : Vec{};
    }
};

struct Color { float r = 1, g = 1, b = 1, a = 1; };

struct Image { unsigned width = 0, height = 0; std::vector<uint8_t> rgba; };

struct Vertex { Vec position, normal; float u = 0, v = 0; };

// Column-major, column vectors. Rig data stays in glTF coordinates until evaluation.
using Mat4 = std::array<float, 16>;
inline constexpr Mat4 identity4{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
using Float4 = std::array<float, 4>;
struct Influence {
    std::array<uint16_t, 4> joints{};
    Float4 weights{};
};
struct RigNode {
    std::string name;
    int parent = -1;
    Vec translation{}, scale{1,1,1};
    Float4 rotation{0,0,0,1};
    Mat4 matrix = identity4; // pre-multiply TRS, for static matrix nodes
};
struct Skin {
    std::vector<unsigned> joints;
    std::vector<Mat4> inverseBind; // one per joint, identity when omitted in file
};
struct Track {
    enum Target { Translation, Rotation, Scale } target = Translation;
    enum Interpolation { Step, Linear, Cubic } interpolation = Linear;
    unsigned node = 0;
    std::vector<float> times;
    std::vector<Float4> values; // cubic uses in/value/out triples
};
struct Clip {
    std::string name;
    float duration = 0;
    std::vector<Track> tracks;
};

struct Primitive {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    Color color;
    std::shared_ptr<Image> texture;
    int skin = -1;
    std::vector<Influence> influences;
};

struct Mesh {
    std::vector<Primitive> primitives;
    std::vector<RigNode> nodes;
    std::vector<Skin> skins;
    std::vector<Clip> clips;
};
struct Playback {
    std::string clip;
    bool loop = true;
    float fade = 0, speed = 1;
    bool restart = false;
};
struct Entity;
class Animator {
    struct Impl;
    std::unique_ptr<Impl> p;
public:
    explicit Animator(std::shared_ptr<const Mesh> mesh);
    ~Animator();
    const Mesh& mesh() const;
    void play(const Playback&);
    void overlay(const std::string& clip, const std::string& root, float fade);
    void stop();
    void pause(bool paused);
    void setSpeed(float speed);
    std::string current() const;
    bool finished() const;
    void advance(float dt);
    Vec bonePosition(const Entity&, const std::string& bone) const;
    const std::vector<Mat4>& palette(unsigned skin) const; // engine space
};
Image loadImage(const Path& file);
Mesh loadMesh(const Path& file, const Path& gameRoot = {});

struct Entity {
    Id id = 0;
    std::string name, tag;
    Vec position, size{1, 1, 1}, velocity, rotation; // rotation x = pitch, y = yaw, z = roll in degrees
    Color color;
    std::string mesh, texture; // relative to game root. Empty mesh means box
    bool visible = true, solid = true, trigger = false, dynamic = false, grounded = false;
    float gravity = 0; // positive downward acceleration
    Id owner = 0;
    Playback animation;
    std::shared_ptr<Animator> animator;
};

struct Hit { Id id = 0; Vec point, normal; float distance = 0; };

struct Light { Vec position; Color color; float radius = 10, intensity = 1; };

// One cache per game session. Entities share immutable assets but own their clocks.
class MeshCache {
    Path root;
    std::map<std::string, std::shared_ptr<const Mesh>> assets;
public:
    explicit MeshCache(const Path& game) : root(std::filesystem::canonical(game)) {}
    std::shared_ptr<const Mesh> get(const std::string& path);
    std::shared_ptr<Animator> create(const std::string& path);
};

struct Camera { Vec position; float yaw = 0, pitch = 0, fov = 80; };

struct View {
    Camera camera;
    Vec up{0, 0, 1};
    float orthoWidth = 0; // world units across the viewport, zero for perspective
};

// Pixel coordinates use a top-left origin and z stores camera-forward distance.
// The viewport dimensions must be positive. Perspective projection requires nonzero depth.
Vec project(const View& view, Vec point, int width, int height);
Vec unproject(const View& view, Vec pixelDepth, int width, int height);

struct World {
    std::shared_ptr<MeshCache> meshes;
    std::map<Id, Entity> entities;
    Id nextId = 1;
    Camera camera;
    Color background{0.06f, 0.08f, 0.13f, 1};
    std::vector<Light> lights;
    std::vector<Vec> waypoints;
    std::vector<std::pair<unsigned, unsigned>> edges;
    std::vector<std::pair<Id, Id>> contacts;
    void load(const Path& scene);
    void loadJson(std::string_view text);
    Id spawn(Entity e);
    void destroy(Id id);
    Entity* get(Id id);
    Id find(const std::string& name) const;
    Hit raycast(Vec origin, Vec direction, float range, Id ignore = 0) const;
    void move(Id id, Vec velocity); // set horizontal velocity
    void jump(Id id, float speed);
    void step(float dt);
    std::vector<Vec> path(Vec from, Vec to) const;
};

struct Input {
    std::string text;
    float mouseX = 0, mouseY = 0;
    bool pointer = false;
    std::set<std::string> down, pressed, released; // lowercase names w space mouse1 mouse2 etc.
    float dx = 0, dy = 0;
    int width = 1280, height = 720;
};

struct Draw {
    enum Kind {Rect, Text, Image, Line, Crosshair} kind = Rect;
    float x = 0, y = 0, w = 0, h = 0, scale = 1;
    Color color;
    std::string text; // or image path
};

class Renderer {
    struct Impl;
    std::unique_ptr<Impl> p;

public:
    Renderer();
    ~Renderer();
    void open(const Path& root, const std::string& title, int width, int height, bool offscreen = false);
    // The caller retains the window and its input handling.
    void attach(const Path& root, void* hwnd);
    bool poll(Input& input);
    void draw(const World& world, const std::vector<Draw>& ui);
    void drawView(const World& world, const View& view, const std::vector<Draw>& ui);
    // Asset failures in the latest editor frame.
    const std::vector<std::string>& warnings() const;
    bool captureBmp(const Path& file) const;
};

class Audio {
    struct Impl;
    std::unique_ptr<Impl> p;

public:
    Audio();
    ~Audio();
    void open(const Path& root, bool headless);
    int play(const std::string& file, float volume = 1, bool loop = false, const Vec* position = nullptr);
    void stop(int handle); // 0 all
    void listener(Vec position, float yaw);
    std::vector<float> mix(unsigned frames);
};

struct Context {
    Network* network = nullptr;
    uint64_t content = 0;
    bool networkEnabled = false;
    Path root;
    World world;
    Input input;
    std::vector<Draw> ui;
    Audio* audio = nullptr;
    bool headless = false, quit = false, restart = false;
    std::string nextScene;
    unsigned seed = 1;
    double time = 0;
};

class Scripts {
    struct Impl;
    std::unique_ptr<Impl> p;

public:
    Scripts();
    ~Scripts();
    void start(Context& ctx, const Path& entry); // absolute
    void update(float dt);
    void collision(Id a, Id b);
    void networkMessage(const Network::Message&);
    std::string snapshot();
    void draw();
    void stop();
};

} // namespace ge
