// Included inside HostScenario only for non-native Debug profile replays.
// The normal walk replay selects and verifies the copied save first.
struct LabyrinthProbe {
    bool enabled = false, fixed = false, route = false, capture = false, east = false;
    bool track = false;
    int initialHP = 0;
    double tileX = -1, tileY = -1, yaw = 0, pitch = 0;
    unsigned index = 0, frame = 0, tick = 0, pair = 0;
    barony::gpu::Stats gpu{};
    barony::gpu::detail::FlipState previousFlip{};
    Clock::time_point started{};
    enum Phase { Setup, Warmup, Measure, Readback } phase = Setup;

    struct Spot { double x, y, angles[3]; };
    static constexpr Spot spots[] = {
        {25.15, 15.10, {188, 220, 270}},
        {14.5, 14.5, {0, 335, 35}}, // one tile south of the pressure plate
        {41.5, 22.5, {270, 235, 310}},
        {43.5, 13.5, {180, 135, 90}},
        {31.5, 39.5, {0, 270, 180}},
        {3.5, 3.5, {0, 270, 180}},
        {13.5, 40.5, {45, 225, 315}} // beside the central wall
    };

    // sweep|fixed tileX tileY yawDegrees pitchDegrees capture(0|1)
    // Tile centers are n + 0.5. Use -1 -1 to keep the original spawn.
    // Revisit five angles after timing, then compare a moving East frame.
    // The first looks up from the saved spawn at the nearby arch.
    struct Check { double x, y, yaw, pitch; };
    static constexpr Check checks[] = {
        {30.5,17.5,57,-15}, {25.15,15.10,188,10.5}, {43.5,13.5,135,10.5},
        {31.5,39.5,180,10.5}, {43.5,13.5,90,10.5}, {43.5,13.5,135,10.5}
    };
    // route -1 -1 0 0 0 uses the fixed positions for this map seed.
    bool configure() {
        auto* f = std::fopen("/app_home/labyrinth-probe.txt", "rb");
        if (!f) return true;
        char line[128]{}, mode[6]{}, extra;
        const auto bytes = std::fread(line, 1, sizeof line, f);
        const bool valid = !std::ferror(f) && bytes < sizeof line && !std::memchr(line, 0, bytes);
        std::fclose(f);
        unsigned readback = 0;
        if (!valid || std::sscanf(line, "%5s %lf %lf %lf %lf %1u %c",
                mode, &tileX, &tileY, &yaw, &pitch, &readback, &extra) != 6) return false;
        fixed = !std::strcmp(mode, "fixed");
        track = !std::strcmp(mode, "track");
        east = track || !std::strcmp(mode, "east");
        route = east || !std::strcmp(mode, "route");
        if (route) {
            if (east && readback) return false;
            capture = readback == 1;
            enabled = tileX == -1 && tileY == -1 && yaw == 0 && pitch == 0 && readback <= 1;
            return enabled;
        }
        capture = readback == 1;
        enabled = (fixed || !std::strcmp(mode, "sweep")) && readback <= 1 &&
            yaw >= -360 && yaw <= 360 && pitch >= -60 && pitch <= 60 &&
            ((tileX == -1 && tileY == -1) || (tileX >= 0 && tileX < 256 && tileY >= 0 && tileY < 256));
        return enabled;
    }

    // Export once before placement and warmup. Keep all host I/O outside
    // measured intervals, including any optional final frame readback.
    bool layout(const Entity& actor) const {
        if (map.width > 256 || map.height > 256) return false;
        auto* f = std::fopen("/app_home/labyrinth-map.txt", "wb");
        if (!f) return false;
        char buffer[16384];
        std::setvbuf(f, buffer, _IOFBF, sizeof buffer);
        std::fprintf(f, "w=%u h=%u seed=%u spawn=%.3f,%.3f #=wall .=floor ~=void\n",
            unsigned(map.width), unsigned(map.height), unsigned(mapseed), actor.x / 16., actor.y / 16.);
        for (unsigned row = 0; row < map.height; ++row) {
            char line[257];
            for (unsigned col = 0; col < map.width; ++col) {
                const auto* tile = map.tiles + (col * map.height + row) * MAPLAYERS;
                line[col] = tile[OBSTACLELAYER] ? '#' : tile[0] ? '.' : '~';
            }
            line[map.width] = '\n';
            std::fwrite(line, 1, map.width + 1, f);
        }
        std::fprintf(f, "ceiling #=tile .=opening\n");
        for (unsigned row = 0; row < map.height; ++row) {
            char line[257];
            for (unsigned col = 0; col < map.width; ++col) {
                const int tile = map.tiles[(col * map.height + row) * MAPLAYERS + OBSTACLELAYER + 1];
                line[col] = tile && tile != TRANSPARENT_TILE ? '#' : '.';
            }
            line[map.width] = '\n';
            std::fwrite(line, 1, map.width + 1, f);
        }
        std::fprintf(f, "uid sprite tileX tileY z yawDegrees invisible pitch roll scaleX scaleY scaleZ focalX focalY focalZ\n");
        unsigned count = 0;
        for (auto* node = map.entities->first; node; node = node->next) {
            if (++count > 4096) {
                std::fprintf(f, "truncated\n");
                break;
            }
            const auto& e = *static_cast<const Entity*>(node->element);
            std::fprintf(f, "%u %d %.3f %.3f %.2f %.2f %d %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f\n",
                unsigned(e.getUID()), int(e.sprite), e.x / 16., e.y / 16., double(e.z),
                e.yaw * 180. / PI, int(e.flags[INVISIBLE]), double(e.pitch), double(e.roll),
                double(e.scalex), double(e.scaley), double(e.scalez),
                double(e.focalx), double(e.focaly), double(e.focalz));
        }
        const bool ok = !std::ferror(f);
        return !std::fclose(f) && ok;
    }

    void face(Entity& actor) {
        if (pair) {
            const auto& check = checks[pair-1];
            tileX = check.x;
            tileY = check.y;
            yaw = check.yaw;
            pitch = check.pitch;
        } else if (route) {
            const auto& spot = spots[east ? 3 : index / 3];
            tileX = spot.x;
            tileY = spot.y;
            yaw = spot.angles[index % 3];
            pitch = 10.5;
        }
        if (tileX >= 0 && (route ? index % 3 == 0 : index == 0)) {
            if (tileX >= map.width || tileY >= map.height) return fail("probe_position");
            const auto* tile = map.tiles + (unsigned(tileX) * map.height + unsigned(tileY)) * MAPLAYERS;
            if (!tile[0] || tile[OBSTACLELAYER]) return fail("probe_position");
            actor.x = tileX * 16.;
            actor.y = tileY * 16.;
            if (route) {
                actor.vel_x = actor.vel_y = 0;
                actor.monsterKnockbackVelocity = actor.playerStrafeVelocity = 0;
            }
            TileEntityList.updateEntity(actor);
        }
        actor.yaw = (route ? yaw : std::fmod(yaw + 360. + index * 45., 360.)) * PI / 180.;
        actor.pitch = pitch * PI / 180.;
        actor.bNeedsRenderPositionInit = true;
        phase = Warmup;
        started = Clock::now();
    }

    void update() {
        if (currentlevel != 11 || (route && mapseed != 1261747259u) || std::strncmp(map.name, "The Labyrinth", 13) ||
            gamePaused || fadealpha || loadnextlevel) return fail("probe_labyrinth");
        auto& actor = *players[0]->entity;
        if (phase == Setup) {
            if (!layout(actor)) return fail("probe_layout");
            initialHP = stats[0]->HP;
            return face(actor);
        }
        // The route runs on a disposable replay. Keep enemies and their AI active.
        if (route) {
            if (stats[0]->HP < initialHP) stats[0]->HP = initialHP;
            // Repeat the three east sight lines, then move along the open
            // strip and turn. This fourth window also exercises cold caches.
            if (pair==6 && phase==Warmup) {
                // Change the camera every frame, even without a simulation tick.
                // Force the new generation to consume predictions from motion.
                const double angle=std::chrono::duration<double>(Clock::now()-started).count()*2.;
                tileX=43.5+1.25*std::sin(angle);
                actor.yaw=(112.5+22.5*std::cos(angle))*PI/180.;
                actor.bNeedsRenderPositionInit=true;
            } else if (east && index == 3 && phase == Measure) {
                const double angle = (ticks - tick) * 2.0 * PI / 150.;
                tileX = 43.5 + 1.25 * std::sin(angle);
                actor.yaw = (112.5 + 22.5 * std::cos(angle)) * PI / 180.;
                actor.bNeedsRenderPositionInit = true;
            }
            // Knockback and follower collisions can otherwise move one
            // camera between the three angles at a stop.
            if (actor.x != tileX*16. || actor.y != tileY*16.) {
                actor.x = tileX*16.;
                actor.y = tileY*16.;
                actor.vel_x = actor.vel_y = 0;
                actor.monsterKnockbackVelocity = actor.playerStrafeVelocity = 0;
                actor.bNeedsRenderPositionInit = true;
                TileEntityList.updateEntity(actor);
            }
        }
        const auto now = Clock::now();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - started).count();
        if (pair) {
            if (phase == Warmup) {
                if (us < 550000) return;
                barony::scene_check::voxelResults=0;
                barony::scene_check::worldResults=0;
                barony::scene_check::sceneryResults=0;
                barony::scene_check::request = int(pair-1);
                phase = Readback;
                return;
            }
            if (barony::scene_check::failed) return fail("scene_capture");
            if (barony::scene_check::request >= 0) return;
            std::printf("BNY_SCENE_VOXELS pair=%u results=%u\n",pair-1,barony::scene_check::voxelResults);
            std::printf("BNY_SCENE_WORLD pair=%u skipped=%u\n",pair-1,barony::scene_check::worldResults);
            if (pair==6 && !barony::scene_check::voxelResults) return fail("unexercised_voxel_batch");
            if (pair==6 && !barony::scene_check::worldResults) return fail("unexercised_world_batch");
            std::printf("BNY_SCENE_CELLS pair=%u results=%u\n",pair-1,barony::scene_check::sceneryResults);
            if (pair==6 && !barony::scene_check::sceneryResults) return fail("unexercised_scenery");
            if (++pair <= sizeof checks / sizeof checks[0]) return face(actor);
            return advance(Step::Quit);
        }
        if (phase == Warmup) {
            if (us < (index ? 500000 : 1500000)) return;
            phase = Measure;
            started = now;
            frame = barony::metrics::detail::recorder.frameNumber();
            tick = ticks;
            gpu = barony::gpu::stats();
            previousFlip=barony::gpu::detail::flipState;
            return;
        }
        // Keep the short East comparison intact. The track variant holds
        // the same movement for six full sweeps, with live AI throughout.
        if (us < (track && index==3 ? 18000000 : fixed || east ? 6000000 : route ? 1600000 : 2000000)) return;
        const unsigned end = barony::metrics::detail::recorder.frameNumber();
        const auto totals = barony::gpu::stats();
        if (!frame || end <= frame || ticks == tick || totals.failures != gpu.failures)
            return fail("probe_metrics");
        const unsigned n = end - frame;
        char info[256];
        const int size = std::snprintf(info, sizeof info,
            "event=view i=%u x=%.2f y=%.2f z=%.2f yaw=%.2f pitch=%.2f start=%u f=%u ticks=%u "
            "us=%llu fps10=%u tri=%u draws=%u wait_us=%llu",
            index, actor.x / 16., actor.y / 16., double(actor.z), actor.yaw * 180. / PI,
            actor.pitch * 180. / PI, frame, n, unsigned(ticks - tick), (unsigned long long)us,
            unsigned(n * 10000000ull / us), unsigned((totals.triangles - gpu.triangles) / n),
            unsigned((totals.draws - gpu.draws) / n), (unsigned long long)((totals.waitUs - gpu.waitUs) / n));
        if (size <= 0 || size >= int(sizeof info)) return fail("probe_overflow");
        barony::platform::milestone("progress", true, info);
        // Count actual completed display changes over the same window.
        // A 60 Hz submission loop can still miss individual refreshes.
        const auto& shown=barony::gpu::detail::flipState;
        const auto& prev=previousFlip;
        std::printf("BNY_PACING i=%u flips=%u us=%lld cadence=%u,%u,%u,%u backend_us=%llu scanout_us=%llu\n",
            index,shown.completed-prev.completed,(long long)(shown.lastUs-prev.lastUs),
            shown.single-prev.single,shown.doubled-prev.doubled,
            shown.longer-prev.longer,shown.invalid-prev.invalid,
            (unsigned long long)(shown.backendUs-prev.backendUs),
            (unsigned long long)(shown.scanoutUs-prev.scanoutUs));
        std::printf("BNY_QUEUE i=%u phase_us=%llu missed_us=%llu behind=%u unknown=%u\n",
            index,(unsigned long long)(shown.queuePhaseUs-prev.queuePhaseUs),
            (unsigned long long)(shown.missedPhaseUs-prev.missedPhaseUs),
            shown.behind-prev.behind,shown.unknownPhase-prev.unknownPhase);
        auto& cover=barony::render::cover::world;
        const auto& roof=barony::render::roof::layer;
        unsigned cells=0;
        for(unsigned x=0;x<roof.width;++x) for(unsigned z=0;z<roof.height;++z)
            cells+=roof.solution.blocked(x,z);
        std::printf("BNY_ROOF i=%u gen=%u blocks=%u eye=%.2f,%.2f,%.2f vp=%d,%d\n",
                    index,roof.generation,cells,roof.x,roof.y,roof.z,roof.viewport.w,roof.viewport.h);
        std::printf("BNY_COVER i=%u tests=%u hidden=%u inputs=%u\n",
                    index,cover.tests,cover.hits,cover.inputs);
        cover.tests=cover.hits=cover.inputs=0;
        if (!fixed && ++index < (east ? 4 : route ? 3 * sizeof spots / sizeof spots[0] : 8)) return face(actor);
        if (route && capture) { pair = 1; return face(actor); }
        if (capture) barony::platform::captureNext("labyrinth");
        advance(Step::Quit);
    }
} labyrinth;
