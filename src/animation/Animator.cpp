#include "Engine.hpp"

#include <algorithm>
#include <iterator>
#include <numbers>
#include <optional>
#include <stdexcept>

namespace ge {
namespace {

constexpr Float4 identityRotation{0, 0, 0, 1};
constexpr Mat4 toEngine{0,-1,0,0, 0,0,1,0, 1,0,0,0, 0,0,0,1};
constexpr Mat4 toGltf{0,0,1,0, -1,0,0,0, 0,1,0,0, 0,0,0,1};

struct Transform {
    Vec translation, scale;
    Float4 rotation;
};

Mat4 multiply(const Mat4& left, const Mat4& right) {
    Mat4 result{};
    for (size_t column = 0; column < 16; column += 4) {
        for (size_t row = 0; row < 4; ++row) {
            for (size_t i = 0; i < 4; ++i)
                result[column + row] += left[i * 4 + row] * right[column + i];
        }
    }
    return result;
}

Float4 normalized(Float4 q) {
    double squaredLength = 0;
    for (float value : q) squaredLength += double(value) * value;
    if (squaredLength == 0 || !std::isfinite(squaredLength)) return identityRotation;
    const double length = std::sqrt(squaredLength);
    for (float& value : q) value = static_cast<float>(value / length);
    return q;
}

Float4 mix(Float4 a, Float4 b, float weight) {
    for (size_t i = 0; i < 4; ++i) a[i] = std::lerp(a[i], b[i], weight);
    return a;
}

Vec mix(Vec a, Vec b, float weight) {
    return {std::lerp(a.x, b.x, weight), std::lerp(a.y, b.y, weight), std::lerp(a.z, b.z, weight)};
}

Float4 slerp(Float4 a, Float4 b, float weight) {
    if (weight == 0) return a;
    if (weight == 1) return b;
    float dot = 0;
    for (size_t i = 0; i < 4; ++i) dot += a[i] * b[i];
    if (dot < 0) {
        for (float& value : b) value = -value;
        dot = -dot;
    }
    if (dot > 0.9995f) return normalized(mix(a, b, weight));

    const float angle = std::acos(dot);
    const float inverseSine = 1 / std::sin(angle);
    const float from = std::sin((1 - weight) * angle) * inverseSine;
    const float to = std::sin(weight * angle) * inverseSine;
    for (size_t i = 0; i < 4; ++i) a[i] = a[i] * from + b[i] * to;
    return normalized(a);
}

Transform blend(const Transform& a, const Transform& b, float weight) {
    return {mix(a.translation, b.translation, weight), mix(a.scale, b.scale, weight),
            slerp(a.rotation, b.rotation, weight)};
}

Float4 cubic(const Track& track, size_t left, size_t right, float weight, double interval) {
    const double t = weight, t2 = t * t, t3 = t2 * t;
    const double h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t;
    const double h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
    Float4 result{};
    for (size_t i = 0; i < 4; ++i) {
        result[i] = static_cast<float>(h00 * track.values[3 * left + 1][i] +
                                       h10 * track.values[3 * left + 2][i] * interval +
                                       h01 * track.values[3 * right + 1][i] +
                                       h11 * track.values[3 * right][i] * interval);
    }
    return result;
}

Float4 sample(const Track& track, double time) {
    const auto key = [&](size_t index) {
        const auto value = track.values[track.interpolation == Track::Cubic ? 3 * index + 1 : index];
        return track.target == Track::Rotation ? normalized(value) : value;
    };
    const auto right = static_cast<size_t>(std::upper_bound(track.times.begin(), track.times.end(), time) -
                                           track.times.begin());
    if (right == 0) return key(0);
    const size_t left = right - 1;
    if (right == track.times.size() || track.interpolation == Track::Step) return key(left);

    const double interval = double(track.times[right]) - track.times[left];
    const auto weight = static_cast<float>((time - track.times[left]) / interval);
    if (track.interpolation == Track::Cubic) {
        const auto value = cubic(track, left, right, weight, interval);
        return track.target == Track::Rotation ? normalized(value) : value;
    }
    return track.target == Track::Rotation ? slerp(key(left), key(right), weight)
                                           : mix(key(left), key(right), weight);
}

void apply(Transform& transform, const Track& track, double time, float weight) {
    const auto value = sample(track, time);
    const Vec vector{value[0], value[1], value[2]};
    switch (track.target) {
    case Track::Translation: transform.translation = mix(transform.translation, vector, weight); break;
    case Track::Scale: transform.scale = mix(transform.scale, vector, weight); break;
    case Track::Rotation: transform.rotation = slerp(transform.rotation, value, weight); break;
    }
}

Mat4 matrix(const Transform& transform) {
    const auto [x, y, z, w] = transform.rotation;
    const auto [sx, sy, sz] = transform.scale;
    const auto [tx, ty, tz] = transform.translation;
    return {
        sx * (1 - 2 * (y*y + z*z)), sx * 2 * (x*y + z*w),       sx * 2 * (x*z - y*w),       0,
        sy * 2 * (x*y - z*w),       sy * (1 - 2 * (x*x + z*z)), sy * 2 * (y*z + x*w),       0,
        sz * 2 * (x*z + y*w),       sz * 2 * (y*z - x*w),       sz * (1 - 2 * (x*x + y*y)), 0,
        tx, ty, tz, 1
    };
}

Vec worldPoint(Vec point, const Entity& entity) {
    constexpr float radians = std::numbers::pi_v<float> / 180;
    const auto sine = [&](float angle) { return std::sin(angle * radians); };
    const auto cosine = [&](float angle) { return std::cos(angle * radians); };
    const auto [pitch, yaw, roll] = entity.rotation;
    const Vec scaled{point.x * entity.size.x, point.y * entity.size.y, point.z * entity.size.z};
    const Vec rolled{scaled.x, scaled.y * cosine(roll) - scaled.z * sine(roll),
                              scaled.y * sine(roll) + scaled.z * cosine(roll)};
    const Vec pitched{rolled.x * cosine(pitch) - rolled.z * sine(pitch), rolled.y,
                      rolled.x * sine(pitch) + rolled.z * cosine(pitch)};
    const Vec rotated{pitched.x * cosine(yaw) - pitched.y * sine(yaw),
                      pitched.x * sine(yaw) + pitched.y * cosine(yaw), pitched.z};
    return entity.position + rotated;
}

void verifyRate(float rate, const char* field) {
    if (!std::isfinite(rate) || rate < 0)
        throw std::invalid_argument(std::string(field) + " must be finite and nonnegative");
}

struct Clock {
    const Clip* clip = nullptr;
    bool loop = false;
    double time = 0;
    float speed = 1;

    void advance(double dt) {
        if (!clip || clip->duration == 0) return;
        const double elapsed = time + dt * speed;
        time = loop ? std::fmod(elapsed, clip->duration) : std::min<double>(elapsed, clip->duration);
    }

    bool finished() const { return clip && !loop && time >= clip->duration; }
};

struct Transition {
    Clock outgoing;
    std::vector<Transform> snapshot;
    double elapsed = 0;
    float duration = 0;
};

struct Overlay {
    const Clip* clip = nullptr;
    std::vector<const Track*> tracks;
    double elapsed = 0;
    float fade = 0;

    double time() const { return std::min<double>(elapsed, clip->duration); }
    bool expired() const { return elapsed >= double(clip->duration) + fade; }

    float weight() const {
        if (fade == 0) return 1;
        const double fadeIn = std::min(1.0, time() / fade);
        const double fadeOut = std::max(0.0, 1 - (elapsed - time()) / fade);
        return static_cast<float>(fadeIn * fadeOut);
    }
};

} // namespace

struct Animator::Impl {
    std::shared_ptr<const Mesh> asset;
    std::vector<size_t> nodeOrder;
    std::vector<Transform> rest, basePose, scratchPose;
    std::vector<Mat4> globals;
    std::vector<std::vector<Mat4>> palettes;
    Clock base;
    Transition fade;
    std::optional<Overlay> layer;
    bool paused = false;

    explicit Impl(std::shared_ptr<const Mesh> mesh) : asset(std::move(mesh)) {
        if (!asset) throw std::invalid_argument("Animator requires a mesh");
        const auto& nodes = asset->nodes;
        std::vector<std::vector<size_t>> children(nodes.size());
        nodeOrder.reserve(nodes.size());
        rest.reserve(nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto& node = nodes[i];
            rest.push_back({node.translation, node.scale, normalized(node.rotation)});
            if (node.parent == -1) nodeOrder.push_back(i);
            else children.at(static_cast<size_t>(node.parent)).push_back(i);
        }
        for (size_t i = 0; i < nodeOrder.size(); ++i) {
            const auto& descendants = children[nodeOrder[i]];
            nodeOrder.insert(nodeOrder.end(), descendants.begin(), descendants.end());
        }
        if (nodeOrder.size() != nodes.size()) throw std::invalid_argument("Animation node hierarchy has a cycle");

        globals.resize(nodes.size());
        for (const auto& skin : asset->skins) palettes.emplace_back(skin.joints.size());
        evaluate();
    }

    const Clip& findClip(const std::string& name) const {
        const auto& clips = asset->clips;
        const auto match = std::find_if(clips.begin(), clips.end(), [&](const Clip& clip) { return clip.name == name; });
        if (match == clips.end()) throw std::invalid_argument("Unknown animation clip: " + name);
        return *match;
    }

    size_t findBone(const std::string& name) const {
        const auto& nodes = asset->nodes;
        const auto named = [&](const RigNode& node) { return node.name == name; };
        const auto match = std::find_if(nodes.begin(), nodes.end(), named);
        if (match == nodes.end() || name.empty()) throw std::invalid_argument("Unknown animation bone: " + name);
        if (std::any_of(std::next(match), nodes.end(), named))
            throw std::invalid_argument("Ambiguous animation bone: " + name);
        return static_cast<size_t>(match - nodes.begin());
    }

    void sampleClip(const Clock& clock, std::vector<Transform>& pose) const {
        pose = rest;
        if (!clock.clip) return;
        for (const auto& track : clock.clip->tracks) apply(pose[track.node], track, clock.time, 1);
    }

    void evaluate() {
        sampleClip(base, basePose);
        if (fade.duration > 0) {
            if (fade.snapshot.empty()) sampleClip(fade.outgoing, scratchPose);
            const auto& from = fade.snapshot.empty() ? scratchPose : fade.snapshot;
            const auto weight = static_cast<float>(fade.elapsed / fade.duration);
            for (size_t i = 0; i < basePose.size(); ++i) basePose[i] = blend(from[i], basePose[i], weight);
        }

        const float overlayWeight = layer ? layer->weight() : 0;
        if (overlayWeight > 0) {
            scratchPose = basePose;
            for (const auto* track : layer->tracks)
                apply(scratchPose[track->node], *track, layer->time(), overlayWeight);
        }

        const auto& pose = overlayWeight > 0 ? scratchPose : basePose;
        for (const size_t index : nodeOrder) {
            const auto& node = asset->nodes[index];
            const auto local = multiply(node.matrix, matrix(pose[index]));
            globals[index] = node.parent < 0 ? local : multiply(globals[static_cast<size_t>(node.parent)], local);
        }

        for (size_t i = 0; i < asset->skins.size(); ++i) {
            const auto& skin = asset->skins[i];
            for (size_t joint = 0; joint < skin.joints.size(); ++joint) {
                const auto transform = multiply(globals[skin.joints[joint]], skin.inverseBind[joint]);
                palettes[i][joint] = multiply(toEngine, multiply(transform, toGltf));
            }
        }
    }
};

Animator::Animator(std::shared_ptr<const Mesh> mesh) : p(std::make_unique<Impl>(std::move(mesh))) {}
Animator::~Animator() = default;

const Mesh& Animator::mesh() const { return *p->asset; }

void Animator::play(const Playback& options) {
    verifyRate(options.fade, "Animation fade");
    verifyRate(options.speed, "Animation speed");
    const auto& clip = p->findClip(options.clip);
    if (p->base.clip == &clip && !options.restart) {
        p->base.loop = options.loop;
        setSpeed(options.speed);
        return;
    }

    Transition transition;
    if (options.fade > 0) {
        transition.duration = options.fade;
        transition.outgoing = p->base;
        if (p->fade.duration > 0) transition.snapshot = p->basePose;
    }
    p->fade = std::move(transition);
    p->base = {&clip, options.loop, 0, options.speed};
    p->evaluate();
}

void Animator::overlay(const std::string& clip, const std::string& root, float fade) {
    verifyRate(fade, "Overlay fade");
    const auto& animation = p->findClip(clip);
    const auto rootIndex = p->findBone(root);
    std::vector<bool> included(p->asset->nodes.size());
    for (const auto index : p->nodeOrder) {
        const int parent = p->asset->nodes[index].parent;
        included[index] = index == rootIndex || (parent >= 0 && included[static_cast<size_t>(parent)]);
    }

    Overlay layer;
    layer.clip = &animation;
    layer.fade = fade;
    for (const auto& track : animation.tracks) {
        if (included[track.node]) layer.tracks.push_back(&track);
    }
    p->layer = std::move(layer);
    p->evaluate();
}

void Animator::stop() {
    p->base = {};
    p->fade = {};
    p->layer.reset();
    p->paused = false;
    p->evaluate();
}

void Animator::pause(bool paused) { p->paused = paused; }

void Animator::setSpeed(float speed) {
    verifyRate(speed, "Animation speed");
    p->base.speed = speed;
}

std::string Animator::current() const { return p->base.clip ? p->base.clip->name : std::string{}; }
bool Animator::finished() const { return p->base.finished(); }

void Animator::advance(float dt) {
    verifyRate(dt, "Animation delta time");
    if (p->paused || dt == 0 || (!p->base.clip && !p->layer)) return;
    p->base.advance(dt);
    if (p->fade.duration > 0) {
        p->fade.elapsed += dt;
        if (p->fade.elapsed >= p->fade.duration) p->fade = {};
        else p->fade.outgoing.advance(dt);
    }
    if (p->layer) {
        p->layer->elapsed += dt;
        if (p->layer->expired()) p->layer.reset();
    }
    p->evaluate();
}

Vec Animator::bonePosition(const Entity& entity, const std::string& bone) const {
    const auto& transform = p->globals[p->findBone(bone)];
    return worldPoint({transform[14], -transform[12], transform[13]}, entity);
}

const std::vector<Mat4>& Animator::palette(unsigned skin) const { return p->palettes.at(skin); }

} // namespace ge
