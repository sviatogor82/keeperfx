/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file player_compprocs.c
 *     Computer player processes definitions and routines.
 * @par Purpose:
 *     Defines a computer player processes and related functions.
 * @par Comment:
 *     None.
 * @author   KeeperFX Team
 * @date     10 Mar 2009 - 06 Jan 2013
 * @par  Copying and copyrights:
 *     This program is free software; you can redistribute it and/or modify
 *     it under the terms of the GNU General Public License as published by
 *     the Free Software Foundation; either version 2 of the License, or
 *     (at your option) any later version.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "player_computer.h"

#include <limits.h>
#include <string.h>

#include "globals.h"
#include "bflib_basics.h"
#include "bflib_math.h"
#include "bflib_planar.h"

#include "config.h"
#include "config_terrain.h"
#include "player_instances.h"
#include "room_lair.h"
#include "room_list.h"
#include "creature_states.h"
#include "power_hand.h"

#include "gui_soundmsgs.h"
#include "dungeon_data.h"
#include "game_legacy.h"
#include "room_entrance.h"
#include "room_jobs.h"
#include "room_workshop.h"
#include "creature_control.h"
#include "creature_jobs.h"
#include "creature_states_train.h"
#include "creature_states_rsrch.h"
#include "creature_states_scavn.h"
#include "creature_states_mood.h"
#include "thing_creature.h"
#include "thing_corpses.h"
#include "thing_list.h"
#include "player_data.h"
#include "map_data.h"
#include "slab_data.h"
#include "post_inc.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
long computer_setup_any_room(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_setup_dig_to_entrance(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_setup_dig_to_gold(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_setup_any_room_continue(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_setup_sight_of_evil(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_setup_attack1(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_build_all_rooms(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_any_room(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_dig_to_entrance(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_dig_to_gold(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_sight_of_evil(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_attack1(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_check_safe_attack(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_process_sight_of_evil(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_process_task(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_paused_task(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_completed_task(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_completed_attack1(struct Computer2 *comp, struct ComputerProcess *cproc);
long computer_completed_build_a_room(struct Computer2 *comp, struct ComputerProcess *cproc);
/******************************************************************************/



/******************************************************************************/
const struct NamedCommand computer_process_func_type[] = {
  {"check_build_all_rooms",   1,},
  {"setup_any_room_continue", 2,},
  {"check_any_room",          3,},
  {"setup_any_room",          4,},
  {"check_dig_to_entrance",   5,},
  {"setup_dig_to_entrance",   6,},
  {"check_dig_to_gold",       7,},
  {"setup_dig_to_gold",       8,},
  {"check_sight_of_evil",     9,},
  {"setup_sight_of_evil",    10,},
  {"process_sight_of_evil",  11,},
  {"check_attack1",          12,},
  {"setup_attack1",          13,},
  {"completed_attack1",      14,},
  {"check_safe_attack",      15,},
  {"process_task",           16,},
  {"completed_build_a_room", 17,},
  {"paused_task",            18,},
  {"completed_task",         19,},
  {"none",                   20,},
  {NULL,                      0,},
};

Comp_Process_Func computer_process_func_list[] = {
  NULL,
  computer_check_build_all_rooms,
  computer_setup_any_room_continue,
  computer_check_any_room,
  computer_setup_any_room,
  computer_check_dig_to_entrance,
  computer_setup_dig_to_entrance,
  computer_check_dig_to_gold,
  computer_setup_dig_to_gold,
  computer_check_sight_of_evil,
  computer_setup_sight_of_evil,
  computer_process_sight_of_evil,
  computer_check_attack1,
  computer_setup_attack1,
  computer_completed_attack1,
  computer_check_safe_attack,
  computer_process_task,
  computer_completed_build_a_room,
  computer_paused_task,
  computer_completed_task,
  NULL,
  NULL,
};


/******************************************************************************/
long computer_setup_any_room(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct ComputerTask* ctask = computer_setup_build_room(comp, cproc->process_configuration_value_4, cproc->process_configuration_value_2, cproc->process_configuration_value_3, cproc->process_configuration_value_5);
    if (!computer_task_invalid(ctask))
    {
        SYNCDBG(8,"Computer %d created task for \"%s\"",(int)comp->dungeon->owner,cproc->name);
        set_flag(cproc->flags, ComProc_Unkn0020);
        long i = (long)((char*)cproc - (char*)&comp->processes[0]) / sizeof(struct ComputerProcess);
        if ((i < 0) || (i > COMPUTER_PROCESSES_COUNT))
        {
          ERRORLOG("Process \"%s\" is outside of Computer Player",cproc->name);
          i = COMPUTER_PROCESSES_COUNT;
        }
        ctask->cproc_idx = i;
        shut_down_process(comp, cproc);
        return CProcRet_Finish;
    }
    if (cproc->process_configuration_value_2 > cproc->process_configuration_value_3)
    {
        if (cproc->process_configuration_value_2 <= 2) {
            return CProcRet_Fail;
        }
        cproc->process_configuration_value_2--;
    } else
    {
        if (cproc->process_configuration_value_3 <= 2) {
            return CProcRet_Fail;
        }
        cproc->process_configuration_value_3--;
    }
    reset_process(comp, cproc);
    return CProcRet_Finish;
}

long computer_setup_any_room_continue(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct ComputerTask* ctask = computer_setup_build_room(comp, cproc->process_configuration_value_4, cproc->process_configuration_value_2, cproc->process_configuration_value_3, cproc->process_configuration_value_5);
    if (!computer_task_invalid(ctask))
    {
        SYNCDBG(8,"Computer %d created task for \"%s\"",(int)comp->dungeon->owner,cproc->name);
        set_flag(cproc->flags, ComProc_Unkn0020);
        long i = (long)((char*)cproc - (char*)&comp->processes[0]) / sizeof(struct ComputerProcess);
        if ((i < 0) || (i > COMPUTER_PROCESSES_COUNT))
        {
          ERRORLOG("Process \"%s\" is outside of Computer Player",cproc->name);
          i = COMPUTER_PROCESSES_COUNT;
        }
        ctask->cproc_idx = i;
        shut_down_process(comp, cproc);
        clear_flag(cproc->flags, ComProc_Unkn0008);
        return CProcRet_Finish;
    }
    if (cproc->process_configuration_value_2 > cproc->process_configuration_value_3)
    {
        if (cproc->process_configuration_value_2 <= 2) {
            return CProcRet_Fail;
        }
        cproc->process_configuration_value_2--;
    } else
    {
        if (cproc->process_configuration_value_3 <= 2) {
            return CProcRet_Fail;
        }
        cproc->process_configuration_value_3--;
    }
    reset_process(comp, cproc);
    return CProcRet_Finish;
}

long computer_setup_sight_of_evil(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    cproc->process_parameter_5++;
    if (cproc->process_configuration_value_3 >= cproc->process_parameter_5) {
        return CProcRet_Continue;
    }
    set_flag(cproc->flags, ComProc_Unkn0001);
    shut_down_process(comp, cproc);
    comp->task_state = CTaskSt_Select;
    return CProcRet_Fail;
}

long computer_setup_attack1(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    return CProcRet_Continue;
}

static TbBool is_room_build_task(const struct ComputerTask *task)
{
    const int type = task->ttype == CTT_WaitForBridge ? task->ottype : task->ttype;
    return type == CTT_DigRoomPassage || type == CTT_DigRoom ||
        type == CTT_CheckRoomDug || type == CTT_PlaceRoom;
}

static TbBool room_build_pending(const struct Computer2 *comp, RoomKind kind)
{
    long i = comp->task_idx;
    for (unsigned n = 0; i != 0 && n < COMPUTER_TASKS_COUNT; ++n)
    {
        const struct ComputerTask *task = get_computer_task(i);
        if (computer_task_invalid(task)) break;
        if (flag_is_set(task->flags, ComTsk_Unkn0001) && is_room_build_task(task) && task->rkind == kind)
            return true;
        i = task->next_task;
    }
    return false;
}

long count_no_room_build_tasks(const struct Computer2 *comp)
{
    long count = 0;
    long i = comp->task_idx;
    unsigned long k = 0;
    while (i != 0)
    {
        const struct ComputerTask* ctask = get_computer_task(i);
        if (computer_task_invalid(ctask))
        {
            ERRORLOG("Jump to invalid task detected");
            break;
        }
        i = ctask->next_task;
        // Per-task code
        if (flag_is_set(ctask->flags, ComTsk_Unkn0001))
        {
            if (is_room_build_task(ctask)) {
                SYNCDBG(9,"Task %d is matching, type %d, building %s",(int)i,(int)ctask->ttype,room_code_name(ctask->rkind));
                count++;
            }
        }
        // Per-task code ends
        k++;
        if (k > COMPUTER_TASKS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping tasks list");
            break;
        }
    }
    return count;
}

struct ComputerTask *get_room_build_task_nearest_to(const struct Computer2 *comp, MapSubtlCoord stl_x, MapSubtlCoord stl_y, int32_t *retdist)
{
    long nearest_dist = INT32_MAX;
    struct ComputerTask* nearest_ctask = INVALID_COMPUTER_TASK;
    long i = comp->task_idx;
    unsigned long k = 0;
    while (i != 0)
    {
        struct ComputerTask* ctask = get_computer_task(i);
        if (computer_task_invalid(ctask))
        {
            ERRORLOG("Jump to invalid task detected");
            break;
        }
        i = ctask->next_task;
        // Per-task code
        if (flag_is_set(ctask->flags, (ComTsk_Unkn0001|ComTsk_Unkn0002)))
        {
            long dist = grid_distance(ctask->new_room_pos.x.stl.num, ctask->new_room_pos.y.stl.num, stl_x, stl_y);
            if (dist < nearest_dist)
            {
                nearest_dist = dist;
                nearest_ctask = ctask;
            }
        }
        // Per-task code ends
        k++;
        if (k > COMPUTER_TASKS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping tasks list");
            break;
        }
    }
    if (retdist != NULL)
        *retdist = nearest_dist;
    return nearest_ctask;
}

/**
 * Checks for rooms which the player doesn't have, and triggers building them.
 * @param comp
 * @param cproc
 */
long computer_check_build_all_rooms(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct Dungeon* dungeon = comp->dungeon;
    if (count_no_room_build_tasks(comp) >= comp->max_room_build_tasks) {
        return CProcRet_Wait;
    }
    for (struct ValidRooms* bldroom = valid_rooms_to_build; bldroom->rkind > 0; bldroom++)
    {
        if (!dungeon_has_room(dungeon, bldroom->rkind) && !room_build_pending(comp, bldroom->rkind))
        {
            if (computer_check_room_available(comp, bldroom->rkind) == IAvail_Now) {
                SYNCDBG(8,"Going to build %s",room_code_name(bldroom->rkind));
                cproc->process_configuration_value_4 = bldroom->rkind;
                return CProcRet_Continue;
            }
        }
    }
    return CProcRet_Wait;
}

long computer_get_room_role_total_capacity(struct Computer2 *comp, RoomRole rrole)
{
    struct Dungeon* dungeon = comp->dungeon;
    int32_t used_capacity_kind;
    int32_t total_capacity_kind;
    long total_capacity = 0;


    for (RoomKind rkind = 0; rkind < game.conf.slab_conf.room_types_count; rkind++)
    {
        if(room_role_matches(rkind,rrole))
        {

            get_room_kind_total_and_used_capacity(dungeon, rkind, &total_capacity_kind, &used_capacity_kind);
            total_capacity += total_capacity_kind;
        }
    }

    return total_capacity;
}

long computer_get_room_kind_free_capacity(struct Computer2 *comp, RoomKind room_kind)
{
    struct Dungeon* dungeon = comp->dungeon;
    if (room_role_matches(room_kind, RoRoF_FoodStorage))
    {
        return 9999;
    }
    if (room_role_matches(room_kind, RoRoF_LairStorage))
    {
        if (!dungeon_has_room(dungeon, room_kind)) {
            return 9999;
        }
        return calculate_free_lair_space(comp->dungeon);
    }
    int32_t used_capacity;
    int32_t total_capacity;
    get_room_kind_total_and_used_capacity(dungeon, room_kind, &total_capacity, &used_capacity);
    if (total_capacity <= 0) {
        return 9999;
    }
    return total_capacity - used_capacity;
}

/* Count rooms themselves, not slabs or the legacy 8-bit discrete count.
 * Exclude a room whose construction has already started but not finished. */
static long completed_room_count(const struct Computer2 *comp, RoomKind kind)
{
    long count = 0;
    RoomIndex partial[COMPUTER_TASKS_COUNT];
    unsigned npartial = 0;
    for (long i = comp->task_idx, n = 0; i != 0 && n < COMPUTER_TASKS_COUNT; ++n)
    {
        const struct ComputerTask *task = get_computer_task(i);
        if (computer_task_invalid(task)) break;
        if (task->ttype == CTT_PlaceRoom && task->rkind == kind && task->dig.room.slabs_processed > 0)
        {
            const struct Room *room = subtile_room_get(task->new_room_pos.x.stl.num, task->new_room_pos.y.stl.num);
            if (room_exists(room) && room->owner == comp->dungeon->owner && room->kind == kind)
                partial[npartial++] = room->index;
        }
        i = task->next_task;
    }
    for (long i = comp->dungeon->room_list_start[kind], n = 0; i != 0 && n < ROOMS_COUNT; ++n)
    {
        const struct Room *room = room_get(i);
        if (!room_exists(room)) break;
        TbBool building = false;
        for (unsigned j = 0; j < npartial; ++j)
            if (partial[j] == room->index) building = true;
        if (!building) ++count;
        i = room->next_of_owner;
    }
    return count;
}

static TbBool room_has_local_pending_object(const struct Dungeon *dungeon, const struct Thing *thing)
{
    if (thing_is_picked_up(thing) || !thing_revealed(thing, dungeon->owner)) return false;
    const struct SlabMap *slab = get_slabmap_for_subtile(thing->mappos.x.stl.num, thing->mappos.y.stl.num);
    return !slabmap_block_invalid(slab) && slabmap_owner(slab) == dungeon->owner;
}

/* These two engine queries implement the same target eligibility as the actual scavenging state.
 * No random target selection is done by the construction planner. */
extern TbBool can_scavenge_creature_from_pool(const struct Dungeon *dungeon, ThingModel model);
extern TbBool thing_is_valid_scavenge_target(const struct Thing *calltng, const struct Thing *scavtng);

static TbBool has_scavenging_candidate(const struct Thing *thing, const struct Dungeon *dungeon)
{
    if (can_scavenge_creature_from_pool(dungeon, thing->model)) return true;
    for (long i = get_thing_class_list_head(TCls_Creature), n = 0; i != 0 && n < THINGS_COUNT; ++n)
    {
        const struct Thing *target = thing_get(i);
        if (thing_is_invalid(target)) break;
        if (thing_is_valid_scavenge_target(thing, target)) return true;
        i = target->next_of_class;
    }
    return false;
}

static long unmet_worker_capacity(const struct Dungeon *dungeon, CreatureJob job, long spare)
{
    // Demand comes from idle eligible workers with a configured preference for this job.
    // Already employed creatures do not create simultaneous demand for other rooms.
    if (worker_needed_in_dungeons_room_role(dungeon, get_room_role_for_job(job)) <= 0) return 0;
    long demand = 0;
    signed char scavenge_candidate[CREATURE_TYPES_MAX] = {0};
    for (long i = dungeon->creatr_list_start, n = 0; i != 0 && n < CREATURES_COUNT; ++n)
    {
        const struct Thing *thing = thing_get(i);
        if (thing_is_invalid(thing)) break;
        const struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
        if (creature_control_invalid(cctrl)) break;
        i = cctrl->players_next_creature_idx;
        if (creature_is_kept_in_custody(thing) || creature_is_dying(thing) ||
            creature_is_leaving_and_cannot_be_stopped(thing) || creature_under_spell_effect(thing, CSAfF_Chicken)) continue;
        const struct Room *work = get_room_creature_works_in(thing);
        if (room_exists(work) && work->owner == dungeon->owner) continue;
        const struct CreatureModelConfig *cfg = creature_stats_get_from_thing(thing);
        if (!((cfg->job_primary | cfg->job_secondary) & job) || creature_will_reject_job(thing, job)) continue;
        if (job == Job_TRAIN && (!creature_can_be_trained(thing) || !player_can_afford_to_train_creature(thing))) continue;
        if (job == Job_RESEARCH && !creature_can_do_research(thing)) continue;
        if (job == Job_MANUFACTURE && cfg->manufacture_value <= 0) continue;
        if (job == Job_SCAVENGE)
        {
            if (!creature_can_do_scavenging(thing) || !player_can_afford_to_scavenge_creature(thing)) continue;
            if (scavenge_candidate[thing->model] == 0)
                scavenge_candidate[thing->model] = has_scavenging_candidate(thing, dungeon) ? 1 : -1;
            if (scavenge_candidate[thing->model] < 0) continue;
        }
        demand += max(1, get_required_room_capacity_for_job(job, thing->model));
        if (demand > spare) return demand;
    }
    return demand;
}

/* Keep one initial hatchery. Additional hatcheries require 3, 6, 10,
 * 15, 21, ... completed lairs (triangular-number thresholds). */
static long hatchery_target_for_lairs(long lairs)
{
    long target = 1;
    while ((target + 1) * (target + 2) / 2 <= lairs)
        ++target;
    return target;
}

TbBool computer_room_needs_additional(struct Computer2 *comp, RoomKind kind)
{
    struct Dungeon *dungeon = comp->dungeon;
    if (room_build_pending(comp, kind)) return false;
    if (computer_check_room_available(comp, kind) != IAvail_Now) return false;
    // Never order a fourth workshop, regardless of worker or storage demand.
    if (kind == RoK_WORKSHOP && completed_room_count(comp, kind) >= 3) return false;
    if (!dungeon_has_room(dungeon, kind)) return true;
    if (room_role_matches(kind, RoRoF_FoodStorage))
    {
        long lairs = completed_room_count(comp, RoK_LAIR);
        long gardens = completed_room_count(comp, kind);
        return gardens < hatchery_target_for_lairs(lairs);
    }
    int32_t total, used;
    get_room_kind_total_and_used_capacity(dungeon, kind, &total, &used);
    long spare = max(0, total - used);
    if (room_role_matches(kind, RoRoF_LairStorage) || room_role_matches(kind, RoRoF_GoldStorage))
    {
        if (total <= 0 || computer_get_room_kind_free_capacity(comp, kind) <= total / 10 + 1)
            return true;
        // Free capacity alone cannot resolve incompatible co-residents.
        return kind == RoK_LAIR && computer_lair_needs_conflict_room(comp);
    }
    if (kind == RoK_LIBRARY || kind == RoK_TRAINING || kind == RoK_WORKSHOP || kind == RoK_SCAVENGER)
    {
        CreatureJob job = kind == RoK_LIBRARY ? Job_RESEARCH : kind == RoK_TRAINING ? Job_TRAIN :
            kind == RoK_WORKSHOP ? Job_MANUFACTURE : Job_SCAVENGE;
        if (worker_needed_in_dungeons_room_role(dungeon, get_room_role_for_job(job)) <= 0) return false;
        if (kind == RoK_WORKSHOP)
        {
            int32_t stored;
            get_room_kind_total_used_and_storage_capacity(dungeon, kind, &total, &used, &stored);
            if (stored >= total && total > 0) return true;
        }
        return unmet_worker_capacity(dungeon, job, spare) > spare;
    }
    if (kind == RoK_PRISON || kind == RoK_TORTURE || kind == RoK_GRAVEYARD || kind == RoK_TEMPLE)
    {
        long demand = 0;
        ThingClass cls = kind == RoK_GRAVEYARD ? TCls_DeadCreature : TCls_Creature;
        for (long i = get_thing_class_list_head(cls), n = 0; i != 0 && n < THINGS_COUNT; ++n)
        {
            const struct Thing *thing = thing_get(i);
            if (thing_is_invalid(thing)) break;
            i = thing->next_of_class;
            if (kind == RoK_GRAVEYARD)
            {
                if (!corpse_ready_for_collection(thing) || !room_has_local_pending_object(dungeon, thing)) continue;
                ++demand;
            }
            else if (kind == RoK_PRISON)
            {
                if (!players_are_enemies(dungeon->owner, thing->owner) || !creature_is_being_unconscious(thing) ||
                    !room_has_local_pending_object(dungeon, thing)) continue;
                ++demand;
            }
            else if (kind == RoK_TORTURE)
            {
                const struct Room *room = get_room_thing_is_on(thing);
                if (!room_exists(room) || room->owner != dungeon->owner || !room_role_matches(room->kind, RoRoF_Prison) ||
                    !creature_is_kept_in_prison(thing) || thing->owner == dungeon->owner || get_creature_health_permil(thing) <= 500) continue;
                ++demand;
            }
            else
            {
                if (thing->owner != dungeon->owner || creature_is_kept_in_custody(thing) || creature_is_dying(thing)) continue;
                const struct Room *room = get_room_creature_works_in(thing);
                if (room_exists(room) && room->owner == dungeon->owner && room->kind == kind) continue;
                if (!anger_is_creature_angry(thing) && !creature_under_spell_effect(thing, CSAfF_Disease)) continue;
                if (creature_will_reject_job(thing, Job_TEMPLE_PRAY)) continue;
                demand += max(1, get_required_room_capacity_for_job(Job_TEMPLE_PRAY, thing->model));
            }
            if (demand > spare) return true;
        }
        return false;
    }
    // Keep the normal policy for barracks, guard posts and any other room type.
    long free_capacity = computer_get_room_kind_free_capacity(comp, kind);
    return free_capacity == 9999 || free_capacity <= total / 10 + 1;
}

long computer_check_any_room(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    ItemAvailability is_avail = computer_check_room_available(comp, cproc->process_configuration_value_4);
    if (is_avail != IAvail_Now)
    {
        if (is_avail == IAvail_Never) {
            set_flag(cproc->flags, ComProc_Unkn0004);
            return CProcRet_Fail;
        }
        return CProcRet_Wait;
    }
    long num_build_tasks = count_no_room_build_tasks(comp);
    if (num_build_tasks >= comp->max_room_build_tasks) {
        SYNCDBG(19,"Not building \"%s\" because already doing %d build tasks",room_code_name(cproc->process_configuration_value_4),(int)num_build_tasks);
        return CProcRet_Wait;
    }
    if (computer_room_needs_additional(comp, cproc->process_configuration_value_4))
        return CProcRet_Continue;
    return CProcRet_Wait;
}

static PlayerNumber get_player_with_more_entrances_than_computer(const struct Computer2 *comp, int *max_entr_count)
{
    const struct Dungeon* dungeon = comp->dungeon;
    PlayerNumber max_plyr_idx = -1;
    *max_entr_count = dungeon->room_discrete_count[RoK_ENTRANCE];
    for (PlayerNumber plyr_idx = 0; plyr_idx < PLAYERS_COUNT; plyr_idx++)
    {
        if (plyr_idx == dungeon->owner)
            continue;
        int entr_count = count_entrances(comp, plyr_idx);
        if ((entr_count > 0) && (entr_count >= *max_entr_count))
        {
            *max_entr_count = entr_count;
            max_plyr_idx = plyr_idx;
        }
    }
    return max_plyr_idx;
}

/**
 * Does a check if there are entrances with specific properties.
 * @param comp
 * @return
 */
TbBool there_is_virgin_entrance_for_computer(const struct Computer2 *comp)
{
    struct Dungeon* dungeon = comp->dungeon;
    long i = game.entrance_room_id;
    unsigned long k = 0;
    while (i != 0)
    {
        struct Room* room = room_get(i);
        if (room_is_invalid(room))
        {
            ERRORLOG("Jump to invalid room detected");
            break;
        }
        i = room->next_of_kind;
        // Per-room code
        if (((room->player_interested[dungeon->owner] & 0x01) != 0) &&
          (room->owner != dungeon->owner))
        {
            return true;
        }
        // Per-room code ends
        k++;
        if (k > ROOMS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping rooms list");
            break;
        }
    }
    return false;
}

long computer_check_dig_to_entrance(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    SYNCDBG(18,"Starting");
    struct Dungeon* dungeon = comp->dungeon;
    int neutral_entrances = count_entrances(comp, game.neutral_player_num);
    if (is_task_in_progress(comp, CTT_DigToEntrance)) {
        return CProcRet_Wait;
    }
    if ((there_is_virgin_entrance_for_computer(comp)) &&
        (get_gameturn() - (GameTurnDelta)cproc->process_parameter_2 < 2000))
    {
        return CProcRet_Wait;
    }
    int better_entr_count;
    PlayerNumber better_plyr_idx = get_player_with_more_entrances_than_computer(comp, &better_entr_count);
    int entr_count = dungeon->room_discrete_count[RoK_ENTRANCE];
    if ((better_plyr_idx >= 0) && (better_entr_count > entr_count))
    {
        return CProcRet_Continue;
    }
    if ((entr_count > 0) && (neutral_entrances/2 <= entr_count))
    {
        return CProcRet_Wait;
    }
    int trn_mul = cproc->process_configuration_value_2;
    long turns = get_gameturn() - (GameTurnDelta)cproc->process_parameter_2;
    if (turns >= trn_mul)
        turns = trn_mul;
    int trn_div = neutral_entrances - entr_count;
    if (trn_div <= 0)
      trn_div = 1;
    return (trn_mul / trn_div <= turns) ? CProcRet_Continue : CProcRet_Fail;
}

long computer_finds_nearest_entrance2(struct Computer2 *comp, struct Coord3d *startpos, struct Room **retroom, short from_plyr_idx)
{
    struct Dungeon* dungeon = comp->dungeon;
    if (from_plyr_idx < 0)
        from_plyr_idx = game.neutral_player_num;
    struct Room* near_entroom = NULL;
    struct Coord3d* near_startpos = NULL;
    struct Coord3d locpos;
    long near_dist = INT32_MAX;
    *retroom = NULL;
    long i;
    unsigned long k = 0;
    if (from_plyr_idx == game.neutral_player_num) {
        i = game.entrance_room_id;
    } else {
        struct Dungeon* fromdngn = get_dungeon(from_plyr_idx);
        i = fromdngn->room_list_start[RoK_ENTRANCE];
    }
    while (i != 0)
    {
        struct Room* entroom = room_get(i);
        if (room_is_invalid(entroom))
        {
            ERRORLOG("Jump to invalid room detected");
            break;
        }
        if (from_plyr_idx == game.neutral_player_num)
            i = entroom->next_of_kind;
        else
            i = entroom->next_of_owner;
        // Per-room code
        MapSubtlCoord from_stl_x = entroom->central_stl_x;
        MapSubtlCoord from_stl_y = entroom->central_stl_y;
        if ((entroom->owner == from_plyr_idx) && ((entroom->player_interested[dungeon->owner] & 3) == 0))
        {
            int32_t dist;
            struct Room* nearoom = get_player_room_any_kind_nearest_to(dungeon->owner, from_stl_x, from_stl_y, &dist);
            if (!room_is_invalid(nearoom) && (dist < near_dist)) {
                near_dist = dist;
                near_entroom = entroom;
                near_startpos = &locpos;
                locpos.x.val = subtile_coord_center(nearoom->central_stl_x);
                locpos.y.val = subtile_coord_center(nearoom->central_stl_y);
                locpos.z.val = subtile_coord(1,0);
            }
        }
        long n = comp->task_idx;
        while (n > 0)
        {
            struct ComputerTask* ctask = get_computer_task(n);
            n = ctask->next_task;
        }
        int32_t dist;
        struct ComputerTask* ctask = get_room_build_task_nearest_to(comp, from_stl_x, from_stl_y, &dist);
        if (!computer_task_invalid(ctask) && (dist < near_dist)) {
            near_dist = dist;
            near_entroom = entroom;
            near_startpos = &ctask->new_room_pos;
        }
        // Per-room code ends
        k++;
        if (k > ROOMS_COUNT)
        {
            ERRORLOG("Infinite loop detected when sweeping rooms list");
            break;
        }
    }
    if (room_is_invalid(near_entroom)) {
        return 0;
    }
    *retroom = near_entroom;
    startpos->x.val = near_startpos->x.val;
    startpos->y.val = near_startpos->y.val;
    startpos->z.val = near_startpos->z.val;
    return near_dist;
}

TbBool imp_can_be_moved_to_dig(const struct Thing *creatng)
{
    CrtrStateId curr_state = get_creature_state_besides_move(creatng);
    struct CreatureStateConfig* curr_stati = get_thing_state_info_num(curr_state);
    switch (curr_stati->state_type)
    {
      case CrStTyp_Work:
      case CrStTyp_Escape:
        switch (curr_state)
        {
          case CrSt_ImpArrivesAtMineGold:
          case CrSt_ImpDigsDirt:
          case CrSt_ImpMinesGold:
          case CrSt_ImpDropsGold:
          case CrSt_ImpPicksUpGoldPile:
          case CrSt_ImpArrivesAtReinforce:
          case CrSt_ImpReinforces:
              return true;
        }
        break;
      case CrStTyp_Idle:
      case CrStTyp_OwnNeeds:
      case CrStTyp_Sleep:
      case CrStTyp_Feed:
      case CrStTyp_Move:
          return true;
    }
    return false;
}

TbBool imp_can_be_moved_to_mine(const struct Thing *creatng)
{
    CrtrStateId curr_state = get_creature_state_besides_move(creatng);
    struct CreatureStateConfig* curr_stati = get_thing_state_info_num(curr_state);
    switch (curr_stati->state_type)
    {
      case CrStTyp_Work:
      case CrStTyp_Escape:
        switch (curr_state)
        {
          case CrSt_ImpDigsDirt:
          case CrSt_ImpArrivesAtReinforce:
          case CrSt_ImpReinforces:
              return true;
        }
        break;
      case CrStTyp_Idle:
      case CrStTyp_OwnNeeds:
      case CrStTyp_Sleep:
      case CrStTyp_Feed:
      case CrStTyp_Move:
          return true;
    }
    return false;
}

long move_imp_to_dig_here(struct Computer2 *comp, struct Coord3d *pos, long max_amount)
{
    long amount_did = 0;
    if (!is_task_in_progress_using_hand(comp))
    {
        struct Dungeon* dungeon = comp->dungeon;
        unsigned long k = 0;
        int i = dungeon->digger_list_start;
        while (i != 0)
        {
            const struct Thing* creatng = thing_get(i);
            TRACE_THING(creatng);
            const struct CreatureControl* cctrl = creature_control_get_from_thing(creatng);
            if (!thing_is_creature(creatng) || creature_control_invalid(cctrl))
            {
                ERRORLOG("Jump to invalid creature detected");
                break;
            }
            i = cctrl->players_next_creature_idx;
            // Thing list loop body
            if (amount_did >= max_amount)
                break;
            if (can_thing_be_picked_up_by_player(creatng, dungeon->owner) && imp_can_be_moved_to_dig(creatng))
            {
                if (!create_task_move_creature_to_pos(comp, creatng, *pos, CrSt_ImpDigsDirt)) {
                    break;
                }
                amount_did++;
            }
            // Thing list loop body ends
            k++;
            if (k > THINGS_COUNT)
            {
                ERRORLOG("Infinite loop detected when sweeping things list");
                break;
            }
        }
    }
    return amount_did;
}

long move_imp_to_mine_here(struct Computer2 *comp, struct Coord3d *pos, long max_amount)
{
    long amount_did = 0;
    if (!is_task_in_progress_using_hand(comp))
    {
        struct Dungeon* dungeon = comp->dungeon;
        unsigned long k = 0;
        int i = dungeon->digger_list_start;
        while (i != 0)
        {
            const struct Thing* creatng = thing_get(i);
            TRACE_THING(creatng);
            const struct CreatureControl* cctrl = creature_control_get_from_thing(creatng);
            if (!thing_is_creature(creatng) || creature_control_invalid(cctrl))
            {
                ERRORLOG("Jump to invalid creature detected");
                break;
            }
            i = cctrl->players_next_creature_idx;
            // Thing list loop body
            if (amount_did >= max_amount)
                break;
            if (can_thing_be_picked_up_by_player(creatng, dungeon->owner) && imp_can_be_moved_to_mine(creatng))
            {
                if (!create_task_move_creature_to_pos(comp, creatng, *pos, CrSt_ImpMinesGold)) {
                    break;
                }
                amount_did++;
            }
            // Thing list loop body ends
            k++;
            if (k > THINGS_COUNT)
            {
                ERRORLOG("Infinite loop detected when sweeping things list");
                break;
            }
        }
    }
    return amount_did;
}

TbBool right_time_to_choose_target_entrance(struct ComputerProcess *cproc, long neutral_entrances, long own_entrances, long targplyr_entrances)
{
    GameTurnDelta turns_to_capture = cproc->process_configuration_value_2;
    GameTurnDelta turns_delta = get_gameturn() - (GameTurnDelta)cproc->process_parameter_2;
    if (turns_delta >= turns_to_capture)
      turns_delta = turns_to_capture;
    long entrances_div = neutral_entrances - own_entrances + targplyr_entrances;
    if (entrances_div <= 0)
        entrances_div = 1;
    return (turns_to_capture/entrances_div <= turns_delta);
}

/**
 * Simulates digging from and to given coords with given flags.
 * @param comp Computer player which does the simulation.
 * @param startpos Digging start point, may be updated in a berrer one is seen.
 * @param endpos Digging final point, constant.
 * @param dig_distance Value which is increased by the amount of slabs travelled.
 * @param digflags Digging flags to be used.
 */
TbBool simulate_dig_to(struct Computer2 *comp, struct Coord3d *startpos, const struct Coord3d *endpos, uint32_t *dig_distance, DigFlags digflags)
{
    struct Dungeon* dungeon = comp->dungeon;
    struct ComputerDig cdig;
    ToolDigResult dig_result;
    // Setup the digging on dummy ComputerDig, to compute distance and move start position near to wall
    setup_dig_to(&cdig, *startpos, *endpos);
    while(1)
    {
        dig_result = tool_dig_to_pos2(comp, &cdig, true, digflags);
        switch(dig_result)
        {
            case TDR_DigSlab:
                // If the slab we've got from digging is safe to walk and connected to original room, use it as starting position
                // But don't change distance - it should be computed from our rooms (and resetting it could lead to infinite loop)
                // Note: when verifying the path traced by computer player, we might want to disable this to see the full path
                if (slab_is_safe_land(dungeon->owner, coord_slab(cdig.pos_next.x.val), coord_slab(cdig.pos_next.y.val))) {
                    if (navigation_points_connected(startpos, &cdig.pos_next)) {
                        *startpos = cdig.pos_next;
                    }
                }
                (*dig_distance)++;
                continue;
            case TDR_ReachedDestination:
            case TDR_BuildBridgeOnSlab:
                return true;
            case TDR_ToolDigError:
            default:
                return false;
        }
    }
}

long computer_setup_dig_to_entrance(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct Dungeon* dungeon = comp->dungeon;
    // Let's find a player with highest number of entrance rooms
    PlayerNumber targplyr_idx = -1;
    long targplyr_entrances = 0;
    for (int i = 0; i < PLAYERS_COUNT; i++)
    {
      if (dungeon->owner == i) {
          continue;
      }
      long num_entrances = count_entrances(comp, i);
      if (num_entrances >= targplyr_entrances) {
          targplyr_idx = i;
          targplyr_entrances = num_entrances;
      }
    }
    // Count our own entrance rooms, and neutral ones
    long own_entrances = count_entrances(comp, dungeon->owner);
    long neutral_entrances = count_entrances(comp, game.neutral_player_num);
    // Prepare for selecting entrance
    struct Coord3d startpos;
    struct Room* entroom = INVALID_ROOM;
    MapCoordDelta entdist = INT32_MAX;
    // Check if it's time to choose the entrance. That depends on how many entrances are claimed.
    if (right_time_to_choose_target_entrance(cproc, neutral_entrances, own_entrances, targplyr_entrances))
    {
        MapCoordDelta dist;
        struct Room *room;
        struct Coord3d pos;
        if ((targplyr_idx >= 0) && (own_entrances < targplyr_entrances))
        {
            room = INVALID_ROOM;
            dist = computer_finds_nearest_entrance2(comp, &pos, &room, targplyr_idx);
            if (dist > 0) {
                entdist = dist;
                entroom = room;
                startpos.x.val = subtile_coord_center(stl_slab_center_subtile(pos.x.stl.num));
                startpos.y.val = subtile_coord_center(stl_slab_center_subtile(pos.y.stl.num));
                startpos.z.val = pos.z.val;
            }
        }
        if (neutral_entrances > 0)
        {
            room = INVALID_ROOM;
            dist = computer_finds_nearest_entrance2(comp, &pos, &room, game.neutral_player_num);
            if (dist > 0)
            {
                struct Dungeon* targdngn = get_players_num_dungeon(targplyr_idx);
                if ((dist < entdist) || (targdngn->num_active_creatrs > dungeon->num_active_creatrs)) {
                    entdist = dist;
                    entroom = room;
                    startpos.x.val = subtile_coord_center(stl_slab_center_subtile(pos.x.stl.num));
                    startpos.y.val = subtile_coord_center(stl_slab_center_subtile(pos.y.stl.num));
                    startpos.z.val = pos.z.val;
                }
            }
        }
    }
    // If no entrance was selected, that's all
    if (room_is_invalid(entroom)) {
        return CProcRet_Fail;
    }
    // Set the end position
    struct Coord3d endpos;
    endpos.x.val = subtile_coord_center(stl_slab_center_subtile(entroom->central_stl_x));
    endpos.y.val = subtile_coord_center(stl_slab_center_subtile(entroom->central_stl_y));
    endpos.z.val = subtile_coord(1,0);
    // If we are supposed to dig there, then do it
    if (comp->sim_before_dig)
    {
        uint32_t dig_distance = 0;
        if (!simulate_dig_to(comp, &startpos, &endpos, &dig_distance, ToolDig_BasicOnly))
        {
            entroom->player_interested[dungeon->owner] |= 0x02;
            return CProcRet_Fail;
        }
    }
    long parent_cproc_idx = computer_process_index(comp, cproc);
    // Now everything is ready - start the task
    if (!create_task_dig_to_entrance(comp, startpos, endpos, parent_cproc_idx, entroom->index)) {
        return CProcRet_Fail;
    }
    entroom->player_interested[dungeon->owner] |= 0x01;
    computer_process_func_list[cproc->func_complete](comp, cproc);
    suspend_process(comp, cproc);
    move_imp_to_dig_here(comp, &startpos, 1);
    return CProcRet_Finish;
}

long computer_setup_dig_to_gold(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    SYNCDBG(18,"Starting");
    struct Dungeon* dungeon = comp->dungeon;
    struct GoldLookup* gldlook = NULL;
    struct Coord3d startpos;
    long digres = computer_finds_nearest_room_to_gold(comp, &startpos, &gldlook);
    if (digres == -1)
    {
        // Request a refresh. The player scheduler will perform it when no
        // active gold task holds an index into the shared lookup array.
        set_flag(cproc->flags, ComProc_Unkn0004);
    }
    if (digres <= 0)
    {
        SYNCDBG(8,"Finding gold to dig didn't worked out");
        return CProcRet_Fail;
    }
    unsigned long max_distance = get_gameturn() / cproc->process_configuration_value_3 + cproc->process_configuration_value_5;
    if (digres > max_distance)
    {
        SYNCDBG(8,"Gold is out of distance (%lu > %lu)",digres,max_distance);
        return CProcRet_Wait;
    }
    struct Coord3d endpos;
    endpos.x.val = subtile_coord_center(stl_slab_center_subtile(gldlook->stl_x));
    endpos.y.val = subtile_coord_center(stl_slab_center_subtile(gldlook->stl_y));
    endpos.z.val = subtile_coord(1,0);
    startpos.x.val = subtile_coord_center(stl_slab_center_subtile(startpos.x.stl.num));
    startpos.y.val = subtile_coord_center(stl_slab_center_subtile(startpos.y.stl.num));
    startpos.z.val = subtile_coord(1,0);
    if (comp->sim_before_dig)
    {
        uint32_t dig_distance = 0;
        if (!simulate_dig_to(comp, &startpos, &endpos, &dig_distance, ToolDig_AllowValuable))
        {
            SYNCDBG(8,"Dig evaluation didn't worked out");
            gldlook->player_interested[dungeon->owner] |= 0x02;
            return CProcRet_Fail;
        }
        if ((long) dig_distance > max_distance)
        {
            SYNCDBG(8,"Gold is out of evaluation distance (%u > %lu)",dig_distance,max_distance);
            return CProcRet_Fail;
        }
        SYNCDBG(8,"Dig evaluation distance %u, result %ld",dig_distance,digres);
    }

    long parent_cproc_idx = computer_process_index(comp, cproc);
    long gold_lookup_idx = gold_lookup_index(gldlook);
    if (!create_task_dig_to_gold(comp, startpos, endpos, parent_cproc_idx, cproc->process_configuration_value_4, gold_lookup_idx)) {
        SYNCDBG(8,"No free task; won't dig");
        return CProcRet_Wait;
    }
    gldlook->player_interested[dungeon->owner] |= 0x01;
    computer_process_func_list[cproc->func_complete](comp, cproc);
    suspend_process(comp, cproc);
    comp->task_state = CTaskSt_Select;
    return CProcRet_Finish;
}

/**
 * Check for gold digging.
 *
 * This function address is compared in computer_check_for_money(); but it is already rewritten.
 */
long computer_check_dig_to_gold(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    // If we have treasure room
    if (!dungeon_has_room_of_role(comp->dungeon, RoRoF_GoldStorage))
    {
        SYNCDBG(8,"Computer player model %d won't dig for gold - no treasure room.",(int)comp->model);
        return CProcRet_Wait;
    }
    // Mining is productive work, not an emergency response to low cash.
    // Keep route feasibility, treasury and active tunnel checks, not a balance threshold.
    // And we're not already digging for gold
    if (is_task_in_progress(comp, CTT_DigToGold)) {
        SYNCDBG(8,"Computer player model %d is already digging for gold.",(int)comp->model);
        return CProcRet_Wait;
    }
    // Then do dig for gold
    SYNCDBG(8,"Computer player model %d is going to start digging for gold.",(int)comp->model);
    return CProcRet_Continue;
}

long computer_check_sight_of_evil(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct Dungeon* dungeon = comp->dungeon;
    if (cproc->process_configuration_value_4 >= get_gameturn()) {
        return CProcRet_Wait;
    }
    TbBool able_to_use_power = computer_able_to_use_power(comp, PwrK_SIGHT, cproc->process_configuration_value_2, 5);
    if (able_to_use_power) {
        if (dungeon->sight_casted_thing_idx > 0) {
            return CProcRet_Wait;
        }
        return CProcRet_Continue;
    }
    if (is_power_obtainable(dungeon->owner, PwrK_SIGHT)) {
        return CProcRet_Wait;
    }
    set_flag(cproc->flags, ComProc_Unkn0004);
    return CProcRet_Fail;
}

TbBool computer_attack_numbers_ok(const struct Computer2 *comp, PlayerNumber enemy, int minimum_percent, TbBool strict)
{
    if (!players_are_enemies(comp->dungeon->owner, enemy)) return false;
    const struct Dungeon *other = get_players_num_dungeon(enemy);
    if (dungeon_invalid(other) || comp->dungeon->num_active_creatrs == 0) return false;
    const int64_t own = 100LL * comp->dungeon->num_active_creatrs;
    const int64_t required = (int64_t)minimum_percent * other->num_active_creatrs;
    return strict ? own > required : own >= required;
}

TbBool computer_attack_free_ok(struct Computer2 *comp, int percent)
{
    const unsigned long free = count_creatures_availiable_for_fight(comp, NULL);
    return free > 0 && 100LL * free >= (int64_t)percent * comp->dungeon->num_active_creatrs;
}

static TbBool planned_attack_recruitment_ready(struct Computer2 *comp, const struct ComputerProcess *cproc)
{
    const int64_t own = comp->dungeon->num_active_creatrs;
    if (own <= 0) return false;
    const int64_t remaining = computer_current_portal_recruits(comp->dungeon);
    if (cproc->func_check == cpfl_computer_check_safe_attack)
        return 100 * own >= 80 * (own + remaining);
    return remaining == 0;
}

TbBool computer_planned_attack_ready(struct Computer2 *comp, const struct ComputerProcess *cproc, PlayerNumber enemy)
{
    const TbBool safe = cproc->func_check == cpfl_computer_check_safe_attack;
    return computer_attack_numbers_ok(comp, enemy, safe ? 125 : 50, safe) &&
        computer_attack_free_ok(comp, safe ? 25 : 50);
}

/* Negative parameter_5 is a route-failure marker; ordinary completion uses
 * this existing field for the task index. parameter_2 is the retry epoch.
 * Both attack processes share the cooldown, not Quick Attack or defense. */
void computer_retry_attack_route(struct Computer2 *comp, PlayerNumber enemy, const struct Coord3d *dest)
{
    long marker = -1;
    if (enemy >= 0 && enemy < PLAYERS_COUNT)
        for (int i = 0; i < COMPUTER_SPARK_POSITIONS_COUNT; ++i)
        {
            const struct Coord3d *pos = &comp->opponent_relations[enemy].pos_A[i];
            if (pos->x.stl.num == dest->x.stl.num && pos->y.stl.num == dest->y.stl.num)
            {
                marker = -2 - (enemy * COMPUTER_SPARK_POSITIONS_COUNT + i);
                break;
            }
        }
    for (int i = 0; i < COMPUTER_PROCESSES_COUNT; ++i)
    {
        struct ComputerProcess *p = &comp->processes[i];
        if (flag_is_set(p->flags, ComProc_ListEnd)) break;
        if (p->func_check == cpfl_computer_check_attack1 || p->func_check == cpfl_computer_check_safe_attack)
        {
            suspend_process(comp, p);
            p->process_parameter_5 = marker;
        }
    }
}

TbBool hate_filter_any_enemy_no_matter_how_strong(const struct Computer2 *comp, const struct ComputerProcess *cproc, const struct THate *hate)
{
    return computer_attack_numbers_ok(comp, hate->plyr_idx, 50, false);
}

TbBool hate_filter_enemy_with_not_many_creatures(const struct Computer2 *comp, const struct ComputerProcess *cproc, const struct THate *hate)
{
    return computer_attack_numbers_ok(comp, hate->plyr_idx, 125, true);
}

long computer_check_attack_with_filter(struct Computer2 *comp, struct ComputerProcess *cproc, Comp_HateTest_Func hate_filter)
{
    const TbBool safe = cproc->func_check == cpfl_computer_check_safe_attack;
    if (is_there_an_attack_task(comp) || !planned_attack_recruitment_ready(comp, cproc) ||
        !computer_attack_free_ok(comp, safe ? 25 : 50))
    {
        suspend_process(comp, cproc);
        return CProcRet_Wait;
    }
    struct THate hates[PLAYERS_COUNT];
    get_opponent(comp, hates);
    // Preserve target memory. On retry, cycle through alternate known positions
    // for the previously failed enemy instead of repeatedly using the same one.
    if (cproc->process_parameter_5 <= -2)
    {
        long code = -2 - cproc->process_parameter_5;
        if (code < PLAYERS_COUNT * COMPUTER_SPARK_POSITIONS_COUNT)
        {
            PlayerNumber enemy = code / COMPUTER_SPARK_POSITIONS_COUNT;
            int last = code % COMPUTER_SPARK_POSITIONS_COUNT;
            struct OpponentRelation *rel = &comp->opponent_relations[enemy];
            for (int i = 0; i < PLAYERS_COUNT; ++i)
                if (hates[i].plyr_idx == enemy)
                    for (int k = 1; k < COMPUTER_SPARK_POSITIONS_COUNT; ++k)
                    {
                        struct Coord3d *pos = &rel->pos_A[(last + k) % COMPUTER_SPARK_POSITIONS_COUNT];
                        if (pos->x.val <= 0 || pos->y.val <= 0 ||
                            search_spiral(pos, enemy, 25, xy_walkable) == 25 ||
                            (pos->x.stl.num == rel->pos_A[last].x.stl.num && pos->y.stl.num == rel->pos_A[last].y.stl.num))
                            continue;
                        hates[i].pos_near = pos;
                        break;
                    }
        }
    }
    for (long i = 0; i < PLAYERS_COUNT; i++)
    {
        struct THate *hate = &hates[i];
        if (hate->pos_near != NULL && hate_filter(comp, cproc, hate) &&
            setup_computer_attack(comp, cproc, hate->pos_near, hate->plyr_idx) == 1)
        {
            cproc->process_parameter_5 = 0;
            SYNCLOG("Player %d decided to attack player %d",(int)comp->dungeon->owner,(int)hate->plyr_idx);
            return CProcRet_Continue;
        }
    }
    suspend_process(comp, cproc);
    return CProcRet_Wait;
}

long computer_check_attack1(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    return computer_check_attack_with_filter(comp, cproc, hate_filter_any_enemy_no_matter_how_strong);
}

long computer_check_safe_attack(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    return computer_check_attack_with_filter(comp, cproc, hate_filter_enemy_with_not_many_creatures);
}

static long computer_look_for_opponent(struct Computer2 *comp, MapSubtlCoord stl_x, MapSubtlCoord stl_y, MapSubtlDelta range)
{
    int block_flags;
    int current_idx;
    struct Coord3d *pos;

    struct Dungeon *dungeon = comp->dungeon;
    PlayerBitFlags potential_opponents = to_flag(dungeon->owner);
    MapSubtlDelta radius = range / 2;

    MapSubtlCoord stl_x_start = STL_PER_SLB * ((stl_x - radius) / STL_PER_SLB);
    if (stl_x_start <= 0)
        stl_x_start = 0;

    MapSubtlCoord stl_y_start = STL_PER_SLB * ((stl_y - radius) / STL_PER_SLB);
    if (stl_y_start <= 0)
        stl_y_start = 0;

    MapSubtlCoord stl_x_end = STL_PER_SLB * ((stl_x + radius) / STL_PER_SLB);
    if (stl_x_end >= game.map_subtiles_x)
        stl_x_end = game.map_subtiles_x;

    MapSubtlCoord stl_y_end = STL_PER_SLB * ((stl_y + radius) / STL_PER_SLB);
    if (stl_y_end >= game.map_subtiles_y)
        stl_y_end = game.map_subtiles_y;


    MapSubtlCoord stl_y_current = stl_y_start;

    while (stl_y_current < stl_y_end)
    {
        MapSubtlCoord stl_x_current = stl_x_start;
        while (stl_x_current < stl_x_end)
        {
            struct SlabMap *slb = get_slabmap_for_subtile(stl_x_current, stl_y_current);

            PlayerNumber slab_owner = slabmap_owner(slb);
            if (dungeon->owner != slab_owner)
            {
                struct SlabConfigStats *slabst = get_slab_kind_stats(slb->kind);
                if (slab_owner != game.neutral_player_num || (!any_flag_is_set(slabst->block_flags, (SlbAtFlg_Valuable | SlbAtFlg_Digable | SlbAtFlg_Filled)) && slb->kind != SlbT_LAVA))
                {
                    if (!flag_is_set(potential_opponents, to_flag(slab_owner)) && (get_slabmap_for_subtile(stl_x_current,stl_y_current)->owner) == slab_owner)
                    {
                        if ((block_flags = slabst->block_flags,
                             (!flag_is_set(block_flags, SlbAtFlg_Blocking)) &&
                                 slb->kind != SlbT_LAVA) ||
                            flag_is_set(block_flags, SlbAtFlg_IsRoom))
                        {
                            set_flag(potential_opponents, to_flag(slab_owner));
                            current_idx = comp->opponent_relations[slab_owner].next_idx;
                            pos = &comp->opponent_relations[slab_owner].pos_A[current_idx];
                            comp->opponent_relations[slab_owner].next_idx = (current_idx + 1) % COMPUTER_SPARK_POSITIONS_COUNT;
                            comp->opponent_relations[slab_owner].last_interaction_turn = get_gameturn();
                            pos->x.stl.num = stl_x_current;
                            pos->x.stl.pos = 0;
                            pos->y.stl.num = stl_y_current;
                            pos->y.stl.pos = 0;
                            if (all_flags_are_set(potential_opponents, PLAYERS_COUNT)) // exit early if every player is a potential opponent
                                return potential_opponents;
                        }
                    }
                }
            }
            stl_x_current += STL_PER_SLB;
        }
        stl_y_current += STL_PER_SLB;
    }

    if (potential_opponents == to_flag(dungeon->owner)) // no opponents found
        return -1;
    else
        return potential_opponents;
}

long computer_process_sight_of_evil(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct Dungeon* dungeon = comp->dungeon;
    if (comp->tasks_did <= 0) {
        return CProcRet_Wait;
    }
    // Compute range from power level
    int range = 12 * cproc->process_configuration_value_2;

    MapSubtlCoord stl_x;
    MapSubtlCoord stl_y;
    {
#define GRID COMPUTER_SOE_GRID_SIZE
        MapSlabCoord slb_x = game.map_tiles_x / 2;
        MapSlabCoord slb_y = game.map_tiles_y / 2;
        int n = PLAYER_RANDOM(dungeon->owner, GRID * GRID);
        int i;
        for (i=0; i < GRID*GRID; i++)
        {
            unsigned int grid_x = n % GRID;
            unsigned int grid_y = n / GRID;
            if ((comp->soe_targets[grid_y] & (1 << grid_x)) == 0)
            {
                slb_x = (unsigned long)game.map_tiles_x * grid_x / GRID + game.map_tiles_x/(2*GRID);
                slb_y = (unsigned long)game.map_tiles_y * grid_y / GRID + game.map_tiles_y/(2*GRID);
                comp->soe_targets[grid_y] |= (1 << grid_x);
                struct SlabMap* slb = get_slabmap_block(slb_x, slb_y);
                if ((slabmap_owner(slb) != dungeon->owner) && (slb->kind != SlbT_ROCK)) {
                    break;
                }
            }
            n = (n + 1) % (GRID*GRID);
        }
        if (i == GRID*GRID) {
            // All targets have been considered. This process is terminal;
            // never leave the scheduler in CTaskSt_Perform.
            set_flag(cproc->flags, ComProc_Unkn0004);
            computer_process_func_list[cproc->func_complete](comp, cproc);
            suspend_process(comp, cproc);
            comp->ongoing_process = 0;
            comp->task_state = CTaskSt_Select;
            return CProcRet_Finish;
        }
        stl_x = slab_subtile_center(slb_x);
        stl_y = slab_subtile_center(slb_y);
#undef GRID
    }
    if (try_game_action(comp, dungeon->owner, GA_UsePwrSight, cproc->process_configuration_value_2, stl_x, stl_y, 0, 0) > Lb_OK)
    {
        computer_look_for_opponent(comp, stl_x, stl_y, range);
    }
    computer_process_func_list[cproc->func_complete](comp, cproc);
    suspend_process(comp, cproc);
    return CProcRet_Continue;
}

long computer_process_task(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    return CProcRet_Fail;
}

long computer_paused_task(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    comp->task_state = CTaskSt_Select;
    return CProcRet_Fail;
}

long computer_completed_task(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    SYNCDBG(8,"Completed process \"%s\"",cproc->name);
    cproc->process_parameter_2 = get_gameturn();
    comp->task_state = CTaskSt_Select;
    return CProcRet_Fail;
}

long computer_completed_attack1(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    struct Dungeon *dungeon = comp->dungeon;
    if (comp->ongoing_process == computer_process_index(comp, cproc)) comp->task_state = CTaskSt_Select;
    struct ComputerTask *ctask = get_computer_task(cproc->process_parameter_5);
    if (computer_task_invalid(ctask)) return CProcRet_Wait;
    const PlayerNumber enemy = ctask->dig_somewhere.target_plyr_idx;
    if (!computer_planned_attack_ready(comp, cproc, enemy)) return CProcRet_Wait;
    const int share = cproc->func_check == cpfl_computer_check_safe_attack ? 25 : 80;
    const long number = min(max(1, share * dungeon->num_active_creatrs / 100),
        (long)count_creatures_availiable_for_fight(comp, NULL));
    struct Coord3d *pos = &ctask->dig.pos_begin;
    if (!computer_attack_staging_land(dungeon->owner,pos->x.stl.num,pos->y.stl.num) || number <= 0)
        return CProcRet_Wait;
    if (computer_able_to_use_power(comp, PwrK_HAND, 1, 1) && create_task_pickup_for_attack(comp, pos, number))
    {
        output_message(SMsg_EnemyHarassments + SOUND_RANDOM(8), MESSAGE_DURATION_KEEPR_TAUNT);
        return CProcRet_Continue;
    }
    if (!computer_able_to_use_power(comp, PwrK_CALL2ARMS, 5, 2) || !check_call_to_arms(comp))
        return CProcRet_Wait;
    const int ratio = cproc->func_check == cpfl_computer_check_safe_attack ? 125 : 50;
    if (!create_task_magic_support_call_to_arms(comp, &ctask->dig_somewhere.endpos, 2500, number, enemy, ratio))
        return CProcRet_Wait;
    output_message(SMsg_EnemyHarassments + SOUND_RANDOM(8), MESSAGE_DURATION_KEEPR_TAUNT);
    return CProcRet_Continue;
}

long computer_completed_build_a_room(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    clear_flag(cproc->flags, ComProc_Unkn0008);
    comp->task_state = CTaskSt_Select;
    return CProcRet_Fail;
}

void shut_down_process(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    if (cproc != NULL)
    {
        set_flag(cproc->flags, ComProc_Unkn0008);
        clear_flag(cproc->flags, ComProc_Unkn0020);
        cproc->process_parameter_2 = get_gameturn();
        Comp_Process_Func callback = computer_process_func_list[cproc->func_complete];
        if (callback != NULL) {
            callback(comp, cproc);
        }
    }
}

struct ComputerProcess *get_computer_process(struct Computer2 *comp, int cproc_idx)
{
    if ((cproc_idx < 0) || (cproc_idx > COMPUTER_PROCESSES_COUNT)) {
        return NULL;//&comp->processes[0]
    }
    return &comp->processes[cproc_idx];
}

long computer_process_index(const struct Computer2 *comp, const struct ComputerProcess *cproc)
{
    long i = ((char*)cproc - (char*)&comp->processes[0]);
    if ( (i < 0) || (i > COMPUTER_PROCESSES_COUNT*sizeof(struct ComputerProcess)) ) {
        ERRORLOG("Process \"%s\" is outside of Computer Player.",cproc->name);
        return 0;
    }
    return i / sizeof(struct ComputerProcess);
}

void suspend_process(struct Computer2 *comp, struct ComputerProcess *cproc)
{
    if (cproc != NULL)
    {
        clear_flag(cproc->flags, ComProc_Unkn0020);
        cproc->process_parameter_3 = 0;
        cproc->last_run_turn = get_gameturn();
        cproc->process_parameter_2 = get_gameturn();
    } else {
        WARNLOG("Invalid computer process referenced");
    }
}

TbBool reactivate_build_process(struct Computer2* comp, RoomKind rkind)
{
    // Do not reopen an existing construction (including a bridge wait).
    if (room_build_pending(comp, rkind)) return false;
    for (int i = 0; i < COMPUTER_PROCESSES_COUNT + 1; i++)
    {
        struct ComputerProcess* cproc = &comp->processes[i];
        if (flag_is_set(cproc->flags, ComProc_ListEnd)) break;
        if ((cproc->func_check == cpfl_computer_check_any_room) && (cproc->process_configuration_value_4 == rkind))
        {
            // Preserve explicit disable/suspend flags. Completed ordinary room
            // processes use 0008, not just 0004; the selector skips both.
            if (any_flag_is_set(cproc->flags, (ComProc_Unkn0001 | ComProc_Unkn0010 | ComProc_Unkn0020)))
                continue;
            if (any_flag_is_set(cproc->flags, (ComProc_Unkn0004 | ComProc_Unkn0008)))
            {
                clear_flag(cproc->flags, ComProc_Unkn0004 | ComProc_Unkn0008);
                cproc->last_run_turn = 0;
                cproc->process_parameter_3 = 0;
                SYNCLOG("AI room process reactivated: player %d, %s", (int)comp->dungeon->owner, room_code_name(rkind));
                return true;
            }
            // An already runnable process retains its scheduling age. Resetting
            // it on every periodic check would make room requests compete unfairly.
            return false;
        }
    }
    return false;
}

void reset_process(struct Computer2 *comp, struct ComputerProcess *cproc)
{
  if (cproc != NULL)
  {
    cproc->last_run_turn = 0;
    cproc->process_parameter_3 = 0;
    clear_flag(cproc->flags, ComProc_Unkn0020);
    cproc->process_parameter_2 = get_gameturn();
  }
}

struct ComputerProcess * find_best_process(struct Computer2 *comp)
{
    struct ComputerProcess* best_cproc = INVALID_COMPUTER_PROCESS;
    long best_prior = INT32_MIN;
    // Computer players without heart can't start any process
    if (dungeon_invalid(comp->dungeon) || !player_has_heart(comp->dungeon->owner)) {
        SYNCDBG(7,"Computer players %d dungeon in invalid or has no heart",(int)comp->dungeon->owner);
        return best_cproc;
    }

    struct ComputerProcess* g2max_cproc = INVALID_COMPUTER_PROCESS;
    GameTurnDelta g2max_prior = 150;

    struct ComputerProcess* g1max_cproc = INVALID_COMPUTER_PROCESS;
    GameTurnDelta g1max_prior = 100;
    for (int i = 0; i < COMPUTER_PROCESSES_COUNT + 1; i++)
    {
        struct ComputerProcess* cproc = &comp->processes[i];
        if (flag_is_set(cproc->flags, ComProc_ListEnd))
            break;
        if (any_flag_is_set(cproc->flags, (ComProc_Unkn0020|ComProc_Unkn0010|ComProc_Unkn0008|ComProc_Unkn0004|ComProc_Unkn0001)))
            continue;
        if ((cproc->func_check == cpfl_computer_check_attack1 || cproc->func_check == cpfl_computer_check_safe_attack) &&
            cproc->process_parameter_5 < 0)
        {
            if ((GameTurnDelta)(get_gameturn() - cproc->process_parameter_2) < 300 * max(1, turns_per_second))
                continue;
        }
        if (cproc->last_run_turn > 0)
        {
            GameTurnDelta prior = (GameTurnDelta)get_gameturn() - (GameTurnDelta)cproc->last_run_turn;
            if (g1max_prior < prior) {
                g1max_prior = prior;
                g1max_cproc = cproc;
            }
        } else
        if (cproc->process_parameter_3 > 0)
        {
            GameTurnDelta prior = (GameTurnDelta)get_gameturn() - (GameTurnDelta)cproc->process_parameter_3;
            if (g2max_prior < prior) {
                g2max_prior = prior;
                g2max_cproc = cproc;
            }
        } else
        {
            if (best_prior < cproc->priority) {
                best_prior = cproc->priority;
                best_cproc = cproc;
            }
        }
    }

    if (g1max_cproc != NULL)
    {
        if (best_cproc == NULL)
        {
            best_cproc = g1max_cproc;
        } else
        if (best_cproc->priority < g1max_cproc->priority)
        {
            best_cproc = g1max_cproc;
        }
    }
    if (g2max_cproc != NULL)
    {
        if (best_cproc == NULL)
        {
            best_cproc = g2max_cproc;
        } else
        if (best_cproc->priority < g2max_cproc->priority)
        {
            best_cproc = g2max_cproc;
        }
    }
    return best_cproc;
}

long set_next_process(struct Computer2 *comp)
{
    long chkres = CProcRet_Fail;
    struct ComputerProcess* cproc = find_best_process(comp);
    if (cproc != INVALID_COMPUTER_PROCESS)
    {
        SYNCDBG(8,"Checking \"%s\" for player %d",cproc->name,(int)comp->dungeon->owner);
        chkres = computer_process_func_list[cproc->func_check](comp, cproc);
        if (chkres == CProcRet_Continue)
        {
            comp->ongoing_process = computer_process_index(comp, cproc); // This should give index of the process
            SYNCDBG(8,"Setting up process %d",(int)comp->ongoing_process);
            chkres = computer_process_func_list[cproc->func_setup](comp, cproc);
            if (chkres == CProcRet_Continue)
            {
                cproc->process_parameter_1 = get_gameturn();
                comp->task_state = CTaskSt_Perform;
            }
        }
        if (chkres == CProcRet_Wait)
        {
            cproc->last_run_turn = get_gameturn();
            cproc->process_parameter_3 = 0;
        }
        if (chkres == CProcRet_Fail)
        {
            cproc->last_run_turn = 0;
            cproc->process_parameter_3 = get_gameturn();
        }
    }
    if (chkres != CProcRet_Continue)
    {
        SYNCDBG(17,"No new process");
        comp->ongoing_process = 0;
    } else
    {
        SYNCDBG(7,"Undertaking new process");
    }
    return chkres;
}
/******************************************************************************/
#ifdef __cplusplus
}
#endif
