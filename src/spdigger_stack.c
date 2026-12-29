/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file spdigger_stack.c
 *     Special diggers task stack support functions.
 * @par Purpose:
 *     Functions to create and maintain list of tasks for special diggers (imps).
 * @par Comment:
 *     None.
 * @author   Tomasz Lis
 * @date     11 Mar 2010 - 04 May 2010
 * @par  Copying and copyrights:
 *     This program is free software; you can redistribute it and/or modify
 *     it under the terms of the GNU General Public License as published by
 *     the Free Software Foundation; either version 2 of the License, or
 *     (at your option) any later version.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "spdigger_stack.h"

#include "globals.h"
#include "bflib_basics.h"
#include "bflib_math.h"
#include "bflib_planar.h"

#include "creature_jobs.h"
#include "creature_states.h"
#include "creature_states_combt.h"
#include "creature_states_train.h"
#include "creature_states_lair.h"
#include "map_blocks.h"
#include "dungeon_data.h"
#include "tasks_list.h"
#include "config_creature.h"
#include "config_crtrstates.h"
#include "config_terrain.h"
#include "thing_corpses.h"
#include "thing_navigate.h"
#include "thing_stats.h"
#include "thing_physics.h"
#include "thing_objects.h"
#include "thing_traps.h"
#include "room_data.h"
#include "room_util.h"
#include "room_lair.h"
#include "room_list.h"
#include "room_jobs.h"
#include "power_hand.h"
#include "map_utils.h"
#include "map_events.h"
#include "ariadne_wallhug.h"
#include "gui_soundmsgs.h"
#include "front_simple.h"
#include "game_legacy.h"
#include "player_instances.h"
#include "ariadne.h"
#include "post_inc.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/

static long const dig_pos[] = {0, -1, 1};
static long r_stackpos;
static struct DiggerStack reinforce_stack[DIGGER_TASK_MAX_COUNT];

/******************************************************************************/
/**
 * Returns if given digger needs to have its task revised due to recent digger tasks list update.
 * The revision of tasks is done by check_out_imp_stack() function.
 * @param creatng The special digger creature to be checked.
 * @return
 * @see check_out_imp_stack()
 */
TbBool creature_task_needs_check_out_after_digger_stack_change(const struct Thing *creatng)
{
    struct Dungeon *dungeon;
    struct CreatureControl *cctrl;
    dungeon = get_dungeon(creatng->owner);
    cctrl = creature_control_get_from_thing(creatng);
    return (dungeon->digger_stack_update_turn != cctrl->digger.stack_update_turn);
}

/**
 * Adds task to imp stack. Returns if the stack still has free space.
 * @param stl_num Map position related to the task.
 * @param task_type Type of the task.
 * @param dungeon The dungeon to which task is to be added.
 * @return True if there is still free slot on the stack after adding, false otherwise.
 */
TbBool add_to_dungeon_imp_stack_using_pos(SubtlCodedCoords stl_num, SpDiggerTaskType task_type, struct Dungeon *dungeon)
{
    struct DiggerStack *dstack;
    SYNCDBG(19,"Task %d at %d,%d",(int)task_type,(int)stl_num_decode_x(stl_num),(int)stl_num_decode_y(stl_num));
    if (dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT)
        return false;
    dstack = &dungeon->digger_stack[dungeon->digger_stack_length];
    dungeon->digger_stack_length++;
    dstack->stl_num = stl_num;
    dstack->task_type = task_type;
    return (dungeon->digger_stack_length < DIGGER_TASK_MAX_COUNT);
}

long find_in_imp_stack_using_pos(SubtlCodedCoords stl_num, SpDiggerTaskType task_type, const struct DiggerStack *dstack, uint32_t digger_stack_length)
{
    long i;
    for (i=0; i < digger_stack_length; i++)
    {
        if ((dstack[i].stl_num == stl_num) && (dstack[i].task_type == task_type)) {
            return i;
        }
    }
    return -1;
}

/**
 * Finds a task of given type which concerns given subtile in the current imp stack.
 * @param stl_num
 * @param task_type
 * @param dungeon
 */
long find_in_dungeon_imp_stack_using_pos(SubtlCodedCoords stl_num, SpDiggerTaskType task_type, const struct Dungeon *dungeon)
{
    return find_in_imp_stack_using_pos(stl_num, task_type, dungeon->digger_stack, dungeon->digger_stack_length);
}

long find_reachable_imp_tasks_excluding_start(struct Thing *creatng, SpDiggerTaskType excl_task_type, long start_pos)
{
    long i;
    const struct Dungeon *dungeon = get_dungeon(creatng->owner);
    long stack_len = dungeon->digger_stack_length;
    long n = start_pos;
    for (i=0; i < stack_len; i++)
    {
        const struct DiggerStack *dstack;
        dstack = &dungeon->digger_stack[n];
        if (dstack->task_type != excl_task_type && dstack->task_type != DigTsk_None) {
            MapSubtlCoord stl_x = 0, stl_y = 0;
            if (dstack->task_type == DigTsk_DigOrMine) {
                 if (check_place_to_dig_and_get_position(creatng, dstack->stl_num, &stl_x, &stl_y)) {
                    return n;
                }
            } else {
                stl_x = stl_num_decode_x(dstack->stl_num);
                stl_y = stl_num_decode_y(dstack->stl_num);
                struct Coord3d pos;
                pos.x.val = subtile_coord_center(stl_x);
                pos.y.val = subtile_coord_center(stl_y);
                pos.z.val = get_thing_height_at(creatng, &pos);

                if (creature_route_length(creatng, &creatng->mappos, &pos, NavRtF_Physical) >= 0) {
                    return n;
                }
            }
        }
        n = (n+1) % stack_len;
    }
    return -1;
}

long find_in_dungeon_imp_stack_starting_at(SpDiggerTaskType task_type, long start_pos, const struct Dungeon *dungeon)
{
    long i;
    long n;
    long stack_len;
    stack_len = dungeon->digger_stack_length;
    n = start_pos;
    for (i=0; i < stack_len; i++)
    {
        const struct DiggerStack *dstack;
        dstack = &dungeon->digger_stack[n];
        if (dstack->task_type == task_type) {
            return n;
        }
        n = (n+1) % stack_len;
    }
    return -1;
}

void remove_task_from_all_other_players_digger_stacks(PlayerNumber skip_plyr_idx, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    PlayerNumber plyr_idx;
    for (plyr_idx=0; plyr_idx < PLAYERS_COUNT; plyr_idx++)
    {
        if (plyr_idx == skip_plyr_idx) {
            continue;
        }
        long stl_num = get_subtile_number(stl_x, stl_y);
        long task_id = find_from_task_list(plyr_idx, stl_num);
        if (task_id >= 0)
        {
            remove_from_task_list(plyr_idx, task_id);
            if (is_my_player_number(plyr_idx)) {
                struct Map *mapblk = get_map_block_at_pos(stl_num);
                if (map_block_revealed(mapblk, plyr_idx))
                {
                    pretty_map_remove_flags_and_update(subtile_slab(stl_x), subtile_slab(stl_y));
                }
            }
        }
    }
}

TbBool imp_will_soon_be_working_at_excluding(const struct Thing *creatng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    SYNCDBG(19,"Starting");
    TRACE_THING(creatng);
    struct Coord3d pos2;
    pos2.x.val = subtile_coord_center(stl_x);
    pos2.y.val = subtile_coord_center(stl_y);
    pos2.z.val = subtile_coord(1,0);
    struct Dungeon *dungeon;
    unsigned long k;
    int i;
    dungeon = get_players_num_dungeon(creatng->owner);
    k = 0;
    i = dungeon->digger_list_start;
    while (i != 0)
    {
        struct CreatureControl *cctrl;
        struct Thing *thing;
        thing = thing_get(i);
        TRACE_THING(thing);
        cctrl = creature_control_get_from_thing(thing);
        if (creature_control_invalid(cctrl))
        {
            ERRORLOG("Jump to invalid creature detected");
            break;
        }
        i = cctrl->players_next_creature_idx;
        // Thing list loop body
        if (!thing_is_picked_up(thing) && !creature_is_being_unconscious(thing) && !creature_is_dying(thing))
        {
            if (thing->index != creatng->index)
            {
              if ((cctrl->moveto_pos.x.stl.num == stl_x) && (cctrl->moveto_pos.y.stl.num == stl_y))
              {
                  MapCoordDelta dist_other;
                  MapCoordDelta dist_creatng;
                  dist_other = get_chessboard_distance(&thing->mappos, &pos2);
                  dist_creatng = get_chessboard_distance(&creatng->mappos, &pos2);
                  if (dist_other <= dist_creatng)
                      return true;
                  if (dist_other - dist_creatng <= subtile_coord(6,0))
                      return true;
              }
            }
        }
        // Thing list loop body ends
        k++;
        if (k > CREATURES_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping creatures list");
            break;
        }
    }
    return false;
}

// 1.27: derive reservations from the existing creature states. No save fields.
// A turn-local index replaces repeated full digger-list scans. New autonomous
// assignments are inserted immediately, and old claims are validated on read.
#define WORKER_GOLD_SLOTS 4096u
#define WORKER_RETRY_SLOTS 4096u
#define WORKER_RETRY_TURNS WORKER_ACCESS_RETRY_TURNS
#define WORKER_RETRY_WAYS 4u
struct WorkerGoldClaim { uint32_t key; int64_t capacity; };
struct WorkerClaims {
    GameTurn turn;
    uint32_t revision;
    TbBool valid;
    ThingIndex object[THINGS_COUNT];
    ThingIndex trap[THINGS_COUNT];
    struct WorkerGoldClaim gold[WORKER_GOLD_SLOTS];
};
static struct WorkerClaims worker_claims[PLAYERS_COUNT];

static TbBool worker_can_act(const struct Thing *worker)
{
    return thing_exists(worker) && thing_is_creature_digger(worker) &&
        !thing_is_picked_up(worker) && !creature_is_being_unconscious(worker) &&
        !creature_is_dying(worker) && !thing_is_dragged_or_pulled(worker) &&
        !is_thing_directly_controlled(worker);
}

static long worker_free_gold_capacity(const struct Thing *worker)
{
    const struct CreatureModelConfig *conf = creature_stats_get_from_thing(worker);
    return max(0, (long)conf->gold_hold - worker->creature.gold_carried);
}

static ThingIndex worker_pickup_claim(const struct Thing *worker, const struct CreatureControl *ctrl)
{
    switch (get_creature_state_besides_interruptions(worker))
    {
    case CrSt_CreaturePickUpUnconsciousBody:
    case CrSt_CreatureSaveUnconsciousCreature:
        return ctrl->pickup_creature_id;
    case CrSt_CreaturePicksUpCorpse:
    case CrSt_CreaturePicksUpSpellObject:
    case CrSt_CreaturePicksUpCrateForWorkshop:
    case CrSt_CreaturePicksUpTrapObject:
        return ctrl->pickup_object_id;
    case CrSt_CreatureDropBodyInPrison:
    case CrSt_CreatureDropBodyInLair:
    case CrSt_CreatureDropsCorpseInGraveyard:
    case CrSt_CreatureDropsSpellObjectInLibrary:
    case CrSt_CreatureDropsCrateInWorkshop:
    case CrSt_CreatureArmsTrap:
        return ctrl->dragtng_idx;
    default: return 0;
    }
}

static ThingIndex worker_trap_claim(const struct Thing *worker, const struct CreatureControl *ctrl)
{
    CrtrStateId state = get_creature_state_besides_interruptions(worker);
    return (state == CrSt_CreaturePicksUpTrapObject || state == CrSt_CreatureArmsTrap) ? ctrl->arming_thing_id : 0;
}

static struct WorkerGoldClaim *worker_gold_slot(struct WorkerClaims *claims, MapSubtlCoord x, MapSubtlCoord y)
{
    uint32_t key = (uint32_t)get_subtile_number(x,y) + 1u;
    unsigned int slot = (key * 2654435761u) & (WORKER_GOLD_SLOTS-1);
    for (unsigned int i = 0; i < WORKER_GOLD_SLOTS; i++, slot = (slot+1)&(WORKER_GOLD_SLOTS-1))
    {
        struct WorkerGoldClaim *entry = &claims->gold[slot];
        if (entry->key == key || entry->key == 0) return entry;
    }
    return NULL;
}

static void worker_claim_insert(struct WorkerClaims *claims, const struct Thing *worker, const struct CreatureControl *ctrl)
{
    ThingIndex target = worker_pickup_claim(worker, ctrl);
    if (target > 0 && target < THINGS_COUNT) claims->object[target] = worker->index;
    target = worker_trap_claim(worker, ctrl);
    if (target > 0 && target < THINGS_COUNT) claims->trap[target] = worker->index;
    if (get_creature_state_besides_interruptions(worker) == CrSt_ImpPicksUpGoldPile)
    {
        const struct Coord3d *pos = &worker->mappos;
        if (worker->active_state == CrSt_MoveToPosition || worker->active_state == CrSt_CreatureSlapCowers)
            pos = &ctrl->moveto_pos;
        struct WorkerGoldClaim *entry = worker_gold_slot(claims, pos->x.stl.num, pos->y.stl.num);
        if (entry != NULL)
        {
            entry->key = (uint32_t)get_subtile_number(pos->x.stl.num, pos->y.stl.num) + 1u;
            entry->capacity += worker_free_gold_capacity(worker);
        }
    }
}

static struct WorkerClaims *worker_claim_refresh(PlayerNumber owner)
{
    if (owner < 0 || owner >= PLAYERS_COUNT) return NULL;
    struct WorkerClaims *claims = &worker_claims[owner];
    GameTurn now = get_gameturn();
    uint32_t revision = ariadne_route_query_revision();
    if (claims->valid && claims->turn == now && claims->revision == revision) return claims;
    memset(claims, 0, sizeof(*claims));
    claims->turn = now;
    claims->revision = revision;
    claims->valid = true;
    const struct Dungeon *dungeon = get_dungeon(owner);
    if (dungeon_invalid(dungeon)) return claims;
    unsigned int visited = 0;
    for (ThingIndex idx = dungeon->digger_list_start; idx != 0; )
    {
        const struct Thing *worker = thing_get(idx);
        const struct CreatureControl *ctrl = creature_control_get_from_thing(worker);
        if (thing_is_invalid(worker) || creature_control_invalid(ctrl))
        { ERRORLOG("Jump to invalid creature detected"); break; }
        idx = ctrl->players_next_creature_idx;
        if (++visited > CREATURES_COUNT)
        { ERRORLOG("Infinite loop detected when sweeping creatures list"); break; }
        if (worker_can_act(worker)) worker_claim_insert(claims, worker, ctrl);
    }
    return claims;
}

static TbBool worker_has_claim(PlayerNumber owner, const struct Thing *target, TbBool trap)
{
    if (thing_is_invalid(target) || target->index >= THINGS_COUNT) return false;
    struct WorkerClaims *claims = worker_claim_refresh(owner);
    if (claims == NULL) return false;
    ThingIndex idx = trap ? claims->trap[target->index] : claims->object[target->index];
    if (idx == 0) return false;
    const struct Thing *worker = thing_get(idx);
    if (worker_can_act(worker) && worker->owner == owner)
    {
        const struct CreatureControl *ctrl = creature_control_get_from_thing(worker);
        if (!creature_control_invalid(ctrl) &&
            (trap ? worker_trap_claim(worker, ctrl) : worker_pickup_claim(worker, ctrl)) == target->index)
            return true;
    }
    // Old save may contain duplicate assignments; rebuild before clearing a stale claim.
    claims->valid = false;
    claims = worker_claim_refresh(owner);
    return claims != NULL && (trap ? claims->trap[target->index] : claims->object[target->index]) != 0;
}

TbBool imp_will_soon_be_getting_object(PlayerNumber owner, const struct Thing *objtng)
{
    return worker_has_claim(owner, objtng, false);
}

TbBool imp_will_soon_be_arming_trap(struct Thing *traptng)
{
    return worker_has_claim(traptng->owner, traptng, true);
}

static int64_t worker_gold_at(const struct Thing *target)
{
    struct Map *block = get_map_block_at(target->mappos.x.stl.num, target->mappos.y.stl.num);
    int64_t gold = 0;
    unsigned int visited = 0;
    for (ThingIndex idx = get_mapwho_thing_index(block); idx != 0; )
    {
        const struct Thing *obj = thing_get(idx);
        if (thing_is_invalid(obj)) { ERRORLOG("Jump to invalid thing detected"); break; }
        idx = obj->next_on_mapblk;
        if (++visited > THINGS_COUNT) { ERRORLOG("Infinite loop detected when sweeping things list"); break; }
        if (object_is_gold_pile(obj) && !thing_is_picked_up(obj) && !thing_is_dragged_or_pulled(obj))
            gold += max(0,obj->valuable.gold_stored);
    }
    return gold;
}

static TbBool worker_gold_needs_carrier(PlayerNumber owner, const struct Thing *target)
{
    struct WorkerClaims *claims = worker_claim_refresh(owner);
    if (claims == NULL) return false;
    struct WorkerGoldClaim *entry = worker_gold_slot(claims, target->mappos.x.stl.num, target->mappos.y.stl.num);
    return worker_gold_at(target) > (entry != NULL ? entry->capacity : 0);
}

// Capacity and placement checks apply from the actual pickup point. A full or
// absent room is distinct from a room that cannot be reached by this worker.
static TbBool worker_room_capacity(const struct Room *room, RoomRole role, const struct Thing *target)
{
    if (role == RoRoF_LairStorage)
        return target != NULL && room_has_enough_free_capacity_for_creature_job(room, target, Job_TAKE_SLEEP);
    if (role == RoRoF_PowersStorage || role == RoRoF_CratesStorage)
        return room->capacity_used_for_storage < room->total_capacity && room->used_capacity < room->total_capacity;
    return room->used_capacity < room->total_capacity;
}

struct Room *worker_find_delivery_room(const struct Thing *worker, const struct Coord3d *from,
    RoomRole role, const struct Thing *target, const struct Room *skip, struct Coord3d *pos, long *length)
{
    struct Dungeon *dungeon = get_dungeon(worker->owner);
    struct Room *best_room = INVALID_ROOM;
    long best = INT32_MAX;
    unsigned char point_kind = WorkerRoomPoint_Any;
    if (role == RoRoF_DeadStorage || role == RoRoF_PowersStorage || role == RoRoF_CratesStorage)
        point_kind = WorkerRoomPoint_Storage;
    else if (role == RoRoF_LairStorage) point_kind = WorkerRoomPoint_Lair;
    else if (role == RoRoF_GoldStorage) point_kind = WorkerRoomPoint_Gold;
    if (dungeon_invalid(dungeon)) return best_room;
    // Keep the normal creature's preferred lair when it is a usable destination.
    if (role == RoRoF_LairStorage && target != NULL)
    {
        struct Room *preferred = get_best_new_lair_for_creature((struct Thing *)target);
        if (!room_is_invalid(preferred) && preferred != skip && worker_room_capacity(preferred, role, target))
        {
            long d = find_worker_delivery_position(worker, preferred, from, point_kind, INT32_MAX, pos);
            if (d >= 0) { if (length != NULL) *length = d; return preferred; }
        }
    }
    for (RoomKind kind = 0; kind < game.conf.slab_conf.room_types_count; kind++)
    {
        if (!room_role_matches(kind, role)) continue;
        unsigned int visited = 0;
        for (RoomIndex idx = dungeon->room_list_start[kind]; idx != 0; )
        {
            struct Room *room = room_get(idx);
            if (room_is_invalid(room)) { ERRORLOG("Jump to invalid room detected"); break; }
            idx = room->next_of_owner;
            if (++visited > ROOMS_COUNT) { ERRORLOG("Infinite loop detected when sweeping rooms list"); break; }
            if (room == skip || !worker_room_capacity(room, role, target)) continue;
            struct Coord3d candidate;
            long d = find_worker_delivery_position(worker, room, from, point_kind, best, &candidate);
            if (d >= 0 && d < best) { best = d; best_room = room; if (pos != NULL) *pos = candidate; }
        }
    }
    // Only the real delivery (not the repeated task scoring) needs a
    // randomized placement. Gold and personal/new lairs retain their rules.
    if (pos != NULL && !room_is_invalid(best_room) &&
        (point_kind == WorkerRoomPoint_Storage || role == RoRoF_Prison))
    {
        struct Coord3d placement;
        long d = find_random_worker_delivery_position(worker, best_room, from, point_kind, &placement);
        if (d >= 0) { *pos = placement; best = d; }
    }
    if (length != NULL) *length = room_is_invalid(best_room) ? -1 : best;
    return best_room;
}

static RoomRole worker_task_role(SpDiggerTaskType task)
{
    switch (task)
    {
    case DigTsk_PickUpUnconscious: return RoRoF_Prison;
    case DigTsk_SaveUnconscious: return RoRoF_LairStorage;
    case DigTsk_PickUpCorpse: return RoRoF_DeadStorage;
    case DigTsk_PicksUpSpellBook: return RoRoF_PowersStorage;
    case DigTsk_PicksUpCrateForWorkshop: return RoRoF_CratesStorage;
    case DigTsk_PicksUpGoldPile: return RoRoF_GoldStorage;
    default: return 0;
    }
}

static CrtrStateId worker_task_state(SpDiggerTaskType task)
{
    switch (task)
    {
    case DigTsk_PickUpUnconscious: return CrSt_CreaturePickUpUnconsciousBody;
    case DigTsk_SaveUnconscious: return CrSt_CreatureSaveUnconsciousCreature;
    case DigTsk_PickUpCorpse: return CrSt_CreaturePicksUpCorpse;
    case DigTsk_PicksUpSpellBook: return CrSt_CreaturePicksUpSpellObject;
    case DigTsk_PicksUpCrateForWorkshop: return CrSt_CreaturePicksUpCrateForWorkshop;
    case DigTsk_PicksUpCrateToArm: return CrSt_CreaturePicksUpTrapObject;
    case DigTsk_PicksUpGoldPile: return CrSt_ImpPicksUpGoldPile;
    default: return CrSt_Unused;
    }
}

static struct Coord3d worker_pickup_position(const struct Thing *worker, const struct Thing *target)
{
    struct Coord3d p;
    set_coords_to_subtile_center(&p, target->mappos.x.stl.num, target->mappos.y.stl.num, worker->mappos.z.val);
    p.z.val = get_thing_height_at(worker, &p);
    return p;
}

// Existing lair is a fixed delivery target, not a room to be reselected.
long worker_delivery_length(const struct Thing *worker, const struct Coord3d *from, const struct Thing *target,
    const struct Thing *trap, SpDiggerTaskType task, struct Coord3d *pos)
{
    if (task == DigTsk_PicksUpCrateToArm)
    {
        if (thing_is_invalid(trap) || trap->class_id != TCls_Trap || trap->owner != worker->owner || trap->trap.num_shots != 0)
            return -1;
        struct Coord3d p = worker_pickup_position(worker, trap);
        long d = creature_route_length(worker, from, &p, NavRtF_Physical);
        if (d >= 0 && pos != NULL) *pos = p;
        return d;
    }
    if (task == DigTsk_SaveUnconscious)
    {
        if (!creature_can_do_healing_sleep(target) || !game.conf.rules[worker->owner].workers.drag_to_lair) return -1;
        struct Room *lair = get_creature_lair_room(target);
        if (!room_is_invalid(lair))
        {
            const struct CreatureControl *ctrl = creature_control_get_from_thing(target);
            const struct Thing *totem = thing_get(ctrl->lairtng_idx);
            if (thing_is_invalid(totem)) return -1;
            struct Coord3d p = worker_pickup_position(worker, totem);
            long d = creature_route_length(worker, from, &p, NavRtF_Physical);
            if (d >= 0 && pos != NULL) *pos = p;
            return d;
        }
        if (game.conf.rules[worker->owner].workers.drag_to_lair != 2) return -1;
    }
    RoomRole role = worker_task_role(task);
    if (!role) return -1;
    long length = -1;
    worker_find_delivery_room(worker, from, role, target, NULL, pos, &length);
    return length;
}

struct WorkerRetry {
    GameTurn turn;
    uint32_t epoch;
    ThingIndex target, trap;
    int32_t creation, trap_creation;
    SubtlCodedCoords tile;
    PlayerNumber owner;
    SpDiggerTaskType task;
    TbBool valid;
};
static struct WorkerRetry worker_retries[WORKER_RETRY_SLOTS][WORKER_RETRY_WAYS];

static TbBool worker_retry_live(const struct WorkerRetry *retry, GameTurn now)
{
    return retry->valid && retry->epoch == ariadne_worker_access_epoch() &&
        now >= retry->turn && now-retry->turn < WORKER_RETRY_TURNS;
}
static TbBool worker_retry_matches(const struct WorkerRetry *retry, PlayerNumber owner, const struct Thing *target,
    const struct Thing *trap, SpDiggerTaskType task)
{
    GameTurn now = get_gameturn();
    return worker_retry_live(retry,now) && retry->owner == owner && retry->task == task && retry->target == target->index &&
        retry->creation == target->creation_turn && retry->tile == get_subtile_number(target->mappos.x.stl.num,target->mappos.y.stl.num) &&
        retry->trap == (thing_is_invalid(trap) ? 0 : trap->index) && retry->trap_creation == (thing_is_invalid(trap) ? 0 : trap->creation_turn);
}

static struct WorkerRetry *worker_retry_slot(PlayerNumber owner, const struct Thing *target, const struct Thing *trap, SpDiggerTaskType task)
{
    uint32_t key = ((uint32_t)target->index * 2654435761u) ^ ((uint32_t)owner * 16777619u) ^ ((uint32_t)task * 65537u);
    if (!thing_is_invalid(trap)) key ^= (uint32_t)trap->index * 2246822519u;
    struct WorkerRetry *set = worker_retries[key & (WORKER_RETRY_SLOTS-1)];
    struct WorkerRetry *free_slot = NULL, *oldest = &set[0];
    GameTurn now = get_gameturn();
    for (unsigned i=0; i<WORKER_RETRY_WAYS; ++i) {
        struct WorkerRetry *r = &set[i];
        if (worker_retry_matches(r,owner,target,trap,task)) return r;
        if (!worker_retry_live(r,now)) { if (!free_slot) free_slot=r; }
        else if (r->turn < oldest->turn) oldest=r;
    }
    return free_slot ? free_slot : oldest;
}

static void worker_retry_note(struct WorkerRetry *retry, PlayerNumber owner, const struct Thing *target,
    const struct Thing *trap, SpDiggerTaskType task)
{
    // Retry a temporary dispatch failure at most every 30 turns. Unrelated
    // map revisions do not cancel the cooldown; a new map/load does.
    *retry = (struct WorkerRetry){get_gameturn(), ariadne_worker_access_epoch(),target->index,
        thing_is_invalid(trap)?0:trap->index,target->creation_turn,thing_is_invalid(trap)?0:trap->creation_turn,
        get_subtile_number(target->mappos.x.stl.num,target->mappos.y.stl.num),owner,task,true};
}

struct WorkerCandidate { struct Thing *thing; long bound; };
static int worker_candidate_compare(const void *pa, const void *pb)
{
    const struct WorkerCandidate *a = pa, *b = pb;
    if (a->bound != b->bound) return a->bound < b->bound ? -1 : 1;
    return (a->thing->index > b->thing->index) - (a->thing->index < b->thing->index);
}
static TbBool worker_available_for_dispatch(const struct Thing *worker)
{
    if (!worker_can_act(worker)) return false;
    const struct CreatureControl *ctrl = creature_control_get_from_thing(worker);
    if (creature_control_invalid(ctrl) || ctrl->digger.last_did_job != SDLstJob_None) return false;
    return (worker->active_state == CrSt_ImpDoingNothing ||
        (worker->active_state == CrSt_MoveToPosition && worker->continue_state == CrSt_ImpDoingNothing)) &&
        get_gameturn()-ctrl->idle.start_gameturn > 1;
}

// The destination leg depends on the worker's physical profile, not where the
// worker starts. Reuse it across candidates during this dispatch only.
struct WorkerDeliveryMemo { int32_t sx, sy, sz, nav; ThingModel model; TbBool lava, flying; long length; };
static long worker_memo_delivery(struct WorkerDeliveryMemo *memo, unsigned int *count,
    const struct Thing *worker, const struct Coord3d *pickup, const struct Thing *target, const struct Thing *trap, SpDiggerTaskType task)
{
    struct WorkerDeliveryMemo key = {worker->clipbox_size_xy, worker->mappos.z.val, worker->clipbox_size_z, (uint16_t)thing_nav_block_sizexy(worker),
        worker->model, creature_can_travel_over_lava(worker), !!(worker->movement_flags & TMvF_Flying), -1};
    for (unsigned int i=0; i<*count; i++)
    {
        const struct WorkerDeliveryMemo *m = &memo[i];
        if (m->sx==key.sx && m->sy==key.sy && m->sz==key.sz && m->nav==key.nav && m->model==key.model && m->lava==key.lava && m->flying==key.flying)
            return m->length;
    }
    key.length = worker_delivery_length(worker, pickup, target, trap, task, NULL);
    if (*count < 32) memo[(*count)++] = key;
    return key.length;
}

// 0: no assignment; 1: requester assigned; 2: another available worker assigned.
// Local manual drop requests keep their explicit worker and existing priority.
long worker_assign_transport(struct Thing *requester, struct Thing *target, struct Thing *trap,
    SpDiggerTaskType task, TbBool choose_best)
{
    if (!thing_exists(target) || thing_is_dragged_or_pulled(target) || thing_is_picked_up(target)) return 0;
    PlayerNumber owner = requester->owner;
    if (task == DigTsk_PicksUpGoldPile)
    {
        if (!worker_gold_needs_carrier(owner, target)) return 0;
    }
    else if (imp_will_soon_be_getting_object(owner, target)) return 0;
    if (task == DigTsk_PicksUpCrateToArm && (thing_is_invalid(trap) || imp_will_soon_be_arming_trap(trap))) return 0;
    struct WorkerRetry *retry = worker_retry_slot(owner, target, trap, task);
    if (choose_best && worker_retry_matches(retry, owner, target, trap, task)) return 0;
    RoomRole role = worker_task_role(task);
    // Keep missing/full-room notifications; do not generate misleading "cannot
    // reach room" warnings for an unassigned task with no physical route.
    if (role && role != RoRoF_LairStorage)
    {
        struct Room *room = (role == RoRoF_PowersStorage || role == RoRoF_CratesStorage) ?
            find_room_of_role_with_spare_room_item_capacity(owner,role) : find_room_of_role_with_spare_capacity(owner,role,1);
        if (room_is_invalid(room))
        {
            update_cannot_find_room_of_role_wth_spare_capacity_event(owner, requester, role);
            // Manual collection of loose gold into the worker's pocket is legal.
            if (task != DigTsk_PicksUpGoldPile || choose_best) {
                if (choose_best) worker_retry_note(retry,owner,target,trap,task);
                return 0;
            }
        }
    }
    struct WorkerCandidate candidates[CREATURES_COUNT];
    unsigned int count = 0;
    if (worker_can_act(requester)) candidates[count++] = (struct WorkerCandidate){requester,0};
    if (choose_best)
    {
        struct Dungeon *dungeon = get_dungeon(owner);
        unsigned int visited = 0;
        if (!dungeon_invalid(dungeon)) for (ThingIndex idx = dungeon->digger_list_start; idx != 0; )
        {
            struct Thing *worker = thing_get(idx);
            struct CreatureControl *ctrl = creature_control_get_from_thing(worker);
            if (thing_is_invalid(worker) || creature_control_invalid(ctrl)) { ERRORLOG("Jump to invalid creature detected"); break; }
            idx = ctrl->players_next_creature_idx;
            if (++visited > CREATURES_COUNT) { ERRORLOG("Infinite loop detected when sweeping creatures list"); break; }
            if (worker == requester || !worker_available_for_dispatch(worker) || count >= CREATURES_COUNT) continue;
            candidates[count++] = (struct WorkerCandidate){worker,0};
        }
    }
    // Reject disconnected candidates before ranking, delivery-room scans,
    // and both expensive legs of a route search. A new worker entering a
    // different component is not excluded by an earlier worker's failure.
    struct Coord3d target_center = target->mappos;
    target_center.x.val = subtile_coord_center(target_center.x.stl.num);
    target_center.y.val = subtile_coord_center(target_center.y.stl.num);
    unsigned int eligible_count = 0;
    for (unsigned int i=0; i<count; i++)
    {
        struct Thing *worker = candidates[i].thing;
        if (ariadne_worker_route_disconnected(worker,&worker->mappos,&target_center)) continue;
        candidates[eligible_count++] = (struct WorkerCandidate){worker,get_chessboard_distance(&worker->mappos,&target_center)};
    }
    count = eligible_count;
    if (count > 1) qsort(candidates,count,sizeof(candidates[0]),worker_candidate_compare);
    struct WorkerDeliveryMemo memo[32]; unsigned int memo_count=0;
    struct Thing *best_worker = NULL;
    long best = INT32_MAX;
    for (unsigned int i=0; i<count; i++)
    {
        struct Thing *worker = candidates[i].thing;
        if (candidates[i].bound >= best) break;
        if (task == DigTsk_PicksUpGoldPile && worker_free_gold_capacity(worker) <= 0) continue;
        struct Coord3d p = worker_pickup_position(worker,target);
        if (thing_in_wall_at(worker,&p)) continue;
        long delivery = worker_memo_delivery(memo,&memo_count,worker,&p,target,trap,task);
        if (delivery < 0 && task == DigTsk_PicksUpGoldPile && !choose_best) delivery=0;
        if (delivery < 0 || candidates[i].bound >= best-delivery) continue;
        long pickup = creature_route_length(worker,&worker->mappos,&p,NavRtF_Physical);
        if (pickup < 0 || pickup >= best-delivery) continue;
        best = pickup+delivery;
        best_worker = worker;
    }
    if (best_worker != NULL)
    {
        struct WorkerClaims *claims = worker_claim_refresh(owner);
        if (setup_person_move_to_coord(best_worker,&target->mappos,NavRtF_Physical))
        {
            struct CreatureControl *ctrl = creature_control_get_from_thing(best_worker);
            best_worker->continue_state = worker_task_state(task);
            if (task == DigTsk_PickUpUnconscious || task == DigTsk_SaveUnconscious)
                ctrl->pickup_creature_id = target->index;
            else if (task != DigTsk_PicksUpGoldPile)
                ctrl->pickup_object_id = target->index;
            if (task == DigTsk_PicksUpCrateToArm) ctrl->arming_thing_id = trap->index;
            if (claims != NULL) worker_claim_insert(claims,best_worker,ctrl);
            if (worker_retry_matches(retry,owner,target,trap,task)) retry->valid = false;
            return best_worker == requester ? 1 : 2;
        }
    }
    if (choose_best) worker_retry_note(retry,owner,target,trap,task);
    return 0;
}

long worker_assign_crate_to_trap(struct Thing *requester, struct Thing *crate, TbBool choose_best)
{
    const struct StructureList *list = get_list_for_thing_class(TCls_Trap);
    unsigned int visited = 0;
    for (ThingIndex idx = list->index; idx != 0; )
    {
        struct Thing *trap = thing_get(idx);
        if (thing_is_invalid(trap)) { ERRORLOG("Jump to invalid thing detected"); break; }
        idx = trap->next_of_class;
        if (++visited > list->count) { ERRORLOG("Infinite loop detected when sweeping things list"); break; }
        if (trap->owner != requester->owner || trap->trap.num_shots != 0 ||
            trap->model != crate_thing_to_workshop_item_model(crate) || imp_will_soon_be_arming_trap(trap)) continue;
        long result = worker_assign_transport(requester,crate,trap,DigTsk_PicksUpCrateToArm,choose_best);
        if (result != 0) return result;
    }
    return 0;
}

void force_any_creature_dragging_owned_thing_to_drop_it(struct Thing *dragtng)
{
    if (thing_is_dragged_or_pulled(dragtng))
    {
        struct Thing *creatng;
        creatng = find_creature_dragging_thing(dragtng);
        // If found a creature dragging the thing, reset it so it will drop the thing
        if (!thing_is_invalid(creatng)) {
            set_start_state(creatng);
        }
    }
}

void force_any_creature_dragging_thing_to_drop_it(struct Thing *dragtng)
{
    TRACE_THING(dragtng);
    if (thing_is_dragged_or_pulled(dragtng))
    {
        struct Thing *creatng;
        creatng = find_creature_dragging_thing(dragtng);
        // If found a creature dragging the thing, reset it so it will drop the thing
        if (!thing_is_invalid(creatng)) {
            SYNCDBG(8,"Reset %s index %d",thing_model_name(creatng),(int)creatng->index);
            set_start_state(creatng);
        } else {
            WARNDBG(4,"Can't find creature dragging %s index %d",thing_model_name(dragtng),(int)dragtng->index);
        }
    }
}

struct Thing *check_for_empty_trap_for_imp_not_being_armed(struct Thing *digger, long trpmodel)
{
    struct Thing *thing;
    long i;
    unsigned long k;
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_Trap);
    k = 0;
    i = slist->index;
    while (i > 0)
    {
        thing = thing_get(i);
        if (thing_is_invalid(thing))
          break;
        i = thing->next_of_class;
        // Per-thing code
        if ( (thing->model == trpmodel) && (thing->trap.num_shots == 0) && (thing->owner == digger->owner) )
        {
            if ( !imp_will_soon_be_arming_trap(thing) )
            {
                return thing;
            }
        }
        // Per-thing code ends
        k++;
        if (k > slist->count)
        {
          ERRORLOG("Infinite loop detected when sweeping things list");
          break;
        }
    }
    return INVALID_THING;
}

long check_out_unprettied_or_unconverted_area(struct Thing *thing)
{
    struct Dungeon *dungeon;
    struct DiggerStack *dstack;
    struct Coord3d navpos;
    SYNCDBG(9,"Starting");
    dungeon = get_dungeon(thing->owner);
    int min_dist;
    int min_taskid;
    struct Coord3d min_pos;
    MapSubtlCoord srcstl_x;
    MapSubtlCoord srcstl_y;
    min_dist = 28;
    srcstl_x = thing->mappos.x.stl.num;
    srcstl_y = thing->mappos.y.stl.num;
    int i;
    for (i=0; i < dungeon->digger_stack_length; i++)
    {
        dstack = &dungeon->digger_stack[i];
        if ((dstack->task_type != DigTsk_ImproveDungeon) && (dstack->task_type != DigTsk_ConvertDungeon)) {
            continue;
        }
        MapSubtlCoord stl_x;
        MapSubtlCoord stl_y;
        MapSlabCoord slb_x;
        MapSlabCoord slb_y;
        stl_x = stl_num_decode_x(dstack->stl_num);
        stl_y = stl_num_decode_y(dstack->stl_num);
        slb_x = subtile_slab(stl_x);
        slb_y = subtile_slab(stl_y);
        int new_dist;
        new_dist = chessboard_distance(srcstl_x, srcstl_y, stl_x, stl_y);
        if (new_dist >= min_dist) {
            continue;
        }
        if (dstack->task_type == DigTsk_ImproveDungeon)
        {
            if (!check_place_to_pretty_excluding(thing, slb_x, slb_y)) {
                // Task is no longer valid
                dstack->task_type = DigTsk_None;
                continue;
            }
            if (!imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
            {
                navpos.x.val = subtile_coord_center(stl_x);
                navpos.y.val = subtile_coord_center(stl_y);
                navpos.z.val = get_thing_height_at(thing, &navpos);
                if (creature_can_navigate_to_with_storage(thing, &navpos, NavRtF_Default))
                {
                    min_taskid = 1;
                    min_dist = new_dist;
                    min_pos.x.val = navpos.x.val;
                    min_pos.y.val = navpos.y.val;
                    min_pos.z.val = navpos.z.val;
                }
            }
        } else
        if (dstack->task_type == DigTsk_ConvertDungeon)
        {
          if (!check_place_to_convert_excluding(thing, slb_x, slb_y)) {
              // Task is no longer valid
              dstack->task_type = DigTsk_None;
              continue;
          }
          if (!imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
          {
              navpos.x.val = subtile_coord_center(stl_x);
              navpos.y.val = subtile_coord_center(stl_y);
              navpos.z.val = get_thing_height_at(thing, &navpos);
              if (creature_can_navigate_to_with_storage(thing, &navpos, NavRtF_Default))
              {
                  min_taskid = 2;
                  min_dist = new_dist;
                  min_pos.x.val = navpos.x.val;
                  min_pos.y.val = navpos.y.val;
                  min_pos.z.val = navpos.z.val;
              }
          }
        } else
        {
            ERRORLOG("Invalid stack type; cleared");
            dstack->task_type = DigTsk_None;
        }
    }
    if (min_dist == 28)
      return 0;
    if (!setup_person_move_to_coord(thing, &min_pos, NavRtF_Default))
    {
        ERRORLOG("Digger can navigate but not move to.");
        return 0;
    }
    if (min_taskid == 1)
    {
        thing->continue_state = CrSt_ImpArrivesAtImproveDungeon;
        return 1;
    } else
    {
        thing->continue_state = CrSt_ImpArrivesAtConvertDungeon;
        return 1;
    }
    return 0;
}

static TbBool imp_will_soon_be_converting_at_excluding(struct Thing *creatng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    int owner;
    int continue_state;
    struct CreatureControl *cctrl;
    struct Coord3d pos2;

    pos2.x.stl.num = stl_x;
    pos2.x.stl.pos = 0;
    pos2.y.stl.num = stl_y;
    pos2.y.stl.pos = 0;
    owner = creatng->owner;
    struct Dungeon *dungeon = get_dungeon(owner);
    struct Thing *thing = thing_get(dungeon->digger_list_start);
    int k = 0;


    while (!thing_is_invalid(thing))
    {
        if ((thing->alloc_flags & TAlF_IsInLimbo) == 0 && (thing->state_flags & TF1_InCtrldLimbo) == 0)
        {
          if (thing->active_state == CrSt_MoveToPosition)
              continue_state = thing->continue_state;
          else
              continue_state = thing->active_state;
          if (continue_state == CrSt_ImpArrivesAtConvertDungeon)
          {
              cctrl = creature_control_get_from_thing(thing);
              if (cctrl->moveto_pos.x.stl.num == stl_x && cctrl->moveto_pos.y.stl.num == stl_y)
              {
                  MapCoordDelta loop_distance = get_chessboard_distance(&thing->mappos, &pos2);
                  MapCoordDelta imp_distance = get_chessboard_distance(&creatng->mappos, &pos2);
                  if (loop_distance <= imp_distance || loop_distance - imp_distance <= 6 * COORD_PER_STL)
                      return true;
              }
          }
        }
        thing = thing_get(creature_control_get_from_thing(thing)->players_next_creature_idx);

        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            return false;
        }
    }
    return false;
}

TbBool check_out_unconverted_spot(struct Thing *creatng, MapSlabCoord slb_x, MapSlabCoord slb_y)
{
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    if ((slb_x < 0) || (slb_x >= game.map_tiles_x)) {
        return false;
    }
    if ((slb_y < 0) || (slb_y >= game.map_tiles_y)) {
        return false;
    }
    if (!check_place_to_convert_excluding(creatng, slb_x, slb_y))
    {
        return false;
    }
    stl_x = slab_subtile_center(slb_x);
    stl_y = slab_subtile_center(slb_y);
    if (imp_will_soon_be_converting_at_excluding(creatng, stl_x, stl_y)) {
        return false;
    }
    if (!setup_person_move_to_position(creatng, stl_x, stl_y, NavRtF_Default)) {
        return false;
    }
    creatng->continue_state = CrSt_ImpArrivesAtConvertDungeon;
    return true;
}

long check_out_unconverted_spiral(struct Thing *thing, long nslabs)
{
    const struct Around *arnd;
    long slb_x;
    long slb_y;
    long slabi;
    long arndi;
    long i;
    long imax;
    long k;
    SYNCDBG(9,"Starting");
    TRACE_THING(thing);

    slb_x = subtile_slab(thing->mappos.x.stl.num);
    slb_y = subtile_slab(thing->mappos.y.stl.num);
    imax = 2;
    arndi = THING_RANDOM(thing, 4);
    for (slabi = 0; slabi < nslabs; slabi++)
    {
        {
          arnd = &small_around[arndi];
          {
              slb_x += arnd->delta_x;
              slb_y += arnd->delta_y;
              if (check_out_unconverted_spot(thing, slb_x, slb_y)) {
                  return 1;
              }
          }
          arndi = (arndi + 1) & 3;
          i = 1;
        }
        for (k = 0; k < 4; k++)
        {
          arnd = &small_around[arndi];
          for (; i < imax; i++)
          {
              slb_x += arnd->delta_x;
              slb_y += arnd->delta_y;
              if (check_out_unconverted_spot(thing, slb_x, slb_y)) {
                  return 1;
              }
          }
          arndi = (arndi + 1) & 3;
          i = 0;
        }
        imax += 2;
    }
    return 0;
}

TbBool check_out_unprettied_spot(struct Thing *creatng, long slb_x, long slb_y)
{
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    if ((slb_x < 0) || (slb_x >= game.map_tiles_x)) {
        return false;
    }
    if ((slb_y < 0) || (slb_y >= game.map_tiles_y)) {
        return false;
    }
    if (!check_place_to_pretty_excluding(creatng, slb_x, slb_y)) {
        return false;
    }
    stl_x = slab_subtile_center(slb_x);
    stl_y = slab_subtile_center(slb_y);
    if (imp_will_soon_be_working_at_excluding(creatng, stl_x, stl_y)) {
        return false;
    }
    if (!setup_person_move_to_position(creatng, stl_x, stl_y, NavRtF_Default)) {
        return false;
    }
    creatng->continue_state = CrSt_ImpArrivesAtImproveDungeon;
    return true;
}

long check_out_unprettied_spiral(struct Thing *thing, long nslabs)
{
    const struct Around *arnd;
    long slb_x;
    long slb_y;
    long slabi;
    long arndi;
    long i;
    long imax;
    long k;
    SYNCDBG(9,"Starting");
    TRACE_THING(thing);

    slb_x = subtile_slab(thing->mappos.x.stl.num);
    slb_y = subtile_slab(thing->mappos.y.stl.num);
    imax = 2;
    arndi = THING_RANDOM(thing, 4);
    for (slabi = 0; slabi < nslabs; slabi++)
    {
        {
          arnd = &small_around[arndi];
          {
              slb_x += arnd->delta_x;
              slb_y += arnd->delta_y;
              if (check_out_unprettied_spot(thing, slb_x, slb_y))
              {
                  return 1;
              }
          }
          arndi = (arndi + 1) & 3;
          i = 1;
        }
        for (k = 0; k < 4; k++)
        {
          arnd = &small_around[arndi];
          for (; i < imax; i++)
          {
              slb_x += arnd->delta_x;
              slb_y += arnd->delta_y;
              if (check_out_unprettied_spot(thing, slb_x, slb_y))
              {
                  return 1;
              }
          }
          arndi = (arndi + 1) & 3;
          i = 0;
        }
        imax += 2;
    }
    return 0;
}

long check_place_to_convert_excluding(struct Thing *creatng, MapSlabCoord slb_x, MapSlabCoord slb_y)
{
    if (!player_can_claim_slab(creatng->owner, slb_x, slb_y))
    {
        return 0;
    }
    TRACE_THING(creatng);
    unsigned long k = 0;
    struct Map *mapblk = get_map_block_at(slab_subtile_center(slb_x), slab_subtile_center(slb_y));
    long i = get_mapwho_thing_index(mapblk);
    while (i != 0)
    {
        struct Thing *thing = thing_get(i);
        TRACE_THING(thing);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_on_mapblk;
        // Per thing code start
        if ( thing_is_creature(thing) && (thing->index != creatng->index) )
        {
            if (!thing_is_picked_up(thing) && (thing->active_state == CrSt_ImpConvertsDungeon)) {
                SYNCDBG(8,"The slab %d,%d is already being converted by %s index %d",
                    (int)slb_x,(int)slb_y,thing_model_name(thing),(int)thing->index);
                return 0;
            }
            else if ((thing->alloc_flags & TAlF_IsControlled) != 0)
            {
                if (players_are_mutual_allies(thing->owner, creatng->owner))
                {
                    TbBool claimable = (thing->owner == creatng->owner) ? true : player_can_claim_slab(thing->owner, slb_x, slb_y);
                    if (claimable)
                    {
                        struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
                        if (cctrl->active_instance_id == CrInst_FIRST_PERSON_DIG)
                        {
                            return 0;
                        }
                    }
                }
            }
        }
        // Per thing code end
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return 1;
}

long check_place_to_pretty_excluding(struct Thing *creatng, MapSlabCoord slb_x, MapSlabCoord slb_y)
{
    struct SlabMap *slb;
    SYNCDBG(19,"Starting");
    TRACE_THING(creatng);
    slb = get_slabmap_block(slb_x, slb_y);
    if (slb->kind != SlbT_PATH) {
        SYNCDBG(8,"The slab %d,%d is not a valid kind %d",(int)slb_x, (int)slb_y, (int)slb->kind);
        return 0;
    }
    struct Map *mapblk;
    mapblk = get_map_block_at(slab_subtile_center(slb_x), slab_subtile_center(slb_y));
    if (!map_block_revealed(mapblk, creatng->owner)) {
        SYNCDBG(8,"The slab %d,%d is not revealed",(int)slb_x, (int)slb_y);
        return 0;
    }
    if (!slab_by_players_land(creatng->owner, slb_x, slb_y)) {
        SYNCDBG(8,"The slab %d,%d is not by players land",(int)slb_x, (int)slb_y);
        return 0;
    }
    struct Thing *thing;
    long i;
    unsigned long k;
    k = 0;
    i = get_mapwho_thing_index(mapblk);
    while (i != 0)
    {
        thing = thing_get(i);
        TRACE_THING(thing);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_on_mapblk;
        // Per thing code start
        if ( thing_is_creature(thing) && (thing->index != creatng->index) )
        {
            if (!thing_is_picked_up(thing) && (thing->active_state == CrSt_ImpImprovesDungeon)) {
                SYNCDBG(8,"The slab %d,%d is already being improved by %s index %d",
                    (int)slb_x,(int)slb_y,thing_model_name(thing),(int)thing->index);
                return 0;
            }
        }
        // Per thing code end
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return 1;
}

static int check_out_unreinforced_spiral(struct Thing *thing, int number_of_iterations)
{
    int spiral_direction;
    int direction_step_count;
    int next_direction;
    int current_iteration;
    const struct Around *ar;
    MapSubtlCoord stl_y;
    MapSubtlCoord stl_x;

    struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
    current_iteration = 0;
    MapSlabCoord slb_x = subtile_slab(thing->mappos.x.stl.num);
    MapSlabCoord slb_y = subtile_slab(thing->mappos.y.stl.num);
    int steps_per_direction = 2;

    while (number_of_iterations > current_iteration)
    {
        --slb_x;
        --slb_y;
        spiral_direction = 0;
        do
        {
            direction_step_count = 0;
            next_direction = spiral_direction + 1;
            ar = &small_around[(spiral_direction + 1) & 3];
            if (steps_per_direction > 0)
            {
                while (1)
                {
                    slb_x += ar->delta_x;
                    slb_y += ar->delta_y;
                    if (slb_x >= 0 && slb_x < game.map_tiles_x && slb_y >= 0 && slb_y < game.map_tiles_y && check_place_to_reinforce(thing, slb_x, slb_y) > 0)
                    {
                        SubtlCodedCoords stl_num = get_subtile_number_at_slab_center(slb_x,slb_y);
                        if (check_out_uncrowded_reinforce_position(thing, stl_num, &stl_x, &stl_y) > 0)
                        {
                            if (setup_person_move_to_position(thing, stl_x, stl_y, 0))
                            {
                                thing->continue_state = CrSt_ImpArrivesAtReinforce;
                                cctrl->digger.working_stl = stl_num;
                                cctrl->digger.consecutive_reinforcements = 0;
                                return 1;
                            }
                        }
                    }
                    if (steps_per_direction <= ++direction_step_count)
                        break;
                }
            }
            spiral_direction = next_direction;
        } while (next_direction < 4);
        ++current_iteration;
        steps_per_direction += 2;
    }

    return 0;
}

static long check_out_unreinforced_place(struct Thing *thing)
{
    SubtlCodedCoords working_stl;
    SubtlCodedCoords stl_num;
    struct CreatureControl *cctrl;
    int direction_attempt_count;
    MapSubtlCoord stl_y;
    MapSubtlCoord stl_x;

    const char around_indexes[16] =
        {0, 1, 1, 0,
         1, 2, 3, 3,
         2, 0, 0, 0,
         0, 0, 0, 0};

    cctrl = creature_control_get_from_thing(thing);
    working_stl = cctrl->digger.working_stl;
    if (working_stl == 0)
        return check_out_unreinforced_spiral(thing, 1) != 0;
    const MapSlabCoord working_slb_x = subtile_slab(stl_num_decode_x(working_stl));
    const MapSlabCoord working_slb_y = subtile_slab(stl_num_decode_y(working_stl));
    if ((int)abs(subtile_slab(thing->mappos.x.stl.num) - working_slb_x) >= 3 || (int)abs(subtile_slab(thing->mappos.y.stl.num) - working_slb_y) >= 3)
    {
        return check_out_unreinforced_spiral(thing, 1) != 0;
    }

    MapSubtlCoord uncrowded_stl_x,uncrowded_stl_y;
    if (check_place_to_reinforce(thing, working_slb_x, working_slb_y) > 0
        && check_out_uncrowded_reinforce_position(thing, cctrl->digger.working_stl, &uncrowded_stl_x, &uncrowded_stl_y) > 0
        && setup_person_move_to_position(thing, uncrowded_stl_x, uncrowded_stl_y, 0)
        )
    {
        thing->continue_state = CrSt_ImpArrivesAtReinforce;
        return true;
    }
    else
    {
        unsigned int ar_idx_x = thing->mappos.x.stl.num % 3u;
        unsigned int ar_idx_y = 3 * (thing->mappos.y.stl.num % 3u);

        direction_attempt_count = 0;
        int around_idx = around_indexes[ar_idx_y + ar_idx_x];
        while (1)
        {
            MapSlabCoord x = working_slb_x + small_around[around_idx].delta_x;
            MapSlabCoord y = working_slb_y + small_around[around_idx].delta_y;
            if (check_place_to_reinforce(thing, x, y) > 0)
            {
                stl_num = get_subtile_number_at_slab_center(x,y);

                if (check_out_uncrowded_reinforce_position(thing, stl_num, &stl_x, &stl_y) > 0)
                {
                    if (setup_person_move_to_position(thing, stl_x, stl_y, 0))
                        break;
                }
            }
            direction_attempt_count += 2;
            around_idx = (around_idx + 2) % SMALL_AROUND_LENGTH;
            if (direction_attempt_count >= 4)
            {
                cctrl->digger.working_stl = 0;
                return check_out_unreinforced_spiral(thing, 1) != 0;
            }
        }
        thing->continue_state = CrSt_ImpArrivesAtReinforce;
        cctrl->digger.working_stl = stl_num;
        cctrl->digger.consecutive_reinforcements = 0;
        return 1;
    }
}

static TbBool check_out_unreinforced_area(struct Thing *spdigtng)
{
    long distance;
    struct Coord3d reinforce_pos;
    SubtlCodedCoords final_working_stl;

    struct CreatureControl *cctrl = creature_control_get_from_thing(spdigtng);
    long min_distance = 28;

    struct Dungeon *dungeon = get_dungeon(spdigtng->owner);
    MapSubtlCoord spdig_stl_x = spdigtng->mappos.x.stl.num;
    MapSubtlCoord spdig_stl_y = spdigtng->mappos.y.stl.num;
    for (int i = 0; dungeon->digger_stack_length > i; i++)
    {
        struct DiggerStack *dstack = &dungeon->digger_stack[i];
        if (dstack->task_type == DigTsk_ReinforceWall)
        {
            SubtlCodedCoords stl_num = dstack->stl_num;

            MapSubtlCoord wall_stl_x = stl_num_decode_x(dstack->stl_num);
            MapSubtlCoord wall_stl_y = stl_num_decode_y(dstack->stl_num);

            MapSlabCoord wall_slb_x = subtile_slab(wall_stl_x);
            MapSlabCoord wall_slb_y = subtile_slab(wall_stl_y);

            distance = chessboard_distance(spdig_stl_x, spdig_stl_y, wall_stl_x, wall_stl_y);
            if ( min_distance > distance )
            {
                MapSubtlCoord reinforce_stl_x;
                MapSubtlCoord reinforce_stl_y;
                if ( check_place_to_reinforce(spdigtng, wall_slb_x, wall_slb_y) <= 0 )
                {
                    dstack->task_type = CrSt_Unused;
                }
                else if ( check_out_uncrowded_reinforce_position(spdigtng, stl_num, &reinforce_stl_x, &reinforce_stl_y) > 0)
                {
                    reinforce_pos.x.stl.num = reinforce_stl_x;
                    reinforce_pos.y.stl.num = reinforce_stl_y;
                    min_distance = distance;
                    final_working_stl = stl_num;
                }
            }
        }
    }
    if ( min_distance == 28 || !setup_person_move_to_coord(spdigtng, &reinforce_pos, 0) )
        return false;
    spdigtng->continue_state = CrSt_ImpArrivesAtReinforce;
    cctrl->digger.working_stl = final_working_stl;
    cctrl->digger.consecutive_reinforcements = 0;
    return true;
}

TbBool check_out_unconverted_place(struct Thing *thing)
{
    long stl_x;
    long stl_y;
    long slb_x;
    long slb_y;
    SYNCDBG(19,"Starting for %s index %d",thing_model_name(thing),(int)thing->index);
    TRACE_THING(thing);
    slb_x = subtile_slab(thing->mappos.x.stl.num);
    slb_y = subtile_slab(thing->mappos.y.stl.num);
    stl_x = slab_subtile_center(slb_x);
    stl_y = slab_subtile_center(slb_y);
    if (check_place_to_convert_excluding(thing, slb_x, slb_y)
      && !imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
    {
        if (setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Default))
        {
            thing->continue_state = CrSt_ImpArrivesAtConvertDungeon;
            return true;
        }
    }
    if (check_out_unconverted_spiral(thing, 1))
    {
        return true;
    }
    return false;
}

long check_out_unprettied_place(struct Thing *thing)
{
    long stl_x;
    long stl_y;
    long slb_x;
    long slb_y;
    SYNCDBG(19, "Starting for %s index %d", thing_model_name(thing), (int)thing->index);
    TRACE_THING(thing);
    slb_x = subtile_slab(thing->mappos.x.stl.num);
    slb_y = subtile_slab(thing->mappos.y.stl.num);
    stl_x = slab_subtile_center(slb_x);
    stl_y = slab_subtile_center(slb_y);
    if (check_place_to_pretty_excluding(thing, slb_x, slb_y) && !imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
    {
        if (setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Default))
        {
            thing->continue_state = CrSt_ImpArrivesAtImproveDungeon;
            return true;
        }
  }
  if ( check_out_unprettied_spiral(thing, 1) )
  {
      return true;
  }
  return false;
}

/**
 * Checks if given special digger is digging a slab which cannot be destroyed.
 * @param creatng
 * @return
 */
TbBool is_digging_indestructible_place(const struct Thing *creatng)
{
    struct CreatureControl *cctrl;
    cctrl = creature_control_get_from_thing(creatng);
    MapSlabCoord slb_x;
    MapSlabCoord slb_y;
    slb_x = subtile_slab(stl_num_decode_x(cctrl->digger.task_stl));
    slb_y = subtile_slab(stl_num_decode_y(cctrl->digger.task_stl));
    SYNCDBG(19,"Starting for %s index %d at %d,%d",thing_model_name(creatng),(int)creatng->index,(int)slb_x,(int)slb_y);
    // Note that digger task position stores the central subtile on slab to be excavated
    // which happens to be the same subtile as one stored in keeper map tasks
    long task_idx;
    task_idx = find_dig_from_task_list(creatng->owner, cctrl->digger.task_stl);
    if (task_idx != -1)
    {
        struct SlabMap *slb;
        slb = get_slabmap_block(slb_x, slb_y);
        if (slab_kind_is_indestructible(slb->kind)) {
            return true;
        }
    }
    return false;
}

long check_out_undug_place(struct Thing *creatng)
{
    struct CreatureControl *cctrl;
    MapSubtlCoord base_stl_x;
    MapSubtlCoord base_stl_y;
    long i;
    long n;
    SYNCDBG(19,"Starting");
    cctrl = creature_control_get_from_thing(creatng);
    base_stl_x = stl_num_decode_x(cctrl->digger.task_stl);
    base_stl_y = stl_num_decode_y(cctrl->digger.task_stl);
    n = THING_RANDOM(creatng, 4);
    for (i=0; i < 4; i++)
    {
        struct MapTask* mtask;
        SubtlCodedCoords task_pos;
        MapSlabCoord slb_x;
        MapSlabCoord slb_y;
        long task_idx;
        slb_x = subtile_slab(base_stl_x)+small_around[n].delta_x;
        slb_y = subtile_slab(base_stl_y)+small_around[n].delta_y;
        task_pos = get_subtile_number_at_slab_center(slb_x, slb_y);
        task_idx = find_dig_from_task_list(creatng->owner, task_pos);
        if (task_idx != -1)
        {
            MapSubtlCoord mv_x;
            MapSubtlCoord mv_y;
            mv_x = 0; mv_y = 0;
            if (check_place_to_dig_and_get_position(creatng, task_pos, &mv_x, &mv_y)
                && setup_person_move_to_position(creatng, mv_x, mv_y, NavRtF_Physical))
            {
                cctrl->digger.task_idx = task_idx;
                cctrl->digger.task_stl = task_pos;
                mtask = get_task_list_entry(creatng->owner, cctrl->digger.task_idx);
                if (mtask->kind == SDDigTask_MineGold)
                {
                  creatng->continue_state = CrSt_ImpArrivesAtMineGold;
                } else
                {
                  creatng->continue_state = CrSt_ImpArrivesAtDigDirt;
                }
                return 1;
            }
        }
        n = (n + 1) % 4;
    }
    return 0;
}

long get_random_mining_undug_area_position_for_digger_drop(PlayerNumber plyr_idx, MapSubtlCoord *retstl_x, MapSubtlCoord *retstl_y)
{
    struct Dungeon *dungeon;
    dungeon = get_dungeon(plyr_idx);
    long i;
    long n;
    long tsk_max;
    tsk_max = dungeon->highest_task_number;
    if (tsk_max > MAPTASKS_COUNT)
        tsk_max = MAPTASKS_COUNT;
    if (tsk_max > 1)
        n = PLAYER_RANDOM(plyr_idx, tsk_max);
    else
        n = 0;
    for (i=0; i < tsk_max; i++,n=(n+1)%tsk_max)
    {
        struct MapTask *mtask;
        mtask = &dungeon->task_list[n];
        if (mtask->kind == SDDigTask_None)
            continue;
        if (mtask->kind == SDDigTask_MineGold)
        {
            MapSubtlCoord tsk_stl_x;
            MapSubtlCoord tsk_stl_y;
            if (check_place_to_dig_and_get_drop_position(plyr_idx, mtask->coords, &tsk_stl_x, &tsk_stl_y))
            {
                if (can_drop_thing_here(tsk_stl_x, tsk_stl_y, plyr_idx, 1))
                {
                    *retstl_x = tsk_stl_x;
                    *retstl_y = tsk_stl_y;
                    return n;
                }
            }
        }
    }
    return -1;
}

#define UNDUG_MAX_DIST 24
long get_nearest_undug_area_position_for_digger(struct Thing *thing, MapSubtlCoord *retstl_x, MapSubtlCoord *retstl_y)
{
    struct CreatureControl *cctrl;
    struct Dungeon *dungeon;
    dungeon = get_dungeon(thing->owner);
    cctrl = creature_control_get_from_thing(thing);
    struct MapTask *mtask;
    long i;
    long tsk_max;
    tsk_max = dungeon->highest_task_number;
    if (tsk_max > MAPTASKS_COUNT)
        tsk_max = MAPTASKS_COUNT;
    MapSubtlCoord digstl_y;
    MapSubtlCoord digstl_x;
    digstl_x = stl_num_decode_x(cctrl->digger.task_stl);
    digstl_y = stl_num_decode_y(cctrl->digger.task_stl);
    MapSubtlCoord best_dist;
    MapSubtlCoord best_stl_x;
    MapSubtlCoord best_stl_y;
    int best_tsk_id;
    best_dist = UNDUG_MAX_DIST;
    best_tsk_id = -1;
    best_stl_x = -1;
    best_stl_y = -1;
    for (i=0; i < tsk_max; i++)
    {
        mtask = &dungeon->task_list[i];
        if (mtask->kind == SDDigTask_None)
            continue;
        if (mtask->kind != SDDigTask_MineGems)
        {
            SubtlCodedCoords tsk_stl_num;
            MapSubtlCoord tsk_dist;
            tsk_stl_num = mtask->coords;
            tsk_dist = chessboard_distance(digstl_x, digstl_y, stl_num_decode_x(tsk_stl_num), stl_num_decode_y(tsk_stl_num));
            if (tsk_dist < best_dist)
            {
                MapSubtlCoord tsk_stl_x;
                MapSubtlCoord tsk_stl_y;
                if (check_place_to_dig_and_get_position(thing, tsk_stl_num, &tsk_stl_x, &tsk_stl_y))
                {
                    best_dist = tsk_dist;
                    best_tsk_id = i;
                    best_stl_x = tsk_stl_x;
                    best_stl_y = tsk_stl_y;
                }
            }
        }
    }
    if (best_dist >= UNDUG_MAX_DIST) {
        return -1;
    }
    *retstl_x = best_stl_x;
    *retstl_y = best_stl_y;
    return best_tsk_id;
}
#undef UNDUG_MAX_DIST

long check_out_undug_area(struct Thing *thing)
{
    SYNCDBG(19,"Starting");
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    int tsk_id;
    stl_x = -1;
    stl_y = -1;
    tsk_id = get_nearest_undug_area_position_for_digger(thing, &stl_x, &stl_y);
    if (tsk_id < 0) {
        return 0;
    }
    if (!setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Physical)) {
        return 0;
    }
    struct Dungeon *dungeon;
    dungeon = get_dungeon(thing->owner);
    struct CreatureControl *cctrl;
    cctrl = creature_control_get_from_thing(thing);
    struct MapTask *mtask;
    mtask = &dungeon->task_list[tsk_id];
    cctrl->digger.task_idx = tsk_id;
    cctrl->digger.task_stl = mtask->coords;
    if (mtask->kind == SDDigTask_MineGold) {
        thing->continue_state = CrSt_ImpArrivesAtMineGold;
    } else {
        thing->continue_state = CrSt_ImpArrivesAtDigDirt;
    }
    return 1;
}

int add_undug_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct MapTask* mtask;
    long stl_x;
    long stl_y;
    long i;
    SYNCDBG(18,"Starting");
    int remain_num;
    remain_num = max_tasks;
    i = -1;
    while ((remain_num > 0) && (dungeon->digger_stack_length < DIGGER_TASK_MAX_COUNT))
    {
        i = find_next_dig_in_dungeon_task_list(dungeon, i);
        if (i < 0)
            break;
        mtask = get_dungeon_task_list_entry(dungeon, i);
        stl_x = stl_num_decode_x(mtask->coords);
        stl_y = stl_num_decode_y(mtask->coords);
        struct SlabMap *slb;
        slb = get_slabmap_for_subtile(stl_x, stl_y);
        if (!slab_kind_is_indestructible(slb->kind)) // Add only blocks which can be destroyed by digging
        {
            if ( block_has_diggable_side(subtile_slab(stl_x), subtile_slab(stl_y)) )
            {
                add_to_dungeon_imp_stack_using_pos(mtask->coords, DigTsk_DigOrMine, dungeon);
                remain_num--;
            }
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}
int add_gems_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct MapTask* mtask;
    long stl_x;
    long stl_y;
    long i;
    SYNCDBG(18,"Starting");
    int remain_num;
    remain_num = max_tasks;
    i = -1;
    while ((remain_num > 0) && (dungeon->digger_stack_length < DIGGER_TASK_MAX_COUNT))
    {
        i = find_next_dig_in_dungeon_task_list(dungeon, i);
        if (i < 0)
            break;
        mtask = get_dungeon_task_list_entry(dungeon, i);
        stl_x = stl_num_decode_x(mtask->coords);
        stl_y = stl_num_decode_y(mtask->coords);
        if ( subtile_revealed(stl_x, stl_y, dungeon->owner) )
        {
            struct SlabMap *slb;
            slb = get_slabmap_for_subtile(stl_x, stl_y);
            if (slab_kind_is_indestructible(slb->kind)) // Add only blocks which cannot be destroyed by digging
            {
                if ( block_has_diggable_side(subtile_slab(stl_x), subtile_slab(stl_y)) )
                {
                    add_to_dungeon_imp_stack_using_pos(mtask->coords, DigTsk_DigOrMine, dungeon);
                    remain_num--;
                }
            }
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

TbBool add_to_reinforce_stack(long slb_x, long slb_y, SpDiggerTaskType task_type)
{
    if (r_stackpos >= DIGGER_TASK_MAX_COUNT) {
        return false;
    }
    struct DiggerStack *rfstack;
    rfstack = &reinforce_stack[r_stackpos];
    r_stackpos++;
    rfstack->stl_num = get_subtile_number_at_slab_center(slb_x, slb_y);
    rfstack->task_type = task_type;
    return true;
}

long add_to_reinforce_stack_if_need_to(long slb_x, long slb_y, struct Dungeon *dungeon)
{
    if (r_stackpos < DIGGER_TASK_MAX_COUNT - dungeon->digger_stack_length)
    {
        SubtlCodedCoords stl_num = get_subtile_number_at_slab_center(slb_x, slb_y);
        struct SlabMap *slb = get_slabmap_block(slb_x, slb_y);
        if (slab_kind_is_friable_dirt(slb->kind)
          && subtile_revealed(slab_subtile_center(slb_x), slab_subtile_center(slb_y), dungeon->owner)
          && slab_by_players_land(dungeon->owner, slb_x, slb_y)
          && find_in_imp_stack_using_pos(stl_num, DigTsk_ReinforceWall, reinforce_stack, r_stackpos) < 0
          )
        {
            add_to_reinforce_stack(slb_x, slb_y, DigTsk_ReinforceWall);
        }
    }
    return (r_stackpos < DIGGER_TASK_MAX_COUNT - dungeon->digger_stack_length);
}

long add_to_pretty_to_imp_stack_if_need_to(MapSlabCoord slb_x, MapSlabCoord slb_y, struct Dungeon *dungeon, int *remain_num)
{
    MapSubtlCoord stl_x = slab_subtile_center(slb_x);
    MapSubtlCoord stl_y = slab_subtile_center(slb_y);
    SubtlCodedCoords stl_num = get_subtile_number_at_slab_center(slb_x, slb_y);
    const struct SlabMap *slb = get_slabmap_block(slb_x, slb_y);
    if (slb->kind == SlbT_PATH)
    {
        if (subtile_revealed(stl_x, stl_y, dungeon->owner)
          && slab_by_players_land(dungeon->owner, slb_x, slb_y)
          && find_in_dungeon_imp_stack_using_pos(stl_num, DigTsk_ImproveDungeon, dungeon) < 0
          ) {
            (*remain_num)--;
            return add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_ImproveDungeon, dungeon);
        }
    } else
    if ((slb->kind == SlbT_CLAIMED) || slab_kind_is_room(slb->kind))
    {
        if (!players_are_mutual_allies(dungeon->owner, slabmap_owner(slb)))
        {
            if (subtile_revealed(stl_x, stl_y, dungeon->owner)
              && slab_by_players_land(dungeon->owner, slb_x, slb_y)
              && find_in_dungeon_imp_stack_using_pos(stl_num, DigTsk_ConvertDungeon, dungeon) < 0
              ) {
                (*remain_num)--;
                return add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_ConvertDungeon, dungeon);
            }
        }
    } else
    if (slab_is_door(slb_x, slb_y)) // Door is in the way of claiming
    {
        struct Thing* doortng = get_door_for_position(stl_x, stl_y);
        if (!thing_is_invalid(doortng))
        {
            if ((players_are_enemies(doortng->owner, dungeon->owner)) && (slab_by_players_land(dungeon->owner, slb_x, slb_y)))
            {
                event_create_event_or_update_same_target_existing_event(doortng->mappos.x.val, doortng->mappos.y.val, EvKind_EnemyDoor, dungeon->owner, doortng->index);
            }
        }
    }
    return (dungeon->digger_stack_length < DIGGER_TASK_MAX_COUNT);
}

/**
 * Array used to determine whether a diagonal slab is blocked by two two slabs around.
 */
struct ExtraSquares spdigger_extra_squares[] = {
    { 0,  0x00},
    { 0,  0x00},
    { 0,  0x00},
    { 1, ~0x03}, // 0x01|0x02 are blocking slab
    { 0,  0x00},
    { 0,  0x00},
    { 2, ~0x06}, // 0x02|0x04 are blocking slab
    { 1, ~0x01}, // 0x01|0x02|0x04 are blocking 2 slabs
    { 0,  0x00},
    { 4, ~0x09}, // 0x01|0x08 are blocking slab
    { 0,  0x00},
    { 1, ~0x02}, // 0x01|0x02|0x08 are blocking 2 slabs
    { 3, ~0x0C}, // 0x04|0x08 are blocking slab
    { 3, ~0x04}, // 0x01|0x04|0x08 are blocking 2 slabs
    { 2, ~0x02}, // 0x02|0x04|0x08 are blocking 2 slabs
    { 1,  0x00}, // all diagonals blocked, special case
};

struct Around spdigger_extra_positions[] = {
    { 0, 0},
    { 1,-1},
    { 1, 1},
    {-1, 1},
    {-1,-1},
};
#define SPDIGGER_EXTRA_POSITIONS_COUNT 5

enum SlabConnectedAreaOptions {
    SlbCAOpt_None      = 0x00,
    SlbCAOpt_Border    = 0x01,
    SlbCAOpt_Processed = 0x02,
};

/**
 * Prepares slab options map used for finding pretty and convert tasks for diggers.
 * @param dungeon Target dungeon for which tasks are to be searched.
 * @param slbopt The slab options map to be initialized.
 */
void add_pretty_and_convert_to_imp_stack_prepare(struct Dungeon *dungeon, unsigned char *slbopt)
{
    MapSlabCoord slb_x;
    MapSlabCoord slb_y;
    // Clear our slab options array and mark tall slabs with SlbCAOpt_Border
    for (slb_y=0; slb_y < game.map_tiles_y; slb_y++)
    {
        for (slb_x=0; slb_x < game.map_tiles_x; slb_x++)
        {
            SlabCodedCoords slb_num = get_slab_number(slb_x, slb_y);
            struct SlabMap *slb = get_slabmap_direct(slb_num);
            struct SlabConfigStats *slabst = get_slab_stats(slb);
            slbopt[slb_num] = 0;
            if ((slabst->block_flags & (SlbAtFlg_Filled|SlbAtFlg_Digable|SlbAtFlg_Valuable)) != 0) {
                slbopt[slb_num] |= SlbCAOpt_Border;
            }
        }
    }
}

/**
 * Adds pretty and convert tasks of areas connected to given position into imp stack.
 * @param dungeon Target dungeon for which tasks should be added.
 * @param slbopt Slab options map.
 * @param slblist Buffer for storing temporary slabs list.
 * @param start_pos The position connected to tasks to find.
 * @param remain_num Limit of tasks which can still be added.
 * @return The amount of slabs checked.
 */
long add_pretty_and_convert_to_imp_stack_starting_from_pos(struct Dungeon *dungeon, unsigned char *slbopt, struct SlabCoord *slblist, const struct Coord3d * start_pos, int *remain_num)
{
    unsigned int slblicount;
    unsigned int slblipos;
    MapSlabCoord slb_x;
    MapSlabCoord slb_y;
    slblipos = 0; // Current position in our list of slabs which should be checked around
    slblicount = 0; // Amount of items in our list of slabs which should be checked around
    MapSlabCoord base_slb_x = subtile_slab(start_pos->x.stl.num);
    MapSlabCoord base_slb_y = subtile_slab(start_pos->y.stl.num);
    struct SlabMap *slb;
    SlabCodedCoords slb_num = get_slab_number(base_slb_x, base_slb_y);
    slbopt[slb_num] |= SlbCAOpt_Processed;

    TbBool extra_handle = false;

    // Verify slabs around; we will add more around slabs to checklist as we progress
    do
    {
        long i;
        long n;
        n = PLAYER_RANDOM(dungeon->owner, 4);
        for (i=0; i < SMALL_AROUND_LENGTH; i++)
        {
            slb_x = base_slb_x + (long)small_around[n].delta_x;
            slb_y = base_slb_y + (long)small_around[n].delta_y;
            slb_num = get_slab_number(slb_x, slb_y);
            // Per around code
            if ((slbopt[slb_num] & SlbCAOpt_Border) != 0)
            {
            }
            if ((slbopt[slb_num] & SlbCAOpt_Processed) == 0)
            {
                slbopt[slb_num] |= SlbCAOpt_Processed;
                // For border wall, check if it can be reinforced
                if ((slbopt[slb_num] & SlbCAOpt_Border) != 0)
                {
                    add_to_reinforce_stack_if_need_to(slb_x, slb_y, dungeon);
                } else
                // If not a border, add it to around verification list and check for pretty
                {
                    slblist[slblicount].x = slb_x;
                    slblist[slblicount].y = slb_y;
                    slblicount++;
                    if ((*remain_num) <= 0)
                    {
                        // Even if the remain_num reaches zero and we can't add new tasks, we may still
                        // want to continue the loop if reinforce stack is not filled.
                        if (r_stackpos >= DIGGER_TASK_MAX_COUNT - dungeon->digger_stack_length) {
                            return slblipos;
                        }
                    } else
                    {
                        // The remain_num parameter must go to subfunction - here we don't know if we should decrement it or not
                        if ( !add_to_pretty_to_imp_stack_if_need_to(slb_x, slb_y, dungeon, remain_num) ) {
                            SYNCDBG(6,"Cannot add any more pretty tasks");
                            return slblipos;
                        }
                    }
                }
            }
            // Per around code ends
            n = (n + 1) % SMALL_AROUND_LENGTH;
        }

        if (slblipos >= slblicount && !extra_handle) {
            // The area not connected to the heart
            // We added additional processing before the original exit to ensure that it does not affect the default behavior
            extra_handle = true;
            for (slb_y=0; slb_y < game.map_tiles_y; slb_y++)
            {
                for (slb_x=0; slb_x < game.map_tiles_x; slb_x++)
                {
                    slb_num = get_slab_number(slb_x, slb_y);
                    slb = get_slabmap_direct(slb_num);
                    if ( (slbopt[slb_num] & SlbCAOpt_Processed) == 0
                      && (slbopt[slb_num] & SlbCAOpt_Border) == 0
                      && slabmap_owner(slb) == dungeon->owner
                      )
                    {
                        slbopt[slb_num] |= SlbCAOpt_Processed;
                        slblist[slblicount].x = slb_x;
                        slblist[slblicount].y = slb_y;
                        slblicount++;
                    }
                }
            }
        }

        base_slb_x = slblist[slblipos].x;
        base_slb_y = slblist[slblipos].y;
        slblipos++;
    }
    while (slblipos <= slblicount);
    return slblipos;
}


/**
 * Adds tasks of claiming unowned and converting enemy land to the digger tasks stack; also fills reinforce tasks.
 * @param dungeon Target dungeon for which tasks should be added.
 * @param max_tasks Max amount of tasks to be added.
 * @return The amount of tasks added.
 */
int add_pretty_and_convert_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    if (dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT) {
        WARNLOG("Too many jobs, no place for more");
        return 0;
    }
    SYNCDBG(18,"Starting");

    struct Thing *heartng;
    heartng = get_player_soul_container(dungeon->owner);
    TRACE_THING(heartng);
    if (!thing_exists(heartng)) {
        WARNLOG("The player %d has no heart, no dungeon position available",(int)dungeon->owner);
        return 0;
    }
    int remain_num;
    remain_num = max_tasks;
    unsigned char *slbopt;
    struct SlabCoord *slblist;
    slbopt = big_scratch;
    slblist = (struct SlabCoord *)(big_scratch + game.map_tiles_x*game.map_tiles_y);
    add_pretty_and_convert_to_imp_stack_prepare(dungeon, slbopt);
    add_pretty_and_convert_to_imp_stack_starting_from_pos(dungeon, slbopt, slblist, &heartng->mappos, &remain_num);
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

/**
 * Returns if thing can be picked by special digger.
 *
 * Things considered "for us" are neutral or own things on neutral ground, and
 * things owned by enemy players on our ground.
 * If either thing owner or ground owner doesn't match, we can't pick that thing.
 * Additionally, we have a special condition in case our thing + our ground, because
 * in that case the thing may already be on a correct position.
 * @return
 */
TbBool thing_can_be_picked_to_place_in_player_room_of_role(const struct Thing* thing, PlayerNumber plyr_idx, RoomRole rrole, unsigned short flags)
{
    if (thing_is_object(thing))
    {
        if (!object_is_room_inventory(thing, rrole)) {
            return false;
        }
    } else
    if (thing_is_dead_creature(thing))
    {
        if (!dead_creature_is_room_inventory(thing, rrole)) {
            return false;
        }
    } else
    {
        return false;
    }
    const struct Dungeon *dungeon;
    dungeon = get_players_num_dungeon(plyr_idx);
    if (dungeon_invalid(dungeon)) {
        return false;
    }
    if (!thing_revealed(thing, dungeon->owner)) {
        return false;
    }
    if (thing_is_dragged_or_pulled(thing)) {
        return false;
    }
    if (object_is_ignored_by_imps(thing)) {
        return false;
    }
    struct SlabMap *slb;
    slb = get_slabmap_for_subtile(thing->mappos.x.stl.num, thing->mappos.y.stl.num);
    // Neutral things on either neutral or owned ground should be always pickable
    if ((thing->owner == game.neutral_player_num) && ((slabmap_owner(slb) == game.neutral_player_num) || (slabmap_owner(slb) == dungeon->owner)))
    {
        return true;
    } else
    // Same goes for owned things on neutral ground
    if ((thing->owner == dungeon->owner) && (slabmap_owner(slb) == game.neutral_player_num))
    {
        if (thing_is_object(thing)) {
            WARNLOG("The %s owner %d found on neutral ground instead of owner's %s",thing_model_name(thing),(int)thing->owner,room_role_code_name(rrole));
        }
        return true;
    } else
    // Things belonging to enemy but laying on our ground can be taken
    if (!players_are_mutual_allies(dungeon->owner, thing->owner) && (slabmap_owner(slb) == dungeon->owner))
    {
        if (thing_is_object(thing)) {
            WARNLOG("The %s owner %d found on own ground instead of owner's %s",thing_model_name(thing),(int)thing->owner,room_role_code_name(rrole));
        }
        return true;
    } else
    // Owned things on owned ground are only pickable if not already in storage room
    if ((thing->owner == dungeon->owner) && (slabmap_owner(slb) == dungeon->owner))
    {
        if ((flags & TngFRPickF_AllowStoredInOwnedRoom) != 0) {
            // Allow things stored in own room if flags say so
            return true;
        }
        struct Room* room;
        room = get_room_thing_is_on(thing);
        if (room_is_invalid(room) || (!room_role_matches(room->kind,rrole)))
        {
            if (thing_is_object(thing)) {
                WARNLOG("The %s owner %d found on his ground but outside %s",thing_model_name(thing),(int)thing->owner,room_role_code_name(rrole));
            }
            return true;
        }
    }
    return false;
}

struct Thing *get_next_unclaimed_gold_thing_pickable_by_digger(PlayerNumber owner, int start_idx)
{
    struct Thing *thing;
    int i;
    int k;
    k = 0;
    i = start_idx;
    while (i > 0)
    {
        thing = thing_get(i);
        if (thing_is_invalid(thing))
            break;
        i = thing->next_of_class;
        // Per-thing code
        if (thing_is_object(thing) && object_is_gold_pile(thing))
        {
            // TODO DIGGERS Use thing_can_be_picked_to_place_in_player_room_of_role() instead of single conditions
            //if (thing_can_be_picked_to_place_in_player_room_of_role(thing, owner, RoRoF_GoldStorage, TngFRPickF_Default))
            if (!thing_is_picked_up(thing) && !thing_is_dragged_or_pulled(thing))
            {
                  if (thing_revealed(thing, owner))
                  {
                      PlayerNumber slb_owner;
                      slb_owner = get_slab_owner_thing_is_on(thing);
                      if ((slb_owner == owner) || (slb_owner == game.neutral_player_num)) {
                          struct Room *room;
                          room = find_any_navigable_room_for_thing_closer_than(thing, owner, RoRoF_GoldStorage, NavRtF_Default, game.map_subtiles_x/2 + game.map_subtiles_y/2);
                          if (!room_is_invalid(room)) {
                              return thing;
                          }
                      }
                }
            }
        }
        // Per-thing code ends
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    return INVALID_THING;
}

int add_unclaimed_gold_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct Room *room;
    room = find_room_of_role_with_spare_capacity(dungeon->owner, RoRoF_GoldStorage, 1);
    if (room_is_invalid(room)) {
        return 0;
    }
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_Object);
    int remain_num;
    remain_num = max_tasks;
    struct Thing *gldtng;
    gldtng = get_next_unclaimed_gold_thing_pickable_by_digger(dungeon->owner, slist->index);
    while ((remain_num > 0) && (dungeon->digger_stack_length < DIGGER_TASK_MAX_COUNT))
    {
        if (thing_is_invalid(gldtng)) {
            break;
        }
        SubtlCodedCoords stl_num;
        stl_num = get_subtile_number(gldtng->mappos.x.stl.num,gldtng->mappos.y.stl.num);
        if (find_in_dungeon_imp_stack_using_pos(stl_num, DigTsk_PicksUpGoldPile, dungeon) == -1) {
            add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_PicksUpGoldPile, dungeon);
            remain_num--;
        }
        gldtng = get_next_unclaimed_gold_thing_pickable_by_digger(dungeon->owner, gldtng->next_of_class);
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

void setup_imp_stack(struct Dungeon *dungeon)
{
    long i;
    for (i = 0; i < dungeon->digger_stack_length; i++)
    {
        dungeon->digger_stack[i].task_type = DigTsk_None;
    }
    dungeon->digger_stack_update_turn = get_gameturn();
    dungeon->digger_stack_length = 0;
    r_stackpos = 0;
}

int add_unclaimed_unconscious_bodies_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct Thing *thing = NULL;
    struct Room *room;
    int remain_num;
    unsigned long k;
    int i;
    if (!dungeon_has_room_of_role(dungeon, RoRoF_Prison)) {
        SYNCDBG(8,"Dungeon %d has no %s",(int)dungeon->owner,room_role_code_name(RoRoF_Prison));
        return 0;
    }
    if (!player_creature_tends_to(dungeon->owner, CrTend_Imprison)) {
        SYNCDBG(8,"Player %d creatures do not tend to imprison",(int)dungeon->owner);
        return 0;
    }
    room = find_room_of_role_with_spare_capacity(dungeon->owner, RoRoF_Prison, 1);
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_Creature);
    k = 0;
    i = slist->index;
    remain_num = max_tasks;
    while (i != 0)
    {
        thing = thing_get(i);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_of_class;
        // Per-thing code
        if ( (dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT) || (remain_num <= 0) ) {
            break;
        }
        if (players_are_enemies(dungeon->owner,thing->owner) && creature_is_being_unconscious(thing) && !thing_is_dragged_or_pulled(thing))
        {
            if (thing_revealed(thing, dungeon->owner))
            {
                if (room_is_invalid(room))
                {
                    // Check why the room search failed and inform the player
                    update_cannot_find_room_of_role_wth_spare_capacity_event(dungeon->owner, thing, RoRoF_Prison);
                    break;
                }
                SubtlCodedCoords stl_num;
                stl_num = get_subtile_number(thing->mappos.x.stl.num,thing->mappos.y.stl.num);
                // All unconscious enemies on one subtile share a search entry,
                // not an object reservation. The dispatcher walks every body.
                if (find_in_dungeon_imp_stack_using_pos(stl_num, DigTsk_PickUpUnconscious, dungeon) < 0)
                {
                    if (!add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_PickUpUnconscious, dungeon))
                        break;
                    remain_num--;
                }
            }
        }
        // Per-thing code ends
        k++;
        if (k > slist->count)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

/**
 * @brief Adds tasks to save unconscious creatures to the imp stack.
 *
 * only if drag_to_lair rule in activated
 *
 * @param dungeon The player's dungeon where the imp stack is updated.
 * @param max_tasks The maximum number of tasks to add to the imp stack.
 * @return The number of tasks actually added to the imp stack.
 */
int add_unsaved_unconscious_creature_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct Thing *thing = NULL;
    struct Room *room;
    int remain_num;
    unsigned long k;
    int i;
    if(!game.conf.rules[dungeon->owner].workers.drag_to_lair)
    {
        return 0;
    }
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_Creature);
    k = 0;
    i = slist->index;
    remain_num = max_tasks;
    while (i != 0)
    {
        thing = thing_get(i);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_of_class;
        // Per-thing code
        if ( (dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT) || (remain_num <= 0) )
        {
            break;
        }
        if ((dungeon->owner == thing->owner) && creature_is_being_unconscious(thing) && !thing_is_dragged_or_pulled(thing))
        {
            if (thing_revealed(thing, dungeon->owner))
            {
                room = get_creature_lair_room(thing);

                if (game.conf.rules[dungeon->owner].workers.drag_to_lair == 1)
                {
                    // if the creature doesn't have a lair
                    if (room_is_invalid(room))
                    {
                        //skip thing
                        continue;
                    }
                }
                else if (game.conf.rules[dungeon->owner].workers.drag_to_lair == 2)
                {
                    // if the creature doesn't have and doesn't need a lair
                    if (room_is_invalid(room) && !creature_can_do_healing_sleep(thing))
                    {
                        //skip thing
                        continue;
                    }
                }
            SubtlCodedCoords stl_num;
            stl_num = get_subtile_number(thing->mappos.x.stl.num,thing->mappos.y.stl.num);
                if (find_in_dungeon_imp_stack_using_pos(stl_num, DigTsk_SaveUnconscious, dungeon) < 0)
                {
                    if (!add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_SaveUnconscious, dungeon))
                        break;
                    remain_num--;
                }
            }
        }
        // Per-thing code ends
        k++;
        if (k > slist->count)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

int add_unclaimed_dead_bodies_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct Thing *thing;
    struct Room *room;
    SubtlCodedCoords stl_num;
    int remain_num;
    unsigned long k;
    int i;
    if (!dungeon_has_room_of_role(dungeon, RoRoF_DeadStorage)) {
        SYNCDBG(8,"Dungeon %d has no %s",(int)dungeon->owner,room_role_code_name(RoRoF_DeadStorage));
        return 0;
    }
    room = find_room_of_role_with_spare_capacity(dungeon->owner, RoRoF_DeadStorage, 1);
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_DeadCreature);
    k = 0;
    i = slist->index;
    remain_num = max_tasks;
    while (i != 0)
    {
        thing = thing_get(i);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_of_class;
        // Per-thing code
        if ( (dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT) || (remain_num <= 0) ) {
            break;
        }
        if (!thing_is_dragged_or_pulled(thing) && (thing->active_state == DCrSt_Dead)
           && (!corpse_laid_to_rest(thing)) && corpse_is_rottable(thing))
        {
            if (thing_revealed(thing, dungeon->owner))
            {
                if (room_is_invalid(room))
                {
                    // Check why the room search failed and inform the player
                    update_cannot_find_room_of_role_wth_spare_capacity_event(dungeon->owner, thing, RoRoF_DeadStorage);
                    return 0;
                }
                stl_num = get_subtile_number(thing->mappos.x.stl.num,thing->mappos.y.stl.num);
                if (!add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_PickUpCorpse, dungeon)) {
                    break;
                }
                remain_num--;
            }
        }
        // Per-thing code ends
        k++;
        if (k > slist->count)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

int add_unclaimed_spells_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    if (!dungeon_has_room_of_role(dungeon, RoRoF_PowersStorage)) {
        SYNCDBG(8,"Dungeon %d has no %s",(int)dungeon->owner,room_role_code_name(RoRoF_PowersStorage));
        return 0;
    }
    struct Room *room;
    room = find_room_of_role_with_spare_room_item_capacity(dungeon->owner, RoRoF_PowersStorage);
    int remain_num;
    remain_num = max_tasks;
    long i;
    unsigned long k;
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_Object);
    k = 0;
    i = slist->index;
    while (i > 0)
    {
        struct Thing *thing;
        thing = thing_get(i);
        TRACE_THING(thing);
        if (thing_is_invalid(thing)) {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_of_class;
        // Per-thing code
        if ((dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT) || (remain_num <= 0)) {
            break;
        }
        if (thing_can_be_picked_to_place_in_player_room_of_role(thing, dungeon->owner, RoRoF_PowersStorage, TngFRPickF_Default))
        {
            if (room_is_invalid(room))
            {
                // Check why the room search failed and inform the player
                update_cannot_find_room_of_role_wth_spare_capacity_event(dungeon->owner, thing, RoRoF_PowersStorage);
                break;
            }
            SubtlCodedCoords stl_num;
            stl_num = get_subtile_number(thing->mappos.x.stl.num, thing->mappos.y.stl.num);
            SYNCDBG(18,"Pickup task for dungeon %d at (%d,%d)",
                (int)dungeon->owner,(int)thing->mappos.x.stl.num,(int)thing->mappos.y.stl.num);
            if (!add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_PicksUpSpellBook, dungeon)) {
                break;
            }
            remain_num--;
        }
        // Per-thing code ends
        k++;
        if (k > slist->count)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

TbBool add_object_for_trap_to_imp_stack(struct Dungeon *dungeon, struct Thing *armtng)
{
    unsigned long k;
    int i;
    k = 0;
    i = game.thing_lists[TngList_Objects].index;
    while (i > 0)
    {
        struct Thing *thing;
        thing = thing_get(i);
        TRACE_THING(thing);
        if (thing_is_invalid(thing))
            break;
        i = thing->next_of_class;
        // Per-thing code
        if (thing->model == trap_crate_object_model(armtng->model))
        {
            struct SlabMap *slb;
            slb = get_slabmap_thing_is_on(thing);
            if (slabmap_owner(slb) == dungeon->owner)
            {
                SubtlCodedCoords stl_num;
                stl_num = get_subtile_number(thing->mappos.x.stl.num, thing->mappos.y.stl.num);
                if (find_in_dungeon_imp_stack_using_pos(stl_num, DigTsk_PicksUpCrateToArm, dungeon) == -1)
                {
                    add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_PicksUpCrateToArm, dungeon);
                    return true;
                }
            }
        }
        // Per-thing code ends
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    return false;
}

int add_empty_traps_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    const struct StructureList *traps = get_list_for_thing_class(TCls_Trap);
    const struct StructureList *objects = get_list_for_thing_class(TCls_Object);
    TbBool needs_crate[OBJECT_TYPES_MAX] = {0};
    unsigned int visited = 0;
    for (ThingIndex idx = traps->index; idx != 0; )
    {
        struct Thing *trap = thing_get(idx);
        if (thing_is_invalid(trap)) { ERRORLOG("Jump to invalid thing detected"); break; }
        idx = trap->next_of_class;
        if (++visited > traps->count) { ERRORLOG("Infinite loop detected when sweeping things list"); break; }
        if (trap->owner != dungeon->owner || trap->trap.num_shots != 0 || imp_will_soon_be_arming_trap(trap)) continue;
        ThingModel model = trap_crate_object_model(trap->model);
        if (model > 0 && model < OBJECT_TYPES_MAX) needs_crate[model] = true;
    }
    int added = 0;
    visited = 0;
    for (ThingIndex idx = objects->index; idx != 0 && added < max_tasks && dungeon->digger_stack_length < DIGGER_TASK_MAX_COUNT; )
    {
        struct Thing *crate = thing_get(idx);
        if (thing_is_invalid(crate)) { ERRORLOG("Jump to invalid thing detected"); break; }
        idx = crate->next_of_class;
        if (++visited > objects->count) { ERRORLOG("Infinite loop detected when sweeping things list"); break; }
        if (crate->model >= OBJECT_TYPES_MAX || !needs_crate[crate->model] || !thing_is_trap_crate(crate) ||
            get_slab_owner_thing_is_on(crate) != dungeon->owner || thing_is_dragged_or_pulled(crate) ||
            thing_is_picked_up(crate) || imp_will_soon_be_getting_object(dungeon->owner,crate)) continue;
        SubtlCodedCoords tile = get_subtile_number(crate->mappos.x.stl.num,crate->mappos.y.stl.num);
        if (find_in_dungeon_imp_stack_using_pos(tile, DigTsk_PicksUpCrateToArm,dungeon) != -1) continue;
        add_to_dungeon_imp_stack_using_pos(tile,DigTsk_PicksUpCrateToArm,dungeon);
        added++;
    }
    return added;
}

int add_unclaimed_traps_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    struct Thing* thing;
    SYNCDBG(18,"Starting");
    // Checking if the workshop exists
    struct Room *room;
    room = find_room_of_role_with_spare_room_item_capacity(dungeon->owner, RoRoF_CratesStorage);
    int remain_num;
    remain_num = max_tasks;
    long i;
    unsigned long k;
    const struct StructureList *slist;
    slist = get_list_for_thing_class(TCls_Object);
    k = 0;
    i = slist->index;
    while (i != 0)
    {
        thing = thing_get(i);
        TRACE_THING(thing);
        if (thing_is_invalid(thing)) {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_of_class;
        // Per-thing code
        if ((dungeon->digger_stack_length >= DIGGER_TASK_MAX_COUNT) || (remain_num <= 0)) {
            break;
        }
        if (thing_can_be_picked_to_place_in_player_room_of_role(thing, dungeon->owner, RoRoF_CratesStorage, TngFRPickF_Default))
        {
            if (room_is_invalid(room))
            {
                // Check why the room search failed and inform the player
                update_cannot_find_room_of_role_wth_spare_capacity_event(dungeon->owner, thing, RoRoF_CratesStorage);
                break;
            }
            SubtlCodedCoords stl_num;
            stl_num = get_subtile_number(thing->mappos.x.stl.num, thing->mappos.y.stl.num);
            SYNCDBG(8,"Pickup task for dungeon %d at (%d,%d)",
                (int)dungeon->owner,(int)thing->mappos.x.stl.num,(int)thing->mappos.y.stl.num);
            if (!add_to_dungeon_imp_stack_using_pos(stl_num, DigTsk_PicksUpCrateForWorkshop, dungeon)) {
                break;
            }
            remain_num--;
        }
        // Per-thing code ends
        k++;
        if (k > slist->count)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break;
        }
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

/**
 * Adds tasks from a pre-made list of reinforce tasks to the digger tasks stack.
 * The reinforce tasks have to be filled by a add_pretty_and_convert_to_imp_stack() call.
 * @param dungeon Target dungeon for which reinforce stack is filled.
 * @param max_tasks Max amount of tasks to be added.
 * @return The amount of tasks added.
 * Only fill up the stack with reinforce task halfway
 */
int add_reinforce_to_imp_stack(struct Dungeon *dungeon, int max_tasks)
{
    int remain_num;
    remain_num = max_tasks;
    long i;
    for (i=0; i < r_stackpos; i++)
    {
        if ((dungeon->digger_stack_length >= 32) || (remain_num <= 0)) {
            break;
        }
        struct DiggerStack *rfstack;
        rfstack = &reinforce_stack[i];
        add_to_dungeon_imp_stack_using_pos(rfstack->stl_num, rfstack->task_type, dungeon);
        remain_num--;
    }
    SYNCDBG(8,"Done, added %d tasks",(int)(max_tasks-remain_num));
    return (max_tasks-remain_num);
}

TbBool slab_is_players_land(PlayerNumber plyr_idx, MapSlabCoord slb_x, MapSlabCoord slb_y)
{
    struct SlabMap *slb;
    slb = get_slabmap_block(slb_x, slb_y);
    if ((slb->kind == SlbT_LAVA) || (slb->kind == SlbT_WATER)) {
        return false;
    }
    struct SlabConfigStats *slabst;
    slabst = get_slab_stats(slb);
    if (!slabst->is_safe_land) {
        return false;
    }
    return (slabmap_owner(slb) == plyr_idx);
}

TbBool imp_already_reinforcing_at_excluding(struct Thing *spdigtng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct Map *mapblk;
    mapblk = get_map_block_at(stl_x, stl_y);
    struct Thing *loop_thing;
    long i;
    unsigned long k;
    k = 0;
    i = get_mapwho_thing_index(mapblk);
    while (i != 0)
    {
        loop_thing = thing_get(i);
        TRACE_THING(loop_thing);
        if (thing_is_invalid(loop_thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = loop_thing->next_on_mapblk;
        // Per thing code start

        if(thing_is_creature(loop_thing) && (loop_thing != spdigtng) && !thing_is_picked_up(loop_thing) && loop_thing->active_state == CrSt_ImpReinforces)
        {
            return true;
        }
        // Per thing code end
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return false;
}

void get_sorted_small_around_side_of_slab(MapCoord dstcor_x, MapCoord dstcor_y, MapCoord srccor_x, MapCoord srccor_y, int sorted_sides[4])
{
    MapCoordDelta delta_x;
    MapCoordDelta delta_y;
    delta_x = dstcor_x - (MapCoordDelta)srccor_x;
    delta_y = dstcor_y - (MapCoordDelta)srccor_y;

    int side_y_near = (delta_y > 0) ? 0 : 2;
    int side_y_far  = (delta_y > 0) ? 2 : 0;

    int side_x_near = (delta_x > 0) ? 3 : 1;
    int side_x_far  = (delta_x > 0) ? 1 : 3;

    int abs_dy = abs(delta_y);
    int abs_dx = abs(delta_x);

    if (abs_dy > abs_dx) {
        sorted_sides[0] = side_y_near;
        sorted_sides[1] = side_x_near;
        sorted_sides[2] = side_x_far;
        sorted_sides[3] = side_y_far;
    } else {
        sorted_sides[0] = side_x_near;
        sorted_sides[1] = side_y_near;
        sorted_sides[2] = side_y_far;
        sorted_sides[3] = side_x_far;
    }
}

long check_out_uncrowded_reinforce_position(struct Thing *thing, SubtlCodedCoords stl_num, MapSubtlCoord *retstl_x, MapSubtlCoord *retstl_y)
{
    MapSubtlCoord basestl_x;
    MapSubtlCoord basestl_y;
    basestl_x = stl_num_decode_x(stl_num);
    basestl_y = stl_num_decode_y(stl_num);
    int i;

    int sorted_sides[4];
    get_sorted_small_around_side_of_slab(subtile_coord_center(basestl_x), subtile_coord_center(basestl_y), thing->mappos.x.val, thing->mappos.y.val, sorted_sides);

    long ret = 0;
    for (i=0; i < SMALL_AROUND_LENGTH; i++)
    {
        int idx = sorted_sides[i];
        MapSubtlCoord stl_x;
        MapSubtlCoord stl_y;
        stl_x = basestl_x + 2 * (long)small_around[idx].delta_x;
        stl_y = basestl_y + 2 * (long)small_around[idx].delta_y;
        if (slab_is_players_land(thing->owner, subtile_slab(stl_x), subtile_slab(stl_y)))
        {
            if (!imp_already_reinforcing_at_excluding(thing, stl_x, stl_y))
            {
                if (!imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
                {
                    struct Coord3d pos;
                    pos.z.val = 0;
                    pos.x.val = subtile_coord_center(stl_x);
                    pos.y.val = subtile_coord_center(stl_y);
                    pos.z.val = get_thing_height_at(thing, &pos);
                    if (creature_can_navigate_to_with_storage(thing, &pos, NavRtF_Default)) {
                        *retstl_x = stl_x;
                        *retstl_y = stl_y;
                        return 1;
                    } else {
                        // We found a valid subtile, but it is currently unreachable. This is expected and not considered an error, so special handling is required
                        ret = -1;
                    }
                }
            }
        }
    }
    return ret;
}

long check_place_to_dig_and_get_drop_position(PlayerNumber plyr_idx, SubtlCodedCoords stl_num, MapSubtlCoord *retstl_x, MapSubtlCoord *retstl_y)
{
    struct SlabMap *place_slb;
    MapSubtlCoord place_x;
    MapSubtlCoord place_y;
    long base_x;
    long base_y;
    long stl_x;
    long stl_y;
    long i;
    long k;
    long n;
    long nstart;
    SYNCDBG(18,"Starting");
    place_x = stl_num_decode_x(stl_num);
    place_y = stl_num_decode_y(stl_num);
    if (!block_has_diggable_side(subtile_slab(place_x), subtile_slab(place_y)))
        return 0;
    place_slb = get_slabmap_for_subtile(place_x,place_y);
    n = PLAYER_RANDOM(plyr_idx, SMALL_AROUND_SLAB_LENGTH);

    for (i = 0; i < SMALL_AROUND_SLAB_LENGTH; i++)
    {
      base_x = place_x + 2 * (long)small_around[n].delta_x;
      base_y = place_y + 2 * (long)small_around[n].delta_y;
      if (valid_dig_position(plyr_idx, base_x, base_y))
      {
          for (k = 0; k < sizeof(dig_pos)/sizeof(dig_pos[0]); k++)
          {
              if ( k )
              {
                nstart = ((n + dig_pos[k]) & 3);
                stl_x = base_x + small_around[nstart].delta_x;
                stl_y = base_y + small_around[nstart].delta_y;
              } else
              {
                stl_x = base_x;
                stl_y = base_y;
              }
              if (valid_dig_position(plyr_idx, stl_x, stl_y))
              {
                    if ((place_slb->kind != SlbT_GEMS) || !gold_pile_with_maximum_at_xy(stl_x, stl_y))
                      if (!imp_already_digging_at_excluding(INVALID_THING, stl_x, stl_y))
                      {
                          *retstl_x = stl_x;
                          *retstl_y = stl_y;
                          return 1;
                      }
              }
          }
      }
      n = (n+1) % 4;
    }
    return 0;
}

long check_place_to_dig_and_get_position(struct Thing *thing, SubtlCodedCoords stl_num, MapSubtlCoord *retstl_x, MapSubtlCoord *retstl_y)
{
    struct SlabMap *place_slb;
    struct Coord3d pos;
    MapSubtlCoord place_x;
    MapSubtlCoord place_y;
    long base_x;
    long base_y;
    long stl_x;
    long stl_y;
    long i;
    long k;
    SYNCDBG(18,"Starting");
    place_x = stl_num_decode_x(stl_num);
    place_y = stl_num_decode_y(stl_num);
    if (!block_has_diggable_side(subtile_slab(place_x), subtile_slab(place_y)))
        return 0;

    int sorted_sides[4];
    get_sorted_small_around_side_of_slab(subtile_coord_center(place_x), subtile_coord_center(place_y), thing->mappos.x.val, thing->mappos.y.val, sorted_sides);

    place_slb = get_slabmap_for_subtile(place_x,place_y);

    for (i = 0; i < SMALL_AROUND_LENGTH; i++)
    {
      int idx1 = sorted_sides[i];
      base_x = place_x + 2 * (long)small_around[idx1].delta_x;
      base_y = place_y + 2 * (long)small_around[idx1].delta_y;
      if (valid_dig_position(thing->owner, base_x, base_y))
      {
          for (k = 0; k < sizeof(dig_pos)/sizeof(dig_pos[0]); k++)
          {
              if ( k )
              {
                int idx2 = ((idx1 + dig_pos[k]) & 3);
                stl_x = base_x + small_around[idx2].delta_x;
                stl_y = base_y + small_around[idx2].delta_y;
              } else
              {
                stl_x = base_x;
                stl_y = base_y;
              }
              if (valid_dig_position(thing->owner, stl_x, stl_y))
              {
                    if ((place_slb->kind != SlbT_GEMS) || !gold_pile_with_maximum_at_xy(stl_x, stl_y))
                      if (!imp_already_digging_at_excluding(thing, stl_x, stl_y))
                        if (!imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
                        {
                          set_coords_to_subtile_center(&pos, stl_x, stl_y, 0);
                          pos.z.val = get_thing_height_at(thing, &pos);
                          if (creature_route_length(thing, &thing->mappos, &pos, NavRtF_Physical) >= 0)
                          {
                              *retstl_x = stl_x;
                              *retstl_y = stl_y;
                              return 1;
                          }
                        }
              }
          }
      }
    }
    return 0;
}

struct Thing *check_place_to_pickup_dead_body(struct Thing *creatng, long stl_x, long stl_y)
{
    struct Thing *thing;
    long i;
    unsigned long k;
    struct Map *mapblk;
    mapblk = get_map_block_at(stl_x,stl_y);
    k = 0;
    i = get_mapwho_thing_index(mapblk);
    while (i != 0)
    {
        thing = thing_get(i);
        TRACE_THING(thing);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_on_mapblk;
        // Per thing code start
        if (corpse_ready_for_collection(thing))
        {
            return thing;
        }
        // Per thing code end
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return INVALID_THING;
}

struct Thing* check_place_to_pickup_gold(struct Thing* thing, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct Map* mapblk = get_map_block_at(stl_x, stl_y);
    unsigned long k = 0;
    for (int i = get_mapwho_thing_index(mapblk); i != 0;)
    {
        struct Thing* ret = thing_get(i);
        i = ret->next_on_mapblk;
        if ((ret->class_id == TCls_Object) && object_is_gold_pile(ret))
        {
            return ret;
        }
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return INVALID_THING;
}

TbBool creature_can_pickup_library_object_at_subtile(struct Thing* spdigtng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct SlabMap* slb = get_slabmap_for_subtile(stl_x, stl_y);
    if (slabmap_owner(slb) != spdigtng->owner)
    {
        return false;
    }
    return true;
}

struct Thing *check_place_to_pickup_spell(struct Thing *spdigtng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct Thing *rettng;
    if (!creature_can_pickup_library_object_at_subtile(spdigtng, stl_x, stl_y))
    {
        return INVALID_THING;
    }
    struct Map* mapblk = get_map_block_at(stl_x, stl_y);
    rettng = thing_get(get_mapwho_thing_index(mapblk));
    if (thing_is_invalid(rettng))
    {
        return INVALID_THING;
    }
    unsigned long k = 0;
    while (!thing_can_be_picked_to_place_in_player_room_of_role(rettng, spdigtng->owner, RoRoF_PowersStorage, TngFRPickF_Default))
    {
        rettng = thing_get(rettng->next_on_mapblk);
        if (thing_is_invalid(rettng))
        {
            return INVALID_THING;
        }

        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return rettng;
}

struct Thing *check_place_to_pickup_unconscious_body(struct Thing *spdigtng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct Map* mapblk = get_map_block_at(stl_x, stl_y);
    struct Thing *thing = thing_get(get_mapwho_thing_index(mapblk));
    unsigned long k = 0;
    if (thing_is_invalid(thing))
        return INVALID_THING;
    while (!thing_is_creature(thing)
         || thing->owner == spdigtng->owner
         || thing->active_state != CrSt_CreatureUnconscious
         || thing_is_dragged_or_pulled(thing))
    {
        thing = thing_get(thing->next_on_mapblk);
        if (thing_is_invalid(thing))
            return INVALID_THING;
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return thing;
}

struct Thing *check_place_to_save_unconscious_creature(struct Thing *spdigtng, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct Map* mapblk = get_map_block_at(stl_x, stl_y);
    struct Thing *thing = thing_get(get_mapwho_thing_index(mapblk));
    unsigned long k = 0;
    if (thing_is_invalid(thing))
        return INVALID_THING;
    while (!thing_is_creature(thing)
         || thing->owner != spdigtng->owner
         || thing->active_state != CrSt_CreatureUnconscious
         || thing_is_dragged_or_pulled(thing))
    {
        thing = thing_get(thing->next_on_mapblk);
        if (thing_is_invalid(thing))
            return INVALID_THING;
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return thing;
}

long check_place_to_reinforce(struct Thing *creatng, MapSlabCoord slb_x, MapSlabCoord slb_y)
{
    struct SlabMap *slb;
    TRACE_THING(creatng);
    slb = get_slabmap_block(slb_x, slb_y);
    if ((slb->kind != SlbT_EARTH) && (slb->kind != SlbT_TORCHDIRT)) {
        SYNCDBG(8,"The slab %d,%d is not a valid type to be reinforced",(int)slb_x, (int)slb_y);
        return 0;
    }
    struct Map *mapblk;
    mapblk = get_map_block_at(slab_subtile_center(slb_x), slab_subtile_center(slb_y));
    if (!map_block_revealed(mapblk, creatng->owner)) {
        SYNCDBG(8,"The slab %d,%d is not revealed",(int)slb_x, (int)slb_y);
        return 0;
    }
    if (!slab_by_players_land(creatng->owner, slb_x, slb_y)) {
        SYNCDBG(8,"The slab %d,%d is not by players land",(int)slb_x, (int)slb_y);
        return 0;
    }
    SubtlCodedCoords task_pos;
    long task_idx;
    task_pos = get_subtile_number_at_slab_center(slb_x, slb_y);
    task_idx = find_dig_from_task_list(creatng->owner, task_pos);
    if (task_idx != -1) {
        return -1;
    }
    return 1;
}

struct Thing *check_place_to_pickup_crate(const struct Thing *creatng, MapSubtlCoord stl_x, MapSubtlCoord stl_y, unsigned short flags, long n)
{
    struct Map *mapblk;
    long i;
    unsigned long k;
    mapblk = get_map_block_at(stl_x,stl_y);
    k = 0;
    i = get_mapwho_thing_index(mapblk);
    while (i != 0)
    {
        struct Thing *thing;
        thing = thing_get(i);
        TRACE_THING(creatng);
        if (thing_is_invalid(thing))
        {
            ERRORLOG("Jump to invalid thing detected");
            break;
        }
        i = thing->next_on_mapblk;
        // Per thing code start
        if (thing_can_be_picked_to_place_in_player_room_of_role(thing, creatng->owner, RoRoF_CratesStorage, flags))
        {
            if (n > 0) {
                n--;
            } else {
                return thing;
            }
        }
        // Per thing code end
        k++;
        if (k > THINGS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping things list");
            break_mapwho_infinite_chain(mapblk);
            break;
        }
    }
    return INVALID_THING;
}

/**
 * Checks if given digger has money that should be placed in treasure room.
 * If he does, he is ordered to return them into nearest treasure room
 * which has the proper capacity. If there's no proper treasure room,
 * a proper speech message is created.
 * @param thing The digger creature.
 * @return Gives 1 if the digger was ordered to go into treasure room, 0 otherwise.
 */
struct WorkerGoldDepositRetry {
    GameTurn turn;
    uint32_t epoch, revision;
    int32_t creation;
    MapSubtlCoord x, y;
    PlayerNumber owner;
    TbBool lava, passdoors, valid;
};
static struct WorkerGoldDepositRetry gold_deposit_retry[THINGS_COUNT];

long check_out_imp_has_money_for_treasure_room(struct Thing *thing)
{
    struct Room *room;
    SYNCDBG(8,"Starting for %s index %d",thing_model_name(thing),(int)thing->index);
    //If the imp doesn't have any money - then just return
    if (thing->creature.gold_carried <= 0) {
        return 0;
    }
    struct WorkerGoldDepositRetry *retry = thing->index > 0 && thing->index < THINGS_COUNT ?
        &gold_deposit_retry[thing->index] : NULL;
    GameTurn now = get_gameturn();
    uint32_t epoch = ariadne_worker_access_epoch(), revision = ariadne_route_query_revision();
    TbBool lava = creature_can_travel_over_lava(thing);
    TbBool passdoors = creature_stats_get_from_thing(thing)->can_go_locked_doors;
    if (retry && retry->valid && retry->epoch == epoch && retry->revision == revision &&
        retry->creation == thing->creation_turn && retry->owner == thing->owner &&
        retry->x == thing->mappos.x.stl.num && retry->y == thing->mappos.y.stl.num &&
        retry->lava == lava && retry->passdoors == passdoors && now >= retry->turn &&
        now - retry->turn < WORKER_ACCESS_RETRY_TURNS)
        return 0;
    struct Coord3d pos;
    room = worker_find_delivery_room(thing, &thing->mappos, RoRoF_GoldStorage, NULL, NULL, &pos, NULL);
    if (!room_is_invalid(room) && setup_person_move_to_coord(thing, &pos, NavRtF_Physical))
    {
        if (retry) retry->valid = false;
        thing->continue_state = CrSt_ImpDropsGold;
        return 1;
    }
    if (retry)
        *retry = (struct WorkerGoldDepositRetry){now,epoch,revision,thing->creation_turn,
            thing->mappos.x.stl.num,thing->mappos.y.stl.num,thing->owner,lava,passdoors,true};
    if (room_is_invalid(room))
        update_cannot_find_room_of_role_wth_spare_capacity_event(thing->owner, thing, RoRoF_GoldStorage);
    return 0;
}

long check_out_available_imp_tasks(struct Thing *thing)
{
    struct CreatureControl *cctrl;
    SYNCDBG(19,"Starting for %s index %d",thing_model_name(thing),(int)thing->index);
    cctrl = creature_control_get_from_thing(thing);
    imp_stack_update(thing);
    if (check_out_imp_stack(thing)) {
        return 1;
    }
    if (get_gameturn()-cctrl->tasks_check_turn > 128)
    {
        check_out_imp_has_money_for_treasure_room(thing);
        cctrl->tasks_check_turn = get_gameturn();
        return 1;
    }
    SYNCDBG(9,"No task for %s index %d",thing_model_name(thing),(int)thing->index);
    return 0;
}

long check_out_imp_tokes(struct Thing *thing)
{
    SYNCDBG(19, "Starting");
    long i = THING_RANDOM(thing, 64);
    // small chance of changing state
    if (i != 0)
      return 0;
    internal_set_thing_state(thing, CrSt_ImpToking);
    thing->continue_state = CrSt_ImpDoingNothing;
    return 1;
}

long check_out_imp_last_did(struct Thing *creatng)
{
  struct CreatureControl *cctrl;
  struct Dungeon *dungeon;
  cctrl = creature_control_get_from_thing(creatng);
  SYNCDBG(19,"Starting for %s index %d, last did %d repeated %d times",thing_model_name(creatng),(int)creatng->index,(int)cctrl->digger.last_did_job,(int)cctrl->digger.task_repeats);
  TRACE_THING(creatng);
  switch (cctrl->digger.last_did_job)
  {
  case SDLstJob_None:
      return false;
  case SDLstJob_DigOrMine:
      if (is_digging_indestructible_place(creatng)) {
          dungeon = get_dungeon(creatng->owner);
          //don't reassign if it's the first gem dig since other tasks
          if (cctrl->digger.task_repeats != 0)
          {
              // If we were digging gems, after 5 repeats of this job, a 1 in 20 chance to select another dungeon job.
              // This allows to switch to other important tasks and not consuming all the diggers workforce forever
              if (( THING_RANDOM(creatng,20) == 1) && ((cctrl->digger.task_repeats % 5) == 0) && (dungeon->digger_stack_length > 1))
              {
                // Set position in digger tasks list to a random place
                SYNCDBG(9,"Digger %s index %d reset due to neverending task",thing_model_name(creatng),(int)creatng->index);
                cctrl->digger.stack_update_turn = dungeon->digger_stack_update_turn;
                cctrl->digger.task_stack_pos = THING_RANDOM(creatng, dungeon->digger_stack_length);
                break;
              }
          }
      }
      if (check_out_undug_place(creatng) || check_out_undug_area(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_DigOrMine;
          return true;
      }
      if (check_out_unconverted_place(creatng) || check_out_unprettied_place(creatng))
      {
          cctrl->digger.task_repeats = 0;
          cctrl->digger.last_did_job = SDLstJob_ConvImprDungeon;
          SYNCDBG(19,"Done on unprettied or unconverted place 1");
          return true;
      }
      imp_stack_update(creatng);
      if (check_out_unprettied_or_unconverted_area(creatng))
      {
          cctrl->digger.task_repeats = 0;
          cctrl->digger.last_did_job = SDLstJob_ConvImprDungeon;
          SYNCDBG(9,"Done on unprettied or unconverted area 1");
          return true;
      }
      break;
  case SDLstJob_ConvImprDungeon:
      if (check_out_unconverted_place(creatng) || check_out_unprettied_place(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_ConvImprDungeon;
          SYNCDBG(19,"Done on unprettied or unconverted place 2");
          return true;
      }
      imp_stack_update(creatng);
      if (check_out_unprettied_or_unconverted_area(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_ConvImprDungeon;
          SYNCDBG(9,"Done on unprettied or unconverted area 2");
          return true;
      }
      if (check_out_undug_area(creatng))
      {
          cctrl->digger.task_repeats = 0;
          cctrl->digger.last_did_job = SDLstJob_DigOrMine;
          return true;
      }
      break;
  case SDLstJob_ReinforceWallUnprompted:
      imp_stack_update(creatng);
      if (creature_task_needs_check_out_after_digger_stack_change(creatng))
      {
          // If there are other tasks besides reinforcing, do not continue reinforcing
          //TODO DIGGERS it would be smarter to include priorities for tasks, and use generic priority handling for all tasks
          if (find_reachable_imp_tasks_excluding_start(creatng, DigTsk_ReinforceWall, 0) != -1)
              break;
      }
      if (check_out_unreinforced_place(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_ReinforceWallUnprompted;
          return true;
      }
      if (check_out_unreinforced_area(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_ReinforceWallUnprompted;
          return true;
      }
      break;
  case SDLstJob_NonDiggerTask:
      if (creature_can_do_job_for_player(creatng, creatng->owner, cctrl->job_assigned, JobChk_None))
      {
          if (send_creature_to_job_for_player(creatng, creatng->owner, cctrl->job_assigned))
          {
              cctrl->job_assigned_check_turn = get_gameturn();
              return true;
          }
      }
      break;
  case SDLstJob_ReinforceWallAssigned:
      if (check_out_unreinforced_place(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_ReinforceWallAssigned;
          return true;
      }
      if (check_out_unreinforced_area(creatng))
      {
          cctrl->digger.task_repeats++;
          cctrl->digger.last_did_job = SDLstJob_ReinforceWallAssigned;
          return true;
      }
      break;
  default:
      break;
  }
  cctrl->digger.task_repeats = 0;
  cctrl->digger.last_did_job = SDLstJob_None;
  SYNCDBG(9,"No job found");
  return false;
}
//Create list of up to 64 tasks.
TbBool imp_stack_update(struct Thing *creatng)
{
    struct Dungeon *dungeon;
    SYNCDBG(18,"Starting");
    dungeon = get_dungeon(creatng->owner);
    if ((get_gameturn() - dungeon->digger_stack_update_turn) < 128)
        return 0;
    SYNCDBG(8,"Updating");
    setup_imp_stack(dungeon);
    if (dungeon_invalid(dungeon)) {
        WARNLOG("Played %d has no dungeon",(int)creatng->owner);
        return false;
    }
    add_unsaved_unconscious_creature_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT*5/8);
    add_unclaimed_unconscious_bodies_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/4 - 1);
    add_unclaimed_dead_bodies_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/4 - 1);
    add_unclaimed_spells_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/4 - 1);
    add_empty_traps_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/6);
    add_pretty_and_convert_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/64);
    add_undug_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/16 - 1);
    add_unclaimed_gold_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/64);
    add_gems_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT*5/8);
    add_unclaimed_traps_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/4);
    add_undug_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT*5/8);
    add_pretty_and_convert_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT*5/8);
    add_unclaimed_gold_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT/3);
    add_reinforce_to_imp_stack(dungeon, DIGGER_TASK_MAX_COUNT);
    return true;
}

long check_out_worker_improve_dungeon(struct Thing *thing, struct DiggerStack *dstack)
{
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    SYNCDBG(18,"Starting");
    stl_x = stl_num_decode_x(dstack->stl_num);
    stl_y = stl_num_decode_y(dstack->stl_num);
    if (!check_place_to_pretty_excluding(thing, subtile_slab(stl_x), subtile_slab(stl_y)))
    {
        dstack->task_type = DigTsk_None;
        return 0;
    }
    if (imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
    {
        return 0;
    }
    if (!setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Default))
    {
        // Do not delete the task - another digger might be able to reach it
        return 0;
    }
    thing->continue_state = CrSt_ImpArrivesAtImproveDungeon;
    struct CreatureControl *cctrl;
    cctrl = creature_control_get_from_thing(thing);
    cctrl->digger.last_did_job = SDLstJob_ConvImprDungeon;
    return 1;
}

long check_out_worker_convert_dungeon(struct Thing *thing, struct DiggerStack *dstack)
{
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    SYNCDBG(18,"Starting");
    TRACE_THING(thing);
    stl_x = stl_num_decode_x(dstack->stl_num);
    stl_y = stl_num_decode_y(dstack->stl_num);
    if (!check_place_to_convert_excluding(thing, subtile_slab(stl_x), subtile_slab(stl_y)))
    {
        dstack->task_type = DigTsk_None;
        return 0;
    }
    if (imp_will_soon_be_working_at_excluding(thing, stl_x, stl_y))
    {
        return 0;
    }
    if (!setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Default))
    {
        // Do not delete the task - another digger might be able to reach it
        return 0;
    }
    thing->continue_state = CrSt_ImpArrivesAtConvertDungeon;
    struct CreatureControl *cctrl;
    cctrl = creature_control_get_from_thing(thing);
    cctrl->digger.last_did_job = SDLstJob_ConvImprDungeon;
    return 1;
}

long check_out_worker_reinforce_wall(struct Thing *thing, struct DiggerStack *dstack)
{
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    struct CreatureControl *cctrl;
    SYNCDBG(18,"Starting");
    cctrl = creature_control_get_from_thing(thing);
    if (get_gameturn() - cctrl->tasks_check_turn > 128)
    {
        cctrl->digger.task_stack_pos--;
        check_out_imp_has_money_for_treasure_room(thing);
        cctrl->tasks_check_turn = get_gameturn();
        return 1;
    }
    stl_x = stl_num_decode_x(dstack->stl_num);
    stl_y = stl_num_decode_y(dstack->stl_num);
    if (check_place_to_reinforce(thing, subtile_slab(stl_x), subtile_slab(stl_y)) <= 0)
    {
        dstack->task_type = DigTsk_None;
        return -1;
    }
    long uncrowde = check_out_uncrowded_reinforce_position(thing, dstack->stl_num, &stl_x, &stl_y);
    if (uncrowde == 0)
    {
        dstack->task_type = DigTsk_None;
        return -1;
    }
    if (uncrowde < 0 || !setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Default))
    {
        // Do not delete the task - another digger might be able to reach it
        return 0;
    }
    thing->continue_state = CrSt_ImpArrivesAtReinforce;
    cctrl->digger.consecutive_reinforcements = 0;
    cctrl->digger.working_stl = dstack->stl_num;
    cctrl->digger.last_did_job = SDLstJob_ReinforceWallUnprompted;
    return 1;
}

// The stock stack identifies a tile, not a particular thing. Walk all
// eligible targets on it so a reservation or failed route for one object
// does not prevent assigning a different object at the same tile.
static long worker_assign_stack_transport(struct Thing *worker, struct DiggerStack *task)
{
    MapSubtlCoord x = stl_num_decode_x(task->stl_num), y = stl_num_decode_y(task->stl_num);
    struct Map *block = get_map_block_at(x,y);
    unsigned int visited = 0;
    TbBool found = false;
    for (ThingIndex idx = get_mapwho_thing_index(block); idx != 0; )
    {
        struct Thing *target = thing_get(idx);
        if (thing_is_invalid(target)) { ERRORLOG("Jump to invalid thing detected"); break; }
        idx = target->next_on_mapblk;
        if (++visited > THINGS_COUNT) { ERRORLOG("Infinite loop detected when sweeping things list"); break_mapwho_infinite_chain(block); break; }
        TbBool eligible = false;
        switch (task->task_type)
        {
        case DigTsk_PickUpUnconscious:
        case DigTsk_SaveUnconscious:
            eligible = thing_is_creature(target) && target->active_state == CrSt_CreatureUnconscious &&
                thing_revealed(target, worker->owner) &&
                (task->task_type == DigTsk_SaveUnconscious ? target->owner == worker->owner :
                    players_are_enemies(worker->owner, target->owner));
            break;
        case DigTsk_PickUpCorpse:
            eligible = corpse_ready_for_collection(target);
            break;
        case DigTsk_PicksUpSpellBook:
            eligible = creature_can_pickup_library_object_at_subtile(worker,x,y) &&
                thing_can_be_picked_to_place_in_player_room_of_role(target,worker->owner,RoRoF_PowersStorage,TngFRPickF_Default);
            break;
        case DigTsk_PicksUpCrateForWorkshop:
            eligible = thing_can_be_picked_to_place_in_player_room_of_role(target,worker->owner,RoRoF_CratesStorage,TngFRPickF_Default);
            break;
        case DigTsk_PicksUpCrateToArm:
            eligible = thing_is_trap_crate(target) &&
                thing_can_be_picked_to_place_in_player_room_of_role(target,worker->owner,RoRoF_CratesStorage,TngFRPickF_AllowStoredInOwnedRoom);
            break;
        default: break;
        }
        if (!eligible) continue;
        found = true;
        if (thing_is_picked_up(target) || thing_is_dragged_or_pulled(target) || imp_will_soon_be_getting_object(worker->owner,target)) continue;
        if (task->task_type == DigTsk_PickUpCorpse &&
            !thing_is_invalid(get_creature_in_range_who_is_enemy_of_able_to_attack_and_not_specdigger(
                target->mappos.x.val,target->mappos.y.val,10,worker->owner))) continue;
        long result = task->task_type == DigTsk_PicksUpCrateToArm ? worker_assign_crate_to_trap(worker,target,true) :
            worker_assign_transport(worker,target,INVALID_THING,task->task_type,true);
        if (result == 0) continue;
        if (task->task_type == DigTsk_PicksUpCrateForWorkshop)
        {
            TbBool trap = thing_is_trap_crate(target);
            EventIndex event = event_create_event_or_update_nearby_existing_event(subtile_coord_center(x),subtile_coord_center(y),
                trap ? EvKind_TrapCrateFound : EvKind_DoorCrateFound, worker->owner,target->index);
            if (event > 0 && is_my_player_number(worker->owner) && target->owner == game.neutral_player_num)
                output_message(trap ? SMsg_DiscoveredTrap : SMsg_DiscoveredDoor,0);
        }
        // Assigning another idle worker does not consume this requester's
        // opportunity to collect the next object on the same subtile. Claims
        // are inserted immediately, by ID, for every transport type here.
        if (result == 2) continue;
        return result == 1;
    }
    if (!found && task->task_type != DigTsk_PicksUpCrateToArm) { task->task_type = DigTsk_None; return -1; }
    return 0;
}

long check_out_worker_pickup_unconscious(struct Thing *thing, struct DiggerStack *dstack)
{
    if (!player_has_room_of_role(thing->owner, RoRoF_Prison) || !player_creature_tends_to(thing->owner, CrTend_Imprison)) return 0;
    return worker_assign_stack_transport(thing,dstack);
}

/**
 * @brief Assigns a special diggers to save an unconscious creature if possible.
 *
 * only if drag_to_lair rule in activated
 *
 * @param thing The special diggers creature attempting to perform the task.
 * @param dstack The digger stack task containing the task type and target coordinates.
 * @return
 * 1 = task was successfully assigned, 0 = task remain, -1 = task is invalid.
 */
long check_out_worker_save_unconscious(struct Thing *thing, struct DiggerStack *dstack)
{
    if (!player_has_room_of_role(thing->owner, RoRoF_LairStorage) || !game.conf.rules[thing->owner].workers.drag_to_lair) return 0;
    return worker_assign_stack_transport(thing,dstack);
}

long check_out_worker_pickup_corpse(struct Thing *thing, struct DiggerStack *dstack)
{
    if (!player_has_room_of_role(thing->owner, RoRoF_DeadStorage)) return 0;
    return worker_assign_stack_transport(thing,dstack);
}

long check_out_worker_pickup_spellbook(struct Thing *thing, struct DiggerStack *dstack)
{
    if (!player_has_room_of_role(thing->owner, RoRoF_PowersStorage)) return 0;
    return worker_assign_stack_transport(thing,dstack);
}

long check_out_worker_pickup_crate_to_arm(struct Thing *thing, struct DiggerStack *dstack)
{
    return worker_assign_stack_transport(thing,dstack);
}

long check_out_worker_pickup_trap_for_workshop(struct Thing *thing, struct DiggerStack *dstack)
{
    if (!player_has_room_of_role(thing->owner, RoRoF_CratesStorage)) return 0;
    return worker_assign_stack_transport(thing,dstack);
}

long check_out_worker_dig_or_mine(struct Thing *thing, struct DiggerStack *dstack)
{
    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    long i;
    i = find_dig_from_task_list(thing->owner, dstack->stl_num);
    if (i == -1)
    {
        dstack->task_type = DigTsk_None;
        return -1;
    }
    stl_x = 0; stl_y = 0;
    if (!check_place_to_dig_and_get_position(thing, dstack->stl_num, &stl_x, &stl_y))
        return 0; // A different worker or a newly opened side may be usable.
    if (!setup_person_move_to_position(thing, stl_x, stl_y, NavRtF_Physical))
    {
        // Do not delete the task - another digger might be able to reach it
        return 0;
    }
    struct CreatureControl *cctrl;
    cctrl = creature_control_get_from_thing(thing);
    cctrl->digger.task_idx = i;
    cctrl->digger.task_stl = dstack->stl_num;
    cctrl->digger.last_did_job = SDLstJob_DigOrMine;
    struct MapTask *task;
    task = get_task_list_entry(thing->owner, i);
    if (task->kind == SDDigTask_MineGold)
    {
        thing->continue_state = CrSt_ImpArrivesAtMineGold;
    } else
    {
        thing->continue_state = CrSt_ImpArrivesAtDigDirt;
    }
    return 1;
}

long check_out_worker_pickup_gold_pile(struct Thing *thing, struct DiggerStack *dstack)
{
    struct CreatureControl *ctrl = creature_control_get_from_thing(thing);
    if (worker_free_gold_capacity(thing) <= 0)
    {
        if (get_gameturn() - ctrl->tasks_check_turn > 128)
        {
            long result = check_out_imp_has_money_for_treasure_room(thing);
            ctrl->tasks_check_turn = get_gameturn();
            return result;
        }
        return 0;
    }
    struct Thing *gold = check_place_to_pickup_gold(thing,stl_num_decode_x(dstack->stl_num),stl_num_decode_y(dstack->stl_num));
    if (thing_is_invalid(gold)) { dstack->task_type = DigTsk_None; return -1; }
    return worker_assign_transport(thing,gold,INVALID_THING,DigTsk_PicksUpGoldPile,true) == 1;
}

TbBool check_out_imp_stack(struct Thing *creatng)
{
    struct CreatureControl *cctrl;
    struct Dungeon *dungeon;
    struct DiggerStack *dstack;
    long ret;
    SYNCDBG(18,"Starting for %s index %d",thing_model_name(creatng),(int)creatng->index);
    cctrl = creature_control_get_from_thing(creatng);
    dungeon = get_dungeon(creatng->owner);
    // If digger stack was re-filled in the meantime, reset current pos
    if (cctrl->digger.stack_update_turn != dungeon->digger_stack_update_turn)
    {
      cctrl->digger.stack_update_turn = dungeon->digger_stack_update_turn;
      cctrl->digger.task_stack_pos = 0;
    }
    if (dungeon->digger_stack_length > DIGGER_TASK_MAX_COUNT)
    {
        ERRORLOG("Digger tasks length %d out of range",(int)dungeon->digger_stack_length);
        dungeon->digger_stack_length = DIGGER_TASK_MAX_COUNT;
    }
    while (cctrl->digger.task_stack_pos < dungeon->digger_stack_length)
    {
        dstack = &dungeon->digger_stack[cctrl->digger.task_stack_pos];
        SYNCDBG(18,"Checking task %d, type %d",(int)cctrl->digger.task_stack_pos,(int)dstack->task_type);
        cctrl->digger.task_stack_pos++;
        SpDiggerTaskType task_type;
        task_type = dstack->task_type;
        switch (task_type)
        {
        case DigTsk_ImproveDungeon:
            ret = check_out_worker_improve_dungeon(creatng, dstack);
            break;
        case DigTsk_ConvertDungeon:
            ret = check_out_worker_convert_dungeon(creatng, dstack);
            break;
        case DigTsk_ReinforceWall:
            ret = check_out_worker_reinforce_wall(creatng, dstack);
            break;
        case DigTsk_SaveUnconscious:
            ret = check_out_worker_save_unconscious(creatng, dstack);
            break;
        case DigTsk_PickUpUnconscious:
            ret = check_out_worker_pickup_unconscious(creatng, dstack);
            break;
        case DigTsk_PickUpCorpse:
            ret = check_out_worker_pickup_corpse(creatng, dstack);
            break;
        case DigTsk_PicksUpSpellBook:
            ret = check_out_worker_pickup_spellbook(creatng, dstack);
            break;
        case DigTsk_PicksUpCrateToArm:
            ret = check_out_worker_pickup_crate_to_arm(creatng, dstack);
            break;
        case DigTsk_PicksUpCrateForWorkshop:
            ret = check_out_worker_pickup_trap_for_workshop(creatng, dstack);
            break;
        case DigTsk_PicksUpGoldPile:
            ret = check_out_worker_pickup_gold_pile(creatng, dstack);
            break;
        case DigTsk_DigOrMine:
            ret = check_out_worker_dig_or_mine(creatng, dstack);
            break;
        case DigTsk_None:
            ret = 0;
            break;
        default:
            ret = 0;
            ERRORLOG("Invalid stack task type, %d",(int)task_type);
            dstack->task_type = DigTsk_None;
            break;
        }
        if (ret > 0) {
            SYNCDBG(9,"Assigned task type %d, new state %s",task_type,creature_state_code_name(get_creature_state_besides_interruptions(creatng)));
            return true;
        } else if (ret < 0) {
            SYNCDBG(9,"Task type %d was impossible",(int)task_type);
            if (task_type == DigTsk_SaveUnconscious || task_type == DigTsk_PickUpUnconscious ||
                task_type == DigTsk_PickUpCorpse || task_type == DigTsk_PicksUpSpellBook ||
                task_type == DigTsk_PicksUpCrateToArm || task_type == DigTsk_PicksUpCrateForWorkshop ||
                task_type == DigTsk_PicksUpGoldPile || task_type == DigTsk_DigOrMine) continue;
            return false;
        }
        SYNCDBG(19,"No task");
    }
    return false;
}

/******************************************************************************/
#ifdef __cplusplus
}
#endif
