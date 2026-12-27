/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file creature_states_pray.h
 *     Header file for creature_states_pray.c.
 * @par Purpose:
 *     Creature state machine functions related to temple.
 * @par Comment:
 *     Just a header file - #defines, typedefs, function prototypes etc.
 * @author   KeeperFX Team
 * @date     23 Sep 2009 - 05 Jan 2011
 * @par  Copying and copyrights:
 *     This program is free software; you can redistribute it and/or modify
 *     it under the terms of the GNU General Public License as published by
 *     the Free Software Foundation; either version 2 of the License, or
 *     (at your option) any later version.
 */
/******************************************************************************/
#ifndef DK_CRTRSTATEPRAY_H
#define DK_CRTRSTATEPRAY_H

#include "bflib_basics.h"
#include "globals.h"

#ifdef __cplusplus
extern "C" {
#endif

/******************************************************************************/
#pragma pack(1)

struct Thing;
struct Dungeon;

#pragma pack()
/******************************************************************************/
short at_temple(struct Thing *thing);
CrStateRet praying_in_temple(struct Thing *thing);
long process_temple_cure(struct Thing *thing);
CrCheckRet process_temple_function(struct Thing *thing);
short state_cleanup_in_temple(struct Thing *thing);
void register_temple_prayer(struct Thing *thing);
void unregister_temple_prayer(struct Thing *thing);
void rebuild_temple_prayer_counts(void);

short cleanup_sacrifice(struct Thing *thing);
short creature_being_sacrificed(struct Thing *thing);
short creature_sacrifice(struct Thing *thing);
short creature_being_summoned(struct Thing *thing);

void kill_all_players_chickens(PlayerNumber plyr_idx);
void apply_spell_effect_to_players_creatures(PlayerNumber plyr_idx, ThingModel crmodel, long spl_idx, CrtrExpLevel overchrg);
TbBool add_anger_to_all_creatures_of_player(PlayerNumber plyr_idx, short percentage);

TbBool find_temple_pool(int player_idx, struct Coord3d *pos);
void process_sacrifice_creature(struct Coord3d *pos, ThingModel model, PlayerNumber owner, TbBool partial);

// One fixed 600-turn window per player, shared by ordinary recipes and spell rituals.
void temple_sacrifice_begin(struct Dungeon *dungeon);
void temple_sacrifice_update(void);
void temple_sacrifice_validate_loaded(void);
long temple_sacrifice_count(const struct Dungeon *dungeon, ThingModel model);
void temple_sacrifice_set_count(struct Dungeon *dungeon, ThingModel model, unsigned char count);

// A ritual target reserves an owned sacrificial pool for a configured power.
TbBool temple_ritual_target(PlayerNumber player, PowerKind power, MapSubtlCoord x, MapSubtlCoord y);
TbBool temple_ritual_ready(PlayerNumber player, PowerKind power, MapSubtlCoord x, MapSubtlCoord y);
TbResult cast_temple_ritual(PlayerNumber player, PowerKind power, KeepPwrLevel level, MapSubtlCoord x, MapSubtlCoord y);

void script_set_sacrifice_recipe(const int action, const int param, ThingModel* victims);
/******************************************************************************/
#ifdef __cplusplus
}
#endif
#endif
