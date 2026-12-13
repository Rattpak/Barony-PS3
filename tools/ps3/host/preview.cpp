// This executable never starts a player or a play session. Sample the
// procedural generator before actor setup and save only aggregate costs.
#include "scenario.hpp"
#include "src/main.hpp"
#include "src/files.hpp"
#include "src/game.hpp"
#include "src/entity.hpp"
#include "src/mod_tools.hpp"
#include <cmath>
#include <fstream>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

namespace HostScenario {
namespace {
struct Request {
    unsigned key, level, seed;
};
std::vector<Request> requests;

void estimate(const Request& request, std::ostream& output) {
    const int width = int(map.width), height = int(map.height);
    const int size = width * height;
    int begin = -1, end = -1, monsters = 0, secret = 0;
    constexpr int inf = 1000000;
    std::vector<int> cost(size), distance(size, inf), steps(size, 0);
    Uint32 hash = 2166136261u;
    for (int i = 0; i < size; ++i) {
        const auto* tile = map.tiles + i * MAPLAYERS;
        for (int layer = 0; layer < MAPLAYERS; ++layer) {
            Uint32 value = tile[layer];
            for (int byte = 0; byte < 4; ++byte, value >>= 8)
                hash = (hash ^ (value & 255u)) * 16777619u;
        }
        if (tile[0] && !tile[OBSTACLELAYER] && !lavatiles[tile[0]])
            cost[i] = swimmingtiles[tile[0]] ? 7 : 1;
    }
    for (auto* node = map.entities->first; node; node = node->next) {
        auto* e = static_cast<Entity*>(node->element);
        if (!e || e->x < 0 || e->y < 0 || e->x >= 16 * width || e->y >= 16 * height) continue;
        const int x = int(e->x / 16), y = int(e->y / 16), i = x * height + y;
        const auto sprite = e->sprite;
        if (sprite == 1 && begin < 0) begin = i;
        if (sprite == 11 || (sprite == 45 && e->skill[3]) || (sprite == 161 && request.level == 23)) end = i;
        else if (sprite == 46 || sprite == 45) ++secret;
        if (checkSpriteType(sprite) == 1) {
            ++monsters;
            for (int u = x-5; u <= x+5; ++u) for (int v = y-5; v <= y+5; ++v) {
                if (u < 0 || v < 0 || u >= width || v >= height) continue;
                const int d2 = (x-u)*(x-u) + (y-v)*(y-v);
                int& c = cost[u * height + v];
                if (c && d2 <= 25) c += !d2 ? 90 : d2 <= 4 ? 15 : d2 <= 10 ? 6 : 2;
            }
        }
        if (!cost[i]) continue;
        switch (sprite) {
            case 2: case 3: case 217: case 218: cost[i] += 3; break;
            case 19: case 20: case 113: case 114: cost[i] += 120; break;
            case 21: case 59: case 60: case 121: case 122: case 123: case 125:
                cost[i] += 35; break;
            case 179: if (e->colliderHasCollision) cost[i] += 35; break;
            case 32: case 33: case 34: case 38: case 44: case 64: case 65:
            case 97: case 102: case 103: case 104: case 105: case 107: case 120:
                cost[i] += 130; break;
        }
    }
    int score = inf, length = 0;
    if (begin >= 0 && end >= 0) {
        using Edge = std::pair<int,int>;
        std::priority_queue<Edge, std::vector<Edge>, std::greater<Edge>> q;
        distance[begin] = 0;
        q.emplace(0, begin);
        while (!q.empty()) {
            const auto [weight, i] = q.top();
            q.pop();
            if (i == end) break;
            if (distance[i] < weight) continue;
            for (int j : {i - height, i + height, i - 1, i + 1}) {
                if (j < 0 || j >= size || !cost[j] || std::abs(j % height - i % height) > 1)
                    continue;
                if (weight + cost[j] >= distance[j]) continue;
                distance[j] = weight + cost[j];
                steps[j] = steps[i] + 1;
                q.emplace(distance[j], j);
            }
        }
        score = distance[end];
        length = steps[end];
    }
    output << request.key << ' ' << request.level << ' ' << request.seed << ' ' << hash << ' '
           << score << ' ' << length << ' ' << monsters << ' ' << int(minotaurlevel) << ' ' << secret
           << std::endl;
}
} // namespace

bool begin() {
    std::ifstream file("preview.request");
    Request r;
    while (file >> r.key >> r.level >> r.seed) {
        if (!r.key || r.key > 0x7fffffffu || r.level < 1 || r.level > 34 ||
            r.level % 5 == 0 || r.level == 24 || requests.size() >= 4096) return false;
        requests.push_back(r);
    }
    return file.eof() && !requests.empty();
}

void afterFrame() {
    if (!intro || loading) return;
    std::ofstream output("preview.rows");
    mainloop = 0;
    // generatePath checks loading during procedural exit placement.
    // The final actor navigation grids do not exist yet.
    loading = true;
    unsigned previousKey = 0;
    for (const auto& request : requests) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                loading = false;
                return;
            }
        }
        darkmap = false;
        if (previousKey != request.key) {
            // Treasure and station placement has per-run state, including
            // conflicts that postpone a treasure room to a later floor.
            previousKey = uniqueGameKey = request.key;
            treasure_room_generator.init();
        }
        currentlevel = request.level;
        if (physfsLoadMapFile(currentlevel, request.seed, false) < 0 ||
            mapseed != request.seed || !map.tiles || !map.entities || !map.width || !map.height) {
            loading = false;
            printlog("[preview] failed seed=%u level=%u", request.key, request.level);
            return;
        }
        estimate(request, output);
    }
    loading = false;
    printlog("[preview] %u maps. No player or gameplay evidence.", unsigned(requests.size()));
}
} // namespace HostScenario
