#include "Engine.hpp"

#include <algorithm>
#include <limits>

namespace ge {
namespace {
constexpr float epsilon = 1e-6f;
constexpr float groundProbe = 0.02f;

struct BoxTrace {
    float time = 0;
    Vec normal;
    float penetration = 0;
};

std::array<float, 3> components(Vec value) {
    return {value.x, value.y, value.z};
}

bool traceBox(Vec origin, Vec delta, Vec center, Vec half, bool includeBoundary, BoxTrace& result) {
    const auto offset = components(origin - center);
    const auto movement = components(delta);
    const auto extent = components(half);
    const std::array<Vec, 3> axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    float first = -std::numeric_limits<float>::infinity();
    float last = std::numeric_limits<float>::infinity();
    float escapeDistance = std::numeric_limits<float>::infinity();
    Vec entryNormal, escapeNormal;
    bool inside = true;

    for (size_t axis = 0; axis < axes.size(); ++axis) {
        const float gap = extent[axis] - std::abs(offset[axis]);
        inside = inside && gap > epsilon;
        if (gap < escapeDistance) {
            escapeDistance = gap;
            escapeNormal = axes[axis] * (offset[axis] < 0 ? -1.0f : 1.0f);
        }
        if (std::abs(movement[axis]) <= epsilon) {
            if (includeBoundary ? gap < -epsilon : gap <= epsilon) return false;
            continue;
        }

        const float enter = (-extent[axis] - offset[axis]) / movement[axis];
        const float exit = (extent[axis] - offset[axis]) / movement[axis];
        const float near = std::min(enter, exit);
        if (near > first) {
            first = near;
            entryNormal = axes[axis] * (movement[axis] > 0 ? -1.0f : 1.0f);
        }
        last = std::min(last, std::max(enter, exit));
        if (first > last) return false;
    }

    if (inside) {
        result = {0, escapeNormal, escapeDistance};
        return true;
    }
    if (last < 0 || first > 1 || (!includeBoundary && (first < -epsilon || first >= last)))
        return false;
    result = {std::max(0.0f, first), entryNormal, 0};
    return true;
}

bool sharesOwner(const Entity& a, const Entity& b) {
    return a.owner == b.id || b.owner == a.id || (a.owner && a.owner == b.owner);
}

struct Sweep {
    Id id = 0;
    BoxTrace trace{1, {}, 0};
};

Sweep sweepSolids(const World& world, const Entity& entity, Vec delta) {
    Sweep best;
    if (entity.trigger) return best;
    for (const auto& [id, other] : world.entities) {
        if (!other.solid || other.trigger || id == entity.id || sharesOwner(entity, other)) continue;
        BoxTrace trial;
        if (traceBox(entity.position, delta, other.position,
                     (entity.size + other.size) * 0.5f, false, trial) &&
            (!best.id || trial.time < best.trace.time ||
             (trial.time == best.trace.time && trial.penetration > best.trace.penetration))) {
            best = {id, trial};
        }
    }
    return best;
}

void touch(World& world, Id source, Id other) {
    const std::pair contact{source, other};
    if (std::find(world.contacts.begin(), world.contacts.end(), contact) == world.contacts.end())
        world.contacts.push_back(contact);
}

void touchTriggers(World& world, const Entity& entity, Vec delta) {
    for (const auto& [id, other] : world.entities) {
        if (id == entity.id || sharesOwner(entity, other)) continue;
        if (!other.trigger && !(entity.trigger && other.solid)) continue;
        BoxTrace hit;
        if (traceBox(entity.position, delta, other.position,
                     (entity.size + other.size) * 0.5f, true, hit))
            touch(world, entity.id, id);
    }
}

Id supportingEntity(const World& world, const Entity& entity) {
    const Sweep support = sweepSolids(world, entity, {0, 0, -groundProbe});
    return support.trace.normal.z > 0.5f ? support.id : 0;
}

void progress(World& world, Entity& entity, float dt) {
    entity.velocity.z -= entity.gravity * dt;
    Vec remaining = entity.velocity * dt;

    // At most three independent box faces can constrain the movement direction.
    // Additional iterations allow for resolving initial overlaps before sliding.
    for (int attempt = 0; attempt < 8; ++attempt) {
        const Sweep collision = sweepSolids(world, entity, remaining);
        const auto& hit = collision.trace;
        const Vec reached = remaining * hit.time;
        touchTriggers(world, entity, reached);
        entity.position += reached;
        if (!collision.id) break;

        touch(world, entity.id, collision.id);
        if (hit.penetration > 0)
            entity.position += hit.normal * (hit.penetration + epsilon);

        entity.velocity -= hit.normal * std::min(0.0f, entity.velocity.dot(hit.normal));
        remaining -= reached;
        remaining -= hit.normal * std::min(0.0f, remaining.dot(hit.normal));
        if (hit.penetration == 0 && remaining.dot(remaining) <= epsilon * epsilon) break;
    }

    const Id support = entity.velocity.z <= 0 ? supportingEntity(world, entity) : 0;
    entity.grounded = support != 0;
    if (support) touch(world, entity.id, support);
}
} // namespace

Hit World::raycast(Vec origin, Vec direction, float range, Id ignore) const {
    if (range <= 0 || !std::isfinite(range)) return {};
    const float length = direction.length();
    if (length <= epsilon || !std::isfinite(length)) return {};
    const Vec delta = direction * (range / length);
    Hit closest;
    for (const auto& [id, other] : entities) {
        if (id == ignore || !other.solid || other.trigger) continue;
        BoxTrace trace;
        if (!traceBox(origin, delta, other.position, other.size * 0.5f, true, trace)) continue;
        const float distance = trace.time * range;
        if (!closest.id || distance < closest.distance)
            closest = {id, origin + delta * trace.time, trace.normal, distance};
    }
    return closest;
}

void World::move(Id id, Vec velocity) {
    if (auto* entity = get(id)) {
        entity->velocity.x = velocity.x;
        entity->velocity.y = velocity.y;
    }
}

void World::jump(Id id, float speed) {
    auto* entity = get(id);
    if (entity && entity->dynamic && speed > 0 && std::isfinite(speed) &&
        entity->velocity.z <= 0 && supportingEntity(*this, *entity)) {
        entity->grounded = false;
        entity->velocity.z = speed;
    }
}

void World::step(float dt) {
    contacts.clear();
    if (dt <= 0 || !std::isfinite(dt)) return;
    for (auto& [id, entity] : entities) {
        if (entity.dynamic) progress(*this, entity, dt);
        if (entity.animator) entity.animator->advance(dt);
    }
}

bool hasNavigationClearance(const World& world, Vec from, Vec to) {
    const Vec delta = to - from;
    for (const auto& [id, obstacle] : world.entities) {
        if (obstacle.dynamic || obstacle.trigger || !obstacle.solid) continue;
        BoxTrace trace;
        if (traceBox(from, delta, obstacle.position, obstacle.size * 0.5f, false, trace))
            return false;
    }
    return true;
}
} // namespace ge
