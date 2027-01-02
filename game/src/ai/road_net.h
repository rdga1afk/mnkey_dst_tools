// The road list of a game world: data/newland/leveldata/<world>/leveldata.level, read as the game reads it. Load time only.
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#include <monkey_dust/io/fcs.h>

namespace md::ai {

inline constexpr int kRoadKind = 53;                  // the record type of a road
inline constexpr float kRoadWorldHalf = 147456.f;     // the file's points have their origin at the world centre; the chain's at its corner

struct RoadPoint { float pos[3]; float along; };      // chain units; along = share of the road's length, 1 at the last point

struct Road {
    int start = 0, end = 0;                           // junction ids: roads that share one meet there
    float length = 0.f, width = 0.f, weight = 1.f;
    bool hidden = false;
    std::vector<RoadPoint> points;
};

struct RoadNet {
    std::vector<Road> roads;

    // false = the file cannot be read. A road with fewer than two points or no length is left out.
    bool Load(const std::string& level_path, md::fcs::Error* error = nullptr) {
        roads.clear();
        md::fcs::File file;
        md::fcs::Error err;
        const bool ok = md::fcs::ReadFile(level_path, file, err);
        if (error) *error = err;
        if (!ok) return false;
        for (const md::fcs::Record& rec : file.records) {
            if (rec.kind != kRoadKind) continue;
            Road r;
            for (const auto& [k, v] : rec.ints) { if (k == "start") r.start = v; if (k == "end") r.end = v; }
            for (const auto& [k, v] : rec.floats) { if (k == "length") r.length = v; if (k == "width") r.width = v; if (k == "weight") r.weight = v; }
            for (const auto& [k, v] : rec.bools) if (k == "hidden") r.hidden = v;
            // points are the instances named 0, 1, 2 ... in hexadecimal, up to the first whose share reaches 1
            for (unsigned i = 0;; ++i) {
                char key[16];
                std::snprintf(key, sizeof key, "%x", i);
                const auto it = std::find_if(rec.instances.begin(), rec.instances.end(), [&](const md::fcs::Instance& in) { return in.id == key; });
                if (it == rec.instances.end()) break;
                const float along = it->rotation[1];
                r.points.push_back({ { it->position[0] + kRoadWorldHalf, it->position[1], it->position[2] + kRoadWorldHalf }, along });
                if (!(along < 1.f)) break;
            }
            if (r.points.size() >= 2 && r.length > 0.f) roads.push_back(std::move(r));
        }
        return true;
    }
};

}  // namespace md::ai
