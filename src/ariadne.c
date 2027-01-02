/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file ariadne.c
 *     Dungeon routing and path finding system.
 * @par Purpose:
 *     Defines functions for finding creature routes and navigating
 *     through the dungeon.
 * @par Comment:
 *     None.
 * @author   Tomasz Lis
 * @date     10 Jan 2010 - 20 Feb 2010
 * @par  Copying and copyrights:
 *     This program is free software; you can redistribute it and/or modify
 *     it under the terms of the GNU General Public License as published by
 *     the Free Software Foundation; either version 2 of the License, or
 *     (at your option) any later version.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "ariadne.h"
#include <SDL2/SDL.h>

#include "globals.h"
#include "bflib_basics.h"
#include "bflib_math.h"
#include "bflib_planar.h"
#include "config_terrain.h"
#include "ariadne_navitree.h"
#include "ariadne_regions.h"
#include "ariadne_tringls.h"
#include "ariadne_points.h"
#include "ariadne_edge.h"
#include "ariadne_findcache.h"
#include "ariadne_naviheap.h"
#include "thing_stats.h"
#include "thing_navigate.h"
#include "thing_physics.h"
#include "gui_topmsg.h"
#include "map_columns.h"
#include "map_utils.h"
#include "game_legacy.h"
#include "post_inc.h"

#define EDGEFIT_LEN           64
#define EDGEOR_COUNT           4

typedef long (*NavRules)(NavColour, NavColour);

struct QuadrantOffset {
    long x;
    long y;
};

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
static long tri_initialised;
static unsigned long edgelen_initialised;
static uint32_t RadiusEdgeFit[EDGEOR_COUNT][EDGEFIT_LEN];
static NavRules nav_rulesA2B;
// High bits unused by the original NavColour. Mark door triangles separately
// from floor triangles; alternating adjacent slabs prevents merging two doors.
#define NAVMAP_PHYSICAL_DOOR 0x4000u
#define NAVMAP_DOOR_PARITY   0x8000u
static const struct Thing *physical_route_creature;
static uint32_t route_query_revision;
// Diagnostic build only: record the stage of a failed ordinary route.
// This is not a game-state field and must never influence route selection.
static const char *route_diagnostic_stage;
static TbBool route_diagnostic_negative_hit;

uint32_t ariadne_route_query_revision(void) { return route_query_revision; }

// A bounded, shared cache of successful directional triangle searches. The
// exact endpoint coordinates are still used by route_to_path and its funnel.
// This state is derived from the navigation map, never serialized.
// Preserve the original 256 MiB short-route cache. Long routes use a separate
// approximately 128 MiB bounded arena and index.
#define ROUTE_CACHE_SETS 122400u
#define ROUTE_CACHE_WAYS 4u
#define ROUTE_CACHE_TRIANGLES 128u
struct RouteSearchKey {
    uint32_t revision, from, to, sx, sy, mode, allies;
};
struct RouteSearchEntry {
    struct RouteSearchKey key;
    int32_t cost;
    uint16_t count; // Zero means unused; otherwise length + 1.
    int32_t triangles[ROUTE_CACHE_TRIANGLES];
};
static struct RouteSearchEntry route_search_cache[ROUTE_CACHE_SETS][ROUTE_CACHE_WAYS];
static uint8_t route_search_next[ROUTE_CACHE_SETS];
// Variable-length sequences packed into 64 KiB blocks. An entry never spans
// blocks. Reusing a block invalidates its old entries via a generation stamp.
// This also handles routes beyond 512 triangles, up to the existing tree limit.
#define LONG_ROUTE_SETS 32768u
#define LONG_ROUTE_WAYS 4u
#define LONG_ROUTE_BLOCK_WORDS 16384u
#define LONG_ROUTE_BLOCKS 1952u
struct LongRouteEntry {
    struct RouteSearchKey key;
    int32_t cost;
    uint32_t offset, generation;
    uint16_t count;
};
static struct LongRouteEntry long_route_cache[LONG_ROUTE_SETS][LONG_ROUTE_WAYS];
static uint8_t long_route_next[LONG_ROUTE_SETS];
static uint32_t long_route_generation[LONG_ROUTE_BLOCKS];
static int32_t long_route_arena[LONG_ROUTE_BLOCKS][LONG_ROUTE_BLOCK_WORDS];
static uint32_t long_route_block, long_route_used;
_Static_assert(TREE_ROUTE_LEN <= LONG_ROUTE_BLOCK_WORDS, "Route must fit in an arena block");
_Static_assert(TREE_ROUTE_LEN <= UINT16_MAX, "Route count must fit in cache index");
_Static_assert(sizeof(long_route_cache)+sizeof(long_route_next)+sizeof(long_route_generation)+sizeof(long_route_arena) <= 128u*1024u*1024u, "Long route cache budget");
// 1.33: short-lived failures for physical routes, including room access.
// Separate bounded exact-key table; normal combat routing is unchanged.
#define WORKER_NEGATIVE_CACHE_SIZE 4096u
#define WORKER_NEGATIVE_CACHE_TURNS WORKER_ACCESS_RETRY_TURNS
struct WorkerNegativeRoute { struct RouteSearchKey key; GameTurn turn; TbBool valid; };
static struct WorkerNegativeRoute worker_negative_cache[WORKER_NEGATIVE_CACHE_SIZE];

// Interval counters are diagnostic only. Sample one in 64 underlying eligible
// searches (misses), with the SDL monotonic high-resolution timer. Never time
// hits or bypasses; never use wall-clock time in a gameplay decision.
#define ROUTE_CACHE_REPORT_TURNS 1200u
#define ROUTE_CACHE_TIMING_SAMPLE 64u
static void clear_grid_route_cache(void);
static struct RouteCacheStats {
    uint64_t access_queries, access_rejects, access_builds, access_cells, access_openings, access_closures;
    uint64_t grid_requests, grid_hits, grid_searches, grid_accepts, grid_exhausted, grid_negative_hits;
    uint64_t hits, misses, bypasses, stores, evictions, stale_reuses;
    uint64_t door_rejects, failures, long_routes, revisions;
    uint64_t timed_searches, search_counter_ticks, worker_negative_hits;
    uint64_t long_hits, long_stores, long_evictions, long_block_reuses;
    uint64_t quality_requests, quality_hits, quality_searches, quality_accepts, quality_budget_exhausted;
    uint64_t trajectory_shortcuts, trajectory_shortcut_checks;
    uint64_t trajectory_routes, trajectory_cell_checks, trajectory_fixed_segments;
    uint64_t trajectory_added_points, trajectory_budget_exhausted, trajectory_wall_segments;
    uint64_t trajectory_timed_routes, trajectory_counter_ticks, trajectory_wallhug_starts;
} route_cache_stats;
// 1.33: shared conservative connectivity for all physical creature routes.
// A component includes every potentially usable cell. Ignore radius, step
// height, occupancy, and diagonal corner clearance here: equality is NOT
// proof of a route; inequality is a cheap proof that a route cannot exist.
// Only the existing exact route planner may approve a transport assignment.
#define WORKER_ACCESS_CELLS ((uint32_t)MAX_SUBTILES_X * MAX_SUBTILES_Y)
#define WORKER_ACCESS_REBUILD_TURNS WORKER_ACCESS_RETRY_TURNS
struct WorkerAccessMap {
    uint32_t parent[WORKER_ACCESS_CELLS]; // 0 blocked; other values are 1-based cells
    uint32_t allies;
    int32_t width, height;
    GameTurn rebuilt;
    uint32_t generation;
    TbBool valid, closed;
};
// Separate by keeper, unsafe-terrain ability and PASS_LOCKED_DOORS. Openings
// are merged immediately. A closure cannot split a union-find set cheaply;
// retain the optimistic superset until a coalesced rebuild (never a false
// negative). No saved structures, no per-worker flood fill, no timer expiry
// for a proof on an unchanged map.
static struct WorkerAccessMap worker_access_maps[PLAYERS_COUNT][2][2];
static uint32_t worker_access_epoch;
static uint32_t worker_access_generation;
uint32_t ariadne_worker_access_epoch(void) { return worker_access_epoch; }

static void worker_access_reset(void)
{
    ++worker_access_epoch;
    for (unsigned p = 0; p < PLAYERS_COUNT; ++p)
        for (unsigned unsafe = 0; unsafe < 2; ++unsafe)
            for (unsigned passdoors = 0; passdoors < 2; ++passdoors)
                worker_access_maps[p][unsafe][passdoors].valid = false;
}

static uint32_t worker_access_root(uint32_t *parent, uint32_t id)
{
    if (!id || !parent[id-1]) return 0;
    while (parent[id-1] != id) {
        parent[id-1] = parent[parent[id-1]-1];
        id = parent[id-1];
    }
    return id;
}

static void worker_access_union(uint32_t *parent, uint32_t a, uint32_t b)
{
    a = worker_access_root(parent, a);
    b = worker_access_root(parent, b);
    if (a && b && a != b) {
        if (a < b) parent[b-1] = a;
        else parent[a-1] = b;
    }
}

// Unknown door data is treated optimistically; the physical route planner
// retains its own live-door checks. Hidden enemy doors are never assumed
// passable just because their legacy navigation ownership bits allow attack.
static uint32_t worker_access_door_mask(NavColour colour, long x, long y)
{
    if (colour == NAV_COL_UNSET || !(colour & NAVMAP_PHYSICAL_DOOR)) return UINT32_MAX;
    const struct Thing *door = get_door_for_position(x, y);
    if (thing_is_invalid(door)) return UINT32_MAX;
    if (door->door.is_locked) return 0;
    if (door->owner >= PLAYERS_COUNT) return UINT32_MAX;
    return 1u << door->owner;
}

static TbBool worker_access_open(NavColour colour, uint32_t door_mask, uint32_t allies, TbBool unsafe, TbBool passdoors)
{
    if (colour == NAV_COL_UNSET) return true;
    if (colour & NAVMAP_PHYSICAL_DOOR) return passdoors || (door_mask & allies) != 0;
    if ((colour & NAVMAP_FLOORHEIGHT_MASK) == NAVMAP_FLOORHEIGHT_MAX) return false;
    return unsafe || !(colour & NAVMAP_UNSAFE_SURFACE);
}

static void worker_access_build(struct WorkerAccessMap *m, uint32_t allies, TbBool unsafe, TbBool passdoors)
{
    const int32_t w = game.navigation_map_size_x, h = game.navigation_map_size_y;
    m->width = w; m->height = h; m->allies = allies;
    memset(m->parent, 0, (size_t)w*h*sizeof(m->parent[0]));
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            NavColour colour = get_navigation_map(x, y);
            if (!worker_access_open(colour, worker_access_door_mask(colour,x,y), allies,unsafe,passdoors)) continue;
            uint32_t id = (uint32_t)y*w+x+1;
            m->parent[id-1] = id;
            // Four already visited neighbours implement undirected 8-connectivity.
            if (x > 0) worker_access_union(m->parent,id,id-1);
            if (y > 0) {
                worker_access_union(m->parent,id,id-w);
                if (x > 0) worker_access_union(m->parent,id,id-w-1);
                if (x+1 < w) worker_access_union(m->parent,id,id-w+1);
            }
        }
    }
    m->rebuilt = get_gameturn(); m->closed = false; m->valid = true;
    m->generation = ++worker_access_generation;
    route_cache_stats.access_builds++;
    route_cache_stats.access_cells += (uint64_t)w*h;
}

// Invoked by the existing navigation-map mutation hook, not by a periodic
// scan. A sequence of door locks/digging operations can only trigger one full
// rebuild per profile per 30 turns. Additions need no rebuild at all.
static void worker_access_update_cell(long x, long y, NavColour colour)
{
    if (x < 0 || y < 0) return;
    uint32_t door_mask = worker_access_door_mask(colour,x,y);
    for (unsigned p=0; p<PLAYERS_COUNT; ++p) for (unsigned unsafe=0; unsafe<2; ++unsafe)
    for (unsigned passdoors=0; passdoors<2; ++passdoors) {
        struct WorkerAccessMap *m = &worker_access_maps[p][unsafe][passdoors];
        if (!m->valid || x >= m->width || y >= m->height) continue;
        uint32_t id = (uint32_t)y*m->width+x+1;
        TbBool open = worker_access_open(colour,door_mask,m->allies,unsafe,passdoors);
        if (!open) {
            if (m->parent[id-1] && !m->closed) {
                m->closed = true;
                route_cache_stats.access_closures++;
            }
            continue;
        }
        if (m->parent[id-1]) continue;
        m->parent[id-1] = id;
        for (long dy=-1; dy<=1; ++dy) for (long dx=-1; dx<=1; ++dx) {
            if ((!dx && !dy) || x+dx < 0 || y+dy < 0 || x+dx >= m->width || y+dy >= m->height) continue;
            uint32_t other = (uint32_t)(y+dy)*m->width+x+dx+1;
            worker_access_union(m->parent,id,other);
        }
        m->generation = ++worker_access_generation;
        route_cache_stats.access_openings++;
    }
}

static uint32_t worker_access_cell_id(int32_t w, int32_t h, const struct Coord3d *p)
{
    int32_t x = p->x.stl.num, y = p->y.stl.num;
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    return (uint32_t)y*w+x+1;
}

struct WorkerAccessQuery ariadne_worker_access_query(const struct Thing *thing, const struct Coord3d *src)
{
    struct WorkerAccessQuery q = {0};
    if (!nav_map_initialised || !thing_is_creature(thing) ||
        thing->owner >= PLAYERS_COUNT) return q;
    const int32_t w = game.navigation_map_size_x, h = game.navigation_map_size_y;
    if (w <= 0 || h <= 0 || w > MAX_SUBTILES_X || h > MAX_SUBTILES_Y) return q;
    uint32_t id = worker_access_cell_id(w,h,src);
    if (!id) return q;
    // The engine permits a non-flying creature to leave or traverse the
    // unsafe area it already stands in. Use the relaxed map in that case.
    TbBool unsafe = creature_can_travel_over_lava(thing) ||
        (get_navigation_map(src->x.stl.num,src->y.stl.num) & NAVMAP_UNSAFE_SURFACE) != 0;
    uint32_t allies = 0;
    for (PlayerNumber p=0; p<PLAYERS_COUNT; ++p)
        if (players_are_mutual_allies(p,thing->owner)) allies |= 1u << p;
    TbBool passdoors = creature_stats_get_from_thing(thing)->can_go_locked_doors;
    struct WorkerAccessMap *m = &worker_access_maps[thing->owner][unsafe != 0][passdoors != 0];
    GameTurn now = get_gameturn();
    if (!m->valid || m->width != w || m->height != h || m->allies != allies || now < m->rebuilt ||
        (m->closed && now-m->rebuilt >= WORKER_ACCESS_REBUILD_TURNS))
        worker_access_build(m,allies,unsafe,passdoors);
    // Endpoints in a solid/unknown cell are not a proof of disconnection;
    // defer those exceptional positions to the real navigation engine.
    if (!m->parent[id-1]) return q;
    q.parent=m->parent; q.source=worker_access_root(m->parent,id); q.generation=m->generation; q.width=w; q.height=h;
    return q;
}

TbBool ariadne_worker_access_disconnected(const struct WorkerAccessQuery *q, const struct Coord3d *dst)
{
    if (q->parent == NULL) return false;
    route_cache_stats.access_queries++;
    uint32_t id=worker_access_cell_id(q->width,q->height,dst);
    if (!id || !q->parent[id-1]) return false;
    if (q->source == worker_access_root(q->parent,id)) return false;
    route_cache_stats.access_rejects++;
    return true;
}

TbBool ariadne_worker_route_disconnected(const struct Thing *thing, const struct Coord3d *src, const struct Coord3d *dst)
{
    if (src->x.stl.num == dst->x.stl.num && src->y.stl.num == dst->y.stl.num) return false;
    struct WorkerAccessQuery q = ariadne_worker_access_query(thing,src);
    return ariadne_worker_access_disconnected(&q,dst);
}

static GameTurn route_cache_report_turn;
static TbBool route_cache_report_started;

static void route_cache_report_if_due(void)
{
    GameTurn now = get_gameturn();
    if (!route_cache_report_started || now < route_cache_report_turn)
    {
        route_cache_report_turn = now;
        route_cache_report_started = true;
        return;
    }
    if (now - route_cache_report_turn < ROUTE_CACHE_REPORT_TURNS)
        return;
    uint64_t eligible = route_cache_stats.hits + route_cache_stats.misses;
    uint64_t hit_permille = eligible ? route_cache_stats.hits * 1000 / eligible : 0;
    uint64_t frequency = SDL_GetPerformanceFrequency();
    double sample_ms = frequency ? (double)route_cache_stats.search_counter_ticks * 1000.0 / frequency : 0.0;
    LbJustLog("NavigationCache: turns=%" PRIu32 "..%" PRIu32 " entries=%u hits=%" PRIu64
        " misses=%" PRIu64 " hit_rate=%" PRIu64 ".%" PRIu64 "%% bypass=%" PRIu64
        " stores=%" PRIu64 " evictions=%" PRIu64 " stale_reuse=%" PRIu64
        " door_rejects=%" PRIu64 " failures=%" PRIu64 " long_routes=%" PRIu64
        " map_updates=%" PRIu64 " timed_searches=%" PRIu64 " sample_search_ms=%.3f worker_negative_hits=%" PRIu64 "\n",
        route_cache_report_turn, now, ROUTE_CACHE_SETS * ROUTE_CACHE_WAYS,
        route_cache_stats.hits, route_cache_stats.misses, hit_permille / 10, hit_permille % 10,
        route_cache_stats.bypasses, route_cache_stats.stores, route_cache_stats.evictions,
        route_cache_stats.stale_reuses, route_cache_stats.door_rejects, route_cache_stats.failures,
        route_cache_stats.long_routes, route_cache_stats.revisions, route_cache_stats.timed_searches, sample_ms, route_cache_stats.worker_negative_hits);
    LbJustLog("NavigationQuality: turns=%" PRIu32 "..%" PRIu32 " long_hits=%" PRIu64
        " long_stores=%" PRIu64 " long_evictions=%" PRIu64 " long_block_reuses=%" PRIu64
        " quality_requests=%" PRIu64 " quality_hits=%" PRIu64 " quality_searches=%" PRIu64
        " quality_accepts=%" PRIu64 " quality_budget_exhausted=%" PRIu64 " shortcuts=%" PRIu64
        " shortcut_checks=%" PRIu64 "\n",
        route_cache_report_turn, now, route_cache_stats.long_hits, route_cache_stats.long_stores,
        route_cache_stats.long_evictions, route_cache_stats.long_block_reuses, route_cache_stats.quality_requests,
        route_cache_stats.quality_hits, route_cache_stats.quality_searches, route_cache_stats.quality_accepts,
        route_cache_stats.quality_budget_exhausted, route_cache_stats.trajectory_shortcuts, route_cache_stats.trajectory_shortcut_checks);
    LbJustLog("NavigationGrid: requests=%" PRIu64 " hits=%" PRIu64 " searches=%" PRIu64 " accepts=%" PRIu64 " exhausted=%" PRIu64 " negative_hits=%" PRIu64 "\n",
        route_cache_stats.grid_requests, route_cache_stats.grid_hits, route_cache_stats.grid_searches, route_cache_stats.grid_accepts, route_cache_stats.grid_exhausted, route_cache_stats.grid_negative_hits);
    LbJustLog("WorkerAccessibility: turns=%" PRIu32 "..%" PRIu32 " queries=%" PRIu64
        " disconnected=%" PRIu64 " builds=%" PRIu64 " cells=%" PRIu64
        " openings=%" PRIu64 " closures=%" PRIu64 "\n",
        route_cache_report_turn, now, route_cache_stats.access_queries, route_cache_stats.access_rejects,
        route_cache_stats.access_builds, route_cache_stats.access_cells, route_cache_stats.access_openings,
        route_cache_stats.access_closures);
    double trajectory_ms = frequency ? (double)route_cache_stats.trajectory_counter_ticks * 1000.0 / frequency : 0.0;
    LbJustLog("NavigationTrajectory: turns=%" PRIu32 "..%" PRIu32 " routes=%" PRIu64
        " cell_checks=%" PRIu64 " fixed_segments=%" PRIu64 " added_points=%" PRIu64
        " budget_exhausted=%" PRIu64 " wall_segments=%" PRIu64 " wallhug_starts=%" PRIu64
        " timed_routes=%" PRIu64 " sample_ms=%.3f\n", route_cache_report_turn, now,
        route_cache_stats.trajectory_routes, route_cache_stats.trajectory_cell_checks,
        route_cache_stats.trajectory_fixed_segments, route_cache_stats.trajectory_added_points,
        route_cache_stats.trajectory_budget_exhausted, route_cache_stats.trajectory_wall_segments,
        route_cache_stats.trajectory_wallhug_starts, route_cache_stats.trajectory_timed_routes, trajectory_ms);
    memset(&route_cache_stats, 0, sizeof(route_cache_stats));
    route_cache_report_turn = now;
}

static void clear_route_search_cache(void)
{
    clear_grid_route_cache();
    memset(route_search_cache, 0, sizeof(route_search_cache));
    memset(route_search_next, 0, sizeof(route_search_next));
    memset(worker_negative_cache, 0, sizeof(worker_negative_cache));
    memset(long_route_cache, 0, sizeof(long_route_cache));
    memset(long_route_next, 0, sizeof(long_route_next));
    memset(long_route_generation, 0, sizeof(long_route_generation));
    long_route_block = long_route_used = 0;
    long_route_generation[0] = 1;
    // Arena contents need not be cleared: no index points to them.
}


static struct WayPoints wayPoints;
static uint32_t *EdgeFit;
static struct Pathway ap_GPathway;
static long tree_routelen;
static int32_t tree_route[TREE_ROUTE_LEN];
static int32_t tree_routecost;
static long tree_triA;
static long tree_triB;
static long tree_altA;
static long tree_altB;
static long tree_Ax8;
static long tree_Ay8;
static long tree_Bx8;
static long tree_By8;
static NavColour *LastTriangulatedMap;
static NavColour *fringe_map;
static long fringe_y1;
static long fringe_y2;
static long fringe_x1;
static long fringe_x2;
static long fringe_y[MAX_SUBTILES_Y];
static long ix_Border;
static int32_t Border[BORDER_LENGTH];
static int32_t route_fwd[ROUTE_LENGTH];
static int32_t route_bak[ROUTE_LENGTH];

/******************************************************************************/
static unsigned char const actual_sizexy_to_nav_block_sizexy_table[] = {
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,
    4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,
    4,
};

static const unsigned long actual_sizexy_to_nav_sizexy_table[] = {
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206,
    206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 206, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462,
    462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 462, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718,
    718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 718, 974,
    974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974,
    974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974,
    974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974, 974,
    974,
};

const struct HugStart blocked_x_hug_start[][2] = {
    {{ANGLE_NORTH, 1}, {ANGLE_SOUTH, 2}},
    {{ANGLE_NORTH, 2}, {ANGLE_SOUTH, 1}},
};

const struct HugStart blocked_y_hug_start[][2] = {
    {{ANGLE_WEST, 2}, {ANGLE_EAST, 1}},
    {{ANGLE_WEST, 1}, {ANGLE_EAST, 2}},
};

const struct HugStart blocked_xy_hug_start[][2][2] = {
   {{{ANGLE_WEST, 2}, {ANGLE_NORTH, 1}},
    {{ANGLE_EAST, 1}, {ANGLE_NORTH, 2}}},
   {{{ANGLE_WEST, 1}, {ANGLE_SOUTH, 2}},
    {{ANGLE_EAST, 2}, {ANGLE_SOUTH, 1}}},
};

static struct Path fwd_path;
static struct Path bak_path;
static struct Path best_path;
/******************************************************************************/
long thing_nav_block_sizexy(const struct Thing *thing)
{
    long i;
    i = thing->clipbox_size_xy;
    if (i >= (long)(sizeof(actual_sizexy_to_nav_block_sizexy_table)/sizeof(actual_sizexy_to_nav_block_sizexy_table[0])))
        i = (long)(sizeof(actual_sizexy_to_nav_block_sizexy_table)/sizeof(actual_sizexy_to_nav_block_sizexy_table[0]))-1;
    if (i < 0)
        i = 0;
    return actual_sizexy_to_nav_block_sizexy_table[i];
}

long thing_nav_sizexy(const struct Thing *thing)
{
    long i;
    i = thing->clipbox_size_xy;
    if (i >= (long)(sizeof(actual_sizexy_to_nav_sizexy_table)/sizeof(actual_sizexy_to_nav_sizexy_table[0])))
        i = (long)(sizeof(actual_sizexy_to_nav_sizexy_table)/sizeof(actual_sizexy_to_nav_sizexy_table[0]))-1;
    if (i < 0)
        i = 0;
    return actual_sizexy_to_nav_sizexy_table[i];
}

/*
unsigned char tag_current;
unsigned char Tags[9000];
long tree.val[9001];
long tree_dad[9000];
long heap_end;
long Heap[258];
unsigned long edgelen_initialised = 0;
uint32_t *EdgeFit = NULL;
unsigned long RadiusEdgeFit[EDGEOR_COUNT][EDGEFIT_LEN];

long count_Points = 0;
long ix_Points = 0;
long free_Points = -1;
*/
/******************************************************************************/
long route_to_path(long ptfind_x, long ptfind_y, long ptstart_x, long ptstart_y, const int32_t *route, long wp_lim, struct Path *path, int32_t *total_len);
void path_out_a_bit(struct Path *path, const int32_t *route);
void gate_navigator_init8(struct Pathway *pway, long trAx, long trAy, long trBx, long trBy, long wp_lim, unsigned char unusedparam);
void route_through_gates(const struct Pathway *pway, struct Path *path, long subroute);
long ariadne_push_position_against_wall(struct Thing *thing, const struct Coord3d *pos1, struct Coord3d *pos_out);
static TbBool ariadne_check_forward_for_wallhug_gap(struct Thing *thing, struct Ariadne *arid, struct Coord3d *pos, long hug_angle);
long ariadne_get_blocked_flags(struct Thing *thing, const struct Coord3d *pos);
static long triangle_findSE8(long ptfind_x, long ptfind_y);
long ma_triangle_route(long ptfind_x, long ptfind_y, int32_t *ptstart_x);
void edgelen_init(void);
/******************************************************************************/

unsigned long fits_thro(long tri_idx, long ormask_idx)
{
    static unsigned long const edgelen_ORmask[] = {60, 51, 15, 0};
    unsigned long eidx;
    unsigned long emask;

    if (tri_idx >= TRIANLGLES_COUNT)
    {
        ERRORDBG(5,"triangles overflow");
        erstat_inc(ESE_NoFreeTriangls);
        return 0;
    }
    if (ormask_idx >= EDGEOR_COUNT)
    {
        ERRORLOG("ORmask overflow");
        return 0;
    }
    emask = get_triangle_edgelen(tri_idx);
    eidx = edgelen_ORmask[ormask_idx] | emask;
    if (EdgeFit != RadiusEdgeFit[0])
    {
      if (EdgeFit != RadiusEdgeFit[1])
      {
        if (EdgeFit != RadiusEdgeFit[2])
        {
          ERRORLOG("table err");
          return 0;
        }
      }
    }
    if (edgelen_initialised != 1)
    {
        ERRORLOG("uninit");
        return 0;
    }
    if (eidx >= EDGEFIT_LEN)
    {
        ERRORLOG("edgebits overflow");
        return 0;
    }
    return EdgeFit[eidx];
}

void triangulate_map(NavColour *imap)
{
    triangulate_area(imap, 0, 0, game.navigation_map_size_x, game.navigation_map_size_y);
}

void init_navigation_map(void)
{
    worker_access_reset();
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    memset(game.navigation_map, 0, sizeof(NavColour)*game.navigation_map_size_x*game.navigation_map_size_y);
    for (stl_y=0; stl_y < game.navigation_map_size_y; stl_y++)
    {
        for (stl_x=0; stl_x < game.navigation_map_size_x; stl_x++)
        {
            set_navigation_map(stl_x, stl_y, get_navigation_colour(stl_x, stl_y));
        }
    }
    nav_map_initialised = 1;
}

static PlayerBitFlags get_navtree_owner_flags(NavColour treeI)
{
    return (treeI & NAVMAP_OWNERSELECT_MASK) >> NAVMAP_OWNERSELECT_BIT;
}

long navigation_rule_normal(NavColour treeA, NavColour treeB)
{
    if ((treeB & NAVMAP_FLOORHEIGHT_MASK) - (treeA & NAVMAP_FLOORHEIGHT_MASK) > 1)
      return NavigationRule_Blocked;
    if ((treeB & (NAVMAP_OWNERSELECT_MASK | NAVMAP_UNSAFE_SURFACE)) == 0)
      return NavigationRule_Normal;
    if (owner_player_navigating != -1)
    {
        if (get_navtree_owner_flags(treeB) & (1 << owner_player_navigating))
          return NavigationRule_Blocked;
    }
    if ((treeB & NAVMAP_UNSAFE_SURFACE) == 0)
        return NavigationRule_Normal;
    if ((treeA & NAVMAP_UNSAFE_SURFACE) != 0)
        return NavigationRule_Normal;
    return nav_thing_can_travel_over_lava;
}

// Only strict queries use these checks. Normal routing may deliberately plan
// a route through enemy doors (to attack them), which must remain possible.
static TbBool physical_triangle_door_allowed(long tri_id)
{
    if ((get_triangle_tree_alt(tri_id) & NAVMAP_PHYSICAL_DOOR) == 0)
        return true;
    if (triangle_is_invalid(get_triangle(tri_id)))
        return false;
    const struct Point *a = get_triangle_point(tri_id, 0);
    const struct Point *b = get_triangle_point(tri_id, 1);
    const struct Point *c = get_triangle_point(tri_id, 2);
    MapSubtlCoord x = (a->x + b->x + c->x) / 3;
    MapSubtlCoord y = (a->y + b->y + c->y) / 3;
    struct Thing *door = get_door_for_position(x, y);
    return !thing_is_invalid(door) &&
        (creature_stats_get_from_thing(physical_route_creature)->can_go_locked_doors ||
         door_will_open_for_thing(door, physical_route_creature));
}

static long navigation_rule_for_triangles(long from, long to)
{
    NavColour a = get_triangle_tree_alt(from);
    NavColour b = get_triangle_tree_alt(to);
    if (physical_route_creature != NULL && b != NAV_COL_UNSET && (b & NAVMAP_PHYSICAL_DOOR))
    {
        if (!physical_triangle_door_allowed(to))
            return NavigationRule_Blocked;
        // Use the live lock/alliance state, not the cached combat/visibility bits.
        b &= ~NAVMAP_OWNERSELECT_MASK;
    }
    return nav_rulesA2B(a, b);
}

long init_navigation(void)
{
    route_query_revision++;
    clear_route_search_cache();
    memset(&route_cache_stats, 0, sizeof(route_cache_stats));
    route_cache_report_started = false;
    IanMap = (NavColour *)&game.navigation_map;
    init_navigation_map();
    triangulate_map(IanMap);
    nav_rulesA2B = navigation_rule_normal;
    game.map_changed_for_navigation = 1;
    return 1;
}

long update_navigation_triangulation(long start_x, long start_y, long end_x, long end_y)
{
    if (++route_query_revision == 0) clear_route_search_cache();
    route_cache_stats.revisions++;
    long sx;
    long sy;
    long ex;
    long ey;
    long x;
    long y;
    if (!nav_map_initialised)
        init_navigation_map();
    // Prepare parameter bounds
    if (end_x < start_x)
      start_x = end_x;
    if (end_y < start_y)
      start_y = end_y;
    sx = start_x - 1;
    if (sx <= 2)
      sx = 2;
    sy = start_y - 1;
    if (sy <= 2)
      sy = 2;
    ex = end_x + 1;
    if (ex >= game.map_subtiles_x-2)
      ex = game.map_subtiles_x-2;
    ey = end_y + 1;
    if (ey >= game.map_subtiles_y-2)
      ey = game.map_subtiles_y-2;
    // Fill a rectangle with nav colors (based on columns and blocks)
    for (y = sy; y <= ey; y++)
    {
        for (x = sx; x <= ex; x++)
        {
            NavColour colour = get_navigation_colour(x,y);
            set_navigation_map(x,y,colour);
            worker_access_update_cell(x,y,colour);
        }
    }
    triangulate_area(IanMap, sx, sy, ex, ey);
    return true;
}

static void edge_points8(long ntri_src, long ntri_dst, int32_t *tipA_x, int32_t *tipA_y, int32_t *tipB_x, int32_t *tipB_y)
{
    struct Point *pt;
    if (Triangles[ntri_src].tags[0] == ntri_dst)
    {
        pt = get_triangle_point(ntri_src,1);
        *tipA_x = pt->x << 8;
        *tipA_y = pt->y << 8;
        pt = get_triangle_point(ntri_src,0);
        *tipB_x = pt->x << 8;
        *tipB_y = pt->y << 8;
    } else
    if (Triangles[ntri_src].tags[1] == ntri_dst)
    {
        pt = get_triangle_point(ntri_src,2);
        *tipA_x = pt->x << 8;
        *tipA_y = pt->y << 8;
        pt = get_triangle_point(ntri_src,1);
        *tipB_x = pt->x << 8;
        *tipB_y = pt->y << 8;
    } else
    if (Triangles[ntri_src].tags[2] == ntri_dst)
    {
        pt = get_triangle_point(ntri_src,0);
        *tipA_x = pt->x << 8;
        *tipA_y = pt->y << 8;
        pt = get_triangle_point(ntri_src,2);
        *tipB_x = pt->x << 8;
        *tipB_y = pt->y << 8;
    }
    else
    {
        ERRORLOG("edge not found %ld->%ld", ntri_src, ntri_dst);
    }
}

long fov_region(long point_x, long point_y, const struct FOV *fov)
{
    long diff_ax;
    long diff_ay;
    diff_ax = point_x - fov->tipA.x;
    diff_ay = point_y - fov->tipA.y;
    long diff_bx;
    long diff_by;
    diff_bx = fov->tipB.x - fov->tipA.x;
    diff_by = fov->tipB.y - fov->tipA.y;
    if (LbCompareMultiplications(diff_ay, diff_bx, diff_ax, diff_by) < 0) {
        return FieldOfViewRegion_OutsideLeft;
    }
    long diff_cx;
    long diff_cy;
    diff_cx = fov->tipC.x - fov->tipA.x;
    diff_cy = fov->tipC.y - fov->tipA.y;
    if (LbCompareMultiplications(diff_ay, diff_cx, diff_ax, diff_cy) > 0) {
        return FieldOfViewRegion_OutsideRight;
    }
    return FieldOfViewRegion_WithinBounds;
}

static long route_distance(long dx, long dy)
{
    uint64_t square = (uint64_t)((int64_t)dx*dx) + (uint64_t)((int64_t)dy*dy);
    if (square <= INT32_MAX) return LbSqrL((long)square);
    // Integer sqrt, independent of host floating-point rounding.
    uint64_t root = 0, bit = UINT64_C(1) << 62;
    while (bit > square) bit >>= 2;
    while (bit != 0) {
        if (square >= root + bit) { square -= root + bit; root = (root >> 1) + bit; }
        else root >>= 1;
        bit >>= 2;
    }
    return (long)root;
}

long route_to_path(long ptfind_x, long ptfind_y, long ptstart_x, long ptstart_y, const int32_t *route, long wp_lim, struct Path *path, int32_t *total_len)
{
    NAVIDBG(19,"Starting");

    struct FOV fov_AC;
    int32_t edge1_x;
    int32_t edge1_y;
    int32_t edge2_x;
    int32_t edge2_y;
    char edge1_region;
    char edge2_region;
    long waypoint_edge1_index;
    long waypoint_edge2_index;
    long wpi;
    int wp_num;

    path->start.x = ptfind_x;
    path->start.y = ptfind_y;
    path->finish.x = ptstart_x;
    path->finish.y = ptstart_y;
    *total_len = 0;
    fov_AC.tipA.x = ptfind_x;
    fov_AC.tipA.y = ptfind_y;
    wp_num = 0;
    if (wp_lim == 0)
    {
      *total_len = route_distance(ptstart_x - ptfind_x, ptstart_y - ptfind_y);
      path->waypoints[0].x = ptstart_x;
      path->waypoints[0].y = ptstart_y;
      wayPoints.waypoint_index_array[0] = 0;
      path->waypoints_num = 1;
      return 1;
    }
    waypoint_edge2_index = 0;
    waypoint_edge1_index = 0;
    wpi = 0;
    edge_points8(route[wpi+0], route[wpi+1], &fov_AC.tipB.x, &fov_AC.tipB.y, &fov_AC.tipC.x, &fov_AC.tipC.y);
    wayPoints.edge1_current_index = wpi;
    wayPoints.edge2_current_index = wpi;
    wpi++;
    while ( 1 )
    {
      if (wpi < wp_lim)
      {
          edge_points8(route[wpi+0], route[wpi+1], &edge1_x, &edge1_y, &edge2_x, &edge2_y);
          wayPoints.edge1_start_index = wpi;
          wayPoints.edge2_start_index = wpi;
          edge1_region = fov_region(edge1_x, edge1_y, &fov_AC);
          edge2_region = fov_region(edge2_x, edge2_y, &fov_AC);
      } else
      {
          edge2_region = fov_region(ptstart_x, ptstart_y, &fov_AC);
          edge1_region = edge2_region;
          if (edge2_region == FieldOfViewRegion_WithinBounds)
            break;
      }
      if (edge1_region == FieldOfViewRegion_WithinBounds)
      {
          fov_AC.tipB.x = edge1_x;
          fov_AC.tipB.y = edge1_y;
          wayPoints.edge1_current_index = wayPoints.edge1_start_index;
          waypoint_edge1_index = wpi;
      }
      if (edge2_region == 0)
      {
          fov_AC.tipC.x = edge2_x;
          fov_AC.tipC.y = edge2_y;
          wayPoints.edge2_current_index = wayPoints.edge2_start_index;
          waypoint_edge2_index = wpi;
      }
      if (edge2_region == FieldOfViewRegion_OutsideLeft)
      {
        *total_len += route_distance(fov_AC.tipB.x - fov_AC.tipA.x, fov_AC.tipB.y - fov_AC.tipA.y);
        fov_AC.tipA.x = fov_AC.tipB.x;
        path->waypoints[wp_num].x = fov_AC.tipB.x;
        path->waypoints[wp_num].y = fov_AC.tipB.y;
        wayPoints.waypoint_index_array[wp_num] = wayPoints.edge1_current_index;
        wp_num++;
        wpi = waypoint_edge1_index;
        fov_AC.tipA.y = fov_AC.tipB.y;
        edge_points8(route[wpi+0], route[wpi+1], &fov_AC.tipB.x, &fov_AC.tipB.y, &fov_AC.tipC.x, &fov_AC.tipC.y);
        wayPoints.edge1_current_index = wpi;
        wayPoints.edge2_current_index = wpi;
        if (wp_num >= ARID_PATH_WAYPOINTS_COUNT) {
            ERRORLOG("Exceeded max path length (i:%ld,L:%ld) (%ld,%ld)->(%ld,%ld)",
            wpi, wp_lim, ptfind_x, ptfind_y, ptstart_x, ptstart_y);
            break;
        }
      } else
      if (edge1_region == FieldOfViewRegion_OutsideRight)
      {
        *total_len += route_distance(fov_AC.tipC.x - fov_AC.tipA.x, fov_AC.tipC.y - fov_AC.tipA.y);
        fov_AC.tipA.x = fov_AC.tipC.x;
        path->waypoints[wp_num].x = fov_AC.tipC.x;
        path->waypoints[wp_num].y = fov_AC.tipC.y;
        wayPoints.waypoint_index_array[wp_num] = wayPoints.edge2_current_index;
        wp_num++;
        wpi = waypoint_edge2_index;
        fov_AC.tipA.y = fov_AC.tipC.y;
        edge_points8(route[wpi+0], route[wpi+1], &fov_AC.tipB.x, &fov_AC.tipB.y, &fov_AC.tipC.x, &fov_AC.tipC.y);
        wayPoints.edge1_current_index = wpi;
        wayPoints.edge2_current_index = wpi;
        if (wp_num >= ARID_PATH_WAYPOINTS_COUNT) {
            ERRORLOG("Exceeded max path length (i:%ld,R:%ld) (%ld,%ld)->(%ld,%ld)",
            wpi, wp_lim, ptfind_x, ptfind_y, ptstart_x, ptstart_y);
            break;
        }
      }
      wpi++;
    }
    if (wp_num >= ARID_PATH_WAYPOINTS_COUNT) {
        ERRORLOG("Exceeded max path length - gate_route_to_coords");
        wp_num = ARID_PATH_WAYPOINTS_COUNT - 1;
    }
    *total_len += route_distance(ptstart_x - fov_AC.tipA.x, ptstart_y - fov_AC.tipA.y);
    path->waypoints[wp_num].x = ptstart_x;
    path->waypoints[wp_num].y = ptstart_y;
    wayPoints.waypoint_index_array[wp_num] = wp_lim;
    wp_num++;
    path->waypoints_num = wp_num;
    return wp_num;
}

void waypoint_normal(long tri1_id, long cor1_id, int32_t *norm_x, int32_t *norm_y)
{
    int tri2_id;
    int tri3_id;
    int cor2_id;
    int cor3_id;
    tri3_id = tri1_id;
    cor3_id = MOD3[cor1_id+2];
    tri2_id = Triangles[tri1_id].tags[cor1_id];
    cor2_id = link_find(tri2_id, tri1_id);
    cor2_id = MOD3[cor2_id+1];
    unsigned long k;
    k = 0;
    while (1)
    {
        int ntri;
        ntri = Triangles[tri2_id].tags[cor2_id];
        if (!navigation_rule_for_triangles(tri2_id, ntri))
            break;
        cor2_id = link_find(ntri, tri2_id);
        if (cor2_id < 0)
            break;
        cor2_id = MOD3[cor2_id+1];
        tri2_id = ntri;
        if (tri1_id == tri2_id)
        {
            tri2_id = Triangles[tri1_id].tags[cor1_id];
            cor2_id = link_find(tri2_id, tri1_id);
            cor2_id = MOD3[cor2_id+1];
            break;
        }
        k++;
        if (k > TRIANLGLES_COUNT) {
            ERRORLOG("Infinite loop detected");
            cor2_id = -1;
            break;
        }
    }

    k = 0;
    while ( 1 )
    {
        int ntri;
        ntri = Triangles[tri3_id].tags[cor3_id];
        if (!navigation_rule_for_triangles(tri3_id, ntri))
            break;
        cor3_id = link_find(ntri, tri3_id);
        if (cor3_id < 0)
            break;
        cor3_id = MOD3[cor3_id+2];
        tri3_id = ntri;
        if (tri1_id == ntri)
        {
            tri3_id = tri1_id;
            cor3_id = MOD3[cor1_id+2];
            break;
        }
        k++;
        if (k > TRIANLGLES_COUNT) {
            ERRORLOG("Infinite loop detected");
            cor3_id = -1;
            break;
        }
    }
    int diff_x;
    int diff_y;
    if ((cor2_id >= 0) && (cor3_id >= 0))
    {
        int triangle_point1_index;
        int triangle_point2_index;
        triangle_point1_index = Triangles[tri2_id].points[MOD3[cor2_id+1]];
        triangle_point2_index = Triangles[tri3_id].points[cor3_id];
        diff_y = ari_Points[triangle_point1_index].y - ari_Points[triangle_point2_index].y;
        diff_x = ari_Points[triangle_point2_index].x - ari_Points[triangle_point1_index].x;
    } else
    {
        diff_y = 0;
        diff_x = 0;
    }
    long nx;
    long ny;
    nx = -1;
    if (diff_y >= 0)
        nx = diff_y != 0;
    ny = -1;
    if (diff_x >= 0)
        ny = diff_x != 0;
    *norm_x = nx;
    *norm_y = ny;
}

void path_out_a_bit(struct Path *path, const int32_t *route)
{
    struct PathWayPoint *ppoint;
    int32_t *wpoint;
    long tip_x;
    long tip_y;
    int32_t norm_x;
    int32_t norm_y;
    long prev_pt;
    long curr_pt;
    long link_fwd;
    long link_bak;
    long i;
    wpoint = &wayPoints.waypoint_index_array[0];
    ppoint = &path->waypoints[0];
    for (i=0; i < path->waypoints_num-1; i++)
    {
        prev_pt = route[*wpoint];
        curr_pt = route[*wpoint+1];
        link_fwd = link_find(prev_pt, curr_pt);
        link_bak = link_find(curr_pt, prev_pt);
        tip_x = (ppoint->x >> 8);
        tip_y = (ppoint->y >> 8);
        if (triangle_tip_equals(prev_pt, link_fwd, tip_x, tip_y))
        {
            waypoint_normal(prev_pt, link_fwd, &norm_x, &norm_y);
        } else
        if (triangle_tip_equals(curr_pt, link_bak, tip_x, tip_y))
        {
            waypoint_normal(curr_pt, link_bak, &norm_x, &norm_y);
        } else
        {
            ERRORLOG("waypoint mismatch");
            continue;
        }
        ppoint->x += norm_x;
        ppoint->y += norm_y;
        wpoint++;
        ppoint++;
    }
}

void cull_gate_to_point(struct Gate *gt, long distance_threshold)
{
    int diff_a;
    int diff_b;
    diff_a = abs(gt->start_coordinate_x - gt->end_coordinate_x);
    diff_b = abs(gt->start_coordinate_y - gt->end_coordinate_y);
    if (diff_a <= diff_b)
    {
      if (diff_b + (diff_a >> 1) < distance_threshold)
          return;
    } else
    {
      if (diff_a + (diff_b >> 1) < distance_threshold)
          return;
    }
    if (gt->pathfinding_direction == PathDir_EndToStart)
    {
        diff_a = (gt->start_coordinate_x - gt->end_coordinate_x) << 6;
        diff_b = (gt->start_coordinate_y - gt->end_coordinate_y) << 6;
    } else
    {
        diff_a = (gt->end_coordinate_x - gt->start_coordinate_x) << 6;
        diff_b = (gt->end_coordinate_y - gt->start_coordinate_y) << 6;
    }
    long div_a;
    long div_b;
    long cmul;
    long val_x;
    long val_y;
    div_b = LbSqrL(((unsigned long long)(diff_a * diff_a) >> 14) + ((unsigned long long)(diff_b * diff_b) >> 14)) << 13;
    if (div_b < 1)
        div_b = 1;
    div_a = div_b;
    if (diff_a < 0)
    {
        diff_a = -diff_a;
        div_a = -div_b;
    }
    cmul = (distance_threshold >> 8) - 1;
    val_x = cmul * ((unsigned long long)diff_a << 14) / div_a;
    if (diff_b < 0)
    {
        diff_b = -diff_b;
        div_b = -div_b;
    }
    val_y = cmul * ((unsigned long long)diff_b << 14) / div_b;
    if (gt->pathfinding_direction == PathDir_EndToStart)
    {
        gt->start_coordinate_x = val_x + gt->end_coordinate_x;
        gt->start_coordinate_y = val_y + gt->end_coordinate_y;
    } else
    {
        gt->end_coordinate_x = val_x + gt->start_coordinate_x;
        gt->end_coordinate_y = val_y + gt->start_coordinate_y;
    }
}

TbBool calc_intersection(struct Gate *gt, long line_start_x, long line_start_y, long line_end_x, long line_end_y)
{
    int gate_start_x_delta;
    int line_y_delta;
    int gate_start_y_delta;
    int line_x_delta;
    int gate_x_span;
    int gate_y_span;
    gate_start_x_delta = (gt->start_coordinate_x - line_start_x) << 6;
    line_y_delta = (line_start_y - line_end_y) << 6;
    gate_start_y_delta = (gt->start_coordinate_y - line_start_y) << 6;
    line_x_delta = (line_start_x - line_end_x) << 6;
    gate_x_span = (gt->end_coordinate_x - gt->start_coordinate_x) << 6;
    gate_y_span = (gt->end_coordinate_y - gt->start_coordinate_y) << 6;
    int intersection_numerator;
    int intersection_denominator;
    int intersection_factor;
    intersection_numerator = ((unsigned long long)(gate_start_x_delta * line_y_delta) >> 14)
       - ((unsigned long long)(gate_start_y_delta * line_x_delta) >> 14);
    intersection_denominator = ((unsigned long long)(line_x_delta * gate_y_span) >> 14)
       - ((unsigned long long)(line_y_delta * gate_x_span) >> 14);
    if (intersection_denominator == 0)
        return false;
    if (intersection_numerator < 0) {
      intersection_numerator = -intersection_numerator;
      intersection_denominator = -intersection_denominator;
    }
    intersection_factor = ((unsigned long long)intersection_numerator << 14) / intersection_denominator;
    if ((intersection_factor < -16384) || (intersection_factor > 16384))
        return false;
    gt->intersection_coordinate_x = gt->start_coordinate_x + (((unsigned long long)(gate_x_span * intersection_factor) >> 14) >> 6);
    gt->intersection_coordinate_y = gt->start_coordinate_y + (((unsigned long long)(gate_y_span * intersection_factor) >> 14) >> 6);

    int vmin;
    vmin = gt->end_coordinate_x;
    if (vmin >= gt->start_coordinate_x)
      vmin = gt->start_coordinate_x;
    if (vmin > gt->intersection_coordinate_x)
        return false;

    vmin = gt->end_coordinate_x;
    if (vmin <= gt->start_coordinate_x)
      vmin = gt->start_coordinate_x;
    if (vmin < gt->intersection_coordinate_x)
        return false;

    vmin = gt->start_coordinate_y;
    if (vmin >= gt->end_coordinate_y)
      vmin = gt->end_coordinate_y;
    if (vmin > gt->intersection_coordinate_y)
        return false;

    vmin = gt->start_coordinate_y;
    if (vmin <= gt->end_coordinate_y)
      vmin = gt->end_coordinate_y;
    if (vmin < gt->intersection_coordinate_y)
        return false;

    return true;
}

void cull_gate_to_best_point(struct Gate *gt, long distance_threshold)
{
    int start_to_intersection_distance;
    int end_to_intersection_distance;
    {
        int diff_x;
        int diff_y;
        diff_x = abs(gt->start_coordinate_x - gt->intersection_coordinate_x);
        diff_y = abs(gt->start_coordinate_y - gt->intersection_coordinate_y);
        if (diff_x <= diff_y)
            start_to_intersection_distance = (diff_x >> 1) + diff_y;
        else
            start_to_intersection_distance = (diff_y >> 1) + diff_x;
        diff_x = abs(gt->end_coordinate_x - gt->intersection_coordinate_x);
        diff_y = abs(gt->end_coordinate_y - gt->intersection_coordinate_y);
        if (diff_x <= diff_y)
            end_to_intersection_distance = diff_y + (diff_x >> 1);
        else
            end_to_intersection_distance = (diff_y >> 1) + diff_x;
    }
    if ((start_to_intersection_distance >= (distance_threshold >> 1)) || (end_to_intersection_distance >= (distance_threshold >> 1)))
    {
        int diff_lim;
        diff_lim = (distance_threshold + 2) >> 1;
        if (start_to_intersection_distance < diff_lim)
        {
            gt->pathfinding_direction = PathDir_StartToEnd;
            cull_gate_to_point(gt, distance_threshold);
        } else
        if (end_to_intersection_distance < diff_lim)
        {
            gt->pathfinding_direction = PathDir_EndToStart;
            cull_gate_to_point(gt, distance_threshold);
        } else
        {
            int rel_A;
            int rel_B;
            {
                int diff_B;
                int diff_A;
                diff_A = (gt->end_coordinate_x - gt->start_coordinate_x) << 6;
                diff_B = (gt->end_coordinate_y - gt->start_coordinate_y) << 6;
                int dlen_A;
                int dlen_B;
                dlen_A = LbSqrL(((unsigned long long)(diff_A * diff_A) >> 14) + ((unsigned long long)(diff_B * diff_B) >> 14)) << 7;
                dlen_B = dlen_A;
                if (dlen_A)
                {
                    if (diff_A < 0)
                    {
                        diff_A = -diff_A;
                        dlen_A = -dlen_A;
                    }
                    rel_A = (((unsigned long long)diff_A << 14) / dlen_A) >> 6;
                } else
                {
                    rel_A = 0;
                }
                if ( dlen_B )
                {
                    if (diff_B < 0)
                    {
                        diff_B = -diff_B;
                        dlen_B = -dlen_B;
                    }
                    rel_B = (((unsigned long long)diff_B << 14) / dlen_B) >> 6;
                } else
                {
                  rel_B = 0;
                }
            }

            long delta_A;
            long delta_B;
            delta_A = (distance_threshold >> 9) * rel_A;
            delta_B = (distance_threshold >> 9) * rel_B;
            int cmin_y;
            int cmin_x;
            int cmax_x;
            int cmax_y;
            cmin_x = gt->intersection_coordinate_x - delta_A;
            cmin_y = gt->intersection_coordinate_y - delta_B;
            cmax_y = gt->intersection_coordinate_y + delta_B;
            cmax_x = gt->intersection_coordinate_x + delta_A;

            int clamp_min_x;
            int clamp_max_x;
            int clamp_min_y;
            int clamp_max_y;

            clamp_min_x = gt->end_coordinate_x;
            if (clamp_min_x >= gt->start_coordinate_x)
              clamp_min_x = gt->start_coordinate_x;
            if (clamp_min_x <= cmin_x)
            {
                clamp_max_x = gt->end_coordinate_x;
                if (clamp_max_x <= gt->start_coordinate_x)
                    clamp_max_x = gt->start_coordinate_x;
                if (clamp_max_x >= cmin_x)
                {
                  clamp_max_y = gt->start_coordinate_y;
                  clamp_min_y = clamp_max_y;
                  if (clamp_min_y >= gt->end_coordinate_y)
                      clamp_min_y = gt->end_coordinate_y;
                  if (clamp_min_y <= cmin_y)
                  {
                    if (clamp_max_y <= gt->end_coordinate_y)
                        clamp_max_y = gt->end_coordinate_y;
                    if (clamp_max_y >= cmin_y)
                    {
                        gt->start_coordinate_x = cmin_x;
                        gt->start_coordinate_y = cmin_y;
                    }
                  }
                }
            }

            clamp_min_x = gt->end_coordinate_x;
            if (clamp_min_x >= gt->start_coordinate_x)
                clamp_min_x = gt->start_coordinate_x;
            if (clamp_min_x <= cmax_x)
            {
                clamp_max_x = gt->end_coordinate_x;
                if (clamp_max_x <= gt->start_coordinate_x)
                    clamp_max_x = gt->start_coordinate_x;
                if (clamp_max_x >= cmax_x)
                {
                  clamp_max_y = gt->start_coordinate_y;
                  clamp_min_y = gt->start_coordinate_y;
                  if (clamp_max_y >= gt->end_coordinate_y)
                      clamp_min_y = gt->end_coordinate_y;
                  if (clamp_min_y <= cmax_y)
                  {
                    if (clamp_max_y <= gt->end_coordinate_y)
                      clamp_max_y = gt->end_coordinate_y;
                    if (clamp_max_y >= cmax_y)
                    {
                        gt->end_coordinate_x = cmax_x;
                        gt->end_coordinate_y = cmax_y;
                    }
                  }
                }
            }
        }
    }
}

long gate_route_to_coords(long trAx, long trAy, long trBx, long trBy, int32_t *route_array, long route_length, struct Pathway *pway, long distance_threshold)
{
    int32_t total_len;
    best_path.waypoints_num = route_to_path(trAx, trAy, trBx, trBy, route_array, route_length, &best_path, &total_len);
    pway->start_coordinate_x = trAx;
    pway->start_coordinate_y = trAy;
    pway->finish_coordinate_x = trBx;
    pway->finish_coordinate_y = trBy;
    if (route_length < 1)
    {
        pway->points[0].end_coordinate_y = trBy;
        pway->points[0].end_coordinate_x = trBx;
        pway->points[0].start_coordinate_x = trBx;
        pway->points[0].start_coordinate_y = trBy;
        pway->points[0].pathfinding_direction = PathDir_StartToEnd;
        pway->points_num = 1;
        return 1;
    }
    struct FOV fov1;
    struct FOV fov2;
    fov1.tipA.x = trAx;
    fov1.tipA.y = trAy;
    edge_points8(route_array[0], route_array[1], &fov1.tipB.x, &fov1.tipB.y, &fov1.tipC.x, &fov1.tipC.y);
    memcpy(&fov2, &fov1, sizeof(struct FOV));
    int pt_num;
    int wp_idx;
    wp_idx = 0;
    pt_num = 0;
    int wp_x;
    int wp_y;
    wp_x = pway->start_coordinate_x;
    wp_y = pway->start_coordinate_y;

    struct Gate *gt;
    gt = pway->points;
    int wpi;
    for (wpi=1; wpi <= route_length; wpi++)
    {
        int32_t edge_x1;
        int32_t edge_y1;
        int32_t edge_x2;
        int32_t edge_y2;
        if (wpi < route_length)
        {
            edge_points8(route_array[wpi+0], route_array[wpi+1], &edge_x1, &edge_y1, &edge_x2, &edge_y2);
        } else
        {
            edge_x2 = trBx;
            edge_x1 = trBx;
            edge_y2 = trBy;
            edge_y1 = trBy;
        }
        char edge1_region;
        char edge2_region;
        char edge1_region_secondary_fov;
        char edge2_region_secondary_fov;
        edge1_region = fov_region(edge_x1, edge_y1, &fov1);
        edge2_region = fov_region(edge_x2, edge_y2, &fov1);
        edge1_region_secondary_fov = fov_region(edge_x1, edge_y1, &fov2);
        edge2_region_secondary_fov = fov_region(edge_x2, edge_y2, &fov2);

        if ( edge1_region || edge2_region || edge1_region_secondary_fov || edge2_region_secondary_fov )
        {
            if (pt_num == 256) {
                ERRORLOG("grtc:Exceeded max path length (i:%d,rl:%ld)", wpi, route_length);
            }
            gt->start_coordinate_x = fov1.tipB.x;
            gt->start_coordinate_y = fov1.tipB.y;
            gt->end_coordinate_x = fov1.tipC.x;
            gt->end_coordinate_y = fov1.tipC.y;
            gt->pathfinding_direction = PathDir_Reverse;
            int dist_x;
            int dist_y;
            int bwp_x;
            int bwp_y;

            int dist_A;
            int dist_B;
            bwp_x = best_path.waypoints[wp_idx].x;
            dist_x = abs(gt->start_coordinate_x - bwp_x);
            bwp_y = best_path.waypoints[wp_idx].y;
            dist_y = abs(gt->start_coordinate_y - bwp_y);
            if (dist_x <= dist_y)
                dist_A = (dist_x >> 1) + dist_y;
            else
                dist_A = (dist_y >> 1) + dist_x;
            dist_B = dist_A;

            int dist_C;
            int dist_D;
            dist_x = abs(gt->end_coordinate_x - bwp_x);
            dist_y = abs(gt->end_coordinate_y - bwp_y);
            if ( dist_x <= dist_y )
                dist_x >>= 1;
            else
                dist_y >>= 1;

            dist_C = dist_x + dist_y;
            dist_D = dist_C;

            if (wp_idx < best_path.waypoints_num-1)
            {
              bwp_x = best_path.waypoints[wp_idx+1].x;
              dist_x = abs(gt->start_coordinate_x - bwp_x);
              bwp_y = best_path.waypoints[wp_idx+1].y;
              dist_y = abs(gt->start_coordinate_y - bwp_y);
              if (dist_x <= dist_y)
                  dist_B = (dist_x >> 1) + dist_y;
              else
                  dist_B = dist_x + (dist_y >> 1);
              dist_x = abs(gt->end_coordinate_x - bwp_x);
              dist_y = abs(gt->end_coordinate_y - bwp_y);
              if (dist_y >= dist_x)
                  dist_D = (dist_x >> 1) + dist_y;
              else
                  dist_D = dist_x + (dist_y >> 1);
            }
            int minimum_distance_first;
            int minimum_distance_second;
            minimum_distance_first = dist_C;
            if (minimum_distance_first >= dist_A)
              minimum_distance_first = dist_A;
            minimum_distance_second = dist_D;
            if (minimum_distance_second >= dist_B)
              minimum_distance_second = dist_B;
            if (minimum_distance_first >= minimum_distance_second)
            {
                gt->pathfinding_direction = (dist_D <= dist_B);
                if (wp_idx < best_path.waypoints_num-1)
                {
                    wp_x = best_path.waypoints[wp_idx].x;
                    wp_y = best_path.waypoints[wp_idx].y;
                    wp_idx++;
                }
            } else
            {
                gt->pathfinding_direction = (dist_C <= dist_A);
                minimum_distance_second = minimum_distance_first;
            }
            if (minimum_distance_second < 256)
            {
                cull_gate_to_point(gt, distance_threshold);
            } else
            {
                int fld18_mem;
                fld18_mem = gt->pathfinding_direction;
                gt->pathfinding_direction = PathDir_BestPoint;
                if ( !calc_intersection(gt, wp_x, wp_y, best_path.waypoints[wp_idx].x, best_path.waypoints[wp_idx].y) )
                {
                  if (calc_intersection(gt,
                         best_path.waypoints[wp_idx].x, best_path.waypoints[wp_idx].y,
                         best_path.waypoints[wp_idx+1].x, best_path.waypoints[wp_idx+1].y) )
                  {
                    if ( best_path.waypoints_num - 1 > wp_idx )
                    {
                        wp_x = best_path.waypoints[wp_idx].x;
                        wp_y = best_path.waypoints[wp_idx].y;
                        ++wp_idx;
                    }
                  }
                  else
                  {
                    gt->pathfinding_direction = fld18_mem;
                  }
              }
              if (gt->pathfinding_direction == PathDir_BestPoint)
              {
                  cull_gate_to_best_point(gt, distance_threshold);
                  gt->pathfinding_direction = fld18_mem;
              } else
              {
                  cull_gate_to_point(gt, distance_threshold);
                  gt->pathfinding_direction = fld18_mem;
              }
            }
            fov1.tipA.x = gt->start_coordinate_x;
            fov1.tipA.y = gt->start_coordinate_y;
            fov2.tipA.x = gt->end_coordinate_x;
            fov2.tipA.y = gt->end_coordinate_y;
            pt_num++;
            gt++;
        }
        fov2.tipB.x = edge_x1;
        fov1.tipB.x = edge_x1;
        fov2.tipB.y = edge_y1;
        fov1.tipB.y = edge_y1;
        fov2.tipC.x = edge_x2;
        fov1.tipC.x = edge_x2;
        fov2.tipC.y = edge_y2;
        fov1.tipC.y = edge_y2;
    }
    if (pt_num == 256) {
        ERRORLOG("grtc:Exceeded max path length (i:%d,rl:%ld)", wpi, route_length);
    }
    pt_num++;
    gt->end_coordinate_x = trBx;
    gt->start_coordinate_x = trBx;
    gt->end_coordinate_y = trBy;
    gt->start_coordinate_y = trBy;
    gt->pathfinding_direction = PathDir_StartToEnd;
    pway->points_num = pt_num;
    return pt_num;
}

void gate_navigator_init8(struct Pathway *pway, long trAx, long trAy, long trBx, long trBy, long wp_lim, unsigned char unusedparam)
{
    pway->start_coordinate_x = trAx;
    pway->start_coordinate_y = trAy;
    pway->finish_coordinate_x = trBx;
    pway->points_num = 0;
    pway->finish_coordinate_y = trBy;
    tree_routelen = -1;
    tree_triA = triangle_findSE8(trAx, trAy);
    tree_triB = triangle_findSE8(trBx, trBy);
    tree_Ax8 = trAx;
    tree_Ay8 = trAy;
    tree_Bx8 = trBx;
    tree_By8 = trBy;
    tree_altA = get_triangle_tree_alt(tree_triA);
    tree_altB = get_triangle_tree_alt(tree_triB);
    if ((tree_triA != -1) && (tree_triB != -1))
    {
        tree_routelen = ma_triangle_route(tree_triA, tree_triB, &tree_routecost);
        if (tree_routelen != -1) {
            pway->points_num = gate_route_to_coords(trAx, trAy, trBx, trBy, tree_route, tree_routelen, pway, wp_lim);
        }
    }
}

void route_through_gates(const struct Pathway *pway, struct Path *path, long subroute)
{
    const struct Gate *ppoint;
    struct PathWayPoint *wpoint;
    long i;
    if (subroute > 16383)
        subroute = 16383;
    if (subroute < 0)
        subroute = 0;
    path->start.x = pway->start_coordinate_x;
    path->start.y = pway->start_coordinate_y;
    path->finish.x = pway->finish_coordinate_x;
    path->finish.y = pway->finish_coordinate_y;
    path->waypoints_num = pway->points_num;
    ppoint = &pway->points[0];
    wpoint = &path->waypoints[0];
    for (i=0; i < pway->points_num-1; i++)
    {
        if (ppoint->pathfinding_direction)
        {
            wpoint->x = ppoint->end_coordinate_x - (subroute * (ppoint->end_coordinate_x - ppoint->start_coordinate_x) >> 14);
            wpoint->y = ppoint->end_coordinate_y - (subroute * (ppoint->end_coordinate_y - ppoint->start_coordinate_y) >> 14);
        } else
        {
            wpoint->x = ppoint->start_coordinate_x + (subroute * (ppoint->end_coordinate_x - ppoint->start_coordinate_x) >> 14);
            wpoint->y = ppoint->start_coordinate_y + (subroute * (ppoint->end_coordinate_y - ppoint->start_coordinate_y) >> 14);
        }
        wpoint++;
        ppoint++;
    }
    path->waypoints[i].x = pway->finish_coordinate_x;
    path->waypoints[i].y = pway->finish_coordinate_y;
}

static long triangle_findSE8(long ptfind_x, long ptfind_y)
{
    int32_t ntri;
    int32_t ncor;
    ntri = triangle_find8(ptfind_x, ptfind_y);
    if (ntri < 0) {
        return ntri;
    }
    for (ncor=0; ncor < 3; ncor++)
    {
        struct Point *pt;
        pt = get_triangle_point(ntri,ncor);
        if ((pt->x << 8 == ptfind_x) && (pt->y << 8 == ptfind_y))
        {
            pointed_at8(65792, 65792, &ntri, &ncor);
            return ntri;
        }
    }
    for (ncor=0; ncor < 3; ncor++)
    {
        struct Point *pt;
        pt = get_triangle_point(ntri,ncor);
        int ptA_x;
        int ptA_y;
        ptA_x = pt->x << 8;
        ptA_y = pt->y << 8;
        pt = get_triangle_point(ntri,MOD3[ncor+1]);
        int ptB_x;
        int ptB_y;
        ptB_x = pt->x << 8;
        ptB_y = pt->y << 8;
        if (LbCompareMultiplications(ptfind_y - ptA_y, ptB_x - ptA_x, ptfind_x - ptA_x, ptB_y - ptA_y) == 0)
        {
            if (LbCompareMultiplications(65792 - ptA_y, ptB_x - ptA_x, 65792 - ptA_x, ptB_y - ptA_y) > 0)
            {
                struct Triangle *tri;
                tri = get_triangle(ntri);
                return tri->tags[ncor];
            }
        }
    }
    return ntri;
}

/* TODO PATHFINDING Enable when needed
void tag_open_closed_init(void)
{
    if (tag_current >= 254)
    {
        memset(Tags, 0, sizeof(Tags));
        tag_current = 0;
    }
    tag_current+=2;
    tag_open = tag_current - 1;
}

*/

unsigned long nav_same_component(long ptAx, long ptAy, long ptBx, long ptBy)
{
    NAVIDBG(19,"F=%u Connect %03ld,%03ld %03ld,%03ld", get_gameturn(), ptAx, ptAy, ptBx, ptBy);
    long tri1_id;
    long tri2_id;
    tri1_id = triangle_findSE8(ptAx, ptAy);
    tri2_id = triangle_findSE8(ptBx, ptBy);
    if ((tree_triA == -1) || (tree_triB == -1)) {
        ERRORLOG("triangle not found");
    }
    TbBool reg_con;
    reg_con = regions_connected(tri1_id, tri2_id);
    NAVIDBG(19,"ret %d", reg_con);
    return reg_con;
}

TbBool navigation_points_connected(struct Coord3d *pt1, struct Coord3d *pt2)
{
  return nav_same_component(pt1->x.val, pt1->y.val, pt2->x.val, pt2->y.val);
}

TbBool triangulation_border_tag(void)
{
    if (border_tags_to_current(Border, ix_Border) != ix_Border)
    {
        ERRORLOG("Some border Tags were outranged");
        return false;
    }
    return true;
}

void creature_radius_set(long radius)
{
    edgelen_init();
    if ((radius < CreatureRadius_Small) || (radius >= EDGEOR_COUNT)) {
        ERRORLOG("only radius 1..%d allowed, got %d",EDGEOR_COUNT,(int)radius);
        if (radius < CreatureRadius_Small) {
            radius = CreatureRadius_Small;
        } else {
            radius = EDGEOR_COUNT - 1;
        }
    }
    EdgeFit = RadiusEdgeFit[radius];
}

static void set_nearpoint(long tri_id, long cor_id, long dstx, long dsty, int32_t *px, int32_t *py)
{
    static struct QuadrantOffset qdrnt_offs[] = {
       {   0,   0},{ 128, 128},{-128, 128},{   0, 128},
       { 128,-128},{ 128,   0},{ 128, 128},{ 128, 128},
       {-128,-128},{ 128,-128},{-128,   0},{-128, 128},
       {   0,-128},{ 128,-128},{-128,-128},{   0,   0},
    };

    struct Point *pt1;
    pt1 = get_triangle_point(tri_id,cor_id);
    unsigned int tngflags;
    tngflags = 0;
    if ((LastTriangulatedMap[256 * (pt1->y-1) + (pt1->x-1)] & TriangleFlag_All) == TriangleFlag_All)
      tngflags = TriangleFlag_TopLeft;
    if ((LastTriangulatedMap[256 * (pt1->y-1) + (pt1->x)]   & TriangleFlag_All) == TriangleFlag_All)
      tngflags |= TriangleFlag_TopRight;
    if ((LastTriangulatedMap[256 * (pt1->y)   + (pt1->x-1)] & TriangleFlag_All) == TriangleFlag_All)
      tngflags |= TriangleFlag_BottomLeft;
    if ((LastTriangulatedMap[256 * (pt1->y)   + (pt1->x)]   & TriangleFlag_All) == TriangleFlag_All)
      tngflags |= TriangleFlag_BottomRight;
    struct Point *pt2;
    switch (tngflags)
    {
    case TriangleFlag_TopRight + TriangleFlag_BottomLeft:
        pt2 = get_triangle_point(tri_id,MOD3[cor_id+1]);
        if ((pt2->x < pt1->x) || (pt2->y > pt1->y))
            tngflags |= TriangleFlag_BottomRight;
        else
            tngflags |= TriangleFlag_TopLeft;
        break;
    case TriangleFlag_TopLeft + TriangleFlag_BottomRight:
        pt2 = get_triangle_point(tri_id,MOD3[cor_id+1]);
        if ((pt2->x < pt1->x) || (pt2->y > pt1->y))
            tngflags |= TriangleFlag_TopRight;
        else
            tngflags |= TriangleFlag_BottomLeft;
        break;
    case TriangleFlag_All:
        ERRORLOG("solid");
        break;
    }
    *px = (pt1->x << 8) + qdrnt_offs[tngflags].x;
    *py = (pt1->y << 8) + qdrnt_offs[tngflags].y;
}

void nearest_search_f(long sizexy, long srcx, long srcy, long dstx, long dsty, int32_t *px, int32_t *py, const char *func_name)
{
    creature_radius_set(sizexy+1);
    tags_init();
    long tri1_id;
    long tri2_id;
    tri1_id = triangle_findSE8(srcx, srcy);
    tri2_id = triangle_findSE8(dstx, dsty);
    region_store_init();
    store_current_tag(tri1_id);
    region_put(tri1_id);
    if (tri2_id == tri1_id)
    {
        *px = dstx;
        *py = dsty;
        return;
    }
    long seltri_id;
    int selcor_id;
    long min_dist;
    signed int cor_id;
    seltri_id = 0;
    selcor_id = 0;
    min_dist = INT32_MAX;
    for (cor_id = 0; cor_id < 3; cor_id++)
    {
        int pt_id;
        pt_id = Triangles[tri1_id].points[cor_id];
        long diff_x;
        long diff_y;
        diff_x = ((ari_Points[pt_id].x << 8) - dstx) >> 5;
        diff_y = ((ari_Points[pt_id].y << 8) - dsty) >> 5;
        long dist;
        dist = diff_x * diff_x + diff_y * diff_y;
        if (min_dist > dist)
        {
          min_dist = dist;
          seltri_id = tri1_id;
          selcor_id = cor_id;
        }
    }
    while (1)
    {
        int regn;
        regn = region_get();
        if (regn == -1)
        {
            if ((Triangles[seltri_id].tree_alt & 0xF) == 15) {
                ERRORLOG("%s: non navigable found",func_name);
            }
            break;
        }
        struct Triangle *tri;
        tri = &Triangles[regn];
        unsigned int ncor1;
        for (ncor1=0; ncor1 < 3; ncor1++)
        {
            long ntri;
            ntri = tri->tags[ncor1];
            if ((ntri != -1) && !is_current_tag(ntri))
            {
                if ((Triangles[ntri].tree_alt & 0xF) != 15)
                {
                    if (fits_thro(regn, ncor1))
                    {
                        store_current_tag(ntri);
                        region_put(ntri);
                        if (tri2_id == ntri)
                        {
                            *px = dstx;
                            *py = dsty;
                            return;
                        }
                        unsigned int ncor2;
                        for (ncor2=0; ncor2 < 3; ncor2++)
                        {
                            int pt_id;
                            long diff_x;
                            long diff_y;
                            pt_id = Triangles[ntri].points[ncor2];
                            diff_x = ((ari_Points[pt_id].x << 8) - dstx) >> 5;
                            diff_y = ((ari_Points[pt_id].y << 8) - dsty) >> 5;
                            int dist;
                            dist = diff_x * diff_x + diff_y * diff_y;
                            if (min_dist > dist)
                            {
                              min_dist = dist;
                              seltri_id = ntri;
                              selcor_id = ncor2;
                            }
                        }
                    }
                }
            }
        }
    }
    set_nearpoint(seltri_id, selcor_id, dstx, dsty, px, py);
}

long cost_to_start(long tri_idx)
{
    long long len_x;
    long long len_y;
    long long mincost;
    long long newcost;
    struct Point *pt;
    struct Triangle *tri;
    long i;
    mincost = 16777215;
    tri = get_triangle(tri_idx);
    for (i=0; i < 3; i++)
    {
        pt = point_get(tri->points[i]);
        len_x = ((tree_Ax8 >> 8) - (long)(pt->x));
        len_y = ((tree_Ay8 >> 8) - (long)(pt->y));
        newcost = len_x*len_x+len_y*len_y;
        if (newcost < mincost)
            mincost = newcost;
    }
    return mincost;
}

/**
 *
 * @param pos_x
 * @param pos_y
 * @param retpos_x
 * @param retpos_y
 */
long pointed_at8(long pos_x, long pos_y, int32_t *ret_tri, int32_t *ret_pt)
{
    //TODO PATHFINDING triangulate_area sub-sub-sub-function, verify
    long npt;
    long ntri;
    int pt_id;
    int ptBx;
    int ptBy;
    int ptAx;
    int ptAy;

    ntri = *ret_tri;
    npt = *ret_pt;
    pt_id = Triangles[ntri].points[npt];
    ptAx = (ari_Points[pt_id].x << 8) - pos_x;
    ptAy = (ari_Points[pt_id].y << 8) - pos_y;
    pt_id =  Triangles[ntri].points[MOD3[npt+2]];
    ptBx = (ari_Points[pt_id].x << 8) - pos_x;
    ptBy = (ari_Points[pt_id].y << 8) - pos_y;
    char pt_rel;
    pt_rel = LbCompareMultiplications(ptBy, ptAx, ptBx, ptAy) > 0;
    char prev_rel;
    unsigned long k;
    k = 0;
    while ( 1 )
    {
        prev_rel = pt_rel;
        pt_id = Triangles[ntri].points[MOD3[npt+1]];
        ptBy = (ari_Points[pt_id].y << 8) - pos_y;
        ptBx = (ari_Points[pt_id].x << 8) - pos_x;
        pt_rel = LbCompareMultiplications(ptBy, ptAx, ptBx, ptAy) > 0;

        if ( prev_rel && !pt_rel )
        {
            *ret_tri = ntri;
            *ret_pt = npt;
            return MOD3[npt+1];
        }
        long tri_id;
        int tri_link;
        tri_id = Triangles[ntri].tags[npt];
        if (tri_id < 0) {
            break;
        }
        tri_link = link_find(tri_id, ntri);
        if (tri_link < 0) {
            ERRORLOG("no tri link");
            break;
        }
        npt = MOD3[tri_link+1];
        ntri = tri_id;
        k++;
        if (k > TRIANLGLES_COUNT) {
            ERRORLOG("Infinite loop detected");
            break;
        }
    }
    return -1;
}

TbBool triangle_check_and_add_navitree_fwd(long ttri)
{
    struct Triangle *tri;
    tri = get_triangle(ttri);
    if (triangle_is_invalid(tri)) {
        ERRORLOG("invalid triangle received, no %d",(int)ttri);
        return false;
    }
    long n;
    long nskipped;
    n = 0;
    nskipped = 0;
    long i;
    long k;
    for (i = 0; i < 3; i++)
    {
        k = tri->tags[i];
        if (!is_current_tag(k))
        {
            if ( fits_thro(ttri, n) )
            {
                NavColour ttri_alt;
                NavColour k_alt;
                ttri_alt = get_triangle_tree_alt(ttri);
                k_alt = get_triangle_tree_alt(k);
                if ((ttri_alt != NAV_COL_UNSET) && (k_alt != NAV_COL_UNSET))
                {
                    long mvcost;
                    long navrule;
                    navrule = navigation_rule_for_triangles(k, ttri);
                    if (navrule)
                    {
                        mvcost = cost_to_start(k);
                        if (navrule == NavigationRule_Special)
                            mvcost *= 16;
                        if (!navitree_add(k,ttri,mvcost))
                            nskipped++;
                    }
                }
            }
        }
        n++;
    }
    if (nskipped != 0) {
        NAVIDBG(6,"navigate heap full, %ld points ignored",nskipped);
        return false;
    }
    return true;
}

TbBool triangle_check_and_add_navitree_bak(long ttri)
{
    struct Triangle *tri;
    tri = get_triangle(ttri);
    if (triangle_is_invalid(tri)) {
        ERRORLOG("invalid triangle received");
        return false;
    }
    long n;
    long nskipped;
    n = 0;
    nskipped = 0;
    long i;
    long k;
    for (i = 0; i < 3; i++)
    {
        k = tri->tags[i];
        if (!is_current_tag(k) && (physical_route_creature == NULL || fits_thro(ttri, n)))
        {
            NavColour ttri_alt;
            NavColour k_alt;
            ttri_alt = get_triangle_tree_alt(ttri);
            k_alt = get_triangle_tree_alt(k);
            if ((ttri_alt != NAV_COL_UNSET) && (k_alt != NAV_COL_UNSET))
            {
                long mvcost;
                long navrule;
                navrule = navigation_rule_for_triangles(ttri, k);
                if (navrule)
                {
                    mvcost = cost_to_start(k);
                    if (navrule == 2)
                        mvcost *= 16;
                    if (!navitree_add(k,ttri,mvcost))
                        nskipped++;
                }
            }
        }
        n++;
    }
    if (nskipped != 0) {
        NAVIDBG(6,"navigate heap full, %ld points ignored",nskipped);
        return false;
    }
    return true;
}

/**
 * Triangulates a forward route to ttriB from ttriA.
 * @param ttriA Beginning region triangle.
 * @param ttriB Final region triangle.
 * @param route Output array of size TRIANLGLES_COUNT where route is copied.
 * @param routecost Output integer where the tree route cost is returned.
 * @return Amount of points copied into the route array, or -1 on routing failure.
 */
long triangle_route_do_fwd(long ttriA, long ttriB, int32_t *route, int32_t *routecost)
{
    NAVIDBG(19,"Starting");
    tags_init();
    if ((ix_Border < 0) || (ix_Border >= BORDER_LENGTH))
    {
        ERRORLOG("Border overflow");
        ix_Border = BORDER_LENGTH-1;
    }
    triangulation_border_tag();

    naviheap_init();
    // Add final region to navigation tree
    if (!navitree_add(ttriB, ttriB, 1)) {
        ERRORLOG("Navigate heap full after cleaning");
        return -1;
    }
    // Keep adding sibling regions until we are in beginning region
    // Do two of them at a time
    while (ttriA != naviheap_top())
    {
        long triangle_heap_first;
        long triangle_heap_second;
        if (naviheap_empty())
            break;
        triangle_heap_first = naviheap_remove();
        if (naviheap_empty())
        {
            triangle_heap_second = -1;
        } else
        {
            triangle_heap_second = naviheap_top();
            if (triangle_heap_second == ttriA)
                break;
            naviheap_remove();
        }
        if (triangle_heap_first != -1)
        {
            triangle_check_and_add_navitree_fwd(triangle_heap_first);
        }
        if (triangle_heap_second != -1)
        {
            triangle_check_and_add_navitree_fwd(triangle_heap_second);
        }
    }
    NAVIDBG(19,"Almost finished");
    if (naviheap_empty()) {
        // The beginning region was never reached
        return -1;
    }
    long i;
    i = copy_tree_to_route(ttriA, ttriB, route, TREE_ROUTE_LEN);
    if (i < 0) {
        erstat_inc(ESE_BadRouteTree);
        ERRORLOG("route length overflow");
    }
    return i;
}

/**
 * Triangulates a backward route to ttriB from ttriA.
 * @param ttriA Beginning region triangle.
 * @param ttriB Final region triangle.
 * @param route Output array of size TRIANLGLES_COUNT where route is copied.
 * @param routecost Output integer where the tree route cost is returned.
 * @return Amount of points copied into the route array, or -1 on routing failure.
 * @note This function should differ from triangle_route_do_bak() in only one line
 */
long triangle_route_do_bak(long ttriA, long ttriB, int32_t *route, int32_t *routecost)
{
    NAVIDBG(19,"Starting");
    tags_init();
    if ((ix_Border < 0) || (ix_Border >= BORDER_LENGTH))
    {
        ERRORLOG("Border overflow");
        ix_Border = BORDER_LENGTH-1;
    }
    triangulation_border_tag();

    naviheap_init();
    // Add final region to navigation tree
    if (!navitree_add(ttriB, ttriB, 1)) {
        ERRORLOG("Navigate heap full after cleaning");
        return -1;
    }
    // Keep adding sibling regions until we are in beginning region
    // Do two of them at a time
    while (ttriA != naviheap_top())
    {
        long triangle_heap_first;
        long triangle_heap_second;
        if (naviheap_empty())
            break;
        triangle_heap_first = naviheap_remove();
        if (naviheap_empty())
        {
            triangle_heap_second = -1;
        } else
        {
            triangle_heap_second = naviheap_top();
            if (triangle_heap_second == ttriA)
                break;
            naviheap_remove();
        }
        if (triangle_heap_first != -1)
        {
            triangle_check_and_add_navitree_bak(triangle_heap_first);
        }
        if (triangle_heap_second != -1)
        {
            triangle_check_and_add_navitree_bak(triangle_heap_second);
        }
    }
    NAVIDBG(19,"Almost finished");
    if (naviheap_empty()) {
        // The beginning region was never reached
        return -1;
    }
    long i;
    i = copy_tree_to_route(ttriA, ttriB, route, TREE_ROUTE_LEN);
    if (i < 0) {
        erstat_inc(ESE_BadRouteTree);
        ERRORLOG("route length overflow");
    }
    return i;
}

// Only the directional graph search is shared. cost_to_start() uses the
// starting *subtile* (not the fractional position), and the rest of the
// search uses triangle IDs, edge clearance, terrain, and ownership rules.
// Backward search uses the swapped starting point, so different creatures in
// the same source triangle can share it when moving to the same target.
typedef long (*TriangleSearch)(long, long, int32_t *, int32_t *);

static uint32_t route_search_hash(const struct RouteSearchKey *k)
{
    uint32_t h = 2166136261u;
    const uint32_t parts[] = {k->from, k->to, k->sx, k->sy, k->mode, k->allies};
    for (unsigned int i = 0; i < sizeof(parts)/sizeof(parts[0]); i++)
        h = (h ^ parts[i]) * 16777619u;
    h ^= h >> 16;
    return h;
}

static TbBool route_search_key_equal(const struct RouteSearchKey *a, const struct RouteSearchKey *b)
{
    return a->revision == b->revision && a->from == b->from && a->to == b->to &&
        a->sx == b->sx && a->sy == b->sy && a->mode == b->mode && a->allies == b->allies;
}

static TbBool route_search_doors_still_open(const int32_t *triangles, unsigned count, TbBool backward)
{
    // Strict searches also use live door rules. Recheck every entered door,
    // including the final one; do not confuse a combat route with a walkable one.
    if (physical_route_creature == NULL) return true;
    for (unsigned int i = 1; i < count; i++)
    {
        long tri = triangles[backward ? i-1 : i];
        if (!physical_triangle_door_allowed(tri)) return false;
    }
    return true;
}

static TbBool long_route_entry_live(const struct LongRouteEntry *entry, uint32_t revision)
{
    return entry->count > ROUTE_CACHE_TRIANGLES && entry->key.revision == revision &&
        entry->offset / LONG_ROUTE_BLOCK_WORDS < LONG_ROUTE_BLOCKS &&
        entry->offset % LONG_ROUTE_BLOCK_WORDS + entry->count <= LONG_ROUTE_BLOCK_WORDS &&
        entry->generation == long_route_generation[entry->offset / LONG_ROUTE_BLOCK_WORDS];
}

static int32_t *long_route_data(uint32_t offset)
{
    return &long_route_arena[offset / LONG_ROUTE_BLOCK_WORDS][offset % LONG_ROUTE_BLOCK_WORDS];
}

static long long_route_lookup(const struct RouteSearchKey *key, uint32_t hash, TbBool backward,
    int32_t *route, int32_t *cost)
{
    struct LongRouteEntry *set = long_route_cache[hash % LONG_ROUTE_SETS];
    for (unsigned i=0; i<LONG_ROUTE_WAYS; ++i) {
        struct LongRouteEntry *e = &set[i];
        if (!long_route_entry_live(e,key->revision) || !route_search_key_equal(&e->key,key)) continue;
        const int32_t *data = long_route_data(e->offset);
        if (!route_search_doors_still_open(data,e->count,backward)) {
            e->count=0; route_cache_stats.door_rejects++; return -1;
        }
        memcpy(route,data,e->count*sizeof(*route)); *cost=e->cost;
        route_cache_stats.hits++; route_cache_stats.long_hits++;
        return (long)e->count-1;
    }
    return -1;
}

static void long_route_store(const struct RouteSearchKey *key, uint32_t hash,
    const int32_t *route, unsigned count, int32_t cost)
{
    if (count <= ROUTE_CACHE_TRIANGLES || count > TREE_ROUTE_LEN) return;
    if (long_route_generation[long_route_block] == 0) long_route_generation[long_route_block]=1;
    if (long_route_used + count > LONG_ROUTE_BLOCK_WORDS) {
        long_route_block=(long_route_block+1)%LONG_ROUTE_BLOCKS;
        long_route_used=0;
        if (long_route_generation[long_route_block] != 0) route_cache_stats.long_block_reuses++;
        if (++long_route_generation[long_route_block] == 0) {
            memset(long_route_cache,0,sizeof(long_route_cache));
            long_route_generation[long_route_block]=1;
        }
    }
    unsigned bucket=hash % LONG_ROUTE_SETS;
    struct LongRouteEntry *set=long_route_cache[bucket], *replace=NULL;
    for (unsigned i=0; i<LONG_ROUTE_WAYS; ++i) {
        if (long_route_entry_live(&set[i],key->revision) && route_search_key_equal(&set[i].key,key)) {
            replace=&set[i]; break;
        }
        if (!replace && !long_route_entry_live(&set[i],key->revision)) replace=&set[i];
    }
    if (!replace) {
        replace=&set[long_route_next[bucket]];
        long_route_next[bucket]=(long_route_next[bucket]+1)%LONG_ROUTE_WAYS;
        route_cache_stats.long_evictions++;
    }
    uint32_t offset=long_route_block*LONG_ROUTE_BLOCK_WORDS+long_route_used;
    memcpy(long_route_data(offset),route,count*sizeof(*route));
    *replace=(struct LongRouteEntry){*key,cost,offset,long_route_generation[long_route_block],(uint16_t)count};
    long_route_used+=count;
    route_cache_stats.stores++; route_cache_stats.long_stores++;
}

static long cached_triangle_search(long from, long to, int32_t *route, int32_t *cost,
    int radius, TbBool backward, TbBool quality, TriangleSearch search)
{
    route_diagnostic_negative_hit = false;
    route_cache_report_if_due();
    if (radius < CreatureRadius_Small || radius > CreatureRadius_Large ||
        nav_rulesA2B != navigation_rule_normal || from == to)
    {
        route_cache_stats.bypasses++;
        return search(from, to, route, cost);
    }
    uint32_t allies = 0;
    if (physical_route_creature != NULL)
    {
        for (PlayerNumber i = 0; i < PLAYERS_COUNT; i++)
            if (players_are_mutual_allies(i, physical_route_creature->owner))
                allies |= 1u << i;
    }
    struct RouteSearchKey key = {route_query_revision, (uint32_t)from, (uint32_t)to,
        (uint32_t)(tree_Ax8 >> 8), (uint32_t)(tree_Ay8 >> 8),
        (uint32_t)(owner_player_navigating + 1) | ((uint32_t)radius << 8) |
        ((uint32_t)(nav_thing_can_travel_over_lava != 0) << 12) |
        ((uint32_t)(physical_route_creature != NULL) << 13) | ((uint32_t)(backward != 0) << 14) |
        ((uint32_t)(physical_route_creature != NULL &&
            creature_stats_get_from_thing(physical_route_creature)->can_go_locked_doors) << 16), allies};
    // Centroid A* depends on triangle IDs, not the exact starting subtile.
    // Never use this relaxed key for the original greedy search.
    if (quality) { key.sx=0; key.sy=0; key.mode |= 1u<<15; }
    uint32_t hash=route_search_hash(&key);
    unsigned int bucket = hash % ROUTE_CACHE_SETS;
    struct RouteSearchEntry *set = route_search_cache[bucket];
    struct RouteSearchEntry *replace = NULL;
    for (unsigned int i = 0; i < ROUTE_CACHE_WAYS; i++)
    {
        struct RouteSearchEntry *entry = &set[i];
        if (entry->count == 0 || entry->key.revision != key.revision)
        {
            if (replace == NULL) replace = entry;
            continue;
        }
        if (route_search_key_equal(&entry->key, &key))
        {
            if (route_search_doors_still_open(entry->triangles, entry->count, backward))
            {
                memcpy(route, entry->triangles, entry->count * sizeof(route[0]));
                *cost = entry->cost;
                route_cache_stats.hits++;
                return (long)entry->count - 1;
            }
            // Live door state rejected this cached path; search again.
            route_cache_stats.door_rejects++;
            entry->count = 0;
            replace = entry;
            break;
        }
    }
    long cached_long=long_route_lookup(&key,hash,backward,route,cost);
    if (cached_long >= 0) return cached_long;
    struct WorkerNegativeRoute *negative = NULL;
    // A bounded quality search failing is not a proof of unreachability.
    if (!quality && physical_route_creature != NULL)
    {
        negative = &worker_negative_cache[bucket % WORKER_NEGATIVE_CACHE_SIZE];
        GameTurn now = get_gameturn();
        if (negative->valid && route_search_key_equal(&negative->key, &key) &&
            now >= negative->turn && now - negative->turn < WORKER_NEGATIVE_CACHE_TURNS)
        {
            route_cache_stats.worker_negative_hits++;
            route_diagnostic_negative_hit = true;
            return -1;
        }
    }
    route_cache_stats.misses++;
    TbBool timed = (route_cache_stats.misses % ROUTE_CACHE_TIMING_SAMPLE == 0);
    uint64_t started = timed ? SDL_GetPerformanceCounter() : 0;
    long length = search(from, to, route, cost);
    if (timed)
    {
        route_cache_stats.search_counter_ticks += SDL_GetPerformanceCounter() - started;
        route_cache_stats.timed_searches++;
    }
    if (length < 0)
    {
        route_cache_stats.failures++;
        if (negative != NULL) *negative = (struct WorkerNegativeRoute){key, get_gameturn(), true};
    }
    else if (negative != NULL && negative->valid && route_search_key_equal(&negative->key, &key))
        negative->valid = false;
    if (length >= ROUTE_CACHE_TRIANGLES) {
        route_cache_stats.long_routes++;
        long_route_store(&key,hash,route,(unsigned)length+1,*cost);
    }
    // Do not store failures or truncate paths in either positive cache.
    if (length >= 0 && length < ROUTE_CACHE_TRIANGLES)
    {
        if (replace == NULL)
        {
            route_cache_stats.evictions++;
            replace = &set[route_search_next[bucket]];
            route_search_next[bucket] = (route_search_next[bucket] + 1) % ROUTE_CACHE_WAYS;
        }
        else if (replace->count != 0 && replace->key.revision != key.revision)
            route_cache_stats.stale_reuses++;
        route_cache_stats.stores++;
        replace->key = key;
        replace->cost = *cost;
        replace->count = (uint16_t)(length + 1);
        memcpy(replace->triangles, route, replace->count * sizeof(route[0]));
    }
    return length;
}

/**
 * Prepares a tree route for reaching ttriB from ttriA.
 * @param ttriA Beginning region triangle.
 * @param ttriB Final region triangle.
 * @param routecost Pointer where the tree route cost is returned.
 * @return
 */
// Bounded A* alternative; integer octile distances between triangle centroids (scaled by 3).
static uint32_t ast_gen, ast_seen[TRIANLGLES_COUNT], ast_g[TRIANLGLES_COUNT], ast_f[TRIANLGLES_COUNT];
static int32_t ast_parent[TRIANLGLES_COUNT], ast_pos[TRIANLGLES_COUNT], ast_heap[TRIANLGLES_COUNT+1];
static int ast_n;
#define QUALITY_SEARCH_LIMIT 4096u
static int32_t hybrid_route[TREE_ROUTE_LEN];
static void ast_center(int t, int *x, int *y)
{
    const struct Triangle *tri=get_triangle(t);
    *x=*y=0;
    for (int j=0;j<3;++j) {
        const struct Point *p=point_get(tri->points[j]);
        *x+=p->x; *y+=p->y;
    }
}

static uint32_t ast_dist(int x, int y, int a, int b)
{
    unsigned dx=abs(x-a), dy=abs(y-b);
    return max(dx,dy)*10+min(dx,dy)*4;
}

static TbBool ast_less(int a, int b)
{
    if (ast_f[a]!=ast_f[b]) return ast_f[a]<ast_f[b];
    if (ast_g[a]!=ast_g[b]) return ast_g[a]>ast_g[b];
    return a<b;
}

// Heap positions provide decrease-key without duplicate queue entries.
static void ast_up(int t)
{
    int i=ast_pos[t];
    if (i<=0) i=++ast_n;
    while (i>1 && ast_less(t,ast_heap[i/2])) {
        ast_heap[i]=ast_heap[i/2];
        ast_pos[ast_heap[i]]=i;
        i/=2;
    }
    ast_heap[i]=t; ast_pos[t]=i;
}

static int ast_pop(void)
{
    int t=ast_heap[1], v=ast_heap[ast_n--], i=1;
    ast_pos[t]=-1;
    if (!ast_n) return t;
    while (i*2<=ast_n) {
        int j=i*2;
        if (j<ast_n && ast_less(ast_heap[j+1],ast_heap[j])) ++j;
        if (!ast_less(ast_heap[j],v)) break;
        ast_heap[i]=ast_heap[j]; ast_pos[ast_heap[i]]=i; i=j;
    }
    ast_heap[i]=v; ast_pos[v]=i;
    return t;
}

static long quality_triangle_search(long from, long to, int32_t *route, int32_t *cost)
{
    route_cache_stats.quality_searches++;
    unsigned expanded=0;
    if (++ast_gen==0) { memset(ast_seen,0,sizeof(ast_seen)); ast_gen=1; }
    ast_n=0;
    tags_init(); triangulation_border_tag();
    int gx,gy,tx,ty;
    ast_center(from,&gx,&gy); ast_center(to,&tx,&ty);
    ast_seen[to]=ast_gen; ast_g[to]=0; ast_f[to]=ast_dist(tx,ty,gx,gy);
    ast_parent[to]=to; ast_pos[to]=0; ast_up(to);
    // Search backwards from the destination, using the original forward
    // transition permissions, including radius fit and live strict doors.
    while (ast_n) {
        int t=ast_pop();
        if (t==from) {
            long n=0;
            for (int u=t;;u=ast_parent[u]) {
                if (n>=TREE_ROUTE_LEN) return -1;
                route[n++]=u;
                if (u==to) break;
            }
            *cost=0;
            return n-1;
        }
        if (expanded++>=QUALITY_SEARCH_LIMIT) {
            route_cache_stats.quality_budget_exhausted++;
            return -1;
        }
        const struct Triangle *tri=get_triangle(t);
        ast_center(t,&tx,&ty);
        for (int i=0;i<3;++i) {
            int k=tri->tags[i];
            if (k<0 || k>=TRIANLGLES_COUNT || is_current_tag(k) || triangle_is_invalid(get_triangle(k))) continue;
            if (!fits_thro(t,i)) continue;
            if (get_triangle_tree_alt(t)==NAV_COL_UNSET || get_triangle_tree_alt(k)==NAV_COL_UNSET) continue;
            long rule=navigation_rule_for_triangles(k,t);
            if (!rule) continue;
            int kx,ky; ast_center(k,&kx,&ky);
            uint32_t g=ast_g[t]+(ast_dist(tx,ty,kx,ky)+1)*(rule==NavigationRule_Special?16:1);
            if (ast_seen[k]==ast_gen && g>=ast_g[k]) continue;
            if (ast_seen[k]!=ast_gen) { ast_seen[k]=ast_gen; ast_pos[k]=0; }
            ast_g[k]=g; ast_f[k]=g+ast_dist(kx,ky,gx,gy);
            ast_parent[k]=t; ast_up(k);
        }
    }
    return -1;
}

// Compare final polylines, not the number of triangles or A* centroid cost.
static long quality_path_length(const int32_t *route, long count)
{
    struct Path path;
    int32_t length;
    route_to_path(tree_Ax8,tree_Ay8,tree_Bx8,tree_By8,route,count,&path,&length);
    if (path.waypoints_num <= 0 || path.waypoints_num >= ARID_PATH_WAYPOINTS_COUNT) return LONG_MAX;
    path_out_a_bit(&path,route);
    long total=0,x=tree_Ax8,y=tree_Ay8;
    for (long i=0;i<path.waypoints_num;++i) {
        total+=route_distance(path.waypoints[i].x-x,path.waypoints[i].y-y);
        x=path.waypoints[i].x; y=path.waypoints[i].y;
    }
    return total;
}

static long ma_triangle_route_impl(long ttriA, long ttriB, int32_t *routecost, int cache_radius)
{
    long forward_route_length;
    long backward_route_length;
    int32_t par_fwd;
    int32_t par_bak;
    int32_t rcost_fwd;
    int32_t rcost_bak;
    long tx;
    long ty;
    // We need to make testing system for routing, then fix the rewritten code
    // and compare results with the original code.
    // Forward route
    NAVIDBG(19,"Making forward route");
    rcost_fwd = 0;
    forward_route_length = cached_triangle_search(ttriA, ttriB, route_fwd, &rcost_fwd,
        cache_radius, false, false, triangle_route_do_fwd);
    if (forward_route_length == -1)
    {
        route_diagnostic_stage = route_diagnostic_negative_hit ?
            "forward_negative_cache" : "forward_search";
        NAVIDBG(19,"No forward route");
        return -1;
    }
    route_to_path(tree_Ax8, tree_Ay8, tree_Bx8, tree_By8, route_fwd, forward_route_length, &fwd_path, &par_fwd);
    tx = tree_Ax8;
    ty = tree_Ay8;
    tree_Ax8 = tree_Bx8;
    tree_Ay8 = tree_By8;
    tree_Bx8 = tx;
    tree_By8 = ty;
    // Backward route
    NAVIDBG(19,"Making backward route");
    rcost_bak = 0;
    backward_route_length = cached_triangle_search(ttriB, ttriA, route_bak, &rcost_bak,
        cache_radius, true, false, triangle_route_do_bak);
    if (backward_route_length == -1)
    {
        route_diagnostic_stage = route_diagnostic_negative_hit ?
            "backward_negative_cache" : "backward_search";
        NAVIDBG(19,"No backward route");
        tree_Bx8=tree_Ax8; tree_By8=tree_Ay8;
        tree_Ax8=tx; tree_Ay8=ty;
        return -1;
    }
    route_to_path(tree_Ax8, tree_Ay8, tree_Bx8, tree_By8, route_bak, backward_route_length, &bak_path, &par_bak);
    tx = tree_Ax8;
    ty = tree_Ay8;
    tree_Ax8 = tree_Bx8;
    tree_Ay8 = tree_By8;
    tree_Bx8 = tx;
    tree_By8 = ty;
    // Select a route
    NAVIDBG(19,"Selecting route");
    long selected;
    if (par_fwd < par_bak) {
        selected=forward_route_length;
        memcpy(tree_route,route_fwd,(selected+1)*sizeof(*tree_route));
        *routecost=rcost_fwd;
    } else {
        selected=backward_route_length;
        for (long i=0;i<=selected;++i) tree_route[i]=route_bak[selected-i];
        *routecost=rcost_bak;
    }
    long direct=route_distance(tree_Ax8-tree_Bx8,tree_Ay8-tree_By8);
    long length=min(par_fwd,par_bak);
    if (cache_radius>=CreatureRadius_Small && cache_radius<=CreatureRadius_Large &&
        nav_rulesA2B==navigation_rule_normal && ttriA!=ttriB &&
        (int64_t)length*100>(int64_t)direct*135 && length-direct>3*3*COORD_PER_STL) {
        route_cache_stats.quality_requests++;
        uint64_t hits=route_cache_stats.hits;
        int32_t alternative_cost=0;
        long alt=cached_triangle_search(ttriA,ttriB,hybrid_route,&alternative_cost,
            cache_radius,false,true,quality_triangle_search);
        route_cache_stats.quality_hits+=route_cache_stats.hits-hits;
        if (alt>=0) {
            long original=quality_path_length(tree_route,selected);
            long candidate=quality_path_length(hybrid_route,alt);
            if (candidate!=LONG_MAX && original!=LONG_MAX && candidate+COORD_PER_STL<original) {
                memcpy(tree_route,hybrid_route,(alt+1)*sizeof(*tree_route));
                *routecost=alternative_cost;
                route_cache_stats.quality_accepts++;
                selected=alt;
            }
        }
    }
    return selected;
}

long ma_triangle_route(long ttriA, long ttriB, int32_t *routecost)
{
    // Legacy gate routing has a different initialization path. Leave it unchanged.
    return ma_triangle_route_impl(ttriA, ttriB, routecost, -1);
}

void edgelen_init(void)
{
    if (edgelen_initialised)
        return;
    edgelen_initialised = true;
    int i;
    // Fill edge values
    EdgeFit = RadiusEdgeFit[0];
    for (i=0; i < EDGEFIT_LEN; i++)
    {
        EdgeFit[i] = 0;
    }
    EdgeFit = RadiusEdgeFit[1];
    for (i=0; i < EDGEFIT_LEN; i++)
    {
        EdgeFit[i] = 1;
    }
    EdgeFit = RadiusEdgeFit[2];
    for (i=0; i < EDGEFIT_LEN; i++)
    {
        EdgeFit[i] = ((i & 0x2A) == 0x2A);
    }
    EdgeFit = RadiusEdgeFit[3];
    for (i=0; i < EDGEFIT_LEN; i++)
    {
        EdgeFit[i] = ((i & 0x3F) == 0x3F);
    }
    // Reset pointer
    EdgeFit = RadiusEdgeFit[1];
}

TbBool ariadne_creature_reached_position(const struct Thing *thing, const struct Coord3d *pos)
{
    if (thing->mappos.x.val != pos->x.val)
    return false;
    if (thing->mappos.y.val != pos->y.val)
        return false;
    return true;
}

long ariadne_creature_blocked_by_wall_at(struct Thing *thing, const struct Coord3d *pos)
{
    struct Coord3d mvpos;
    long zmem;
    long ret;
    zmem = thing->mappos.z.val;
    mvpos.x.val = pos->x.val;
    mvpos.y.val = pos->y.val;
    mvpos.z.val = pos->z.val;
    mvpos.z.val = get_floor_height_under_thing_at(thing, &thing->mappos);
    thing->mappos.z.val = mvpos.z.val;
    ret = creature_cannot_move_directly_to(thing, &mvpos);
    thing->mappos.z.val = zmem;
    return ret;
}

// 1.29: bounded execution-path refinement. The funnel operates on point
// centres; the moving creature occupies a square. These geometric corrections
// are for actual execution, not bulk reachability/distance queries. If a local
// correction cannot be verified, keep the old route (including door attacks).
#define TRAJECTORY_CELL_BUDGET 2048
#define TRAJECTORY_SHORTCUT_BUDGET 4096
#define TRAJECTORY_SHORTCUT_LOOKAHEAD 5
#define TRAJECTORY_MAX_FIXES 2
#define TRAJECTORY_MAX_LOCAL_SPAN 4
#define TRAJECTORY_CENTER (COORD_PER_STL/2)

enum TrajectoryClearance { Trajectory_Clear, Trajectory_Wall, Trajectory_Unsupported };
struct TrajectoryHit {
    struct PathWayPoint first, last; // subtile coordinates
};

static long trajectory_decode_axis(long raw, long radius)
{
    long offset = raw & (COORD_PER_STL-1);
    long base = (raw + 1) & ~(COORD_PER_STL-1);
    if (offset == COORD_PER_STL-1) return base-radius-1;
    if (offset != 0) return base+radius;
    return base;
}

static TbBool trajectory_is_exact_center(long x, long y)
{
    // Legacy funnel intermediates are vertices (multiples of 256) nudged by
    // -1/0/+1 in path_out_a_bit. A pair of centre offsets is unambiguous.
    return (x & (COORD_PER_STL-1)) == TRAJECTORY_CENTER &&
           (y & (COORD_PER_STL-1)) == TRAJECTORY_CENTER;
}

static struct PathWayPoint trajectory_decode(struct PathWayPoint raw, long radius, TbBool final)
{
    if (!final && !trajectory_is_exact_center(raw.x, raw.y)) {
        raw.x = trajectory_decode_axis(raw.x, radius);
        raw.y = trajectory_decode_axis(raw.y, radius);
    }
    return raw;
}

static enum TrajectoryClearance trajectory_cell(const struct Thing *thing, long x, long y, unsigned floor, TbBool verify_physical)
{
    if (x < 0 || y < 0 || x >= game.navigation_map_size_x || y >= game.navigation_map_size_y)
        return Trajectory_Unsupported;
    NavColour colour = get_navigation_map(x, y);
    if (colour & NAVMAP_UNSAFE_SURFACE) return Trajectory_Unsupported;
    if (colour & NAVMAP_PHYSICAL_DOOR) {
        // Do not shortcut a combat route past a door or change lock policy.
        struct Thing *door = get_door_for_position(x, y);
        if (thing_is_invalid(door) || !door_will_open_for_thing(door, thing))
            return Trajectory_Unsupported;
    } else if (colour & NAVMAP_OWNERSELECT_MASK) {
        return Trajectory_Unsupported;
    }
    unsigned h = colour & NAVMAP_FLOORHEIGHT_MASK;
    if (h == NAVMAP_FLOORHEIGHT_MAX) return Trajectory_Wall;
    // Allow ordinary floor heights 0 and 1 (one permitted step).
    // Check ceiling clearance at the higher plane for every swept cell.
    if (h > floor || floor != 1) return Trajectory_Unsupported;
    // Only candidates pay for an additional real floor/ceiling check.
    // An allied unlocked door is deliberately allowed to open on approach.
    if (verify_physical && !(colour & NAVMAP_PHYSICAL_DOOR) &&
        map_is_solid_at_height(x,y,floor*COORD_PER_STL,floor*COORD_PER_STL+thing->clipbox_size_z))
        return Trajectory_Unsupported;
    return Trajectory_Clear;
}

// Enumerate exactly the subtiles touched by the swept square, using strips
// perpendicular to the dominant axis. Rational bounds avoid rounding a
// clear segment into an adjacent wall.
// A long clear line costs O(length in subtiles), never O(bounding-box area).
static enum TrajectoryClearance trajectory_segment(const struct Thing *thing,
    struct PathWayPoint a, struct PathWayPoint b, long radius, unsigned floor,
    int *budget, struct TrajectoryHit *hit)
{
    if (a.x < radius || a.y < radius || b.x < radius || b.y < radius ||
        a.x + radius >= (long)game.navigation_map_size_x * COORD_PER_STL ||
        b.x + radius >= (long)game.navigation_map_size_x * COORD_PER_STL ||
        a.y + radius >= (long)game.navigation_map_size_y * COORD_PER_STL ||
        b.y + radius >= (long)game.navigation_map_size_y * COORD_PER_STL)
        return Trajectory_Unsupported;
    TbBool transpose = labs(b.x-a.x) > labs(b.y-a.y);
    if (transpose) {
        long v = a.x; a.x = a.y; a.y = v;
        v = b.x; b.x = b.y; b.y = v;
    }
    TbBool reverse = a.y > b.y;
    if (reverse) { struct PathWayPoint t = a; a = b; b = t; }
    long dy = b.y-a.y;
    enum TrajectoryClearance result = Trajectory_Clear;
    for (long row = (a.y-radius)/COORD_PER_STL; row <= (b.y+radius)/COORD_PER_STL; ++row) {
        long col_lo = (min(a.x,b.x)-radius)/COORD_PER_STL;
        long col_hi = (max(a.x,b.x)+radius)/COORD_PER_STL;
        if (dy && a.x != b.x) {
            long t0 = max(0, row*COORD_PER_STL-radius-a.y);
            long t1 = min(dy, (row+1)*COORD_PER_STL-1+radius-a.y);
            int64_t p = (int64_t)a.x*(dy-t0) + (int64_t)b.x*t0;
            int64_t q = (int64_t)a.x*(dy-t1) + (int64_t)b.x*t1;
            int64_t denom = (int64_t)dy*COORD_PER_STL;
            // A cell occupies [col*256, col*256+255]. Use exact ceil/floor
            // on the rational x interval, expanded by the creature radius.
            col_lo = (min(p,q)-(int64_t)(radius+COORD_PER_STL-1)*dy+denom-1)/denom;
            col_hi = (max(p,q)+(int64_t)radius*dy)/denom;
        }
        for (long col = col_lo; col <= col_hi; ++col) {
            if (*budget <= 0) return Trajectory_Unsupported;
            --*budget;
            long x = transpose ? row : col, y = transpose ? col : row;
            enum TrajectoryClearance cell = trajectory_cell(thing,x,y,floor,hit==NULL);
            if (cell == Trajectory_Unsupported) return cell;
            if (cell == Trajectory_Wall) {
                if (!hit) return cell;
                struct PathWayPoint pt = {x,y};
                if (result == Trajectory_Clear) hit->first = pt;
                hit->last = pt;
                result = cell;
            }
        }
    }
    if (reverse && result == Trajectory_Wall && hit) {
        struct PathWayPoint t = hit->first; hit->first = hit->last; hit->last = t;
    }
    return result;
}

static long trajectory_cost(struct PathWayPoint a, struct PathWayPoint b)
{
    long dx = labs(a.x-b.x), dy = labs(a.y-b.y);
    return max(dx,dy) + min(dx,dy)/2;
}

static TbBool trajectory_same_point(struct PathWayPoint a, struct PathWayPoint b)
{
    return a.x == b.x && a.y == b.y;
}

// Candidate centres in the immediate neighbourhood of the offending wall.
// Verify the entire new segment before accepting it, never search the map.
static int trajectory_candidates(const struct Thing *thing, struct PathWayPoint wall,
    struct PathWayPoint endpoint, long radius, unsigned floor, int *budget,
    struct PathWayPoint out[8])
{
    int count = 0;
    for (int dy=-1; dy<=1; ++dy) for (int dx=-1; dx<=1; ++dx) {
        if ((!dx && !dy) || *budget <= 0) continue;
        struct PathWayPoint p = {(wall.x+dx)*COORD_PER_STL+TRAJECTORY_CENTER,
                                 (wall.y+dy)*COORD_PER_STL+TRAJECTORY_CENTER};
        if (trajectory_same_point(p,endpoint)) continue;
        --*budget;
        if (trajectory_cell(thing,wall.x+dx,wall.y+dy,floor,false) != Trajectory_Clear) continue;
        if (trajectory_segment(thing,endpoint,p,radius,floor,budget,NULL) == Trajectory_Clear)
            out[count++] = p;
    }
    return count;
}

static int trajectory_detour(const struct Thing *thing, struct PathWayPoint a,
    struct PathWayPoint b, struct TrajectoryHit hit, long radius, unsigned floor,
    int *budget, struct PathWayPoint out[2])
{
    if (labs(hit.first.x-hit.last.x) > TRAJECTORY_MAX_LOCAL_SPAN ||
        labs(hit.first.y-hit.last.y) > TRAJECTORY_MAX_LOCAL_SPAN) return 0;
    struct PathWayPoint from[8], to[8];
    int nf = trajectory_candidates(thing,hit.first,a,radius,floor,budget,from);
    int nt = trajectory_candidates(thing,hit.last,b,radius,floor,budget,to);
    // Reject excessive detours. The original route remains the fallback.
    long best = trajectory_cost(a,b) + 2*COORD_PER_STL + 1;
    int count = 0;
    for (int i=0; i<nf; ++i) for (int j=0; j<nt; ++j) {
        long cost = trajectory_cost(a,from[i]) + trajectory_cost(from[i],to[j]) + trajectory_cost(to[j],b);
        if (cost >= best) continue;
        if (!trajectory_same_point(from[i],to[j]) &&
            trajectory_segment(thing,from[i],to[j],radius,floor,budget,NULL) != Trajectory_Clear) continue;
        best = cost;
        out[0] = from[i]; out[1] = to[j];
        count = trajectory_same_point(from[i],to[j]) ? 1 : 2;
    }
    return count;
}

// RC3: independent centre-grid search. The triangle route remains the fallback.
// This searches for a NEW corridor, not just shortcuts inside the old corridor.
// Only ordinary 0/1 floor cells and doors that will open are eligible.
#define GRID_STRIDE 512
#define GRID_NODES (GRID_STRIDE*GRID_STRIDE)
#define GRID_EXPANSIONS 4096
#define GRID_MARGIN 12
#define GRID_SWEEP_BUDGET 24000
#define GRID_CACHE_SIZE 8192u
#define GRID_NEGATIVE_TURNS 8u
#define GRID_MIN_GAIN (COORD_PER_STL/2)
struct GridNode { uint32_t stamp, g, f; int parent, pos; unsigned char pass; };
static struct GridNode grid_nodes[GRID_NODES];
static int grid_heap[GRID_NODES+1], grid_heap_n;
static uint32_t grid_stamp;
struct GridRouteEntry {
    uint32_t revision;
    GameTurn turn;
    struct PathWayPoint start, end;
    int radius, height, owner, count;
    struct PathWayPoint wp[ARID_WAYPOINTS_COUNT];
};
static struct GridRouteEntry grid_route_cache[GRID_CACHE_SIZE];
static unsigned grid_hash(struct PathWayPoint a, struct PathWayPoint b, int radius, int height, int owner)
{
    uint32_t h=2166136261u;
    const uint32_t keys[]={a.x,a.y,b.x,b.y,radius,height,owner,route_query_revision};
    for (unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);++i) h=(h^keys[i])*16777619u;
    return (h^(h>>16))&(GRID_CACHE_SIZE-1);
}
static struct PathWayPoint grid_center(int p)
{
    struct PathWayPoint pt={(p%GRID_STRIDE)*COORD_PER_STL+TRAJECTORY_CENTER,
                            (p/GRID_STRIDE)*COORD_PER_STL+TRAJECTORY_CENTER};
    return pt;
}
static int grid_heuristic(int p,int q)
{
    int dx=abs(p%GRID_STRIDE-q%GRID_STRIDE),dy=abs(p/GRID_STRIDE-q/GRID_STRIDE);
    return 1000*max(dx,dy)+414*min(dx,dy);
}
static struct GridNode *grid_node(int p)
{
    struct GridNode *n=&grid_nodes[p];
    if (n->stamp!=grid_stamp) {
        n->stamp=grid_stamp;n->g=UINT32_MAX;n->f=UINT32_MAX;n->parent=-1;n->pos=0;n->pass=0;
    }
    return n;
}
static TbBool grid_pass(const struct Thing *thing,int p)
{
    struct GridNode *n=grid_node(p);
    if (!n->pass) n->pass=trajectory_cell(thing,p%GRID_STRIDE,p/GRID_STRIDE,1,true)==Trajectory_Clear?1:2;
    return n->pass==1;
}
static TbBool grid_less(int p,int q)
{
    const struct GridNode *a=&grid_nodes[p],*b=&grid_nodes[q];
    if(a->f!=b->f)return a->f<b->f;
    if(a->g!=b->g)return a->g>b->g;
    return p<q;
}
static void grid_push(int p)
{
    int i=grid_nodes[p].pos;
    if(i<=0)i=++grid_heap_n;
    while(i>1&&grid_less(p,grid_heap[i/2])){
        grid_heap[i]=grid_heap[i/2];grid_nodes[grid_heap[i]].pos=i;i/=2;
    }
    grid_heap[i]=p;grid_nodes[p].pos=i;
}
static int grid_pop(void)
{
    int p=grid_heap[1],v=grid_heap[grid_heap_n--],i=1;
    grid_nodes[p].pos=-1;
    if(!grid_heap_n)return p;
    while(i*2<=grid_heap_n){
        int j=i*2;if(j<grid_heap_n&&grid_less(grid_heap[j+1],grid_heap[j]))++j;
        if(!grid_less(grid_heap[j],v))break;
        grid_heap[i]=grid_heap[j];grid_nodes[grid_heap[i]].pos=i;i=j;
    }
    grid_heap[i]=v;grid_nodes[v].pos=i;return p;
}
static long grid_length(struct PathWayPoint a,const struct PathWayPoint *p,int n)
{
    long length=0;
    for(int i=0;i<n;++i){length+=route_distance(a.x-p[i].x,a.y-p[i].y);a=p[i];}
    return length;
}
static TbBool grid_validate(const struct Thing *thing,struct PathWayPoint a,
    const struct PathWayPoint *wp,int n,long radius,int *budget)
{
    for(int i=0;i<n;++i){
        if(trajectory_segment(thing,a,wp[i],radius,1,budget,NULL)!=Trajectory_Clear)return false;
        a=wp[i];
    }
    return true;
}
static int grid_find(const struct Thing *thing,struct PathWayPoint a,struct PathWayPoint z,
    long radius,struct PathWayPoint out[ARID_WAYPOINTS_COUNT])
{
    int width=game.navigation_map_size_x,height=game.navigation_map_size_y;
    if(width<=0||height<=0||width>GRID_STRIDE||height>GRID_STRIDE||a.x<0||a.y<0||z.x<0||z.y<0)return 0;
    int sx=a.x/COORD_PER_STL,sy=a.y/COORD_PER_STL,tx=z.x/COORD_PER_STL,ty=z.y/COORD_PER_STL;
    if(sx>=width||tx>=width||sy>=height||ty>=height)return 0;
    int xmin=max(0,min(sx,tx)-GRID_MARGIN),xmax=min(width-1,max(sx,tx)+GRID_MARGIN);
    int ymin=max(0,min(sy,ty)-GRID_MARGIN),ymax=min(height-1,max(sy,ty)+GRID_MARGIN);
    int s=sy*GRID_STRIDE+sx,t=ty*GRID_STRIDE+tx;
    if(++grid_stamp==0){memset(grid_nodes,0,sizeof(grid_nodes));grid_stamp=1;}
    grid_heap_n=0;
    int budget=GRID_SWEEP_BUDGET;
    if(!grid_pass(thing,s)||!grid_pass(thing,t)||
       trajectory_segment(thing,a,grid_center(s),radius,1,&budget,NULL)!=Trajectory_Clear||
       trajectory_segment(thing,grid_center(t),z,radius,1,&budget,NULL)!=Trajectory_Clear)return 0;
    grid_nodes[s].g=0;grid_nodes[s].f=grid_heuristic(s,t);grid_push(s);
    int expanded=0;TbBool found=false;
    while(grid_heap_n){
        int p=grid_pop();if(p==t){found=true;break;}
        if(expanded++>=GRID_EXPANSIONS){route_cache_stats.grid_exhausted++;return 0;}
        int x=p%GRID_STRIDE,y=p/GRID_STRIDE;
        for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){
            if((!dx&&!dy)||x+dx<xmin||x+dx>xmax||y+dy<ymin||y+dy>ymax)continue;
            int q=p+dy*GRID_STRIDE+dx;
            struct GridNode *n=grid_node(q);
            uint32_t g=grid_nodes[p].g+(dx&&dy?1414:1000);
            if(g>=n->g||!grid_pass(thing,q))continue;
            // Radius < 128: a centre-to-centre diagonal sweeps only these four cells.
            if(dx&&dy&&(!grid_pass(thing,p+dx)||!grid_pass(thing,p+dy*GRID_STRIDE)))continue;
            n->g=g;n->f=g+grid_heuristic(q,t);n->parent=p;grid_push(q);
        }
    }
    if(!found)return 0;
    // Recover exact centre sequence, then string-pull using the physical sweep.
    // No truncation: only accept if the complete route fits the saved waypoint array.
    struct PathWayPoint rev[GRID_EXPANSIONS+2];int nr=0;
    rev[nr++]=z;
    for(int p=t;p!=-1;p=grid_nodes[p].parent){
        if(nr>=GRID_EXPANSIONS+1)return 0;
        rev[nr++]=grid_center(p);
        if(p==s)break;
    }
    int count=0;struct PathWayPoint anchor=a;
    while(nr>0){
        int j;
        for(j=0;j<nr&&budget>0;++j){
            if(trajectory_same_point(anchor,rev[j]))break;
            if(trajectory_segment(thing,anchor,rev[j],radius,1,&budget,NULL)==Trajectory_Clear)break;
        }
        if(j>=nr||budget<=0)return 0;
        if(!trajectory_same_point(anchor,rev[j])){
            if(count>=ARID_WAYPOINTS_COUNT)return 0;
            out[count++]=rev[j];anchor=rev[j];
        }
        nr=j;
    }
    if(!count||!trajectory_same_point(out[count-1],z))return 0;
    return count;
}
static void trajectory_grid_alternative(const struct Thing *thing,struct Path *path,long radius)
{
    if(path->waypoints_num<2||path->waypoints_num>=ARID_PATH_WAYPOINTS_COUNT)return;
    struct PathWayPoint a=path->start,z=path->waypoints[path->waypoints_num-1];
    if (!trajectory_same_point(z,path->finish)) return;
    long direct=route_distance(a.x-z.x,a.y-z.y),old=0;
    struct PathWayPoint prev=a;
    for(long i=0;i<path->waypoints_num;++i){
        struct PathWayPoint p=trajectory_decode(path->waypoints[i],radius,i==path->waypoints_num-1);
        old+=route_distance(p.x-prev.x,p.y-prev.y);prev=p;
    }
    // Only clearly excessive paths, not small differences in geometry.
    if(old-direct<3*COORD_PER_STL||old*4<direct*5)return;
    route_cache_stats.grid_requests++;
    struct GridRouteEntry *e=&grid_route_cache[grid_hash(a,z,radius,thing->clipbox_size_z,thing->owner)];
    struct PathWayPoint out[ARID_WAYPOINTS_COUNT];int n=0;
    if(e->count!=0&&e->revision==route_query_revision&&e->radius==radius&&e->height==thing->clipbox_size_z&&e->owner==thing->owner&&
       trajectory_same_point(e->start,a)&&trajectory_same_point(e->end,z)){
        // Negative entries only skip optional improvement for a few ticks.
        // Never cache a failure of ordinary navigation or block movement.
        if(e->count<0){
            if(get_gameturn()-e->turn<(thing_is_creature_digger(thing) ? WORKER_NEGATIVE_CACHE_TURNS : GRID_NEGATIVE_TURNS)){route_cache_stats.grid_negative_hits++;return;}
        }else{
            int budget=GRID_SWEEP_BUDGET;
            // Live validation even if a door/alliance changed without a revision.
            if(grid_validate(thing,a,e->wp,e->count,radius,&budget)){
                n=e->count;memcpy(out,e->wp,n*sizeof(out[0]));route_cache_stats.grid_hits++;
            }else e->count=0;
        }
    }
    if(!n){
        route_cache_stats.grid_searches++;
        n=grid_find(thing,a,z,radius,out);
        e->turn=get_gameturn();
        e->revision=route_query_revision;e->start=a;e->end=z;e->radius=radius;e->height=thing->clipbox_size_z;e->owner=thing->owner;e->count=n?n:-1;
        if(!n)return;
        memcpy(e->wp,out,n*sizeof(out[0]));
    }
    if(grid_length(a,out,n)+GRID_MIN_GAIN>=old)return;
    memcpy(path->waypoints,out,n*sizeof(out[0]));path->waypoints_num=n;
    route_cache_stats.grid_accepts++;
}

static void clear_grid_route_cache(void) { memset(grid_route_cache,0,sizeof(grid_route_cache)); }

static void trajectory_refine_execution_path(const struct Thing *thing, struct Path *path)
{
    if (path->waypoints_num <= 0 || path->waypoints_num >= ARID_PATH_WAYPOINTS_COUNT) return;
    long radius = thing_nav_sizexy(thing)/2;
    // Current creature models fit within one subtile. Larger models retain
    // legacy routing; the centre-candidate method is not suitable for them.
    if (radius <= 0 || radius >= TRAJECTORY_CENTER) return;
    int budget = TRAJECTORY_CELL_BUDGET, fixes = 0, added = 0;
    struct PathWayPoint a = path->start;
    route_cache_stats.trajectory_routes++;
    TbBool timed = (route_cache_stats.trajectory_routes % ROUTE_CACHE_TIMING_SAMPLE) == 0;
    uint64_t started = timed ? SDL_GetPerformanceCounter() : 0;
    // Prefer a physically verified direct line or a shorter prefix. Use a
    // separate budget, so a failed shortcut cannot consume the RC1 local
    // correction budget. Leave the waypoint's original encoding intact.
    int shortcut_budget=TRAJECTORY_SHORTCUT_BUDGET;
    if (path->waypoints_num>1) {
        struct PathWayPoint end=path->waypoints[path->waypoints_num-1];
        if (trajectory_segment(thing,a,end,radius,1,&shortcut_budget,NULL)==Trajectory_Clear) {
            path->waypoints[0]=end;
            path->waypoints_num=1;
            route_cache_stats.trajectory_shortcuts++;
        } else {
            struct PathWayPoint anchor=a;
            for (long i=0; i+1<path->waypoints_num && i<ARID_WAYPOINTS_COUNT && shortcut_budget>0; ++i) {
                long last=min(path->waypoints_num-1,i+TRAJECTORY_SHORTCUT_LOOKAHEAD);
                for (long j=last;j>i;--j) {
                    // The initial full-length attempt already failed.
                    if (i==0 && j==path->waypoints_num-1) continue;
                    struct PathWayPoint target=trajectory_decode(path->waypoints[j],radius,j==path->waypoints_num-1);
                    if (trajectory_segment(thing,anchor,target,radius,1,&shortcut_budget,NULL)!=Trajectory_Clear) {
                        if (shortcut_budget<=0) break;
                        continue;
                    }
                    memmove(&path->waypoints[i],&path->waypoints[j],
                        (path->waypoints_num-j)*sizeof(path->waypoints[0]));
                    path->waypoints_num-=j-i;
                    route_cache_stats.trajectory_shortcuts++;
                    break;
                }
                anchor=trajectory_decode(path->waypoints[i],radius,i==path->waypoints_num-1);
            }
        }
    }
    route_cache_stats.trajectory_shortcut_checks+=TRAJECTORY_SHORTCUT_BUDGET-shortcut_budget;
    for (long i=0; i<path->waypoints_num && i<ARID_WAYPOINTS_COUNT && budget>0; ++i) {
        struct PathWayPoint b = trajectory_decode(path->waypoints[i],radius,i==path->waypoints_num-1);
        if (a.x < 0 || a.y < 0 || b.x < 0 || b.y < 0) break;
        // Ordinary ground (heights 0/1) only. No new permissions for
        // unsafe surfaces, larger steps or flying.
        struct TrajectoryHit hit;
        enum TrajectoryClearance clearance = trajectory_segment(thing,a,b,radius,1,&budget,&hit);
        if (clearance == Trajectory_Wall) route_cache_stats.trajectory_wall_segments++;
        if (clearance == Trajectory_Wall && fixes < TRAJECTORY_MAX_FIXES && i+2 < ARID_WAYPOINTS_COUNT) {
            struct PathWayPoint detour[2];
            int n = trajectory_detour(thing,a,b,hit,radius,1,&budget,detour);
            if (n && path->waypoints_num+n < ARID_PATH_WAYPOINTS_COUNT) {
                memmove(&path->waypoints[i+n],&path->waypoints[i],
                    (path->waypoints_num-i)*sizeof(path->waypoints[0]));
                for (int j=0; j<n; ++j) path->waypoints[i+j] = detour[j];
                path->waypoints_num += n;
                i += n; ++fixes; added += n;
            }
        }
        a = b;
        if (fixes >= TRAJECTORY_MAX_FIXES) break;
    }
    trajectory_grid_alternative(thing,path,radius);
    route_cache_stats.trajectory_cell_checks += TRAJECTORY_CELL_BUDGET-budget;
    route_cache_stats.trajectory_fixed_segments += fixes;
    route_cache_stats.trajectory_added_points += added;
    if (budget <= 0) route_cache_stats.trajectory_budget_exhausted++;
    if (timed) {
        route_cache_stats.trajectory_timed_routes++;
        route_cache_stats.trajectory_counter_ticks += SDL_GetPerformanceCounter()-started;
    }
}

void ariadne_pull_out_waypoint(const struct Thing *thing, const struct Ariadne *arid, long wpoint_id, struct Coord3d *pos)
{
    const struct Coord2d *wp;
    long size_radius;
    if ((wpoint_id < 0) || (wpoint_id >= ARID_WAYPOINTS_COUNT))
    {
        pos->x.val = 0;
        pos->y.val = 0;
        return;
    }
    wp = &arid->waypoints[wpoint_id];
    if (arid->total_waypoints-wpoint_id == 1 || trajectory_is_exact_center(wp->x.val,wp->y.val))
    {
        pos->x.val = wp->x.val;
        pos->y.val = wp->y.val;
        return;
    }
    size_radius = (thing_nav_sizexy(thing) >> 1);
    pos->x.val = wp->x.val + 1;
    pos->x.stl.pos = 0;
    pos->y.val = wp->y.val + 1;
    pos->y.stl.pos = 0;

    // looks like 0 and 255 are special values - check where they are set
    if (wp->x.stl.pos == (COORD_PER_STL-1))
    {
        pos->x.val -= size_radius+1;
    } else
    if (wp->x.stl.pos != 0)
    {
        pos->x.val += size_radius;
    }

    if (wp->y.stl.pos == (COORD_PER_STL-1))
    {
        pos->y.val -= size_radius+1;
    } else
    if (wp->y.stl.pos != 0)
    {
        pos->y.val += size_radius;
    }
}

/** Initializes current waypoint position in Ariadne based on the current waypoint index.
 *
 * @param thing The thing which is moving.
 * @param arid The Ariadne which is being changed.
 */
void ariadne_init_current_waypoint(const struct Thing *thing, struct Ariadne *arid)
{
    ariadne_pull_out_waypoint(thing, arid, arid->current_waypoint, &arid->current_waypoint_pos);
    arid->current_waypoint_pos.z.val = get_thing_height_at(thing, &arid->current_waypoint_pos);
    arid->straight_dist_to_next_waypoint = get_2d_distance(&thing->mappos, &arid->current_waypoint_pos);
}

long angle_to_quadrant(long angle)
{
    return ((angle + DEGREES_45) / DEGREES_90) & 3;
}

TbBool ariadne_wallhug_angle_valid(struct Thing *thing, struct Ariadne *arid, long angle)
{
    struct Coord3d pos;
    pos.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, angle);
    pos.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, angle);
    pos.z.val = subtile_coord(1,0);
    return (ariadne_creature_blocked_by_wall_at(thing, &pos) == 0);
}

long ariadne_get_wallhug_angle(struct Thing *thing, struct Ariadne *arid)
{
    long whangle;
    if (arid->hug_side == WallhugPreference_Right)
    {
        whangle = DEGREES_90 * ((angle_to_quadrant(thing->move_angle_xy) - 1) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
        whangle = DEGREES_90 * (angle_to_quadrant(thing->move_angle_xy) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
        whangle = DEGREES_90 * ((angle_to_quadrant(thing->move_angle_xy) + 1) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
        whangle = DEGREES_90 * ((angle_to_quadrant(thing->move_angle_xy) + 2) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
    } else
    if (arid->hug_side == WallhugPreference_Left)
    {
        whangle = DEGREES_90 * ((angle_to_quadrant(thing->move_angle_xy) + 1) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
        whangle = DEGREES_90 * (angle_to_quadrant(thing->move_angle_xy) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
        whangle = DEGREES_90 * ((angle_to_quadrant(thing->move_angle_xy) - 1) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
        whangle = DEGREES_90 * ((angle_to_quadrant(thing->move_angle_xy) + 2) & 3);
        if (ariadne_wallhug_angle_valid(thing, arid, whangle))
            return whangle;
    }
    return -1;
}

void ariadne_get_starting_angle_and_side_of_wallhug_for_desireable_move(struct Thing *thing, struct Ariadne *arid, long inangle, short *rangle, unsigned char *rflag)
{
    struct Coord3d bkp_mappos;
    bkp_mappos = thing->mappos;
    int inangle_oneaxis;
    int bkp_angle_xy;
    int bkp_hug_side;
    int bkp_speed;
    bkp_angle_xy = thing->move_angle_xy;
    bkp_speed = arid->move_speed;
    bkp_hug_side = arid->hug_side;
    int angle_beg;
    int hug_side;
    int angle_end;
    if (inangle == ANGLE_NORTH)
    {
        angle_beg = ANGLE_WEST;
        hug_side = WallhugPreference_Left;
        angle_end = ANGLE_EAST;
        inangle_oneaxis = 1;
    } else
    if (inangle == ANGLE_EAST)
    {
        angle_beg = ANGLE_NORTH;
        hug_side = WallhugPreference_Left;
        angle_end = ANGLE_SOUTH;
        inangle_oneaxis = 1;
    } else
    if (inangle == ANGLE_SOUTH)
    {
        angle_beg = ANGLE_EAST;
        hug_side = WallhugPreference_Left;
        angle_end = ANGLE_WEST;
        inangle_oneaxis = 1;
    } else
    if (inangle == ANGLE_WEST)
    {
        angle_beg = ANGLE_SOUTH;
        hug_side = WallhugPreference_Left;
        angle_end = ANGLE_NORTH;
        inangle_oneaxis = 1;
    } else
    {
        NAVIDBG(9,"Unsupported inangle %d",(int)inangle);
        angle_beg = 0;
        hug_side = WallhugPreference_None;
        angle_end = 0;
        inangle_oneaxis = 0;
    }
    arid->move_speed = 256;
    int whsteps;
    int wallhug_distance_left;
    int wallhug_distance_right;
    int size_steps;
    size_steps = thing_nav_sizexy(thing) >> 9;
    thing->move_angle_xy = angle_beg;
    size_steps += 2;
    whsteps = size_steps;
    wallhug_distance_right = size_steps;
    wallhug_distance_left = size_steps;
    arid->hug_side = hug_side;
    struct Coord3d pos;
    int i;
    long hug_angle;
    for (i = 0; i < whsteps; i++)
    {
        hug_angle = ariadne_get_wallhug_angle(thing, arid);
        if (hug_angle != -1)
        {
            if (hug_angle == inangle) {
                wallhug_distance_right = i;
                break;
            }
            pos.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, hug_angle);
            pos.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, hug_angle);
            pos.z.val = get_thing_height_at(thing, &pos);
            if (ariadne_check_forward_for_wallhug_gap(thing, arid, &pos, hug_angle)) {
                wallhug_distance_right = i;
                break;
            }
            thing->mappos = pos;
        }
    }
    thing->move_angle_xy = angle_end;
    arid->hug_side = inangle_oneaxis;
    thing->mappos = bkp_mappos;
    for (i = 0; i < whsteps; i++)
    {
        hug_angle = ariadne_get_wallhug_angle(thing, arid);
        if (hug_angle != -1)
        {
            if (hug_angle == inangle) {
                wallhug_distance_left = i;
                break;
            }
            pos.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, hug_angle);
            pos.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, hug_angle);
            pos.z.val = get_thing_height_at(thing, &pos);
            if (ariadne_check_forward_for_wallhug_gap(thing, arid, &pos, hug_angle)) {
                wallhug_distance_left = i;
                break;
            }
            thing->mappos = pos;
        }
    }
    thing->move_angle_xy = bkp_angle_xy;
    thing->mappos = bkp_mappos;
    arid->move_speed = bkp_speed;
    arid->hug_side = bkp_hug_side;
    if (wallhug_distance_left > wallhug_distance_right)
    {
        *rangle = angle_beg;
        *rflag = hug_side;
    } else
    if (wallhug_distance_left >= wallhug_distance_right)
    {
        *rangle = angle_beg;
        *rflag = hug_side;
    } else
    {
        *rangle = angle_end;
        *rflag = inangle_oneaxis;
    }
}

TbBool ariadne_get_starting_angle_and_side_of_wallhug(struct Thing *thing, struct Ariadne *arid, struct Coord3d *pos, short *rangle, unsigned char *rflag)
{
    TbBool nxdelta_x_neg;
    TbBool nxdelta_y_neg;
    TbBool crdelta_x_neg;
    TbBool crdelta_y_neg;
    crdelta_x_neg = (thing->mappos.x.val - (long)pos->x.val) <= 0;
    crdelta_y_neg = (thing->mappos.y.val - (long)pos->y.val) <= 0;
    nxdelta_x_neg = (thing->mappos.x.val - (long)arid->current_waypoint_pos.x.val) <= 0;
    nxdelta_y_neg = (thing->mappos.y.val - (long)arid->current_waypoint_pos.y.val) <= 0;
    int axis_closer;
    int nav_radius;
    axis_closer = abs(thing->mappos.x.val - (long)arid->current_waypoint_pos.x.val) < abs(thing->mappos.y.val - (long)arid->current_waypoint_pos.y.val);
    nav_radius = thing_nav_sizexy(thing) / 2;
    MapCoord cur_pos_y_beg;
    MapCoord cur_pos_y_end;
    MapCoord cur_pos_x_beg;
    MapCoord cur_pos_x_end;
    cur_pos_x_beg = thing->mappos.x.val - nav_radius;
    cur_pos_x_end = thing->mappos.x.val + nav_radius;
    cur_pos_y_beg = thing->mappos.y.val - nav_radius;
    cur_pos_y_end = thing->mappos.y.val + nav_radius;
    int wp_num;
    MapCoord wp_x;
    MapCoord wp_y;
    wp_num = arid->current_waypoint;
    wp_x = arid->waypoints[wp_num].x.val;
    wp_y = arid->waypoints[wp_num].y.val;
    unsigned long blk_flags;
    blk_flags = ariadne_get_blocked_flags(thing, pos);
    if ((blk_flags & SlbBloF_WalledX) != 0)
    {
        if ((wp_y >= cur_pos_y_beg) && (wp_y <= cur_pos_y_end))
        {
            if (nxdelta_x_neg)
                ariadne_get_starting_angle_and_side_of_wallhug_for_desireable_move(thing, arid, ANGLE_EAST, rangle, rflag);
            else
                ariadne_get_starting_angle_and_side_of_wallhug_for_desireable_move(thing, arid, ANGLE_WEST, rangle, rflag);
        } else
        {
            *rangle = blocked_x_hug_start[crdelta_x_neg][nxdelta_y_neg].wh_angle;
            *rflag = blocked_x_hug_start[crdelta_x_neg][nxdelta_y_neg].wh_side;
        }
        return true;
    }
    if ((blk_flags & SlbBloF_WalledY) != 0)
    {
        if ((wp_x >= cur_pos_x_beg) && (wp_x <= cur_pos_x_end))
        {
            if (nxdelta_y_neg)
                ariadne_get_starting_angle_and_side_of_wallhug_for_desireable_move(thing, arid, ANGLE_SOUTH, rangle, rflag);
            else
                ariadne_get_starting_angle_and_side_of_wallhug_for_desireable_move(thing, arid, ANGLE_NORTH, rangle, rflag);
        } else
        {
            *rangle = blocked_y_hug_start[crdelta_y_neg][nxdelta_x_neg].wh_angle;
            *rflag = blocked_y_hug_start[crdelta_y_neg][nxdelta_x_neg].wh_side;
        }
        return true;
    }
    if ((blk_flags & SlbBloF_WalledZ) != 0)
    {
        *rangle = blocked_xy_hug_start[crdelta_y_neg][crdelta_x_neg][axis_closer].wh_angle;
        *rflag = blocked_xy_hug_start[crdelta_y_neg][crdelta_x_neg][axis_closer].wh_side;
        return true;
    }
    return false;
}

AriadneReturn ariadne_init_wallhug(struct Thing *thing, struct Ariadne *arid, struct Coord3d *pos)
{
    if (arid->move_speed <= 0) {
        ERRORLOG("Ariadne Speed not positive");
    }
    if (!ariadne_get_starting_angle_and_side_of_wallhug(thing, arid, pos, &arid->wallhug_angle, &arid->hug_side))
    {
        arid->next_position.x.val = thing->mappos.x.val;
        arid->next_position.y.val = thing->mappos.y.val;
        arid->next_position.z.val = thing->mappos.z.val;
        arid->update_state = AridUpSt_OnLine;
        return AridRet_OK;
    }
    arid->update_state = AridUpSt_Wallhug;
    route_cache_stats.trajectory_wallhug_starts++;
    arid->next_position.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, arid->wallhug_angle);
    arid->next_position.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, arid->wallhug_angle);
    arid->next_position.z.val = get_thing_height_at(thing, &arid->next_position);
    arid->previous_position = thing->mappos;
    arid->wallhug_stored_angle = arid->wallhug_angle;
    if (ariadne_check_forward_for_wallhug_gap(thing, arid, &arid->next_position, arid->wallhug_angle))
    {
        arid->manoeuvre_fixed_position.x.val = arid->next_position.x.val;
        arid->manoeuvre_fixed_position.y.val = arid->next_position.y.val;
        arid->manoeuvre_fixed_position.z.val = arid->next_position.z.val;
        arid->update_state = AridUpSt_Manoeuvre;
        arid->manoeuvre_state = AridUpSStM_ContinueWallhug;
        return AridRet_OK;
    }
    long cannot_move;
    {
        MapCoord tng_z_mem;
        tng_z_mem = thing->mappos.z.val;
        struct Coord3d mvpos;
        mvpos.x.val = arid->next_position.x.val;
        mvpos.y.val = arid->next_position.y.val;
        mvpos.z.val = get_floor_height_under_thing_at(thing, &thing->mappos);
        thing->mappos.z.val = mvpos.z.val;
        cannot_move = creature_cannot_move_directly_to(thing, &mvpos);
        thing->mappos.z.val = tng_z_mem;
    }
    if ( cannot_move )
    {
        struct Coord3d pos2;
        ariadne_push_position_against_wall(thing, &arid->next_position, &pos2);
        arid->manoeuvre_fixed_position.x.val = pos2.x.val;
        arid->manoeuvre_fixed_position.y.val = pos2.y.val;
        arid->manoeuvre_fixed_position.z.val = pos2.z.val;
        arid->manoeuvre_requested_position.x.val = arid->next_position.x.val;
        arid->manoeuvre_requested_position.y.val = arid->next_position.y.val;
        arid->manoeuvre_requested_position.z.val = arid->next_position.z.val;
        arid->update_state = AridUpSt_Manoeuvre;
        arid->manoeuvre_state = AridUpSStM_StartWallhug;
        return AridRet_OK;
    }
    return AridRet_OK;
}

void initialise_wallhugging_path_from_to(struct Navigation *navi, struct Coord3d *mvstart, struct Coord3d *mvend)
{
    navi->navstate = NavS_WallhugInProgress;
    navi->pos_final.x.val = mvend->x.val;
    navi->pos_final.y.val = mvend->y.val;
    navi->pos_final.z.val = mvend->z.val;
    navi->wallhug_state = WallhugCurrentState_None;
    navi->wallhug_retry_counter = 0;
    navi->push_counter = 0;
}

long ariadne_get_blocked_flags(struct Thing *thing, const struct Coord3d *pos)
{
    struct Coord3d lpos;
    unsigned long blkflags;
    lpos.x.val = pos->x.val;
    lpos.y.val = thing->mappos.y.val;
    lpos.z.val = thing->mappos.z.val;
    blkflags = SlbBloF_None;
    if (ariadne_creature_blocked_by_wall_at(thing, &lpos))
        blkflags |= SlbBloF_WalledX;
    lpos.x.val = thing->mappos.x.val;
    lpos.y.val = pos->y.val;
    lpos.z.val = thing->mappos.z.val;
    if (ariadne_creature_blocked_by_wall_at(thing, &lpos))
        blkflags |= SlbBloF_WalledY;
    if (blkflags == SlbBloF_None)
    {
        lpos.x.val = pos->x.val;
        lpos.y.val = pos->y.val;
        lpos.z.val = thing->mappos.z.val;
        if (ariadne_creature_blocked_by_wall_at(thing, &lpos))
          blkflags |= SlbBloF_WalledZ;
    }
    return blkflags;
}

TbBool blocked_by_door_at(struct Thing *thing, struct Coord3d *pos, unsigned long blk_flags)
{
    long radius;
    long start_x;
    long end_x;
    long start_y;
    long end_y;
    long stl_x;
    long stl_y;

    radius = thing_nav_sizexy(thing) >> 1;
    start_x = ((long)pos->x.val - radius) / 256;
    end_x = ((long)pos->x.val + radius) / 256;
    start_y = ((long)pos->y.val - radius) / 256;
    end_y = ((long)pos->y.val + radius) / 256;
    if ((blk_flags & SlbBloF_WalledX) != 0)
    {
        stl_x = end_x;
        if (thing->mappos.x.val >= pos->x.val)
            stl_x = start_x;
        if (end_y >= start_y)
        {
            for (stl_y = start_y; stl_y <= end_y; stl_y++)
            {
                if (subtile_is_door(stl_x, stl_y))
                    return true;
            }
        }
    }
    if ((blk_flags & SlbBloF_WalledY) != 0)
    {
        stl_y = end_y;
        if (thing->mappos.y.val >= pos->y.val)
              stl_y = start_y;
        if (end_x >= start_x)
        {
            for (stl_x = start_x; stl_x <= end_x; stl_x++)
            {
                if (subtile_is_door(stl_x, stl_y))
                    return true;
            }
        }
    }
    return false;
}

long ariadne_push_position_against_wall(struct Thing *thing, const struct Coord3d *pos1, struct Coord3d *pos_out)
{
    struct Coord3d lpos;
    long radius;
    unsigned long blk_flags;
    blk_flags = ariadne_get_blocked_flags(thing, pos1);
    radius = thing_nav_sizexy(thing) >> 1;
    lpos.x.val = pos1->x.val;
    lpos.y.val = pos1->y.val;
    lpos.z.val = 0;

    if ((blk_flags & SlbBloF_WalledX) != 0)
    {
      if (pos1->x.val >= thing->mappos.x.val)
      {
          lpos.x.val = thing->mappos.x.val + radius;
          lpos.x.stl.pos = COORD_PER_STL-1;
          lpos.x.val -= radius;
      } else
      {
          lpos.x.val = thing->mappos.x.val - radius;
          lpos.x.stl.pos = 0;
          lpos.x.val += radius;
      }
      lpos.z.val = get_thing_height_at(thing, &lpos);
    }
    if ((blk_flags & SlbBloF_WalledY) != 0)
    {
      if (pos1->y.val >= thing->mappos.y.val)
      {
        lpos.y.val = thing->mappos.y.val + radius;
        lpos.y.stl.pos = COORD_PER_STL-1;
        lpos.y.val -= radius;
      } else
      {
        lpos.y.val = thing->mappos.y.val - radius;
        lpos.y.stl.pos = 0;
        lpos.y.val += radius;
      }
      lpos.z.val = get_thing_height_at(thing, &lpos);
    }
    if ((blk_flags & SlbBloF_WalledZ) != 0)
    {
      if (pos1->x.val >= thing->mappos.x.val)
      {
          lpos.x.val = thing->mappos.x.val + radius;
          lpos.x.stl.pos = COORD_PER_STL-1;
          lpos.x.val -= radius;
      } else
      {
          lpos.x.val = thing->mappos.x.val - radius;
          lpos.x.stl.pos = 0;
          lpos.x.val += radius;
      }
      if (pos1->y.val >= thing->mappos.y.val)
      {
          lpos.y.val = thing->mappos.y.val + radius;
          lpos.y.stl.pos = COORD_PER_STL-1;
          lpos.y.val -= radius;
      }
      else
      {
          lpos.y.val = thing->mappos.y.val - radius;
          lpos.y.stl.pos = 0;
          lpos.y.val += radius;
      }
      lpos.z.val = get_thing_height_at(thing, &lpos);
    }
    pos_out->x.val = lpos.x.val;
    pos_out->y.val = lpos.y.val;
    pos_out->z.val = lpos.z.val;
    return blk_flags;
}

long ariadne_init_movement_to_current_waypoint(struct Thing *thing, struct Ariadne *arid)
{
    struct Coord3d requested_pos;
    struct Coord3d fixed_pos;
    long angle;
    long delta_x;
    long delta_y;
    unsigned long blk_flags;
    TRACE_THING(thing);
    angle = get_angle_xy_to(&thing->mappos, &arid->current_waypoint_pos);
    delta_x = distance_with_angle_to_coord_x(arid->move_speed, angle);
    delta_y = distance_with_angle_to_coord_y(arid->move_speed, angle);
    requested_pos.x.val = (long)thing->mappos.x.val + delta_x;
    requested_pos.y.val = (long)thing->mappos.y.val + delta_y;
    requested_pos.z.val = get_thing_height_at(thing, &requested_pos);
    if (!ariadne_creature_blocked_by_wall_at(thing, &requested_pos))
    {
        arid->update_state = AridUpSt_OnLine;
        return 1;
    }
    blk_flags = ariadne_get_blocked_flags(thing, &requested_pos);
    if (blocked_by_door_at(thing, &requested_pos, blk_flags))
    {
        arid->update_state = AridUpSt_OnLine;
        return 1;
    }
    ariadne_push_position_against_wall(thing, &requested_pos, &fixed_pos);
    if ( (((blk_flags & SlbBloF_WalledX) != 0) && (thing->mappos.x.val == fixed_pos.x.val))
      || (((blk_flags & SlbBloF_WalledY) != 0) && (thing->mappos.y.val == fixed_pos.y.val)) )
    {
        ariadne_init_wallhug(thing, arid, &requested_pos);
        arid->wallhug_active = WallhugActive_On;
        return 1;
    }
    arid->manoeuvre_fixed_position.x.val = fixed_pos.x.val;
    arid->manoeuvre_fixed_position.y.val = fixed_pos.y.val;
    arid->manoeuvre_fixed_position.z.val = fixed_pos.z.val;
    arid->manoeuvre_requested_position.x.val = requested_pos.x.val;
    arid->manoeuvre_requested_position.y.val = requested_pos.y.val;
    arid->manoeuvre_requested_position.z.val = requested_pos.z.val;
    arid->next_position.x.val = fixed_pos.x.val;
    arid->next_position.y.val = fixed_pos.y.val;
    arid->next_position.z.val = fixed_pos.z.val;
    arid->update_state = AridUpSt_Manoeuvre;
    arid->manoeuvre_state = AridUpSStM_StartWallhug;
    return 1;
}

long ariadne_creature_can_continue_direct_line_to_waypoint(struct Thing *thing, struct Ariadne *arid, long speed)
{
    long angle;
    angle = get_angle_xy_to(&thing->mappos, &arid->current_waypoint_pos);
    struct Coord3d pos_dlim;
    pos_dlim.x.val = thing->mappos.x.val;
    pos_dlim.y.val = thing->mappos.y.val;
    pos_dlim.z.val = thing->mappos.z.val;
    pos_dlim.x.val += distance_with_angle_to_coord_x(speed, angle);
    pos_dlim.y.val += distance_with_angle_to_coord_y(speed, angle);
    pos_dlim.z.val = get_thing_height_at(thing, &pos_dlim);
    struct Coord3d pos_xlim;
    struct Coord3d pos_ylim;
    {
        MapCoord coord_fix;
        coord_fix = thing->mappos.x.val;
        if (pos_dlim.x.val > thing->mappos.x.val) {
            coord_fix += speed;
        } else
        if (pos_dlim.x.val < thing->mappos.x.val) {
            coord_fix -= speed;
        }
        pos_xlim.x.val = coord_fix;
        pos_xlim.y.val = thing->mappos.y.val;
        pos_xlim.z.val = get_thing_height_at(thing, &pos_xlim);
        coord_fix = thing->mappos.y.val;
        if (pos_dlim.y.val > thing->mappos.y.val) {
            coord_fix += speed;
        } else
        if (pos_dlim.y.val < thing->mappos.y.val) {
            coord_fix -= speed;
        }
        pos_ylim.x.val = thing->mappos.x.val;
        pos_ylim.y.val = coord_fix;
        pos_ylim.z.val = get_thing_height_at(thing, &pos_ylim);
    }
    if (!ariadne_creature_blocked_by_wall_at(thing, &pos_xlim))
    {
        if (!ariadne_creature_blocked_by_wall_at(thing, &pos_ylim))
        {
            if (!ariadne_creature_blocked_by_wall_at(thing, &pos_dlim)) {
                return 1;
            }
        }
    }
    return 0;
}

/**
 * Prepares a creature route in which targed is already reached.
 *
 * @param thing
 * @param arid
 * @param srcpos
 * @param dstpos
 * @return
 */
AriadneReturn ariadne_prepare_creature_route_target_reached(const struct Thing *thing, struct Ariadne *arid, const struct Coord3d *srcpos, const struct Coord3d *dstpos)
{
    arid->startpos.x.val = srcpos->x.val;
    arid->startpos.y.val = srcpos->y.val;
    arid->startpos.z.val = srcpos->z.val;
    arid->endpos.x.val = dstpos->x.val;
    arid->endpos.y.val = dstpos->y.val;
    arid->endpos.z.val = dstpos->z.val;
    arid->waypoints[0].x.val = srcpos->x.val;
    arid->waypoints[0].y.val = srcpos->y.val;
    arid->current_waypoint_pos.x.val = srcpos->x.val;
    arid->current_waypoint_pos.y.val = srcpos->y.val;
    arid->current_waypoint_pos.z.val = srcpos->z.val;
    arid->current_waypoint = 0;
    arid->next_position.x.val = thing->mappos.x.val;
    arid->next_position.y.val = thing->mappos.y.val;
    arid->next_position.z.val = thing->mappos.z.val;
    arid->stored_waypoints = 1;
    arid->total_waypoints = 1;
    arid->route_flags = 0;
    return AridRet_OK;
}

/**
 * Prepares creature route from source to destination position.
 * @param thing
 * @param arid
 * @param srcpos
 * @param dstpos
 * @param speed
 * @param flags
 * @param func_name
 * @return
 */
// Only extra diagnostics are rate limited. Original warnings/errors remain unchanged.
struct ScavRouteDiagnostic {
    const char *stage;
    GameTurn turn;
    int32_t creation_turn;
};
static struct ScavRouteDiagnostic scav_route_diagnostics[THINGS_COUNT];
static void log_scav_route_failure(const struct Thing *thing, const struct Coord3d *src,
    const struct Coord3d *dst, AriadneRouteFlags flags, const char *func_name,
    const char *stage, long tri_a, long tri_b)
{
    if (strcmp(func_name, "scavengering") != 0 || thing->index >= THINGS_COUNT) return;
    struct ScavRouteDiagnostic *d = &scav_route_diagnostics[thing->index];
    GameTurn now = get_gameturn();
    if (d->stage == stage && d->creation_turn == thing->creation_turn && now >= d->turn && now-d->turn < 128) return;
    *d = (struct ScavRouteDiagnostic){stage, now, thing->creation_turn};
    const struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
    SYNCLOG("ScavRouteDiag stage=%s creature=%d model=%d owner=%d room=%d src=(%d,%d,%d) dst=(%d,%d,%d) flags=%u navblock=%ld navradius=%ld height=%d map=%dx%d revision=%" PRIu32 " navcolors=%04x/%04x tri=%ld/%ld tricolors=%04x/%04x regions=%ld/%ld",
        stage, (int)thing->index, (int)thing->model, (int)thing->owner,
        creature_control_invalid(cctrl) ? -1 : (int)cctrl->work_room_id,
        (int)src->x.val, (int)src->y.val, (int)src->z.val, (int)dst->x.val, (int)dst->y.val, (int)dst->z.val,
        (unsigned)flags, thing_nav_block_sizexy(thing), thing_nav_sizexy(thing)/2, (int)thing->clipbox_size_z,
        (int)game.navigation_map_size_x, (int)game.navigation_map_size_y, route_query_revision,
        (unsigned)get_navigation_map(src->x.stl.num,src->y.stl.num), (unsigned)get_navigation_map(dst->x.stl.num,dst->y.stl.num),
        tri_a, tri_b, (unsigned)get_triangle_tree_alt(tri_a), (unsigned)get_triangle_tree_alt(tri_b),
        get_triangle_region_id(tri_a), get_triangle_region_id(tri_b));
}

AriadneReturn ariadne_prepare_creature_route_to_target_f(const struct Thing *thing, struct Ariadne *arid,
    const struct Coord3d *srcpos, const struct Coord3d *dstpos, long speed, AriadneRouteFlags flags, const char *func_name)
{
    if ((flags & AridRtF_Physical) &&
        ariadne_worker_route_disconnected(thing,srcpos,dstpos)) {
        log_scav_route_failure(thing,srcpos,dstpos,flags,func_name,"access_index",-1,-1);
        return AridRet_Failed;
    }
    struct Path path;
    long nav_sizexy;
    NAVIDBG(18,"%s: The %s index %d from %3d,%3d to %3d,%3d", func_name, thing_model_name(thing), (int)thing->index,
        (int)srcpos->x.stl.num, (int)srcpos->y.stl.num, (int)dstpos->x.stl.num, (int)dstpos->y.stl.num);
    memset(&path, 0, sizeof(struct Path));
    // Set the required parameters
    const struct Thing *previous_physical = physical_route_creature;
    physical_route_creature = (flags & AridRtF_Physical) ? thing : NULL;
    nav_thing_can_travel_over_lava = creature_can_travel_over_lava(thing);
    if ((flags & AridRtF_NoOwner) != 0 && physical_route_creature == NULL)
        owner_player_navigating = -1;
    else
        owner_player_navigating = thing->owner;
    nav_sizexy = thing_nav_block_sizexy(thing);
    if (nav_sizexy > 0) nav_sizexy--;
    // Find the path
    path_init8_wide_f(&path, srcpos->x.val, srcpos->y.val,
        dstpos->x.val, dstpos->y.val, -2, nav_sizexy, func_name);
    physical_route_creature = previous_physical;
    // Reset globals
    nav_thing_can_travel_over_lava = 0;
    owner_player_navigating = -1;
    // Refine only a route that will actually be executed.
    trajectory_refine_execution_path(thing, &path);
    // Fill the Ariadne struct
    arid->startpos.x.val = srcpos->x.val;
    arid->startpos.y.val = srcpos->y.val;
    arid->startpos.z.val = srcpos->z.val;
    arid->endpos.x.val = dstpos->x.val;
    arid->endpos.y.val = dstpos->y.val;
    arid->endpos.z.val = dstpos->z.val;
    if (path.waypoints_num <= 0) {
        log_scav_route_failure(thing,srcpos,dstpos,flags,func_name,
            route_diagnostic_stage ? route_diagnostic_stage : "no_waypoints", tree_triA, tree_triB);
        NAVIDBG(18,"%s: Cannot find route", func_name);
        arid->total_waypoints = 0;
        arid->stored_waypoints = arid->total_waypoints;
        return AridRet_Failed;
    }
    // Fill total waypoints number
    if (path.waypoints_num < ARID_PATH_WAYPOINTS_COUNT) {
        arid->total_waypoints = path.waypoints_num;
    } else {
        WARNLOG("%s: The %d waypoints is too many - cutting down", func_name,(int)path.waypoints_num);
        arid->total_waypoints = ARID_PATH_WAYPOINTS_COUNT-1;
    }
    // Fill stored waypoints (up to ARID_WAYPOINTS_COUNT)
    if (arid->total_waypoints < ARID_WAYPOINTS_COUNT) {
        arid->stored_waypoints = arid->total_waypoints;
    } else {
        arid->stored_waypoints = ARID_WAYPOINTS_COUNT;
    }
    long i;
    long k;
    k = 0;
    for (i = 0; i < arid->stored_waypoints; i++)
    {
        arid->waypoints[i].x.val = path.waypoints[k].x;
        arid->waypoints[i].y.val = path.waypoints[k].y;
        k++;
    }
    arid->current_waypoint = 0;
    arid->route_flags = flags;
    arid->next_position.x.val = thing->mappos.x.val;
    arid->next_position.y.val = thing->mappos.y.val;
    arid->next_position.z.val = thing->mappos.z.val;
    arid->move_speed = speed;
    return AridRet_OK;
}

/**
 * Prepares creature route from source to destination position, and gives amount of waypoints.
 * @param thing
 * @param srcpos
 * @param dstpos
 * @param flags
 * @param func_name
 * @return
 * @see ariadne_prepare_creature_route_to_target() similar function which stores resulting route in Ariadne struct.
 */
long ariadne_count_waypoints_on_creature_route_to_target_f(const struct Thing *thing,
    const struct Coord3d *srcpos, const struct Coord3d *dstpos, AriadneRouteFlags flags, const char *func_name)
{
    if ((flags & AridRtF_Physical) &&
        ariadne_worker_route_disconnected(thing,srcpos,dstpos)) return 0;
    struct Path path;
    long nav_sizexy;
    NAVIDBG(18,"%s: The %s index %d from %3d,%3d to %3d,%3d", func_name, thing_model_name(thing), (int)thing->index,
        (int)srcpos->x.stl.num, (int)srcpos->y.stl.num, (int)dstpos->x.stl.num, (int)dstpos->y.stl.num);
    memset(&path, 0, sizeof(struct Path));
    // Set the required parameters
    const struct Thing *previous_physical = physical_route_creature;
    physical_route_creature = (flags & AridRtF_Physical) ? thing : NULL;
    nav_thing_can_travel_over_lava = creature_can_travel_over_lava(thing);
    if ((flags & AridRtF_NoOwner) != 0 && physical_route_creature == NULL)
        owner_player_navigating = -1;
    else
        owner_player_navigating = thing->owner;
    nav_sizexy = thing_nav_block_sizexy(thing);
    if (nav_sizexy > 0) nav_sizexy--;
    // Find the path
    path_init8_wide_f(&path, srcpos->x.val, srcpos->y.val,
        dstpos->x.val, dstpos->y.val, -2, nav_sizexy, func_name);
    physical_route_creature = previous_physical;
    // Reset globals
    nav_thing_can_travel_over_lava = 0;
    owner_player_navigating = -1;
    // Note: since this point, the function body should be identical to ariadne_prepare_creature_route_to_target().
    NAVIDBG(19,"%s: Finished, %d waypoints",func_name,(int)path.waypoints_num);
    return path.waypoints_num;
}

long ariadne_position_triangle(const struct Coord3d *pos)
{
    return triangle_findSE8(pos->x.val, pos->y.val);
}

static long measured_route_length(const struct Path *path, const struct Coord3d *srcpos, const struct Coord3d *dstpos)
{
    if (path->waypoints_num <= 0 || path->waypoints_num > ARID_PATH_WAYPOINTS_COUNT)
        return -1;
    long x = srcpos->x.val, y = srcpos->y.val;
    long length = 0;
    for (long i = 0; i < path->waypoints_num; i++)
    {
        long dx = labs(path->waypoints[i].x - x);
        long dy = labs(path->waypoints[i].y - y);
        length += max(max(dx, dy), LbDiagonalLength(dx, dy));
        x = path->waypoints[i].x;
        y = path->waypoints[i].y;
    }
    if (x != dstpos->x.val || y != dstpos->y.val)
        return -1;
    return length;
}

long ariadne_creature_route_length_f(const struct Thing *thing, const struct Coord3d *srcpos,
    const struct Coord3d *dstpos, AriadneRouteFlags flags, const char *func_name)
{
    if ((flags & AridRtF_Physical) &&
        ariadne_worker_route_disconnected(thing,srcpos,dstpos)) return -1;
    struct Path path;
    memset(&path, 0, sizeof(path));
    const long previous_owner = owner_player_navigating;
    const long previous_lava = nav_thing_can_travel_over_lava;
    const struct Thing *previous_physical = physical_route_creature;
    physical_route_creature = (flags & AridRtF_Physical) ? thing : NULL;
    nav_thing_can_travel_over_lava = creature_can_travel_over_lava(thing);
    owner_player_navigating = ((flags & AridRtF_NoOwner) && !physical_route_creature) ? -1 : thing->owner;
    long nav_size = thing_nav_block_sizexy(thing);
    if (nav_size > 0) nav_size--;
    path_init8_wide_f(&path, srcpos->x.val, srcpos->y.val, dstpos->x.val, dstpos->y.val,
        -2, nav_size, func_name);
    physical_route_creature = previous_physical;
    nav_thing_can_travel_over_lava = previous_lava;
    owner_player_navigating = previous_owner;
    return measured_route_length(&path, srcpos, dstpos);
}

AriadneReturn ariadne_invalidate_creature_route(struct Thing *thing)
{
    struct CreatureControl *cctrl;
    struct Ariadne *arid;
    TRACE_THING(thing);
    cctrl = creature_control_get_from_thing(thing);
    arid = &cctrl->arid;
    memset(arid, 0, sizeof(struct Ariadne));
    return AridRet_OK;
}

AriadneReturn ariadne_initialise_creature_route_f(struct Thing *thing, const struct Coord3d *pos, long speed, AriadneRouteFlags flags, const char *func_name)
{
    struct CreatureControl *cctrl;
    struct Ariadne *arid;
    AriadneReturn ret;
    NAVIDBG(18,"%s: Route for %s index %d from %3d,%3d to %3d,%3d", func_name,thing_model_name(thing),(int)thing->index,
        (int)thing->mappos.x.stl.num, (int)thing->mappos.y.stl.num, (int)pos->x.stl.num, (int)pos->y.stl.num);
    TRACE_THING(thing);
    cctrl = creature_control_get_from_thing(thing);
    arid = &cctrl->arid;
    memset(arid, 0, sizeof(struct Ariadne));
    if (ariadne_creature_reached_position(thing, pos))
    {
        ret = ariadne_prepare_creature_route_target_reached(thing, arid, &thing->mappos, pos);
        if (ret != AridRet_OK) {
            NAVIDBG(19,"%s: Failed to reach route from %5d,%5d to %5d,%5d", func_name,
                (int)thing->mappos.x.val,(int)thing->mappos.y.val, (int)pos->x.val,(int)pos->y.val);
            return ret;
        }
    } else
    {
        ret = ariadne_prepare_creature_route_to_target_f(thing, arid, &thing->mappos, pos, speed, flags, func_name);
        if (ret != AridRet_OK) {
            NAVIDBG(19,"%s: Failed to prepare route from %5d,%5d to %5d,%5d", func_name,
                (int)thing->mappos.x.val,(int)thing->mappos.y.val, (int)pos->x.val,(int)pos->y.val);
            return ret;
        }
        ariadne_init_current_waypoint(thing, arid);
    }
    ret = ariadne_init_movement_to_current_waypoint(thing, arid);
    NAVIDBG(19,"%s: Route prepared", func_name);
    return AridRet_OK;
}

AriadneReturn ariadne_creature_get_next_waypoint(struct Thing *thing, struct Ariadne *arid)
{
    struct Coord3d pos;
    // Make sure we didn't exceeded the stored waypoints count
    if (arid->current_waypoint >= arid->stored_waypoints)
    {
        return AridRet_PartOK;
    }
    // Note that the last condition assured us that we
    // won't make overflow by this increase
    arid->current_waypoint++;
    if (arid->current_waypoint != arid->stored_waypoints)
    {
        // Init route to the new current waypoint
        ariadne_init_current_waypoint(thing, arid);
        ariadne_init_movement_to_current_waypoint(thing, arid);
        return AridRet_OK;
    }
    // We've reached the last waypoint
    if (arid->stored_waypoints >= arid->total_waypoints)
    {
        return AridRet_FinalOK;
    }
    pos.x.val = arid->endpos.x.val;
    pos.y.val = arid->endpos.y.val;
    pos.z.val = arid->endpos.z.val;
    NAVIDBG(8,"Route for %s index %d from %3d,%3d to %3d,%3d", thing_model_name(thing),(int)thing->index,
        (int)thing->mappos.x.stl.num, (int)thing->mappos.y.stl.num, (int)pos.x.stl.num, (int)pos.y.stl.num);
    return ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags);
}

TbBool ariadne_creature_reached_waypoint(const struct Thing *thing, const struct Ariadne *arid)
{
    return ariadne_creature_reached_position(thing, &arid->current_waypoint_pos);
}

AriadneReturn ariadne_update_state_manoeuvre_to_position(struct Thing *thing, struct Ariadne *arid)
{
    struct Coord3d pos;
    MapCoord dist;
    long hug_angle;

    if (ariadne_creature_blocked_by_wall_at(thing, &arid->manoeuvre_fixed_position))
    {
        pos.x.val = arid->endpos.x.val;
        pos.y.val = arid->endpos.y.val;
        pos.z.val = arid->endpos.z.val;
        NAVIDBG(8,"Route for %s index %d from %3d,%3d to %3d,%3d", thing_model_name(thing),(int)thing->index,
            (int)thing->mappos.x.stl.num, (int)thing->mappos.y.stl.num, (int)pos.x.stl.num, (int)pos.y.stl.num);
        AriadneReturn aret;
        aret = ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags);
        if (aret != AridRet_OK) {
            return AridRet_PartOK;
        }
    }
    dist = get_2d_distance(&thing->mappos, &arid->current_waypoint_pos);
    if (arid->straight_dist_to_next_waypoint > dist)
        arid->straight_dist_to_next_waypoint = dist;
    if ((thing->mappos.x.val != arid->manoeuvre_fixed_position.x.val)
     || (thing->mappos.y.val != arid->manoeuvre_fixed_position.y.val))
    {
        arid->next_position.x.val = arid->manoeuvre_fixed_position.x.val;
        arid->next_position.y.val = arid->manoeuvre_fixed_position.y.val;
        arid->next_position.z.val = arid->manoeuvre_fixed_position.z.val;
        return AridRet_OK;
    }
    switch (arid->manoeuvre_state)
    {
    case AridUpSStM_StartWallhug:
        return ariadne_init_wallhug(thing, arid, &arid->manoeuvre_requested_position);
    case AridUpSStM_ContinueWallhug:
        hug_angle = ariadne_get_wallhug_angle(thing, arid);
        arid->wallhug_angle = hug_angle;
        arid->next_position.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, hug_angle);
        arid->next_position.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, hug_angle);
        arid->update_state = AridUpSt_Wallhug;
        return AridRet_OK;
    default:
        ERRORLOG("Unknown Manoeuvre state %d",(int)arid->manoeuvre_state);
        break;
    }
    return AridRet_OK;
}

AriadneReturn ariadne_update_state_on_line(struct Thing *thing, struct Ariadne *arid)
{
    long angle;
    long distance;
    NAVIDBG(19,"Starting");
    angle = get_angle_xy_to(&thing->mappos, &arid->current_waypoint_pos);
    distance = get_2d_distance(&thing->mappos, &arid->current_waypoint_pos);
    if ((distance - arid->straight_dist_to_next_waypoint) > 4 * COORD_PER_STL)
    {
        struct Coord3d pos;
        arid->next_position.x.val = thing->mappos.x.val;
        arid->next_position.y.val = thing->mappos.y.val;
        arid->next_position.z.val = thing->mappos.z.val;
        pos.x.val = arid->endpos.x.val;
        pos.y.val = arid->endpos.y.val;
        pos.z.val = arid->endpos.z.val;
        if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags)) {
            return AridRet_PartOK;
        }
    } else
    {
        if (distance <= arid->move_speed)
        {
            arid->next_position.x.val = arid->current_waypoint_pos.x.val;
            arid->next_position.y.val = arid->current_waypoint_pos.y.val;
            arid->next_position.z.val = arid->current_waypoint_pos.z.val;
        }
        else
        {
            arid->next_position.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, angle);
            arid->next_position.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, angle);
            arid->next_position.z.val = get_thing_height_at(thing, &arid->next_position);
        }
    }
    if (arid->straight_dist_to_next_waypoint > distance) {
        arid->straight_dist_to_next_waypoint = distance;
    }
    if (ariadne_creature_blocked_by_wall_at(thing, &arid->next_position))
    {
        if ( arid->may_need_reroute )
        {
            struct Coord3d pos;
            pos.x.val = arid->endpos.x.val;
            pos.y.val = arid->endpos.y.val;
            pos.z.val = arid->endpos.z.val;
            if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags)) {
                return AridRet_PartOK;
            }
        }
        else
        {
            unsigned long blk_flags;
            blk_flags = ariadne_get_blocked_flags(thing, &arid->next_position);
            if (!blocked_by_door_at(thing, &arid->next_position, blk_flags))
            {
                struct Coord3d pos;
                ariadne_push_position_against_wall(thing, &arid->next_position, &pos);
                arid->update_state = AridUpSt_Manoeuvre;
                arid->manoeuvre_state = AridUpSStM_StartWallhug;
                arid->manoeuvre_fixed_position.x.val = pos.x.val;
                arid->manoeuvre_fixed_position.y.val = pos.y.val;
                arid->manoeuvre_fixed_position.z.val = pos.z.val;
                arid->manoeuvre_requested_position.x.val = arid->next_position.x.val;
                arid->manoeuvre_requested_position.y.val = arid->next_position.y.val;
                arid->manoeuvre_requested_position.z.val = arid->next_position.z.val;
                arid->next_position.x.val = pos.x.val;
                arid->next_position.y.val = pos.y.val;
                arid->next_position.z.val = pos.z.val;
            }
        }
    }
    return AridRet_OK;
}

static TbBool ariadne_check_forward_for_wallhug_gap(struct Thing *thing, struct Ariadne *arid, struct Coord3d *pos, long hug_angle)
{
    struct Coord3d nav_boundry_pos;
    struct Coord3d potentional_next_pos_3d;
    struct Coord3d original_mappos;

    long nav_radius = thing_nav_sizexy(thing) / 2;

    TbBool isOk = false;
    switch (hug_angle)
    {
    case ANGLE_NORTH:
        if ((int)((pos->y.val - nav_radius) & 0xFFFFFF00) < (int)((thing->mappos.y.val - nav_radius) & 0xFFFFFF00))
        {
            nav_boundry_pos.x.val = pos->x.val;
            nav_boundry_pos.y.val = subtile_coord((thing->mappos.y.val - nav_radius) >> 8, 0) + nav_radius;
            isOk = true;
        }
        break;
    case ANGLE_SOUTH:
        if ((int)((nav_radius + pos->y.val) & 0xFFFFFF00) > (int)((nav_radius + thing->mappos.y.val) & 0xFFFFFF00))
        {
            nav_boundry_pos.x.val = pos->x.val;
            nav_boundry_pos.y.val = subtile_coord((nav_radius + thing->mappos.y.val) >> 8, COORD_PER_STL - 1) - nav_radius;
            isOk = true;
        }
        break;
    case ANGLE_WEST:
        if ((int)((pos->x.val - nav_radius) & 0xFFFFFF00) < (int)((thing->mappos.x.val - nav_radius) & 0xFFFFFF00))
        {
            nav_boundry_pos.y.val = pos->y.val;
            nav_boundry_pos.x.val = subtile_coord((thing->mappos.x.val - nav_radius) >> 8, 0) + nav_radius;
            isOk = true;
        }
        break;
    case ANGLE_EAST:
        if ((int)((nav_radius + pos->x.val) & 0xFFFFFF00) > (int)((nav_radius + thing->mappos.x.val) & 0xFFFFFF00))
        {
            nav_boundry_pos.y.val = pos->y.val;
            nav_boundry_pos.x.val = subtile_coord((nav_radius + thing->mappos.x.val) >> 8, COORD_PER_STL - 1) - nav_radius;
            isOk = true;
        }
        break;
    default:
        return 0;
    }
    if (!isOk)
        return 0;

    char angle_offset;

    if (arid->hug_side == WallhugPreference_Right)
        angle_offset = -1;
    else if (arid->hug_side == WallhugPreference_Left)
        angle_offset = 1;
    else
        return 0;

    long quadrant = DEGREES_90 * ((angle_to_quadrant(hug_angle) + angle_offset) & 3);

    potentional_next_pos_3d.x.val = move_coord_with_angle_x(thing->mappos.x.val, arid->move_speed, quadrant);
    potentional_next_pos_3d.y.val = move_coord_with_angle_y(thing->mappos.y.val, arid->move_speed, quadrant);
    potentional_next_pos_3d.z.val = get_floor_height_under_thing_at(thing, &thing->mappos);

    thing->mappos.z.val = potentional_next_pos_3d.z.val;
    TbBool cant_move_to_pos_directly = creature_cannot_move_directly_to(thing, &potentional_next_pos_3d);

    if (cant_move_to_pos_directly)
    {
        original_mappos = thing->mappos;
        thing->mappos = nav_boundry_pos;

        thing->mappos.z.val = get_thing_height_at(thing, &thing->mappos);

        potentional_next_pos_3d.x.val = move_coord_with_angle_x(thing->mappos.x.val, arid->move_speed, quadrant);
        potentional_next_pos_3d.y.val = move_coord_with_angle_y(thing->mappos.y.val, arid->move_speed, quadrant);
        potentional_next_pos_3d.z.val = get_floor_height_under_thing_at(thing, &thing->mappos);
        thing->mappos.z.val = potentional_next_pos_3d.z.val;
        cant_move_to_pos_directly = creature_cannot_move_directly_to(thing, &potentional_next_pos_3d);

        thing->mappos = original_mappos;

        if (cant_move_to_pos_directly)
        {
            return false;
        }
        *pos = nav_boundry_pos;
        return true;
    }
    return false;
}

TbBool ariadne_creature_on_circular_hug(const struct Thing *thing, const struct Ariadne *arid)
{
    long src_x;
    long src_y;
    long dst_x;
    long dst_y;
    dst_x = arid->previous_position.x.val;
    src_x = thing->mappos.x.val;
    dst_y = arid->previous_position.y.val;
    src_y = thing->mappos.y.val;
    if (dst_x == src_x)
    {
      if ((dst_y >= src_y) && (arid->next_position.y.val >= dst_y)) {
          return true;
      }
      if ((dst_y <= src_y) && (arid->next_position.y.val <= dst_y)) {
          return true;
      }
      return false;
    }
    if (dst_y == src_y)
    {
        if ((dst_x >= src_x) && (arid->next_position.x.val >= dst_x)) {
              return true;
        }
        if ((dst_x <= src_x) && (arid->next_position.x.val <= dst_x)) {
            return true;
        }
    }
    return false;
}

AriadneReturn ariadne_update_state_wallhug(struct Thing *thing, struct Ariadne *arid)
{
    MapCoordDelta distance;
    NAVIDBG(18,"Route for %s index %d from %3d,%3d to %3d,%3d", thing_model_name(thing),(int)thing->index,
        (int)thing->mappos.x.val, (int)thing->mappos.y.val, (int)arid->current_waypoint_pos.x.val, (int)arid->current_waypoint_pos.y.val);
    distance = get_2d_distance(&thing->mappos, &arid->current_waypoint_pos);
    if ((distance - arid->straight_dist_to_next_waypoint) > 4 * COORD_PER_STL)
    {
        struct Coord3d pos;
        arid->next_position.x.val = thing->mappos.x.val;
        arid->next_position.y.val = thing->mappos.y.val;
        arid->next_position.z.val = thing->mappos.z.val;
        pos.x.val = arid->endpos.x.val;
        pos.y.val = arid->endpos.y.val;
        pos.z.val = arid->endpos.z.val;
        if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags)) {
            return AridRet_PartOK;
        }
        return AridRet_OK;
    }
    if (distance <= arid->move_speed)
    {
        arid->next_position.x.val = arid->current_waypoint_pos.x.val;
        arid->next_position.y.val = arid->current_waypoint_pos.y.val;
        arid->next_position.z.val = arid->current_waypoint_pos.z.val;
        if (ariadne_creature_blocked_by_wall_at(thing, &arid->next_position))
        {
            if ( arid->may_need_reroute )
            {
                struct Coord3d pos;
                pos.x.val = arid->endpos.x.val;
                pos.y.val = arid->endpos.y.val;
                pos.z.val = arid->endpos.z.val;
                if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags)) {
                    return AridRet_PartOK;
                }
            }
            else
            {
                struct Coord3d pos;
                ariadne_push_position_against_wall(thing, &arid->next_position, &pos);
                arid->update_state = AridUpSt_Manoeuvre;
                arid->manoeuvre_state = AridUpSStM_StartWallhug;
                arid->manoeuvre_fixed_position.x.val = pos.x.val;
                arid->manoeuvre_fixed_position.y.val = pos.y.val;
                arid->manoeuvre_fixed_position.z.val = pos.z.val;
                arid->manoeuvre_requested_position.x.val = arid->next_position.x.val;
                arid->manoeuvre_requested_position.y.val = arid->next_position.y.val;
                arid->manoeuvre_requested_position.z.val = arid->next_position.z.val;
                arid->next_position.x.val = pos.x.val;
                arid->next_position.y.val = pos.y.val;
                arid->next_position.z.val = pos.z.val;
            }
        }
    } else
    if (thing->move_angle_xy == arid->wallhug_angle)
    {
        if ((thing->mappos.x.val != arid->next_position.x.val) || (arid->next_position.y.val != thing->mappos.y.val))
        {
            ariadne_init_movement_to_current_waypoint(thing, arid);
            return 0;
        }
        if (distance < arid->straight_dist_to_next_waypoint)
        {
            if (ariadne_creature_can_continue_direct_line_to_waypoint(thing, arid, arid->move_speed)) {
                if (ariadne_init_movement_to_current_waypoint(thing, arid) < 1) {
                    return AridRet_PartOK;
                }
                return AridRet_OK;
            }
            arid->straight_dist_to_next_waypoint = distance;
        }
        long hug_angle;
        hug_angle = ariadne_get_wallhug_angle(thing, arid);
        if (hug_angle == -1)
        {
            ariadne_init_movement_to_current_waypoint(thing, arid);
            return AridRet_OK;
        }
        if (hug_angle != thing->move_angle_xy)
        {
            struct Coord3d pos;
            pos.x.val = arid->endpos.x.val;
            pos.y.val = arid->endpos.y.val;
            pos.z.val = arid->endpos.z.val;
            if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags) == AridRet_OK) {
                return AridRet_OK;
            }
        }
        arid->next_position.x.val = thing->mappos.x.val + distance_with_angle_to_coord_x(arid->move_speed, hug_angle);
        arid->next_position.y.val = thing->mappos.y.val + distance_with_angle_to_coord_y(arid->move_speed, hug_angle);
        arid->next_position.z.val = get_thing_height_at(thing, &arid->next_position);
        if ((thing->move_angle_xy == hug_angle) && ariadne_check_forward_for_wallhug_gap(thing, arid, &arid->next_position, hug_angle))
        {
            arid->update_state = AridUpSt_Manoeuvre;
            arid->manoeuvre_state = AridUpSStM_ContinueWallhug;
            arid->manoeuvre_fixed_position.x.val = arid->next_position.x.val;
            arid->manoeuvre_fixed_position.y.val = arid->next_position.y.val;
            arid->manoeuvre_fixed_position.z.val = arid->next_position.z.val;
            return AridRet_OK;
        }
        arid->wallhug_angle = hug_angle;
        if (ariadne_creature_on_circular_hug(thing, arid))
        {
            struct Coord3d pos;
            arid->next_position.x.val = thing->mappos.x.val;
            arid->next_position.y.val = thing->mappos.y.val;
            arid->next_position.z.val = thing->mappos.z.val;
            pos.x.val = arid->endpos.x.val;
            pos.y.val = arid->endpos.y.val;
            pos.z.val = arid->endpos.z.val;
            if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags) >= 1) {
                return 3;
            }
            return AridRet_OK;
        }
        if (ariadne_creature_blocked_by_wall_at(thing, &arid->next_position))
        {
            if (!arid->may_need_reroute)
            {
                struct Coord3d pos;
                ariadne_push_position_against_wall(thing, &arid->next_position, &pos);
                arid->update_state = AridUpSt_Manoeuvre;
                arid->manoeuvre_state = AridUpSStM_ContinueWallhug;
                arid->manoeuvre_fixed_position.x.val = pos.x.val;
                arid->manoeuvre_fixed_position.y.val = pos.y.val;
                arid->manoeuvre_fixed_position.z.val = pos.z.val;
                arid->manoeuvre_requested_position.x.val = arid->next_position.x.val;
                arid->manoeuvre_requested_position.y.val = arid->next_position.y.val;
                arid->manoeuvre_requested_position.z.val = arid->next_position.z.val;
                arid->next_position.x.val = pos.x.val;
                arid->next_position.y.val = pos.y.val;
                arid->next_position.z.val = pos.z.val;
                return AridRet_OK;
            }
            struct Coord3d pos;
            pos.x.val = arid->endpos.x.val;
            pos.y.val = arid->endpos.y.val;
            pos.z.val = arid->endpos.z.val;
            if (ariadne_initialise_creature_route(thing, &pos, arid->move_speed, arid->route_flags)) {
                return 3;
            }
            return AridRet_OK;
          }
    }
    return AridRet_OK;
}

//TODO investigate when we get same coords
AriadneReturn ariadne_get_next_position_for_route(struct Thing *thing, struct Coord3d *finalpos, long speed, struct Coord3d *nextpos, AriadneRouteFlags flags)
{
    struct CreatureControl *cctrl;
    struct Ariadne *arid;
    AriadneReturn result;
    AriadneReturn aret;
    NAVIDBG(18,"Route for %s index %d from %3d,%3d to %3d,%3d", thing_model_name(thing),(int)thing->index,
        (int)thing->mappos.x.stl.num, (int)thing->mappos.y.stl.num, (int)finalpos->x.stl.num, (int)finalpos->y.stl.num);
    cctrl = creature_control_get_from_thing(thing);
    arid = &cctrl->arid;
    arid->wallhug_active = WallhugActive_Off;
    if ((finalpos->x.val != arid->endpos.x.val)
     || (finalpos->y.val != arid->endpos.y.val)
     || (arid->move_speed != speed))
    {
        aret = ariadne_initialise_creature_route(thing, finalpos, speed, flags);
        if (aret != AridRet_OK) {
            return AridRet_Failed;
        }
        arid->move_speed = speed;
        if (arid->wallhug_active)
        {
            nextpos->x.val = arid->next_position.x.val;
            nextpos->y.val = arid->next_position.y.val;
            nextpos->z.val = arid->next_position.z.val;
            return AridRet_OK;
        }
    }
    if (ariadne_creature_reached_waypoint(thing,arid))
    {
        aret = ariadne_creature_get_next_waypoint(thing,arid);
        if (aret == AridRet_FinalOK)
        {
            arid->endpos.x.val = 0;
            arid->endpos.y.val = 0;
            arid->endpos.z.val = 0;
            nextpos->x.val = thing->mappos.x.val;
            nextpos->y.val = thing->mappos.y.val;
            nextpos->z.val = thing->mappos.z.val;
            return AridRet_FinalOK;
        } else
        if (aret == AridRet_OK)
        {
            ariadne_init_movement_to_current_waypoint(thing, arid);
        } else
        {
            aret = ariadne_initialise_creature_route(thing, finalpos, speed, flags);
            if (aret != AridRet_OK) {
                return AridRet_PartOK;
            }
        }
    }
    switch (arid->update_state)
    {
    case AridUpSt_OnLine:
        result = ariadne_update_state_on_line(thing, arid);
        nextpos->x.val = arid->next_position.x.val;
        nextpos->y.val = arid->next_position.y.val;
        nextpos->z.val = arid->next_position.z.val;
        break;
    case AridUpSt_Wallhug:
        result = ariadne_update_state_wallhug(thing, arid);
        nextpos->x.val = arid->next_position.x.val;
        nextpos->y.val = arid->next_position.y.val;
        nextpos->z.val = arid->next_position.z.val;
        break;
    case AridUpSt_Manoeuvre:
        result = ariadne_update_state_manoeuvre_to_position(thing, arid);
        nextpos->x.val = arid->next_position.x.val;
        nextpos->y.val = arid->next_position.y.val;
        nextpos->z.val = arid->next_position.z.val;
        break;
    default:
        result = AridRet_PartOK;
        break;
    }
    if (result != AridRet_OK)
    {
        WARNDBG(3, "Update state %d returned %d", (int)arid->update_state, (int)result);
    }
    return result;
}

/** Initializes creature to start moving towards given position.
 *  Hero Gates can be used by the creature to shorten distance.
 * @param thing The creature thing to be moved.
 * @param finalpos Final position coordinates.
 * @param nextpos Next step coordinates.
 * @param speed
 * @param flags
 * @return
 */
AriadneReturn creature_follow_route_to_using_gates(struct Thing *thing, struct Coord3d *finalpos, struct Coord3d *nextpos, long speed, AriadneRouteFlags flags)
{
    SYNCDBG(18,"Starting");
    if (game.map_changed_for_navigation)
    {
        struct CreatureControl *cctrl;
        cctrl = creature_control_get_from_thing(thing);
        cctrl->arid.may_need_reroute = 1;
    }
    return ariadne_get_next_position_for_route(thing, finalpos, speed, nextpos, flags);
}

/**
 * Initializes Path structure with path data to travel between given coordinates.
 * Note that it works a bit different than in original DK - makes more error checks.
 *
 * @param path Target Path structure.
 * @param start_x Starting point coordinate.
 * @param start_y Starting point coordinate.
 * @param end_x Destination point coordinate.
 * @param end_y Destination point coordinate.
 * @param subroute Random factor for determining position within route, or negative special value.
 * @param nav_size
 */
void path_init8_wide_f(struct Path *path, long start_x, long start_y, long end_x, long end_y,
    long subroute, unsigned char nav_size, const char *func_name)
{
    int32_t route_dist;
    NAVIDBG(9,"%s: Path from %5ld,%5ld to %5ld,%5ld on turn %u", func_name, start_x, start_y, end_x, end_y, get_gameturn());
    if (subroute == -1)
      WARNLOG("%s: implement random externally", func_name);
    path->start.x = start_x;
    path->start.y = start_y;
    path->finish.x = end_x;
    path->finish.y = end_y;
    path->waypoints_num = 0;
    route_diagnostic_stage = "no_waypoints";
    tree_Ax8 = start_x;
    tree_Ay8 = start_y;
    tree_Bx8 = end_x;
    tree_By8 = end_y;
    tree_routelen = -1;
    tree_triA = triangle_findSE8(start_x, start_y);
    tree_triB = triangle_findSE8(end_x, end_y);
    if ((tree_triA == -1) || (tree_triB == -1))
    {
        route_diagnostic_stage = "triangle_not_found";
        ERRORLOG("%s: Boundary triangle not found: %ld -> %ld.", func_name,tree_triA,tree_triB);
        return;
    }
    NAVIDBG(19,"%s: prepared triangles %ld -> %ld", func_name,tree_triA,tree_triB);
    if (!regions_connected(tree_triA, tree_triB))
    {
        route_diagnostic_stage = "regions_disconnected";
        NAVIDBG(9,"%s: Regions not connected, cannot trace a path.", func_name);
        return;
    }
    NAVIDBG(19,"%s: regions connected", func_name);
    if (physical_route_creature != NULL)
    {
        NavColour dest = get_triangle_tree_alt(tree_triB);
        if (!physical_triangle_door_allowed(tree_triB)) {
            route_diagnostic_stage = "destination_door";
            return;
        }
        if ((dest & NAVMAP_UNSAFE_SURFACE) && !nav_thing_can_travel_over_lava) {
            route_diagnostic_stage = "destination_lava";
            return;
        }
    }
    edgelen_init();
    {
        int creature_radius;
        creature_radius = nav_size + 1;
        if ((creature_radius < CreatureRadius_Small) || (creature_radius > CreatureRadius_Large))
        {
            route_diagnostic_stage = "radius_out_of_range";
            ERRORLOG("%s: only radius 1..3 allowed, got %d", func_name,creature_radius);
            return;
        }
        EdgeFit = RadiusEdgeFit[creature_radius];
    }
    tree_altA = get_triangle_tree_alt(tree_triA);
    tree_altB = get_triangle_tree_alt(tree_triB);
    if (subroute == -2)
    {
        tree_routelen = ma_triangle_route_impl(tree_triA, tree_triB, &tree_routecost, nav_size + 1);
        NAVIDBG(19,"%s: route=%ld", func_name, tree_routelen);
        if (tree_routelen != -1)
        {
            path->waypoints_num = route_to_path(start_x, start_y, end_x, end_y, tree_route, tree_routelen, path, &route_dist);
            path_out_a_bit(path, tree_route);
            if (path->waypoints_num <= 0) route_diagnostic_stage = "funnel_no_waypoints";
        }
    } else
    {
        gate_navigator_init8(&ap_GPathway, start_x, start_y, end_x, end_y, 4096, nav_size);
        route_through_gates(&ap_GPathway, path, subroute);
    }
    if (path->waypoints_num > 0) {
        NAVIDBG(9,"%s: Finished with %3ld waypoints, start: (%d,%d), (%d,%d), (%d,%d), (%d,%d), (%d,%d), (%d,%d), (%d,%d), (%d,%d), (%d,%d)",
            func_name,(long)path->waypoints_num,
            (int)path->waypoints[0].x,(int)path->waypoints[0].y,
            (int)path->waypoints[1].x,(int)path->waypoints[1].y,
            (int)path->waypoints[2].x,(int)path->waypoints[2].y,
            (int)path->waypoints[3].x,(int)path->waypoints[3].y,
            (int)path->waypoints[4].x,(int)path->waypoints[4].y,
            (int)path->waypoints[5].x,(int)path->waypoints[5].y,
            (int)path->waypoints[6].x,(int)path->waypoints[6].y,
            (int)path->waypoints[7].x,(int)path->waypoints[7].y,
            (int)path->waypoints[8].x,(int)path->waypoints[8].y);
    } else {
        NAVIDBG(9,"%s: Finished with %3ld waypoints", func_name,(long)path->waypoints_num);
    }
}

/**
 * Changes path level to 3 or 4.
 *
 * @param pt_tri
 * @param pt_cor
 * @return Returns resulted level (3 or 4), or non-positive value on error.
 */
long make_3or4point(int32_t *pt_tri, int32_t *pt_cor)
{
    long initial_loop_result;
    long final_loop_result;
    long n;
    do
    {
        initial_loop_result = point_loop(*pt_tri, *pt_cor);
        if (initial_loop_result == 3)
          return 3;
        n = reduce_point(pt_tri, pt_cor);
        if (n == 3)
          return 3;
        if (n < 0)
          return -1;
        final_loop_result = point_loop(*pt_tri, *pt_cor);
        if (final_loop_result == n)
        {
            if ((n == 3) || (n == 4))
              break;
        }
        if ((final_loop_result != n) || (final_loop_result >= initial_loop_result))
        {
            ERRORLOG("bad state, l0:%02ld n:%02ld l1:%02ld", initial_loop_result, n, final_loop_result);
            return -1;
        }
    } while (n > 4);
    return n;
}

static long delete_quad_point(long tri1_id, long cor1_id)
{
    struct Triangle *tri1;
    tri1 = &Triangles[tri1_id];
    long del_pt_id;
    del_pt_id = tri1->points[cor1_id];
    long cor2_id;
    long cor3_id;
    long cor4_id;
    long tri2_id;
    long tri3_id;
    long tri4_id;

    tri2_id = tri1->tags[cor1_id];
    cor2_id = link_find(tri2_id, tri1_id);
    cor2_id = MOD3[cor2_id+1];
    struct Triangle *tri2;
    tri2 = &Triangles[tri2_id];

    tri3_id = tri2->tags[cor2_id];
    cor3_id = link_find(tri3_id, tri2_id);
    cor3_id = MOD3[cor3_id+1];
    struct Triangle *tri3;
    tri3 = &Triangles[tri3_id];

    tri4_id = tri3->tags[cor3_id];
    cor4_id = link_find(tri4_id, tri3_id);
    cor4_id = MOD3[cor4_id+1];
    struct Triangle *tri4;
    tri4 = &Triangles[tri4_id];

    if (tri4->tags[cor4_id] != tri1_id) {
        return false;
    }

    int nreg;
    long tri5_id;
    long tri6_id;
    long cor5_id;
    long cor6_id;

    int ptA_cor;
    int ptB_cor;
    int ptC_cor;
    int ptD_cor;
    ptA_cor = tri1->points[MOD3[cor1_id+1]];
    ptB_cor = tri3->points[MOD3[cor3_id+1]];

    int diff_ax;
    int diff_ay;
    diff_ax = ari_Points[ptA_cor].x - ari_Points[ptB_cor].x;
    diff_ay = ari_Points[ptA_cor].y - ari_Points[ptB_cor].y;
    ptC_cor = tri3->points[MOD3[cor3_id+2]];
    int diff_bx;
    int diff_by;
    diff_bx = ari_Points[ptC_cor].x - ari_Points[ptB_cor].x;
    diff_by = ari_Points[ptC_cor].y - ari_Points[ptB_cor].y;

    ptD_cor = tri1->points[MOD3[cor1_id + 2]];
    int diff_cx;
    int diff_cy;
    diff_cx = ari_Points[ptD_cor].x - ari_Points[ptB_cor].x;
    diff_cy = ari_Points[ptD_cor].y - ari_Points[ptB_cor].y;

    if ((LbCompareMultiplications(diff_ay, diff_bx, diff_ax, diff_by) >= 0) ||
        (LbCompareMultiplications(diff_ay, diff_cx, diff_ax, diff_cy) <= 0))
    {
        tri5_id = tri2->tags[MOD3[cor2_id+1]];
        cor5_id = link_find(tri5_id, tri2_id);
        struct Triangle *tri5;
        tri5 = &Triangles[tri5_id];
        tri1->points[cor1_id] = tri2->points[MOD3[cor2_id+1]];
        tri1->tags[cor1_id] = tri5_id;
        tri5->tags[cor5_id] = tri1_id;

        tri6_id = tri4->tags[MOD3[cor4_id+1]];
        cor6_id = link_find(tri6_id, tri4_id);
        struct Triangle *tri6;
        tri6 = &Triangles[tri6_id];
        tri3->points[cor3_id] = tri4->points[MOD3[cor4_id+1]];
        tri3->tags[cor3_id] = tri6_id;
        tri6->tags[cor6_id] = tri3_id;

        tri1->tags[MOD3[cor1_id+2]] = tri3_id;
        tri3->tags[MOD3[cor3_id+2]] = tri1_id;

        nreg = get_triangle_region_id(tri2_id);
        if (nreg > 0) {
            region_unset(tri2_id, nreg);
        }
        nreg = get_triangle_region_id(tri4_id);
        if (nreg > 0) {
            region_unset(tri4_id, nreg);
        }
        tri_dispose(tri2_id);
        tri_dispose(tri4_id);
        edgelen_set(tri1_id);
        edgelen_set(tri3_id);
    }
    else
    {
        tri5_id = tri3->tags[MOD3[cor3_id+1]];
        cor5_id = link_find(tri5_id, tri3_id);
        struct Triangle *tri5;
        tri5 = &Triangles[tri5_id];
        tri2->points[cor2_id] = ptB_cor;
        tri2->tags[cor2_id] = tri5_id;
        tri5->tags[cor5_id] = tri2_id;

        tri6_id = tri1->tags[MOD3[cor1_id+1]];
        cor6_id = link_find(tri6_id, tri1_id);
        struct Triangle *tri6;
        tri6 = &Triangles[tri6_id];
        tri4->points[cor4_id] = tri1->points[MOD3[cor1_id+1]];
        tri4->tags[cor4_id] = tri6_id;
        tri6->tags[cor6_id] = tri4_id;

        tri2->tags[MOD3[cor2_id+2]] = tri4_id;
        tri4->tags[MOD3[cor4_id+2]] = tri2_id;

        nreg = get_triangle_region_id(tri3_id);
        if (nreg > 0) {
            region_unset(tri3_id, nreg);
        }
        nreg = get_triangle_region_id(tri1_id);
        if (nreg > 0) {
            region_unset(tri1_id, nreg);
        }
        tri_dispose(tri3_id);
        tri_dispose(tri1_id);
        edgelen_set(tri2_id);
        edgelen_set(tri4_id);
    }
    point_dispose(del_pt_id);
    return 1;
}

static long delete_triangle_point(long tri1_id, long cor1_id)
{
    struct Triangle *tri1;
    tri1 = &Triangles[tri1_id];
    long del_pt_id;
    del_pt_id = tri1->points[cor1_id];

    int tri2_id;
    tri2_id = tri1->tags[cor1_id];
    if (tri2_id == -1) {
        return false;
    }
    int cor2_id;
    cor2_id = link_find(tri2_id, tri1_id);
    cor2_id = MOD3[cor2_id + 1];
    struct Triangle *tri2;
    tri2 = &Triangles[tri2_id];

    long tri3_id;
    tri3_id = tri2->tags[cor2_id];
    if (tri3_id == -1) {
      return false;
    }
    int cor3_id;
    cor3_id = link_find(tri3_id, tri2_id);
    cor3_id = MOD3[cor3_id+1];
    struct Triangle *tri3;
    tri3 = &Triangles[tri3_id];

    if (tri3->tags[cor3_id] != tri1_id) {
      return false;
    }
    int cor4_id;
    int cor5_id;
    cor4_id = tri2->tags[MOD3[cor2_id+1]];
    cor5_id = tri3->tags[MOD3[cor3_id+1]];
    int tri4_id;
    int tri5_id;
    tri4_id = link_find(cor4_id, tri2_id);
    tri5_id = link_find(cor5_id, tri3_id);
    tri1->points[cor1_id] = tri2->points[MOD3[cor2_id+1]];
    tri1->tags[cor1_id] = cor4_id;
    tri1->tags[MOD3[cor1_id+2]] = cor5_id;
    Triangles[cor4_id].tags[tri4_id] = tri1_id;
    Triangles[cor5_id].tags[tri5_id] = tri1_id;
    int nreg;
    nreg = get_triangle_region_id(tri2_id);
    if (nreg > 0)
    {
        region_unset(tri2_id, nreg);
    }
    nreg = get_triangle_region_id(tri3_id);
    if (nreg > 0)
    {
        region_unset(tri3_id, nreg);
    }
    tri_dispose(tri2_id);
    tri_dispose(tri3_id);
    edgelen_set(tri1_id);
    point_dispose(del_pt_id);
    return true;
}

TbBool delete_point(long pt_tri, long pt_cor)
{
    long n;
    int32_t ntri;
    int32_t ncor;
    ntri = pt_tri;
    ncor = pt_cor;
    n = make_3or4point(&ntri, &ncor);
    if (n <= 0)
    {
        ERRORLOG("make_3or4point failure");
        return false;
    }
    if (n == 4)
    {
        if (!delete_quad_point(ntri, ncor))
        {
          ERRORLOG("variant 4 fails");
          return false;
        }
    } else
    {
        if (!delete_triangle_point(ntri, ncor))
        {
          ERRORLOG("variant 3 fails");
          return false;
        }
    }
    return true;
}

long tri_split3(long btri_id, long pt_x, long pt_y)
{
    NAVIDBG(19,"Starting");
    struct Triangle *btri;
    struct Triangle *tri1;
    struct Triangle *tri2;
    long new_triangle1_id;
    long new_triangle2_id;
    new_triangle1_id = tri_new();
    if (new_triangle1_id < 0) {
        return -1;
    }
    new_triangle2_id = tri_new();
    if (new_triangle2_id < 0) {
        tri_dispose(new_triangle1_id);
        return -1;
    }
    btri = &Triangles[btri_id];
    tri1 = &Triangles[new_triangle1_id];
    tri2 = &Triangles[new_triangle2_id];
    memcpy(tri1,btri,sizeof(struct Triangle));
    memcpy(tri2,btri,sizeof(struct Triangle));
    long pt_id;
    pt_id = point_set_new_or_reuse(pt_x, pt_y);
    //pt_id = point_new(); // from before point_set_new_or_reuse()
    if (pt_id < 0) {
        tri_dispose(new_triangle1_id);
        tri_dispose(new_triangle2_id);
        return -1;
    }
    //point_set(pt_id, pt_x, pt_y); // from before point_set_new_or_reuse()
    btri->points[2] = pt_id;
    tri1->points[0] = pt_id;
    tri2->points[1] = pt_id;
    btri->tags[1] = new_triangle1_id;
    btri->tags[2] = new_triangle2_id;
    btri->navigation_flags |= 0x06;
    btri->navigation_flags &= 0x0F;
    tri1->tags[0] = btri_id;
    tri1->tags[2] = new_triangle2_id;
    tri1->navigation_flags |= 0x05;
    tri1->navigation_flags &= 0x17;
    tri2->tags[0] = btri_id;
    tri2->tags[1] = new_triangle1_id;
    tri2->navigation_flags |= 0x03;
    tri2->navigation_flags &= 0x27;

    long ttri_id;
    long ltri_id;
    ttri_id = tri1->tags[1];
    if (ttri_id != -1)
    {
        ltri_id = link_find(ttri_id, btri_id);
        if (ltri_id >= 0) {
            Triangles[ttri_id].tags[ltri_id] = new_triangle1_id;
        } else {
            ERRORLOG("A not found");
        }
    }
    ttri_id = tri2->tags[2];
    if (ttri_id != -1)
    {
        ltri_id = link_find(ttri_id, btri_id);
        if (ltri_id >= 0) {
            Triangles[ttri_id].tags[ltri_id] = new_triangle2_id;
        } else {
            ERRORLOG("B not found");
        }
    }
    long reg_id;
    reg_id = get_triangle_region_id(btri_id);
    if (reg_id > 0) {
        region_unset(btri_id, reg_id);
    }
    tri1->region_and_edgelen = 0;
    tri2->region_and_edgelen = 0;
    edgelen_set(btri_id);
    edgelen_set(new_triangle1_id);
    edgelen_set(new_triangle2_id);
    return pt_id;
}

long tri_split2(long tri_id1, long cor_id1, long pt_x, long pt_y, long pt_id1)
{
    long tri_id2;
    tri_id2 = tri_new();
    if (tri_id2 < 0) {
        return -1;
    }
    struct Triangle *tri1;
    struct Triangle *tri2;
    tri1 = &Triangles[tri_id1];
    tri2 = &Triangles[tri_id2];
    memcpy(tri2, tri1, sizeof(struct Triangle));
    long cor_id2;
    long reg_id1;
    cor_id2 = MOD3[cor_id1 + 1];
    tri1->points[cor_id2] = pt_id1;
    tri2->points[cor_id1] = pt_id1;
    tri1->tags[cor_id2] = tri_id2;
    tri1->navigation_flags |= (1 << cor_id2);
    tri1->navigation_flags &= ~(1 << (cor_id2 + 3));
    long tri_id3;
    tri_id3 = MOD3[cor_id1 + 2];
    tri2->tags[tri_id3] = tri_id1;
    tri2->navigation_flags |= (1 << tri_id3);
    tri2->navigation_flags &= ~(1 << (tri_id3 + 3));
    long tri_id4;
    tri_id3 = tri2->tags[cor_id2];
    if (tri_id3 != -1)
    {
        tri_id4 = link_find(tri_id3, tri_id1);
        if (tri_id4 == -1) {
            ERRORLOG("A not found");
        }
        Triangles[tri_id3].tags[tri_id4] = tri_id2;
    }
    reg_id1 = get_triangle_region_id(tri_id1);
    if (reg_id1 > 0) {
        region_unset(tri_id1, reg_id1);
    }
    tri2->region_and_edgelen = 0;
    edgelen_set(tri_id1);
    edgelen_set(tri_id2);
    return tri_id2;
}

long edge_split(long ntri, long ncor, long pt_x, long pt_y)
{
    long pt_idx;
    long ntr2;
    long ncr2;
    long tri_sp1;
    long tri_sp2;
    NAVIDBG(19,"Starting");
    // Create and fill new point
    pt_idx = point_set_new_or_reuse(pt_x, pt_y);
    //pt_idx = point_new(); // from before point_set_new_or_reuse()
    if (pt_idx < 0) {
        return -1;
    }
    //point_set(pt_idx, pt_x, pt_y); // from before point_set_new_or_reuse()
    // Find second ntri and ncor
    ntr2 = Triangles[ntri].tags[ncor];
    ncr2 = link_find(ntr2, ntri);
    if (ncr2 < 0) {
        point_dispose(pt_idx);
        return -1;
    }
    // Do the splitting
    tri_sp1 = tri_split2(ntri, ncor, pt_x, pt_y, pt_idx);
    tri_sp2 = tri_split2(ntr2, ncr2, pt_x, pt_y, pt_idx);
    Triangles[ntr2].tags[ncr2] = tri_sp1;
    Triangles[ntri].tags[ncor] = tri_sp2;
    return pt_idx;
}

/** Returns if given coords can divide triangle into same areas.
 *
 * @param ntri Triangle index.
 * @param ncorA First tip of the edge to be divided.
 * @param ncorB Second tip of the edge to be divided.
 * @param pt_x Coord X of the dividing point.
 * @param pt_y Coord Y of the dividing point.
 * @return Zero if areas do not differ; -1 or 1 otherwise.
 */
char triangle_divide_areas_differ(long ntri, long ncorA, long ncorB, long pt_x, long pt_y)
{
    long tipA_x;
    long tipA_y;
    long tipB_x;
    long tipB_y;
    struct Point *pt;

    pt = get_triangle_point(ntri,ncorA);
    tipA_x = pt->x;
    tipA_y = pt->y;
    pt = get_triangle_point(ntri,ncorB);
    tipB_x = pt->x;
    tipB_y = pt->y;
    return LbCompareMultiplications(pt_y-tipA_y, tipB_x-tipA_x, pt_x-tipA_x, tipB_y-tipA_y);
}

/*
 * There are mesh of all triangles on a map
 * This function inserts another point into mesh by splitting triangles into parts
 */
static TbBool insert_point(long pt_x, long pt_y)
{
    long ntri;
    NAVIDBG(19,"Starting for (%d,%d)", (int)pt_x, (int)pt_y);
    ntri = triangle_find8(pt_x << 8, pt_y << 8);
    if ((ntri < 0) || (ntri >= TRIANLGLES_COUNT))
    {
        ERRORLOG("triangle not found");
        return false;
    }
    if (triangle_tip_equals(ntri, 0, pt_x, pt_y))
        return true;
    if (triangle_tip_equals(ntri, 1, pt_x, pt_y))
        return true;
    if (triangle_tip_equals(ntri, 2, pt_x, pt_y))
        return true;

    if (triangle_divide_areas_differ(ntri, 0, 1, pt_x, pt_y) == 0)
    {
        return edge_split(ntri, 0, pt_x, pt_y) >= 0;
    }
    if (triangle_divide_areas_differ(ntri, 1, 2, pt_x, pt_y) == 0)
    {
        return edge_split(ntri, 1, pt_x, pt_y) >= 0;
    }
    if (triangle_divide_areas_differ(ntri, 2, 0, pt_x, pt_y) == 0)
    {
        return edge_split(ntri, 2, pt_x, pt_y) >= 0;
    }
    return tri_split3(ntri, pt_x, pt_y) >= 0;
}

long fill_concave(long tri_beg_id, long tag_id, long tri_end_id)
{
    long tri_id;
    long cor_id;
    while ( 1 )
    {
      tri_id = Triangles[tri_beg_id].tags[tag_id];
      if (tri_id == -1) {
        return 0;
      }
      cor_id = link_find(tri_id, tri_beg_id);
      cor_id = MOD3[cor_id+1];
      int rotate_n;
      int rotate_y;
      rotate_y = 0;
      rotate_n = 0;
      while (Triangles[tri_id].tags[cor_id] != tri_end_id)
      {
          if (edge_rotateAC(tri_id, cor_id))
          {
              rotate_y++;
          } else
          {
              long n;
              n = Triangles[tri_id].tags[cor_id];
              if ((n == -1) || (n == tri_beg_id)) {
                  return 0;
              }
              cor_id = link_find(n, tri_id);
              cor_id = MOD3[cor_id+1];
              tri_id = n;
              rotate_n++;
          }
      }
      if ( !rotate_n || !rotate_y )
        break;
    }
    return 1;
}

void make_edge_sub(long start_tri_id1, long start_cor_id1, long start_tri_id4, long start_cor_id4, long sx, long sy, long ex, long ey)
{
    struct Triangle *tri;
    struct Point *pt;
    struct Point *pt1;
    struct Point *pt2;
    struct Point *pt3;
    long tri_id1;
    long cor_id1;
    long tri_id2;
    long cor_id2;
    long tri_id3;
    long cor_id3;
    long tri_id4;
    long cor_id4;
    long i;
    long cx;
    long cy;
    unsigned long k;
    cor_id1 = start_cor_id1;
    tri_id1 = start_tri_id1;
    cor_id4 = start_cor_id4;
    tri_id4 = start_tri_id4;
    k = 0;
    do
    {
        tri = get_triangle(tri_id1);
        tri_id2 = tri->tags[cor_id1];
        i = link_find(tri_id2,tri_id1);
        cor_id2 = MOD3[i+2];
        tri_id1 = tri->tags[cor_id1];
        cor_id1 = MOD3[i+1];
        pt = get_triangle_point(tri_id2, cor_id2);
        cx = pt->x;
        cy = pt->y;
        if (LbCompareMultiplications(cy - ey, sx - ex, cx - ex, sy - ey) < 0) {
            continue;
        }
        tri = get_triangle(tri_id2);
        tri_id3 = tri->tags[cor_id1];
        cor_id3 = link_find(tri_id3,tri_id2);
        pt1 = get_triangle_point(tri_id3, cor_id3);
        pt2 = get_triangle_point(tri_id4, MOD3[cor_id4+1]);
        pt3 = get_triangle_point(tri_id4, cor_id4);
        //if (triangle_divide_areas_differ(tri_id4, MOD3[cor_id4+1], cor_id4, pt1->x, pt1->y) < 0)
        if (LbCompareMultiplications(pt1->y - pt2->y, pt3->x - pt2->x,
                                     pt1->x - pt2->x, pt3->y - pt2->y) < 0)
        {
            fill_concave(tri_id4, cor_id4, tri_id3);
            break;
        }
        tri_id4 = tri_id3;
        cor_id4 = cor_id3;
        cor_id1 = cor_id2;
        k++;
        if (k >= TRIANLGLES_COUNT)
        {
            ERRORLOG("Infinite loop detected");
            break;
        }
    } while ((cx != sx) || (cy != sy));
}

static TbBool make_edge(long start_x, long start_y, long end_x, long end_y)
{
    struct Triangle *tri;
    struct Point *pt;
    long sx;
    long ex;
    long sy;
    long ey;
    int32_t tri_id1;
    int32_t cor_id1;
    int32_t tri_id2;
    int32_t cor_id2;
    int32_t tri_id3;
    int32_t cor_id3;
    long tmpX;
    long tmpY;
    long pt_cor;
    unsigned long k;
    NAVIDBG(19,"Starting");
    k = 0;
    sx = start_x;
    sy = start_y;
    ex = end_x;
    ey = end_y;
    while ((ex != sx) || (ey != sy))
    {
        // Find triangles to which start point and end point belongs
        if (!point_find(ex, ey, &tri_id1, &cor_id1))
            break;
        if (!point_find(sx, sy, &tri_id2, &cor_id2))
            break;
        pt_cor = pointed_at8(sx << 8, sy << 8, &tri_id1, &cor_id1);
        if (pt_cor == -1)
        {
            ERRORLOG("border point not found, pointed at %ld,%ld",sx,sy);
            return false;
        }
        pt = get_triangle_point(tri_id1, pt_cor);
        if ((pt->x == sx) && (pt->y == sy))
            break;
        tri = get_triangle(tri_id1);
        tri_id3 = tri->tags[cor_id1];
        cor_id3 = link_find(tri_id3,tri_id1);
        pt = get_triangle_point(tri_id3, cor_id3);
        tri = get_triangle(tri_id1);
        tri_id3 = tri->tags[cor_id1];
        cor_id3 = link_find(tri_id3,tri_id1);
        pt = get_triangle_point(tri_id3, cor_id3);
        tmpX = pt->x;
        tmpY = pt->y;
        SYNCDBG(18,"Triangle %d point %d is (%d,%d)",(int)tri_id3,(int)tri_id1,(int)tmpX,(int)tmpY);
        if (LbCompareMultiplications(tmpY-ey, sx-ex, tmpX-ex, sy-ey) == 0)
        {
            if (!make_edge(ex, ey, tmpX, tmpY)) {
                return false;
            }
            ex = tmpX;
            ey = tmpY;
            continue;
        }
        make_edge_sub(tri_id1, pt_cor, tri_id3, cor_id3, sx, sy, ex, ey);
        tmpX = ex;
        tmpY = ey;
        ex = sx;
        ey = sy;
        sx = tmpX;
        sy = tmpY;
        k++;
        if (k >= TRIANLGLES_COUNT)
        {
            ERRORLOG("Infinite loop detected at area (%d,%d) to (%d,%d)",(int)sx,(int)sy,(int)ex,(int)ey);
            return false;
        }
    }
    return true;
}

TbBool border_clip_horizontal(const NavColour *imap, long start_x, long end_x, long start_y, long end_y)
{
    NavColour map_center;
    NavColour map_up;
    const NavColour* mapp_center;
    const NavColour* mapp_up;
    TbBool clipping_successful;
    long i;
    clipping_successful = true;
    NAVIDBG(19,"Starting from (%ld,%ld) to (%ld,%ld)",start_x, start_y, end_x, end_y);
    i = start_x;
    {
        mapp_center = &imap[navmap_tile_number(i,start_y)];
        mapp_up = &imap[navmap_tile_number(i,start_y-1)];
        {
            clipping_successful &= insert_point(i, start_y);
            map_up = *mapp_up;
            map_center = *mapp_center;
        }
    }
    for (i++; i < end_x; i++)
    {
        mapp_center = &imap[navmap_tile_number(i,start_y)];
        mapp_up = &imap[navmap_tile_number(i,start_y-1)];
        if ((*mapp_center != map_center) || (*mapp_up != map_up))
        {
            clipping_successful &= insert_point(i, start_y);
            map_up = *mapp_up;
            map_center = *mapp_center;
        }
    }
    clipping_successful &= insert_point(end_x, start_y);
    if (!clipping_successful) {
        ERRORLOG("Couldn't insert points to make border");
        //TODO PATHFINDING on a failure, we could release all allocated points...
        return clipping_successful;
    }
    clipping_successful &= make_edge(start_x, start_y, end_x, start_y);
    if (!clipping_successful) {
        ERRORLOG("Couldn't make edge for border");
    }
    return clipping_successful;
}

TbBool border_clip_vertical(const NavColour *imap, long start_x, long end_x, long start_y, long end_y)
{
    NavColour map_center;
    NavColour map_left;
    const NavColour* mapp_center;
    const NavColour* mapp_left;
    TbBool clipping_successful;
    long i;
    clipping_successful = true;
    NAVIDBG(19,"Starting from (%ld,%ld) to (%ld,%ld)",start_x, start_y, end_x, end_y);
    i = start_y;
    {
        mapp_center = &imap[navmap_tile_number(start_x,i)];
        mapp_left = &imap[navmap_tile_number(start_x-1,i)];
        {
            clipping_successful &= insert_point(start_x, i);
            map_left = *mapp_left;
            map_center = *mapp_center;
        }
    }
    for (i++; i < end_y; i++)
    {
        mapp_center = &imap[navmap_tile_number(start_x,i)];
        mapp_left = &imap[navmap_tile_number(start_x-1,i)];
        if ((*mapp_center != map_center) || (*mapp_left != map_left))
        {
            clipping_successful &= insert_point(start_x, i);
            map_left = *mapp_left;
            map_center = *mapp_center;
        }
    }
    clipping_successful &= insert_point(start_x, end_y);
    if (!clipping_successful) {
        ERRORLOG("Couldn't insert points to make border");
        //TODO PATHFINDING on a failure, we could release all allocated points...
        return clipping_successful;
    }
    clipping_successful &= make_edge(start_x, start_y, start_x, end_y);
    if (!clipping_successful) {
        ERRORLOG("Couldn't make edge for border");
    }
    return clipping_successful;
}

TbBool point_redundant(long tri_idx, long cor_idx)
{
    long tri_first;
    long cor_first;
    long tri_secnd;
    long cor_secnd;
    tri_first = tri_idx;
    cor_first = cor_idx;
    unsigned long k;
    k = 0;
    while ( 1 )
    {
        tri_secnd = Triangles[tri_first].tags[cor_first];
        if ((tri_secnd < 0) || (tri_secnd >= TRIANLGLES_COUNT))
            break;
        if (get_triangle_tree_alt(tri_secnd) != get_triangle_tree_alt(tri_idx))
          break;
        cor_secnd = link_find(tri_secnd, tri_first);
        if (cor_secnd < 0)
            break;
        cor_first = MOD3[cor_secnd+1];
        tri_first = tri_secnd;
        if (tri_secnd == tri_idx)
        {
            return true;
        }
        k++;
        if (k >= TRIANLGLES_COUNT) {
            ERRORDBG(9,"Infinite loop detected");
            break;
        }
    }
    return false;
}

static long edge_find(long stlstart_x, long stlstart_y, long stlend_x, long stlend_y, int32_t *edge_tri, int32_t *edge_cor)
{
    //Note: uses LbCompareMultiplications()
    struct Triangle *tri;
    struct Point *pt;
    int32_t dst_tri_idx;
    int32_t dst_cor_idx;
    long tri_idx;
    long cor_idx;
    long tri_id2;
    long delta_x;
    long delta_y;
    long len_x;
    long len_y;
    long i;
    NAVIDBG(19,"Starting");
    if (!point_find(stlstart_x, stlstart_y, &dst_tri_idx, &dst_cor_idx))
    {
        return 0;
    }
    tri_idx = dst_tri_idx;
    cor_idx = dst_cor_idx;
    len_y = stlend_y - stlstart_y;
    len_x = stlend_x - stlstart_x;
    unsigned long k;
    k = 0;
    do
    {
        pt = get_triangle_point(tri_idx, MOD3[cor_idx+1]);
        delta_y = (pt->y - stlstart_y);
        delta_x = (pt->x - stlstart_x);
        if (LbCompareMultiplications(len_y, delta_x, len_x, delta_y) == 0)
        {
            if (LbNumberSignsSame(delta_x, len_x) && LbNumberSignsSame(delta_y, len_y))
            {
                *edge_tri = tri_idx;
                *edge_cor = cor_idx;
                return 1;
            }
        }
        tri = get_triangle(tri_idx);
        tri_id2 = tri->tags[cor_idx];
        if (tri_id2 == -1)
          break;
        i = link_find(tri_id2, tri_idx);
        if (i < 0) {
            ERRORLOG("no tri link");
            break;
        }
        tri_idx = tri_id2;
        cor_idx = MOD3[i+1];
        k++;
        if (k > TRIANLGLES_COUNT) {
            ERRORLOG("Infinite loop detected");
            break;
        }
    }
    while (tri_idx != dst_tri_idx);
    return 0;
}

TbBool edge_lock_f(long ptend_x, long ptend_y, long ptstart_x, long ptstart_y, const char *func_name)
{
    long pt_x;
    long pt_y;
    unsigned long k;
    pt_x = ptstart_x;
    pt_y = ptstart_y;
    k = 0;
    while ((pt_x != ptend_x) || (pt_y != ptend_y))
    {
        int32_t tri_id;
        int32_t cor_id;
        if (!edge_find(pt_x, pt_y, ptend_x, ptend_y, &tri_id, &cor_id))
        {
            ERRORMSG("%s: edge from (%d,%d) to (%d,%d) not found",func_name,(int)pt_x, (int)pt_y, (int)ptend_x, (int)ptend_y);
            return false;
        }
        struct Triangle *tri;
        tri = get_triangle(tri_id);
        tri->navigation_flags |= 1 << (cor_id+3);
        struct Point *pt;
        pt = get_triangle_point(tri_id,MOD3[cor_id+1]);
        if (point_is_invalid(pt)) {
            ERRORLOG("Invalid point on edge");
            return false;
        }
        pt_x = pt->x;
        pt_y = pt->y;
        k++;
        if (k >= TRIANLGLES_COUNT)
        {
            ERRORLOG("Infinite loop detected");
            return false;
        }
    }
    return true;
}

TbBool edge_unlock_record_and_regions_f(long ptend_x, long ptend_y, long ptstart_x, long ptstart_y, const char *func_name)
{
    long pt_x;
    long pt_y;
    unsigned long k;
    long nerr;
    pt_x = ptstart_x;
    pt_y = ptstart_y;
    k = 0;
    nerr = 0;
    while (pt_x != ptend_x || pt_y != ptend_y)
    {
        int32_t tri_id;
        int32_t cor_id;
        if (!edge_find(pt_x, pt_y, ptend_x, ptend_y, &tri_id, &cor_id))
        {
            ERRORMSG("%s: edge from (%d,%d) to (%d,%d) not found",func_name,(int)pt_x, (int)pt_y, (int)ptend_x, (int)ptend_y);
            return false;
        }
        if (edge_point_add(pt_x, pt_y) < 0) {
            nerr++;
        }
        region_unlock(tri_id);
        struct Triangle *tri;
        tri = get_triangle(tri_id);
        tri->navigation_flags &= ~(1 << (cor_id+3));
        struct Point *pt;
        pt = get_triangle_point(tri_id,MOD3[cor_id+1]);
        if (point_is_invalid(pt)) {
            ERRORLOG("Invalid point on edge");
            return false;
        }
        pt_x = pt->x;
        pt_y = pt->y;
        k++;
        if (k >= TRIANLGLES_COUNT)
        {
            ERRORLOG("Infinite loop detected");
            return false;
        }
    }
    if (nerr != 0)
    {
        ERRORMSG("%s: overflow for %ld edge points",func_name,nerr);
        //ERRORLOG("edge_setlock_record:overflow");
        return true; //TODO PATHFINDING make sure we should return true
    }
    return true;
}

TbBool border_lock(long start_x, long start_y, long end_x, long end_y)
{
    TbBool lock_successful;
    NAVIDBG(19,"Starting");
    lock_successful = true;
    lock_successful &= edge_lock(start_x, start_y, start_x, end_y);
    lock_successful &= edge_lock(start_x, end_y, end_x, end_y);
    lock_successful &= edge_lock(end_x, end_y, end_x, start_y);
    lock_successful &= edge_lock(end_x, start_y, start_x, start_y);
    return lock_successful;
}

void border_internal_points_delete(long start_x, long start_y, long end_x, long end_y)
{
    int32_t edge_tri;
    int32_t edge_cor;
    long ntri;
    long ncor;
    unsigned long k;
    struct Point *pt;
    long i;
    long n;
    NAVIDBG(19,"Starting");
    if (!edge_find(start_x, start_y, end_x, start_y, &edge_tri, &edge_cor))
    {
        ERRORLOG("Top not found");
        return;
    }

    ntri = Triangles[edge_tri].tags[edge_cor];
    ncor = link_find(ntri, edge_tri);
    if (ncor < 0)
    {
        ERRORLOG("Cannot find edge link");
        return;
    }
    k = 0;
    while ( 1 )
    {
        if (k >= TRIANLGLES_COUNT)
        {
            ERRORLOG("Infinite loop detected");
            break;
        }
        region_set(ntri, 0);
        pt = get_triangle_point(ntri,MOD3[ncor+2]);
        if ((pt->x != start_x) && (pt->x != end_x)
         && (pt->y != start_y) && (pt->y != end_y))
        {
            if (!delete_point(ntri, MOD3[ncor+2]))
                break;
            ntri = Triangles[edge_tri].tags[edge_cor];
            ncor = link_find(ntri, edge_tri);
            if (ncor < 0)
            {
                ERRORLOG("Cannot re-find edge link");
                break;
            }
            k++;
            continue;
        }
        ncor = MOD3[ncor+1];
        while (!outer_locked(ntri, ncor))
        {
            if (k >= TRIANLGLES_COUNT)
            {
                // Message will be displayed in big loop, so not here
                break;
            }
            n = Triangles[ntri].tags[ncor];
            i = link_find(n, ntri);
            if (i < 0)
            {
                ERRORLOG("Cannot find triangle link");
                return;
            }
            ntri = n;
            ncor = MOD3[i+1];
            region_set(ntri, 0);
            k++;
        }
        k++;
        if (Triangles[ntri].tags[ncor] == edge_tri)
            break;
    }
}

long triangle_area1(long tri_idx)
{
    int ptidx0;
    int ptidx1;
    int ptidx2;
    ptidx0 = Triangles[tri_idx].points[0];
    ptidx1 = Triangles[tri_idx].points[1];
    ptidx2 = Triangles[tri_idx].points[2];
    long long area1;
    long long area2;
    area1 = (ari_Points[ptidx2].x - (int)ari_Points[ptidx0].x) * (ari_Points[ptidx0].y - (int)ari_Points[ptidx1].y);
    area2 = (ari_Points[ptidx1].x - (int)ari_Points[ptidx0].x) * (ari_Points[ptidx2].y - (int)ari_Points[ptidx0].y);
    return llabs(area1+area2);
}

static void brute_fill_rectangle(long start_x, long start_y, long end_x, long end_y, NavColour ntree_alt)
{
    // Replace start and end if they are switched
    if (end_x < start_x)
    {
        long i;
        i = end_x;
        end_x = start_x;
        start_x = i;
    }
    if (end_y < start_y)
    {
        long i;
        i = end_y;
        end_y = start_y;
        start_y = i;
    }
    long long area;
    area = 0;
    long tri_idx;
    for (tri_idx = ix_Triangles - 1; tri_idx >= 0; tri_idx--)
    {
        struct Triangle *tri;
        tri = &Triangles[tri_idx];
        int ptidx;
        long x;
        long y;
        ptidx = tri->points[0];
        x = ari_Points[ptidx].x;
        y = ari_Points[ptidx].y;
        if ((x >= start_x) && (x <= end_x) && (y >= start_y) && (y <= end_y))
        {
            ptidx = tri->points[1];
            x = ari_Points[ptidx].x;
            y = ari_Points[ptidx].y;
            if ((x >= start_x) && (x <= end_x) && (y >= start_y) && (y <= end_y))
            {
                ptidx = tri->points[2];
                x = ari_Points[ptidx].x;
                y = ari_Points[ptidx].y;
                if ((x >= start_x) && (x <= end_x) && (y >= start_y) && (y <= end_y))
                {
                    tri->tree_alt = ntree_alt;
                    area += triangle_area1(tri_idx);
                    if (2 * (end_x - start_x) * (end_y - start_y) == area) {
                        break;
                    }
                }
            }
        }
    }
}

#define fill_rectangle(start_x, start_y, end_x, end_y, nav_colour) fill_rectangle_f(start_x, start_y, end_x, end_y, nav_colour, __func__)
void fill_rectangle_f(long start_x, long start_y, long end_x, long end_y, NavColour nav_colour, const char *func_name)
{
    int32_t tri_n0;
    int32_t tri_k0;
    int32_t tri_n1;
    int32_t tri_k1;
    int32_t tri_n2;
    int32_t tri_k2;
    int32_t tri_n3;
    int32_t tri_k3;
    long tri_area;
    long req_area;
    req_area = 2 * (end_x - start_x) * (end_y - start_y);
    if (!edge_find(start_x, start_y, start_x, end_y, &tri_n0, &tri_k0))
    {
        ERRORMSG("%s: edge from (%d,%d) to (%d,%d) not found",func_name,(int)start_x, (int)start_y, (int)start_x, (int)end_y);
        return;
    }
    Triangles[tri_n0].tree_alt = nav_colour;
    tri_area = triangle_area1(tri_n0);
    if (tri_area == req_area) {
        return;
    }
    if (!edge_find(end_x, end_y, end_x, start_y, &tri_n1, &tri_k1))
    {
        ERRORMSG("%s: edge from (%d,%d) to (%d,%d) not found",func_name,(int)end_x, (int)end_y, (int)end_x, (int)start_y);
        return;
    }
    if (tri_n1 != tri_n0)
    {
        Triangles[tri_n1].tree_alt = nav_colour;
        tri_area += triangle_area1(tri_n1);
    }
    if (tri_area == req_area) {
        return;
    }
    if (!edge_find(end_x, start_y, start_x, start_y, &tri_n2, &tri_k2))
    {
        ERRORMSG("%s: edge from (%d,%d) to (%d,%d) not found",func_name,(int)end_x, (int)start_y, (int)start_x, (int)start_y);
        return;
    }
    if ((tri_n2 != tri_n0) && (tri_n2 != tri_n1))
    {
        Triangles[tri_n2].tree_alt = nav_colour;
        tri_area += triangle_area1(tri_n2);
    }
    if (tri_area == req_area) {
        return;
    }
    if (!edge_find(start_x, end_y, end_x, end_y, &tri_n3, &tri_k3))
    {
        ERRORMSG("%s: edge from (%d,%d) to (%d,%d) not found",func_name,(int)start_x, (int)end_y, (int)end_x, (int)end_y);
        return;
    }
    if ((tri_n3 != tri_n0) && (tri_n1 != tri_n3) && (tri_n2 != tri_n3))
    {
        Triangles[tri_n3].tree_alt = nav_colour;
        tri_area += triangle_area1(tri_n3);
    }
    if (tri_area == req_area) {
        return;
    }
    brute_fill_rectangle(start_x, start_y, end_x, end_y, nav_colour);
}

TbBool tri_set_rectangle(long start_x, long start_y, long end_x, long end_y, NavColour nav_colour)
{
    long sx;
    long sy;
    long ex;
    long ey;
    NAVIDBG(19,"Starting");
    sx = start_x;
    ex = end_x;
    if (sx > ex) {
      sx = end_x;
      ex = start_x;
    }
    sy = start_y;
    ey = end_y;
    if (sy > ey) {
      sy = end_y;
      ey = start_y;
    }
    TbBool rectangle_creation_successful;
    rectangle_creation_successful = true;
    rectangle_creation_successful &= insert_point(sx, sy);
    rectangle_creation_successful &= insert_point(sx, ey);
    rectangle_creation_successful &= insert_point(ex, ey);
    rectangle_creation_successful &= insert_point(ex, sy);
    if (!rectangle_creation_successful) {
        ERRORLOG("Couldn't insert points to make rectangle; start (%d,%d), end (%d,%d)",(int)start_x,(int)start_y,(int)end_x,(int)end_y);
        return rectangle_creation_successful;
    }
    rectangle_creation_successful &= make_edge(sx, sy, sx, ey);
    rectangle_creation_successful &= make_edge(sx, ey, ex, ey);
    rectangle_creation_successful &= make_edge(ex, ey, ex, sy);
    rectangle_creation_successful &= make_edge(ex, sy, sx, sy);
    if (!rectangle_creation_successful) {
        ERRORLOG("Couldn't make edge for rectangle; start (%d,%d), end (%d,%d)",(int)start_x,(int)start_y,(int)end_x,(int)end_y);
        return rectangle_creation_successful;
    }
    fill_rectangle(sx, sy, ex, ey, nav_colour);
    return rectangle_creation_successful;
}

long fringe_scan(int32_t *outfri_x, int32_t *outfri_y, int32_t *outlen_x, int32_t *outlen_y)
{
    long loc_x;
    long sub_y;
    long sub_x;
    int dist_x;
    sub_y = fringe_y2;
    sub_x = 0;
    dist_x = 0;
    for (loc_x = fringe_x1; loc_x < fringe_x2; )
    {
        if (fringe_y[loc_x] < sub_y)
        {
          sub_y = fringe_y[loc_x];
          sub_x = loc_x;
          for (loc_x++; loc_x < fringe_x2; loc_x++)
          {
              if (sub_y != fringe_y[loc_x])
                break;
          }
          dist_x = loc_x - sub_x;
        } else
        {
          loc_x++;
        }
    }
    if (sub_y == fringe_y2) {
        return 0;
    }
    *outfri_x = sub_x;
    *outfri_y = sub_y;
    *outlen_x = dist_x;
    *outlen_y = fringe_y2 - sub_y;
    return 1;
}

long fringe_get_rectangle(int32_t *outfri_x1, int32_t *outfri_y1, int32_t *outfri_x2, int32_t *outfri_y2, NavColour *oval)
{
    NAVIDBG(19,"Starting");
    int32_t fri_x;
    int32_t fri_y;
    int32_t len_x;
    int32_t len_y;
    len_x = 0;
    len_y = 0;
    if (!fringe_scan(&fri_x,&fri_y,&len_x,&len_y)) {
        return 0;
    }
    NavColour *fri_map;
    fri_map = &fringe_map[get_subtile_number(fri_x,fri_y)];
    // Find dx and dy
    long dx;
    long dy;
    for (dx = 1; dx < len_x; dx++)
    {
        if (fri_map[dx] != fri_map[0]) {
            break;
        }
    }
    for (dy = 1; dy < len_y; dy++)
    {
        // Our data is 0-terminated, so we can use string functions to compare
        if (memcmp(&fri_map[(game.map_subtiles_x + 1) * dy], &fri_map[0], dx*sizeof(NavColour)) != 0) {
            break;
        }
    }
    long i;
    for (i = 0; i < dx; i++) {
        fringe_y[fri_x+i] = fri_y+dy;
    }
    *oval = fri_map[0];
    *outfri_x1 = fri_x;
    *outfri_y1 = fri_y;
    *outfri_x2 = fri_x + dx;
    *outfri_y2 = fri_y + dy;
    return 1;
}

void border_unlock(long start_x, long start_y, long end_x, long end_y)
{
    struct EdgePoint *ept;
    long ept_id;
    int32_t tri_idx;
    int32_t cor_idx;
    long nerr;
    edge_points_clean();
    edge_unlock_record_and_regions(start_x, start_y, start_x, end_y);
    edge_unlock_record_and_regions(start_x, end_y, end_x, end_y);
    edge_unlock_record_and_regions(end_x, end_y, end_x, start_y);
    edge_unlock_record_and_regions(end_x, start_y, start_x, start_y);
    if (ix_EdgePoints < 1)
        return;
    nerr = 0;
    for (ept_id = ix_EdgePoints; ept_id > 0; ept_id--)
    {
        ept = edge_point_get(ept_id-1);
        if (!point_find(ept->pt_x, ept->pt_y, &tri_idx, &cor_idx))
        {
            nerr++;
            continue;
        }
        if (point_redundant(tri_idx, cor_idx))
        {
            delete_point(tri_idx, cor_idx);
        }
    }
    if (nerr != 0)
    {
        ERRORLOG("Out of %ld edge points, %ld were not found",(long)ix_EdgePoints,nerr);
    }
}

TbBool triangulation_border_start(int32_t *border_a, int32_t *border_b)
{
    struct Triangle *tri;
    long tri_idx;
    long brd_idx;
    long i;
    long k;
    // First try - border
    for (brd_idx=0; brd_idx < ix_Border; brd_idx++)
    {
        tri_idx = Border[brd_idx];
        if (get_triangle_tree_alt(tri_idx) != NAV_COL_UNSET)
        {
            tri = get_triangle(tri_idx);
            for (i=0; i < 3; i++)
            {
                k = tri->tags[i];
                if (k == -1)
                {
                    *border_a = tri_idx;
                    *border_b = i;
                    return true;
                }
            }
        }
    }
    // Second try - triangles
    for (tri_idx=0; tri_idx < ix_Triangles; tri_idx++)
    {
        if (get_triangle_tree_alt(tri_idx) != NAV_COL_UNSET)
        {
            tri = get_triangle(tri_idx);
            for (i=0; i < 3; i++)
            {
                k = tri->tags[i];
                if (k == -1)
                {
                    *border_a = tri_idx;
                    *border_b = i;
                    return true;
                }
            }
        }
    }
    // Failure
    ERRORLOG("not found");
    *border_a = 0;
    *border_b = 0;
    return false;
}

NavColour get_navigation_colour_for_door(long stl_x, long stl_y)
{
    struct Thing *doortng;
    NavColour colour = (1 << NAVMAP_FLOORHEIGHT_BIT) | NAVMAP_PHYSICAL_DOOR;
    if ((subtile_slab(stl_x) + subtile_slab(stl_y)) & 1)
        colour |= NAVMAP_DOOR_PARITY;

    doortng = get_door_for_position(stl_x, stl_y);
    if (thing_is_invalid(doortng))
    {
        ERRORLOG("Cannot find door for flagged position (%d,%d)",(int)stl_x,(int)stl_y);
        return colour;
    }

    for (PlayerNumber plyr_idx = 0; plyr_idx < PLAYERS_COUNT; plyr_idx++)
    {
        if ((players_are_mutual_allies(plyr_idx,doortng->owner) && doortng->door.is_locked) ||
            door_is_hidden_to_player(doortng,plyr_idx))
        {
            colour |= 1 << (NAVMAP_OWNERSELECT_BIT + plyr_idx);
        }
    }
    return colour;

}

NavColour get_navigation_colour_for_cube(long stl_x, long stl_y)
{
    long tcube;
    int32_t cube_pos;
    NavColour i;
    i = get_floor_filled_subtiles_at(stl_x, stl_y);
    if (i > NAVMAP_FLOORHEIGHT_MAX)
      i = NAVMAP_FLOORHEIGHT_MAX;
    tcube = get_top_cube_at(stl_x, stl_y, &cube_pos);
    if (cube_is_lava(tcube) || (cube_pos<4 && cube_is_sacrificial(tcube)))
      i |= NAVMAP_UNSAFE_SURFACE;
    return i;
}

NavColour get_navigation_colour(long stl_x, long stl_y)
{
    struct Map *mapblk;
    mapblk = get_map_block_at(stl_x, stl_y);
    if ((mapblk->flags & SlbAtFlg_IsDoor) != 0)
    {
        return get_navigation_colour_for_door(stl_x, stl_y);
    }
    if ((mapblk->flags & SlbAtFlg_Blocking) != 0)
    {
        return (NAVMAP_FLOORHEIGHT_MAX << NAVMAP_FLOORHEIGHT_BIT);
    }
    return get_navigation_colour_for_cube(stl_x, stl_y);
}

NavColour uniform_area_colour(const NavColour *imap, long start_x, long start_y, long end_x, long end_y)
{
    NavColour uniform;
    long x;
    long y;
    uniform = imap[navmap_tile_number(start_x,start_y)];
    for (y = start_y; y < end_y; y++)
    {
        for (x = start_x; x < end_x; x++)
        {
            if (imap[navmap_tile_number(x,y)] != uniform)
            {
                return NAV_COL_UNSET;
            }
        }
    }
    return uniform;
}

void triangulation_border_init(void)
{
    int32_t border_a;
    int32_t border_b;
    long tri_a;
    long tri_b;
    long i;
    long n;
    NAVIDBG(9,"Starting");
    triangulation_border_start(&border_a, &border_b);
    tri_a = border_a;
    tri_b = border_b;
    ix_Border = 0;
    do
    {
      Border[ix_Border] = tri_a;
      ix_Border++;
      if (ix_Border >= BORDER_LENGTH)
      {
        ERRORLOG("Border overflow");
        break;
      }
      tri_b = MOD3[tri_b+1];
      while ( 1 )
      {
          i = Triangles[tri_a].tags[tri_b];
          n = link_find(i, tri_a);
          if (n < 0) {
              break;
          }
          tri_b = MOD3[n+1];
          tri_a = i;
      }
    }
    while ((tri_a != border_a) || (tri_b != border_b));
    NAVIDBG(19,"Finished");
}

void triangulation_initxy(long startx, long starty, long endx, long endy)
{
    long i;
    for (i=0; i < TRIANLGLES_COUNT; i++)
    {
        struct Triangle *tri;
        tri = &Triangles[i];
        tri->tree_alt = NAV_COL_UNSET;
    }
    tri_initialised = 1;
    triangulation_initxy_points(startx, starty, endx, endy);
    triangulation_init_triangles(0, 1, 2, 3);
    edgelen_set(0);
    edgelen_set(1);
    triangulation_init_cache(triangle_find_first_used());
    triangulation_init_regions();
}

void triangulation_init(void)
{
    if (!tri_initialised)
    {
        tri_initialised = 1;
        triangulation_initxy(-256, -256, 512, 512);
    }
}

TbBool triangulate_area(NavColour *imap, long start_x, long start_y, long end_x, long end_y)
{
    TbBool one_tile;
    TbBool not_whole_map;
    NavColour colour;
    NavColour ccolour;
    int32_t rect_sx;
    int32_t rect_sy;
    int32_t rect_ex;
    int32_t rect_ey;
    TbBool triangulation_successful;
    long i;
    triangulation_successful = true;
    LastTriangulatedMap = imap;
    NAVIDBG(9,"Area from (%03ld,%03ld) to (%03ld,%03ld) with %04ld triangles",start_x,start_y,end_x,end_y,count_Triangles);
    // Switch coords to make end_x larger than start_x
    if (end_x < start_x)
    {
        i = start_x;
        start_x = end_x;
        end_x = i;
    }
    if (end_y < start_y)
    {
        i = start_y;
        start_y = end_y;
        end_y = i;
    }
    if ((start_x == -1) || (start_y == -1) || (end_x == start_x) || (end_y == start_y))
    {
        NAVIDBG(9,"Invalid area bounds");
        return false;
    }
    // Prepare some basic logic information
    one_tile = (((end_x - start_x) == 1) && ((end_y - start_y) == 1));
    not_whole_map = (start_x != 0) || (start_y != 0) || (end_x != game.map_subtiles_x + 1) || (end_y != game.map_subtiles_y + 1);
    // If coordinates are out of range, update the whole map area
    if ((start_x < 1) || (start_y < 1) || (end_x >= game.map_subtiles_x) || (end_y >= game.map_subtiles_y))
    {
        one_tile = 0;
        not_whole_map = 0;
        start_x = 0;
        end_x = game.map_subtiles_x + 1;
        start_y = 0;
        end_y = game.map_subtiles_y + 1;
    }
    triangulation_init();
    if ( not_whole_map )
    {
        triangulation_successful &= border_clip_horizontal(imap, start_x, end_x, start_y, 0);
        triangulation_successful &= border_clip_horizontal(imap, start_x, end_x, end_y, -1);
        triangulation_successful &= border_clip_vertical(imap, start_x, -1, start_y, end_y);
        triangulation_successful &= border_clip_vertical(imap, end_x, 0, start_y, end_y);
        triangulation_successful &= border_lock(start_x, start_y, end_x, end_y);
        if ( !one_tile ) {
            border_internal_points_delete(start_x, start_y, end_x, end_y);
        }
    } else
    {
        triangulation_initxy(-(game.map_subtiles_x + 1), -(game.map_subtiles_y + 1), (game.map_subtiles_x + 1) * 2, (game.map_subtiles_y + 1) * 2);
        tri_set_rectangle(start_x, start_y, end_x, end_y, 0);
    }
    colour = -1;
    if ( one_tile )
    {
        colour = imap[navmap_tile_number(start_x,start_y)];
    } else
    if ((not_whole_map) && (end_x - start_x <= 3) && (end_y - start_y <= 3))
    {
        colour = uniform_area_colour(imap, start_x, start_y, end_x, end_y);
    }

    if (colour == NAV_COL_UNSET)
    {
        fringe_map = imap;
        fringe_x1 = start_x;
        fringe_y1 = start_y;
        fringe_x2 = end_x;
        fringe_y2 = end_y;
        for (i = start_x; i < end_x; i++)
        {
            fringe_y[i] = start_y;
        }
        while ( fringe_get_rectangle(&rect_sx, &rect_sy, &rect_ex, &rect_ey, &ccolour) )
        {
            if ((ccolour) || (not_whole_map))
            {
                if (!tri_set_rectangle(rect_sx, rect_sy, rect_ex, rect_ey, ccolour))
                    break; // Run out of triangle space
                delaunay_seeded(rect_sx, rect_sy, rect_ex, rect_ey);
            }
        }
    } else
    {
        tri_set_rectangle(start_x, start_y, end_x, end_y, colour);
    }
    delaunay_seeded(start_x, start_y, end_x, end_y);
    if ( not_whole_map )
        border_unlock(start_x, start_y, end_x, end_y);
    triangulation_border_init();
    NAVIDBG(9,"Done");
    return triangulation_successful;
}
/******************************************************************************/
#ifdef __cplusplus
}
#endif
