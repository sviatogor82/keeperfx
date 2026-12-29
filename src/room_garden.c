/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file room_garden.c
 *     Hatchery room maintain functions.
 * @par Purpose:
 *     Functions to create and use garden rooms.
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
#include "room_garden.h"

#include "globals.h"
#include "bflib_basics.h"
#include "room_data.h"
#include "thing_navigate.h"
#include "thing_list.h"
#include "config_terrain.h"
#include "player_data.h"
#include "dungeon_data.h"
#include "thing_data.h"
#include "thing_physics.h"
#include "game_legacy.h"

#include "post_inc.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/

/******************************************************************************/
#ifdef __cplusplus
}
#endif
/******************************************************************************/
TbBool remove_food_from_food_room_if_possible(struct Thing *thing)
{
    struct Room *room;
    if ( thing->owner == game.neutral_player_num )
    {
        return false;
    }
    if ( thing->food.life_remaining != -1 )
    {
        return false;
    }
    room = get_room_thing_is_on(thing);
    if ( room_is_invalid(room) || !room_role_matches(room->kind,RoRoF_FoodStorage) || room->owner != thing->owner )
    {
        return false;
    }
    if ( room->used_capacity > 0 )
    {
        room->used_capacity--;
    }
    thing->food.life_remaining = game.conf.rules[thing->owner].game.food_life_out_of_hatchery;
    thing->parent_idx = -1;
    return true;
}

short room_grow_food(struct Room *room)
{
    if (room->slabs_count < 1)
    {
        ERRORLOG("Room %s index %d has no slabs",room_code_name(room->kind),(int)room->index);
        return 0;
    }
    if (room->used_capacity > room->total_capacity)
    {
        ERRORLOG("Room %s index %d has too much used capacity: %d/%d", room_code_name(room->kind), (int)room->index, room->used_capacity, room->total_capacity);
        count_food_in_room(room);
    }
    if ((room->used_capacity >= room->total_capacity)
      || get_gameturn() % ((game.conf.rules[room->owner].rooms.food_generation_speed / room->total_capacity) + 1))
    {
        return 0;
    }
    struct RoomConfigStats* roomst = get_room_kind_stats(room->kind);
    unsigned long k;
    long n = PLAYER_RANDOM(room->owner, room->slabs_count);
    SlabCodedCoords slbnum = room->slabs_list;
    for (k = n; k > 0; k--)
    {
        if (slbnum == 0)
            break;
        slbnum = get_next_slab_number_in_room(slbnum);
    }
    if (slbnum == 0) {
        ERRORLOG("Taking random slab (%d/%d) in %s index %d failed - internal inconsistency",(int)n,(int)room->slabs_count,room_code_name(room->kind),(int)room->index);
        slbnum = room->slabs_list;
    }
    for (k = 0; k < room->slabs_count; k++)
    {
        MapSlabCoord slb_x = slb_num_decode_x(slbnum);
        MapSlabCoord slb_y = slb_num_decode_y(slbnum);

        int m = PLAYER_RANDOM(room->owner, STL_PER_SLB * STL_PER_SLB);
        for (int i = 0; i < STL_PER_SLB * STL_PER_SLB; i++)
        {
            MapSubtlCoord stl_x = slab_subtile(slb_x, m % STL_PER_SLB);
            MapSubtlCoord stl_y = slab_subtile(slb_y, m / STL_PER_SLB);
            // Check if there is a food object already
            struct Thing* thing = find_base_thing_on_mapwho(TCls_Object, ObjMdl_ChickenGrowing, stl_x, stl_y);
            if (thing_is_invalid(thing)) {
                thing = find_base_thing_on_mapwho(TCls_Object, ObjMdl_StatueLit, stl_x, stl_y);
            }
            if (thing_is_invalid(thing))
            {
                if ((roomst->storage_height < 0) || (get_floor_filled_subtiles_at(stl_x, stl_y) == roomst->storage_height))
                {
                    return room_create_new_food_at(room, stl_x, stl_y);
                }
            }
            m = (m + 1) % (STL_PER_SLB*STL_PER_SLB);
        }

        slbnum = get_next_slab_number_in_room(slbnum);
        if (slbnum == 0) {
            slbnum = room->slabs_list;
        }
    }
    ERRORLOG("Could not find valid RANDOM point in room %s index %d",room_code_name(room->kind),(int)room->index);
    return false;
}

// Count all retained objects before attempting to relocate anything. Store
// individual Thing indices, not unique model IDs; preserve object identity,
// chicken growth and workshop inventory on a successful relocation.
static TbBool recount_food_matches(const struct Room *room, struct Thing *obj)
{
    return thing_is_object(obj) && (object_is_infant_food(obj) || object_is_growing_food(obj) || object_is_mature_food(obj));
}

void count_food_in_room(struct Room *room)
{
    ThingIndex pending[THINGS_COUNT];
    unsigned int queued = 0, done = 0;
    room->used_capacity = 0;
    room->capacity_used_for_storage = 0;
    const struct RoomConfigStats *roomst = get_room_kind_stats(room->kind);
    unsigned long slab = room->slabs_list, visited = 0;
    while (slab != 0 && visited++ < room->slabs_count)
    {
        MapSlabCoord sx = slb_num_decode_x(slab), sy = slb_num_decode_y(slab);
        slab = get_next_slab_number_in_room(slab);
        for (int dy = 0; dy < STL_PER_SLB; ++dy)
        for (int dx = 0; dx < STL_PER_SLB; ++dx)
        {
            struct Map *blk = get_map_block_at(slab_subtile(sx,dx),slab_subtile(sy,dy));
            if (map_block_invalid(blk)) continue;
            TbBool height_ok = roomst->storage_height < 0 || get_map_floor_filled_subtiles(blk) == roomst->storage_height;
            long idx = get_mapwho_thing_index(blk);
            for (unsigned int n = 0; idx != 0 && n < THINGS_COUNT; ++n)
            {
                struct Thing *obj = thing_get(idx);
                if (thing_is_invalid(obj)) break;
                idx = obj->next_on_mapblk;
                if (!recount_food_matches(room,obj)) continue;
                int cap = get_required_room_capacity_for_object(RoRoF_FoodStorage,obj->model,0);
                TbBool fits = height_ok && !thing_in_wall_at(obj,&obj->mappos);
                if (!fits && height_ok)
                {
                    struct Coord3d adjusted = obj->mappos;
                    adjusted.z.val = get_thing_height_at(obj,&adjusted);
                    if (!thing_in_wall_at(obj,&adjusted))
                    {
                        move_thing_in_map(obj,&adjusted);
                        fits = true;
                    }
                }
                if (fits && room->used_capacity + cap <= room->total_capacity)
                    room->used_capacity += cap;
                else if (queued < THINGS_COUNT) pending[queued++] = obj->index;
            }
        }
    }
    if (slab != 0) ERRORLOG("Room slabs list length exceeded when recounting %s",room_code_name(room->kind));
    // The full count above prevents recreating items ahead of existing ones.
    slab = room->slabs_list; visited = 0;
    while (slab != 0 && done < queued && room->used_capacity < room->total_capacity && visited++ < room->slabs_count)
    {
        MapSlabCoord sx = slb_num_decode_x(slab), sy = slb_num_decode_y(slab);
        slab = get_next_slab_number_in_room(slab);
        for (int dy = 0; dy < STL_PER_SLB && done < queued && room->used_capacity < room->total_capacity; ++dy)
        for (int dx = 0; dx < STL_PER_SLB && done < queued && room->used_capacity < room->total_capacity; ++dx)
        {
            MapSubtlCoord x = slab_subtile(sx,dx), y = slab_subtile(sy,dy);
            struct Map *blk = get_map_block_at(x,y);
            if (map_block_invalid(blk) || (blk->flags & SlbAtFlg_Blocking) ||
                (roomst->storage_height >= 0 && get_map_floor_filled_subtiles(blk) != roomst->storage_height)) continue;
            // Room decoration is not a storage item. Use the same occupancy
            // criterion as the original recount, not an arbitrary object test.
            TbBool occupied = false;
            long idx = get_mapwho_thing_index(blk);
            for (unsigned int n = 0; idx != 0 && n < THINGS_COUNT; ++n)
            {
                struct Thing *other = thing_get(idx);
                if (thing_is_invalid(other)) { occupied = true; break; }
                idx = other->next_on_mapblk;
                if (recount_food_matches(room,other)) { occupied = true; break; }
            }
            if (occupied) continue;
            // A large item may not fit here, while a later smaller one can.
            for (unsigned candidate=done; candidate<queued; ++candidate)
            {
                struct Thing *obj = thing_get(pending[candidate]);
                if (!thing_exists(obj) || !recount_food_matches(room,obj)) continue;
                int cap = get_required_room_capacity_for_object(RoRoF_FoodStorage,obj->model,0);
                if (room->used_capacity + cap > room->total_capacity) continue;
                struct Coord3d pos = obj->mappos;
                pos.x.val = subtile_coord_center(x); pos.y.val = subtile_coord_center(y);
                pos.z.val = get_thing_height_at(obj,&pos);
                if (thing_in_wall_at(obj,&pos)) continue;
                move_thing_in_map(obj,&pos);
                room->used_capacity += cap;
                pending[candidate] = pending[done];
                pending[done++] = obj->index;
                break;
            }
        }
    }
    // Preserve the original true-overflow policy, but only after counting and
    // attempting to relocate every individual object into actual free space.
    if (done < queued)
        WARNLOG("The %s index %d cannot retain %u excess or unplaceable items",room_code_name(room->kind),(int)room->index,queued-done);
    while (done < queued)
    {
        struct Thing *obj = thing_get(pending[done++]);
        if (!thing_exists(obj) || !recount_food_matches(room,obj)) continue;
        destroy_object(obj);
    }
    room->capacity_used_for_storage = room->used_capacity;
}

TbBool room_create_new_food_at(struct Room *room, MapSubtlCoord stl_x, MapSubtlCoord stl_y)
{
    struct Coord3d pos;
    pos.x.val = subtile_coord_center(stl_x);
    pos.y.val = subtile_coord_center(stl_y);
    pos.z.val = 0;
    struct Thing* foodtng = create_object(&pos, ObjMdl_ChickenGrowing, room->owner, -1);
    if (thing_is_invalid(foodtng))
    {
        ERRORLOG("Cannot Create Food!");
        return false;
    }
    foodtng->mappos.z.val = get_thing_height_at(foodtng, &foodtng->mappos);
    if (thing_in_wall_at(foodtng, &foodtng->mappos)) {
        ERRORLOG("Created chicken in a wall");
    }
    int required_cap = get_required_room_capacity_for_object(RoRoF_FoodStorage, foodtng->model, 0);
    room->used_capacity += required_cap;
    foodtng->food.life_remaining = (foodtng->max_frames << 8) / foodtng->anim_speed - 1;
    return true;
}
/******************************************************************************/
