#pragma once
#include <deque>
#include <queue>
#include <vector>

namespace barony::path {
// A single A* search owns the records. Pushing at the back of a deque keeps
// their addresses stable as both the heap and the list of visited tiles grow.
class Search {
public:
    struct Tile {
        pathnode_t node;
        Tile* next;
        bool closed;
    };
private:
    struct Greater {
        bool operator()(const Tile* a, const Tile* b) const {
            // Costs can decrease in place. Use the live values and keep the
            // stock priority_queue tie order and pop/push sequence.
            return a->node.g + a->node.h > b->node.g + b->node.h;
        }
    };
    std::deque<Tile> tiles;
    std::priority_queue<Tile*, std::vector<Tile*>, Greater> heap;
    // 1 KiB on the PPU for the common 40/200-expansion searches. Collisions
    // chain, so this does not limit path length, coordinates or search caps.
    Tile* buckets[256]{};
    static unsigned bucket(int x, int y) {
        return (unsigned(x) * 47u + unsigned(y)) & 255u;
    }
public:
    Tile* find(int x, int y) const {
        for (auto* t = buckets[bucket(x, y)]; t; t = t->next) {
            if (t->node.x == x && t->node.y == y) return t;
        }
        return nullptr;
    }
    void push(const pathnode_t& node) {
        auto& head = buckets[bucket(node.x, node.y)];
        tiles.push_back({node, head, false});
        head = &tiles.back();
        heap.push(head);
    }
    bool empty() const { return heap.empty(); }
    pathnode_t take() {
        Tile* best = heap.top();
        heap.pop();
        best->closed = true;
        return best->node;
    }
};
}
