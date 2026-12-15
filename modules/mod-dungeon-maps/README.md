# mod-dungeon-maps

A dropped map item opens a fresh Deadmines instance for a 1–5 player party,
scaled by party size and LFG roles, with a per-player return item.

## Current state (Phase 3)

- `mod-dungeon-maps` compiles, registers its world script, its two item scripts
  and the item-cast spell script.
- `mod_dungeon_maps_dungeon` defines the Deadmines test dungeon: map `36`,
  entrance `(-16.4, -383.07, 61.78, 1.86)`, reference level `18`.
- Custom items `92000` (Dungeon Map: The Deadmines) and `92001` (Return to
  Original Location) use duplicate spell `54318` (Hearthstone cast bar and
  visual, dummy effect, no category cooldown). Stock Hearthstone `8690` is
  untouched.
- `spell_dungeon_maps_item_cast` is bound to spell `54318`; it runs only for
  casts whose cast item is `92000`/`92001`. Both item rows set explicit zero
  cooldown fields so using a map does not put the return item or another map
  on cooldown.
- Map use validates a 1–5 player online party, world location, no
  arena/battleground/instance, and a free bag slot for every online member,
  then asks the `DungeonMaps` companion add-on to show a Tank/Healer/Damage
  frame for every online member. When every member has chosen a role, the map
  owner's cast starts. On
  cast completion it snapshots each member's current map/instance/position,
  creates a fresh Deadmines instance id and `InstanceSave`, binds the online
  party and party leader temporarily to it, creates the instance map, creates
  one soulbound return item per member with the issued instance id, persists
  each return record in `character_dungeon_map_return`, teleports the party to
  the configured entrance, and consumes one map item. If instance creation or
  every teleport fails before any member is sent, the instance binding and
  return items are rolled back and the map is not consumed.
- Return-item use requires the owning player to be on the issued dungeon map
  and exact issued instance, then teleports the player to the stored location
  and consumes the item. Destroying a return item removes its record through
  `ItemScript::OnRemove`.
- Configuration is loaded from `conf/mod-dungeon-maps.conf.dist`.

Creature scaling by party size, role mix, and level remains for Phase 4.

## Data

| File | Content |
|---|---|
| `data/sql/world/base/dungeon_maps_10_schema.sql` | `mod_dungeon_maps_dungeon` definition table |
| `data/sql/world/base/dungeon_maps_20_deadmines.sql` | Deadmines test row |
| `data/sql/world/base/dungeon_maps_30_items.sql` | custom item templates `92000`–`92001` |
| `data/sql/world/base/dungeon_maps_40_spell_scripts.sql` | binds spell `54318` to `spell_dungeon_maps_item_cast` |

The characters table `character_dungeon_map_return` is created by the module
at startup (`CREATE TABLE IF NOT EXISTS`) and stores, per return item GUID:
owner, return map/instance/position/orientation, issued map/instance, and
creation timestamp.

## Configuration

`conf/mod-dungeon-maps.conf.dist`:

| Key | Default | Meaning |
|---|---:|---|
| `DungeonMaps.Enable` | 1 | master switch |
| `DungeonMaps.MapItemEntry` | 92000 | map item template |
| `DungeonMaps.ReturnItemEntry` | 92001 | return item template |
| `DungeonMaps.Debug` | 0 | module debug logging |

## Files

```
conf/mod-dungeon-maps.conf.dist
data/sql/world/base/dungeon_maps_10_schema.sql
data/sql/world/base/dungeon_maps_20_deadmines.sql
data/sql/world/base/dungeon_maps_30_items.sql
data/sql/world/base/dungeon_maps_40_spell_scripts.sql
src/DungeonMaps.cpp
src/dungeon_maps.h
src/dungeon_maps_loader.cpp
```
