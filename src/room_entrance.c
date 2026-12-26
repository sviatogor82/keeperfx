/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file room_entrance.c
 *     Entrance maintain functions.
 * @par Purpose:
 *     Functions to create and use entrances.
 * @par Comment:
 *     None.
 * @author   Tomasz Lis
 * @date     07 Apr 2011 - 19 Nov 2012
 * @par  Copying and copyrights:
 *     This program is free software; you can redistribute it and/or modify
 *     it under the terms of the GNU General Public License as published by
 *     the Free Software Foundation; either version 2 of the License, or
 *     (at your option) any later version.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "room_entrance.h"
#include "keeperfx.hpp"
#include "globals.h"
#include "bflib_basics.h"
#include "bflib_math.h"
#include "room_data.h"
#include "room_lair.h"
#include "player_data.h"
#include "player_instances.h"
#include "dungeon_data.h"
#include "dungeon_stats.h"
#include "player_utils.h"
#include "thing_data.h"
#include "thing_list.h"
#include "thing_navigate.h"
#include "creature_states.h"
#include "creature_control.h"
#include "config_creature.h"
#include "config_terrain.h"
#include "gui_soundmsgs.h"
#include "game_legacy.h"
#include "post_inc.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/******************************************************************************/
/******************************************************************************/
#ifdef __cplusplus
}
#endif
/******************************************************************************/
static struct Thing *create_creature_at_entrance_internal(struct Room * room, ThingModel crkind, TbBool from_pool)
{
    struct Coord3d pos;
    pos.x.val = room->central_stl_x;
    pos.y.val = room->central_stl_y;
    pos.z.val = subtile_coord(1,0);
    struct Thing* creatng = create_creature(&pos, crkind, room->owner);
    if (thing_is_invalid(creatng)) {
        ERRORLOG("Cannot create creature %s for player %d entrance",creature_code_name(crkind),(int)room->owner);
        return INVALID_THING;
    }
    struct Dungeon* dungeon = get_dungeon(room->owner);
    if (!dungeon_invalid(dungeon))
    {
        unsigned char entrance_level = from_pool ? get_creature_entrance_level(crkind) : 0;
        if (entrance_level > 0)
        {
            set_creature_level(creatng, entrance_level - 1);
        }
        else if (dungeon->creature_entrance_level > 0)
        {
            set_creature_level(creatng, dungeon->creature_entrance_level);
        }
    }
    mark_creature_joined_dungeon(creatng);
    if (!find_random_valid_position_for_thing_in_room(creatng, room, &pos)) {
        ERRORLOG("Cannot find a valid place in player %d entrance to create creature %s",(int)room->owner,creature_code_name(crkind));
        delete_thing_structure(creatng, 0);
        return INVALID_THING;
    }
    move_thing_in_map(creatng, &pos);
    if (room->owner != game.neutral_player_num)
    {
        dungeon->lvstats.creatures_attracted++;
    }
    struct Thing* heartng = get_player_soul_container(room->owner);
    TRACE_THING(heartng);
    if (thing_exists(heartng))
    {
        if (setup_person_move_to_position(creatng, heartng->mappos.x.stl.num, heartng->mappos.y.stl.num, 0)) {
            creatng->continue_state = CrSt_CreaturePresentToDungeonHeart;
        } else {
            heartng = INVALID_THING;
        }
    }
    if (!thing_exists(heartng))
    {
        set_start_state(creatng);
    }
    return creatng;
}

struct Thing *create_creature_at_entrance(struct Room * room, ThingModel crkind)
{
    return create_creature_at_entrance_internal(room, crkind, false);
}

TbBool generation_due_for_dungeon(struct Dungeon * dungeon)
{
    if (!creature_count_below_map_limit(0))
    {
        SYNCDBG(9, "At map limit");
        return false;
    }

    if ( (game.armageddon_cast_turn == 0) || (game.conf.rules[game.armageddon_caster_idx].magic.armageddon_count_down + game.armageddon_cast_turn > get_gameturn()) )
    {
        if ( (dungeon->turns_between_entrance_generation != -1) &&
             (get_gameturn() - dungeon->last_entrance_generation_gameturn >= dungeon->turns_between_entrance_generation) ) {
            SYNCDBG(9,"Due confirmed");
            return true;
        }
    }
    SYNCDBG(9,"Due negative");
    return false;
}

long count_creatures_for_attraction_limit(const struct Dungeon *dungeon)
{
    long count = 0;
    unsigned long visited = 0;
    ThingIndex idx = dungeon->creatr_list_start;
    while (idx != 0 && visited++ < CREATURES_COUNT)
    {
        struct Thing *thing = thing_get(idx);
        if (thing_is_invalid(thing)) break;
        struct CreatureControl *ctrl = creature_control_get_from_thing(thing);
        if (!(ctrl->creature_state_flags & (TF2_Spectator | TF2_SummonedCreature)) &&
            !(ctrl->creature_control_flags & CCFlg_TempleReward) &&
            !get_creature_ignore_attraction_limit(thing->model)) count++;
        idx = ctrl->players_next_creature_idx;
    }
    return count;
}

TbBool generation_available_to_dungeon(const struct Dungeon * dungeon)
{
    SYNCDBG(9,"Starting");
    if (!dungeon_has_room_of_role(dungeon, RoRoF_CrPoolSpawn))
        return false;
    if (((game.conf.rules[game.armageddon_caster_idx].magic.armageddon_count_down + game.armageddon_cast_turn) > get_gameturn()) && (game.armageddon_cast_turn > 0)) //No new creatures during armageddon
        return false;
    return true; // Model-specific limit is checked when selecting a creature.
}

long calculate_attractive_room_quantity(RoomKind room_kind, PlayerNumber plyr_idx, int crmodel)
{
    struct Dungeon* dungeon = get_dungeon(plyr_idx);
    long slabs_count = get_room_slabs_count(plyr_idx, room_kind);
    long used_fraction;
    switch (room_kind)
    {
    case RoK_LAIR:
        // Add one attractiveness per 2 unused slabs in the room
        used_fraction = get_room_kind_used_capacity_fraction(plyr_idx, room_kind);
        return (slabs_count * (256-used_fraction)) / 256 / 2 - (long)dungeon->owned_creatures_of_model[crmodel];
    case RoK_DUNGHEART:
    case RoK_BRIDGE:
        // Add one attractiveness per 9 slabs of such room
        return slabs_count / 9 - (long)dungeon->owned_creatures_of_model[crmodel];
    case RoK_ENTRANCE:
    case RoK_LIBRARY:
    case RoK_PRISON:
    case RoK_TORTURE:
    case RoK_TRAINING:
    case RoK_SCAVENGER:
    case RoK_TEMPLE:
    case RoK_GRAVEYARD:
    case RoK_BARRACKS:
    case RoK_GUARDPOST:
        // Add one attractiveness per 3 slabs of such room
        return slabs_count / 3 - (long)dungeon->owned_creatures_of_model[crmodel];
    case RoK_WORKSHOP:
    case RoK_GARDEN:
        // Add one attractiveness per 4 slabs of such room
        return slabs_count / 4 - (long)dungeon->owned_creatures_of_model[crmodel];
    case RoK_TREASURE:
        // Add one attractiveness per 3 used slabs in the room
        used_fraction = get_room_kind_used_capacity_fraction(plyr_idx, room_kind);
        return (slabs_count * used_fraction) / 256 / 3;
    case RoK_NONE:
    default:
        return 0;
    }
}

static long calculate_excess_attraction_for_creature(ThingModel crmodel, PlayerNumber plyr_idx)
{
    SYNCDBG(11, "Starting");

    struct CreatureModelConfig* stats = creature_stats_get(crmodel);
    long excess_attraction = 0;
    for (int i = 0; i < ENTRANCE_ROOMS_COUNT; i++)
    {
        RoomKind room_kind = stats->entrance_rooms[i];
        if ((room_kind != RoK_NONE) && (stats->entrance_slabs_req[i] > 0)) {
            // First room adds fully to attraction, second adds only 1/2, third adds 1/3
            excess_attraction += calculate_attractive_room_quantity(room_kind, plyr_idx, crmodel) / (i+1);
        }
    }
    return excess_attraction;
}

long count_player_available_creatures_of_model(PlayerNumber plyr_idx, ThingModel crmodel)
{
    struct Dungeon *dungeon = get_dungeon(plyr_idx);
    long count = 0;
    long exempt = 0;
    for (ThingModel i = 0; i < CREATURE_TYPES_MAX; i++)
    {
        if (!creature_model_matches_model(i, plyr_idx, crmodel))
            continue;

        if (creature_will_generate_for_dungeon(dungeon, i))
        {
            if (get_creature_ignore_attraction_limit(i)) exempt += game.pool.crtr_kind[i];
            else count += game.pool.crtr_kind[i];
        }
    }
    return exempt + min(count, max(0, dungeon->max_creatures_attracted - count_creatures_for_attraction_limit(dungeon)));
}

// A line is the ordinary (0) line or the source model of the first L10 -> L1
// boundary actually crossed by this individual. The stored original_model is
// unchanged by GrowUp, ownership changes, resurrection and level transfers.
// Derive the line from current CFG, rather than adding fields to the save.
static TbBool evolution_model_valid(ThingModel model)
{
    return model > 0 && model < CREATURE_TYPES_MAX && model < game.conf.crtr_conf.model_count;
}

// Availability belongs to the map, not to the evolving creature's owner.
// Read the live script-controlled flags, including slots of defeated players.
// Do not require a portal, a pool entry, or a currently active player.
static TbBool evolution_model_available_on_map(ThingModel model)
{
    if (!evolution_model_valid(model))
        return false;
    for (PlayerNumber owner = 0; owner < DUNGEONS_COUNT; ++owner)
    {
        const struct Dungeon *dungeon = get_dungeon(owner);
        if (!dungeon_invalid(dungeon) && dungeon->creature_allowed[model])
            return true;
    }
    return false;
}

// Only these three configured GrowUp edges can cross the dragon factions.
// This is an outcome of an already authorized evolution, not a second quota
// check or a portal acquisition. A map-disabled result remains unavailable.
ThingModel evolution_choose_grow_up_target(ThingModel source, ThingModel target)
{
    static const char *const branches[][3] = {
        {"DRAGON",       "DRAGON_BLACK", "DRAGON_BRONZE"},
        {"DRAGON_BLACK", "DRAGON_BLUE",  "DRAGON_SILVER"},
        {"DRAGON_BLUE",  "DRAGON_RED",   "DRAGON_GOLD"},
    };
    if (!evolution_model_valid(source) || !evolution_model_valid(target))
        return target;
    const char *source_name = creature_code_name(source);
    for (unsigned int i = 0; i < sizeof(branches) / sizeof(branches[0]); ++i)
    {
        if (strcasecmp(source_name, branches[i][0]) != 0 ||
            target != get_id(creature_desc, branches[i][1]))
            continue;
        const long alternate = get_id(creature_desc, branches[i][2]);
        if (alternate <= 0 || alternate >= CREATURE_TYPES_MAX ||
            !evolution_model_available_on_map((ThingModel)alternate))
            return target;
        return GAME_RANDOM(100) < 20 ? (ThingModel)alternate : target;
    }
    return target;
}

// Legacy random GrowUp uses the same map gate as named evolution, while
// retaining the original faction and non-digger eligibility restrictions.
TbBool evolution_random_target_eligible(ThingModel source, ThingModel target)
{
    if (!evolution_model_valid(source) || source == target || !evolution_model_available_on_map(target))
        return false;
    const unsigned long flags = creature_stats_get(target)->model_flags;
    const unsigned long source_flags = creature_stats_get(source)->model_flags;
    if (flags & (CMF_IsSpectator | CMF_IsSpecDigger | CMF_IsDiggingCreature))
        return false;
    return (flags & CMF_IsEvil) == (source_flags & CMF_IsEvil);
}

static ThingModel evolution_line_key(const struct Thing *creature)
{
    const struct CreatureControl *cctrl = creature_control_get_from_thing(creature);
    if (!creature_control_exists(cctrl))
        return 0;
    ThingModel model = cctrl->original_model;
    ThingModel line = 0;
    // Bounded traversal: an invalid/disconnected origin or cyclic CFG must not
    // invent a lineage. A directly created model belongs to the ordinary line.
    for (int step = 0; step < CREATURE_TYPES_MAX && evolution_model_valid(model); ++step)
    {
        if (model == creature->model)
            return line;
        const struct CreatureModelConfig *cfg = creature_stats_get(model);
        if (line == 0 && cfg->grow_up_level == 1)
            line = model;
        model = cfg->grow_up;
    }
    return 0;
}

// Check exactly one configured edge. Current ownership, not birth ownership,
// determines participation. A Keeper supplies their own source creatures;
// targets consume the quota across the whole map, separately for each line.
static int64_t evolution_edge_remaining(const struct Dungeon *dungeon, ThingModel source,
    ThingModel target, ThingModel source_line)
{
    const int32_t ratio = get_creature_evolution_ratio(source);
    const TbBool same_tier = creature_stats_get(source)->grow_up_level == 1;
    const ThingModel target_line = same_tier && source_line == 0 ? source : source_line;
    // Portal and GrowUp callers apply their distinct availability gates
    // before evaluating this shared quota.

    TbBool descendant[CREATURE_TYPES_MAX] = {0};
    // For an L10 -> L1 edge, descendants continue to occupy its quota even
    // after further GrowUp. Own descendants also remain part of the original
    // population: 10 Rogues at ratio 5 can yield 2 Knights (not just one).
    ThingModel model = target;
    while (evolution_model_valid(model) && !descendant[model])
    {
        if (model == source) // malformed cycle through the tested edge
            return false;
        descendant[model] = true;
        if (!same_tier)
            break;
        model = creature_stats_get(model)->grow_up;
    }
    if (same_tier && evolution_model_valid(model))
        return false; // cycle in downstream configuration

    const struct StructureList *list = get_list_for_thing_class(TCls_Creature);
    unsigned long visited = 0;
    int64_t own_source = 0, global_target = 0;
    for (ThingIndex idx = list->index; idx != 0; )
    {
        const struct Thing *creature = thing_get(idx);
        if (thing_is_invalid(creature) || ++visited > THINGS_COUNT)
            return false;
        if (evolution_model_valid(creature->model) &&
            (creature->model == source || descendant[creature->model]))
        {
            const ThingModel line = evolution_line_key(creature);
            if (creature->model == source && line == source_line && creature->owner == dungeon->owner)
                ++own_source;
            if (descendant[creature->model] && line == target_line)
            {
                if (creature->owner != PLAYER_GOOD)
                    ++global_target;
                if (same_tier && creature->owner == dungeon->owner && creature->owner != PLAYER_GOOD)
                    ++own_source;
            }
        }
        idx = creature->next_of_class;
    }
    if (ratio <= 0) return 0;
    return max(0, own_source / ratio - global_target);
}

static TbBool evolution_edge_allowed(const struct Dungeon *dungeon, ThingModel source,
    ThingModel target, ThingModel source_line)
{
    return evolution_edge_remaining(dungeon, source, target, source_line) > 0;
}

// Portal acquisition creates a new individual in the ordinary line. A same-
// tier predecessor never restricts its independent acquisition. Ordinary
// incoming edges keep their 1.12 gate, scoped to the ordinary line.
TbBool evolution_target_allowed(const struct Dungeon *dungeon, ThingModel target)
{
    if (dungeon_invalid(dungeon) || !evolution_model_valid(target))
        return false;
    for (ThingModel source = 1; evolution_model_valid(source); ++source)
    {
        const struct CreatureModelConfig *cfg = creature_stats_get(source);
        if (get_creature_evolution_ratio(source) <= 0 || cfg->grow_up != target || cfg->grow_up_level == 1)
            continue;
        if (!evolution_edge_allowed(dungeon, source, target, 0))
            return false;
    }
    return true;
}

// GrowUp and training must use the actual individual, not a portal candidate.
TbBool evolution_creature_allowed(const struct Thing *creature, ThingModel target)
{
    if (thing_is_invalid(creature) || !evolution_model_valid(creature->model))
        return false;
    // Map heroes may gain ordinary levels, but must never evolve while owned
    // by PLAYER_GOOD. Converted heroes use their current owner's normal rules.
    if (creature->owner == PLAYER_GOOD)
        return false;
    const struct Dungeon *dungeon = get_dungeon(creature->owner);
    if (dungeon_invalid(dungeon) || creature_stats_get(creature->model)->grow_up != target)
        return false;
    // Legacy random GrowUp has no configured edge or quota. Do not start it
    // unless at least one of its possible results is enabled on this map.
    if (target == CREATURE_NOT_A_DIGGER)
    {
        if (get_creature_evolution_ratio(creature->model) > 0)
            return false;
        for (ThingModel model = 1; evolution_model_valid(model); ++model)
        {
            if (evolution_random_target_eligible(creature->model, model))
                return true;
        }
        return false;
    }
    if (!evolution_model_available_on_map(target))
        return false;
    if (get_creature_evolution_ratio(creature->model) <= 0)
        return true;
    return evolution_edge_allowed(dungeon, creature->model, target, evolution_line_key(creature));
}

TbBool creature_will_generate_for_dungeon(const struct Dungeon * dungeon, ThingModel crmodel)
{
    SYNCDBG(11, "Starting for creature model %s", creature_code_name(crmodel));

    if (game.pool.crtr_kind[crmodel] <= 0) {
        SYNCDBG(11, "The %s is not in pool", creature_code_name(crmodel));
        return false;
    }

    if (!get_creature_ignore_attraction_limit(crmodel) &&
        count_creatures_for_attraction_limit(dungeon) >= dungeon->max_creatures_attracted) return false;

    // Not allowed creatures can never be attracted
    if (!dungeon->creature_allowed[crmodel]) {
        SYNCDBG(11, "The %s is not allowed for player %d", creature_code_name(crmodel),(int)dungeon->owner);
        return false;
    }

    if (!evolution_target_allowed(dungeon, crmodel)) return false;

    // Enabled creatures don't need additional conditions to be met
    if (dungeon->creature_force_enabled[crmodel] > dungeon->creature_models_joined[crmodel]) {
        SYNCDBG(11, "The %s is forced for player %d", creature_code_name(crmodel),(int)dungeon->owner);
        return true;
    }

    // Typical way is to allow creatures which meet attraction conditions
    struct CreatureModelConfig* stats = creature_stats_get(crmodel);

    // Check if we've got rooms of enough size for attraction
    for (int i = 0; i < ENTRANCE_ROOMS_COUNT; ++i)
    {
        RoomKind room_kind = stats->entrance_rooms[i];

        if (room_kind != RoK_NONE) {
            int slabs_count = get_room_slabs_count(dungeon->owner, room_kind);

            if (slabs_count < stats->entrance_slabs_req[i]) {
                SYNCDBG(11, "The %s needs more %s space for player %d", creature_code_name(crmodel),room_code_name(room_kind),(int)dungeon->owner);
                return false;
            }
        }
    }

    return true;
}

/* Current recruitment capacity, not a forecast of future rooms, evolution or
 * other players' recruitment. Each ordinary incoming edge has its own global
 * quota; only ordinary-line portal arrivals consume it. Count the common
 * attraction slots once and cap forced availability when rooms are missing. */
int64_t computer_current_portal_recruits(const struct Dungeon *dungeon)
{
    if (dungeon_invalid(dungeon) || !dungeon_has_room_of_role(dungeon, RoRoF_CrPoolSpawn))
        return 0;
    int64_t ordinary = 0, exempt = 0;
    const long slots = max(0, dungeon->max_creatures_attracted - count_creatures_for_attraction_limit(dungeon));
    for (ThingModel model = 1; evolution_model_valid(model); ++model)
    {
        if (creature_kind_is_for_dungeon_diggers_list(dungeon->owner, model) ||
            !creature_will_generate_for_dungeon(dungeon, model))
            continue;
        int64_t available = game.pool.crtr_kind[model];
        for (ThingModel source = 1; evolution_model_valid(source); ++source)
        {
            const struct CreatureModelConfig *cfg = creature_stats_get(source);
            if (get_creature_evolution_ratio(source) > 0 && cfg->grow_up == model && cfg->grow_up_level != 1)
                available = min(available, evolution_edge_remaining(dungeon, source, model, 0));
        }
        const struct CreatureModelConfig *cfg = creature_stats_get(model);
        for (int i = 0; i < ENTRANCE_ROOMS_COUNT; ++i)
        {
            RoomKind room = cfg->entrance_rooms[i];
            if (room != RoK_NONE && get_room_slabs_count(dungeon->owner, room) < cfg->entrance_slabs_req[i])
            {
                available = min(available, max(0, (int)dungeon->creature_force_enabled[model] - dungeon->creature_models_joined[model]));
                break;
            }
        }
        if (get_creature_ignore_attraction_limit(model)) exempt += available;
        else ordinary += available;
    }
    return exempt + min(ordinary, slots);
}

TbBool remove_creature_from_generate_pool(ThingModel crmodel)
{
    if (game.pool.crtr_kind[crmodel] > INT32_MIN)
    {
        game.pool.crtr_kind[crmodel]--;
        return true;
    }
    WARNLOG("Could not remove creature %s from the creature pool", creature_code_name(crmodel));
    return false;
}

static int calculate_creature_to_generate_for_dungeon(const struct Dungeon * dungeon)
{
    //cumulative frequency
    long crmodel;

    SYNCDBG(9,"Starting");

    long cum_freq = 0;
    long gen_count = 0;
    long crtr_freq[CREATURE_TYPES_MAX];
    crtr_freq[0] = 0;
    for (crmodel = 1; crmodel < game.conf.crtr_conf.model_count; crmodel++)
    {
        if (creature_will_generate_for_dungeon(dungeon, crmodel))
        {
            struct CreatureModelConfig* crconf = creature_stats_get(crmodel);

            gen_count += 1;

            long score = (long)crconf->entrance_score + calculate_excess_attraction_for_creature(crmodel, dungeon->owner);
            if (score < 1) {
                score = 1;
            }
            cum_freq += score;
            crtr_freq[crmodel] = cum_freq;
        } else
        {
            crtr_freq[crmodel] = 0;
        }
    }

    SYNCDBG(19,"Getting random out of %d creature models",(int)gen_count);
    // Select a creature kind to generate based on score we've got for every kind
    // Scores define a chance of being generated.
    if (gen_count > 0)
    {
        if (cum_freq > 0)
        {
            long rnd = PLAYER_RANDOM(dungeon->owner, cum_freq);

            crmodel = 1;
            while (rnd >= crtr_freq[crmodel])
            {
                crmodel++;
                if (crmodel >= game.conf.crtr_conf.model_count) {
                    ERRORLOG("Internal problem; got outside of cummulative range.");
                    return 0;
                }
            }

            return crmodel;
        } else
        {
            ERRORLOG("Bad configuration; creature available but no scores for randomization.");
        }
    }

    return 0;
}

TbBool generate_creature_at_random_entrance(struct Dungeon * dungeon, ThingModel crmodel)
{
    SYNCDBG(9,"Starting");

    struct Room* room = pick_random_room_of_role(dungeon->owner, RoRoF_CrPoolSpawn);
    if (room_is_invalid(room))
    {
        ERRORLOG("Could not get a random entrance for player %d",(int)dungeon->owner);
        return false;
    }
    if (!creature_will_generate_for_dungeon(dungeon, crmodel)) return false;
    struct Thing* creatng = create_creature_at_entrance_internal(room, crmodel, true);
    if (thing_is_invalid(creatng)) {
        return false;
    }
    remove_creature_from_generate_pool(crmodel);
    return true;
}

void generate_creature_for_dungeon(struct Dungeon * dungeon)
{
    SYNCDBG(9,"Starting");
    ThingModel crmodel = calculate_creature_to_generate_for_dungeon(dungeon);

    if (crmodel > 0)
    {
        struct CreatureModelConfig* crconf = creature_stats_get(crmodel);
        long lair_space = calculate_free_lair_space(dungeon);

        // Creature cannot enter dungeon unless player has enough gold
        if ((long)crconf->pay > dungeon->total_money_owned)
        {
            SYNCDBG(8,"The %s will not come as player %d has less than %d gold",creature_code_name(crmodel),(int)dungeon->owner,(int)crconf->pay);
            if (is_my_player_number(dungeon->owner)) {
                output_message(SMsg_GoldLow, MESSAGE_DURATION_TREASURY);
            }
        }
        else if (lair_space >= 0)
        {
            // Creatures can only enter the dungeon if your Lair has space for them. But one homeless creature is also allowed.
            if (lair_space > 0) {
                SYNCDBG(8,"The %s will come to player %d",creature_code_name(crmodel),(int)dungeon->owner);
            } else {
                SYNCDBG(8,"The %s will come to player %d even though lair is full",creature_code_name(crmodel),(int)dungeon->owner);
            }
            generate_creature_at_random_entrance(dungeon, crmodel);
        }
        else
        {
            // Lair is over capacity
            SYNCDBG(8,"The %s will not come as player %d has lair capacity exceeded",creature_code_name(crmodel),(int)dungeon->owner);
        }
        // Notify player they're out of lair space and play important EvKind_NoMoreLivingSet event for Computer Player.
        if (lair_space <= 0)
        {
            RoomKind rkind = find_first_available_roomkind_with_role(dungeon->owner, RoRoF_LairStorage);
            if (rkind == RoK_NONE) {
                rkind = find_first_roomkind_with_role(RoRoF_LairStorage);
            }
            if (dungeon_has_room_of_role(dungeon, RoRoF_LairStorage)) {
                event_create_event_or_update_nearby_existing_event(0, 0, EvKind_NoMoreLivingSet, dungeon->owner, 0);
                output_room_message(dungeon->owner, rkind, OMsg_RoomTooSmall);
            } else {
                output_room_message(dungeon->owner, rkind, OMsg_RoomNeeded);
            }
        }
    }
    else
    {
        SYNCDBG(9,"There is no creature for player %d",(int)dungeon->owner);
    }
}

void process_entrance_generation(void)
{
    SYNCDBG(8,"Starting");
    TbBool due = false;
    for (long i = 0; i < PLAYERS_COUNT; i++)
    {
        struct PlayerInfo* plyr = get_player(i);
        if (!player_exists(plyr)) {
            continue;
        }
        struct Dungeon* dungeon = get_players_dungeon(plyr);
        if (!dungeon_invalid(dungeon))
        {
            if (generation_due_for_dungeon(dungeon))
            {
                due = true;
                if ((plyr->is_active) && (plyr->victory_state != VicS_LostLevel) )
                {
                    if (generation_available_to_dungeon(dungeon)) {
                        generate_creature_for_dungeon(dungeon);
                    }
                    dungeon->last_entrance_generation_gameturn = get_gameturn();
                    dungeon->portal_scavenge_boost = 0;
                }
            }
        }
    }
    if (due)
    {
        if (game.armageddon_cast_turn == 0)
        {
            update_dungeons_scores();
            update_dungeon_generation_speeds();
        }
    }
}
/******************************************************************************/
TbBool update_creature_pool_state(void)
{
    int i;
    game.pool.is_empty = true;
    for (i=1; i < game.conf.crtr_conf.model_count; i++)
    {
        if (game.pool.crtr_kind[i] > 0)
        { game.pool.is_empty = false; break; }
    }
    return true;
}

void add_creature_to_pool(ThingModel kind, int32_t amount)
{
    kind %= game.conf.crtr_conf.model_count;

    if (amount > 0 && game.pool.crtr_kind[kind] > INT32_MAX - amount)
    {
        game.pool.crtr_kind[kind] = INT32_MAX;
    }
    else if (amount < 0 && game.pool.crtr_kind[kind] < INT32_MIN - amount)
    {
        game.pool.crtr_kind[kind] = INT32_MIN;
    }
    else
    {
        game.pool.crtr_kind[kind] += amount;
    }
}
