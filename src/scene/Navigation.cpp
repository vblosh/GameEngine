#include "Engine.hpp"

#include <algorithm>
#include <limits>
#include <queue>

namespace ge {
bool hasNavigationClearance(const World& world, Vec from, Vec to);

std::vector<Vec> World::path(Vec from, Vec to) const {
    if (hasNavigationClearance(*this, from, to)) return {to};

    // Connect each query endpoint to the waypoints it can reach directly.
    // Static geometry is checked along authored links too.
    const size_t start = waypoints.size();
    const size_t goal = start + 1;
    std::vector<std::vector<size_t>> links(goal + 1);
    for (const auto& [a, b] : edges) {
        if (a >= start || b >= start || a == b) continue;
        if (!hasNavigationClearance(*this, waypoints[a], waypoints[b])) continue;
        links[a].push_back(b);
        links[b].push_back(a);
    }
    for (size_t waypoint = 0; waypoint < start; ++waypoint) {
        if (hasNavigationClearance(*this, from, waypoints[waypoint]))
            links[start].push_back(waypoint);
        if (hasNavigationClearance(*this, waypoints[waypoint], to))
            links[waypoint].push_back(goal);
    }

    const auto position = [&](size_t index) {
        if (index == start) return from;
        if (index == goal) return to;
        return waypoints[index];
    };
    using Candidate = std::pair<float, size_t>;
    std::priority_queue<Candidate, std::vector<Candidate>, std::greater<>> open;
    std::vector<float> cost(links.size(), std::numeric_limits<float>::infinity());
    std::vector<size_t> previous(links.size(), goal);
    cost[start] = 0;
    open.emplace((to - from).length(), start);

    while (!open.empty()) {
        const auto [estimate, current] = open.top();
        open.pop();
        const Vec currentPosition = position(current);
        if (estimate > cost[current] + (to - currentPosition).length()) continue;
        if (current == goal) {
            std::vector<Vec> route;
            for (size_t node = goal; node != start; node = previous[node])
                route.push_back(position(node));
            std::reverse(route.begin(), route.end());
            return route;
        }
        for (const size_t next : links[current]) {
            const Vec nextPosition = position(next);
            const float distance = cost[current] + (nextPosition - currentPosition).length();
            if (distance >= cost[next]) continue;
            cost[next] = distance;
            previous[next] = current;
            open.emplace(distance + (to - nextPosition).length(), next);
        }
    }
    return {};
}
} // namespace ge
