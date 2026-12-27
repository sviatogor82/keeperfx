/* Temporary 1.29 stall diagnostics. No simulation or save-state data. */
#ifndef KFX_TICK_PROFILE_H
#define KFX_TICK_PROFILE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Exclusive time is charged to the innermost category. Max is inclusive. */
#define TP_CATEGORIES(X) \
 X(Other, "other") \
 X(Input, "input") \
 X(Packets, "packets") \
 X(Api, "api") \
 X(Pool, "pool") \
 X(Things, "things_other") \
 X(Creature, "creatures") \
 X(Digger, "diggers") \
 X(WorkerAssign, "worker_assign") \
 X(WorkerDelivery, "worker_delivery") \
 X(Path, "nav_path") \
 X(Triangle, "nav_triangle") \
 X(Trajectory, "nav_trajectory") \
 X(Grid, "nav_grid") \
 X(NavMap, "nav_map") \
 X(Rooms, "rooms") \
 X(Dungeons, "dungeons") \
 X(Payday, "payday") \
 X(Production, "research_manufacture") \
 X(Events, "events") \
 X(Script, "script_lua") \
 X(AI, "ai") \
 X(AIEvent, "ai_event") \
 X(AICheck, "ai_check") \
 X(AITask, "ai_task") \
 X(AIProcess, "ai_process") \
 X(CombatScan, "combat_scan") \
 X(Players, "players") \
 X(Sound, "sound") \
 X(Lighting, "lighting") \
 X(Save, "save") \
 X(Render, "render") \
 X(Focus, "focus_wait") \
 X(Swap, "screen_swap")
#define TP_ENUM(name, text) TP_##name,
enum TickProfileCategory { TP_CATEGORIES(TP_ENUM) TP_Count };
#undef TP_ENUM
struct TickProfileScope { uint64_t started; int previous; int category; };
struct TickProfileScope tick_profile_enter(enum TickProfileCategory category);
uint64_t tick_profile_leave(struct TickProfileScope scope);
#ifdef __cplusplus
}
#endif
#define TP_CALL(category, statement) do { \
    struct TickProfileScope tp_local_scope = tick_profile_enter(TP_##category); \
    statement; \
    tick_profile_leave(tp_local_scope); \
} while (0)
#endif
