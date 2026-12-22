# mod-dungeon-maps

A dropped map item opens a fresh dungeon instance for a 1-5 player party, scaled
to the party's average level, size, and LFG roles, with a per-player return item
and per-boss satchel rewards.

## Current state

- `mod_dungeon_maps_dungeon` defines item-keyed dungeon/wing variants. The
  initial set covers Deadmines, Scarlet Monastery's four wings, Maraudon's three
  wings, Dire Maul's three wings, Stratholme's two entrances, and Gnomeregan's
  two entrances.
- Custom map items `92000` and `92002`-`92015` share the duplicate stock spell
  `54318` (Hearthstone cast bar and visual 220, dummy effect, no category
  cooldown). `92001` is the per-player return item. Stock Hearthstone `8690` is
  untouched.
- `spell_dungeon_maps_item_cast` is bound to spell `54318`; it runs only when
  the cast item is one of the configured map items or the return item. Every
  map item is resolved by its own `item_entry`, not by a single global key.
- Map use validates a 1-5 player online party, world location, no
  arena/battleground/instance, and a free bag slot for every online member, then
  asks the `DungeonMaps` companion add-on to show a Tank/Healer/Damage frame for
  every online member. When every member chooses a role, the map owner's cast
  starts. On completion it creates a fresh instance, binds the party temporarily,
  creates per-member return items, registers the dungeon run, and teleports the
  party to the configured entrance.
- Each registered run stores its effective party level, party size, role
  counts, original party GUIDs, and required boss entries. The run is removed
  when the map is destroyed.
- Return-item use requires the owning player to be on the issued dungeon map
  and exact issued instance, then teleports the player to the stored location
  and consumes the item.
- `mod_dungeon_maps_boss` lists the required bosses per dungeon/wing. Killing
  one awards each eligible party member a level-appropriate `Fine Satchel`
  (the existing loot-bag item for the matching 5-level bracket). Progress and
  completion are sent as system messages.
- `mod_dungeon_maps_pool` contains generated level-bracket gear pools. Loot
  replacement removes stock weapon/armor drops in dungeon-map instances and
  adds level-appropriate items by creature rank while preserving quest and
  non-equipment loot.

## Scaling

`Creature::SelectLevel` calls the patched `OnCreatureCalculateStatScale` hook.
Dungeon-map instances use the party average level (`1..80`) and a party-size
multiplier:

| Party size | Health | Damage |
|---:|---:|---:|
| 1 | 0.45 | 0.40 |
| 2 | 0.60 | 0.55 |
| 3 | 0.75 | 0.70 |
| 4 | 0.88 | 0.85 |
| 5 | 1.00 | 1.00 |

A party with no Healer takes another `0.90` damage multiplier; a party with no
Tank takes another `0.90` health multiplier. Only hostile, non-pet creatures
inside the registered instance are scaled. `reference_level` remains the
dungeon's native anchor for future tuning and loot-tier work; it is not the
final creature level.

## Goal-based slices and the add-on

Required-boss tracking is entirely server-side, so a goal-based slice does not
need a new add-on protocol or client data. The server sends progress and
completion messages, and the existing `DungeonMaps` add-on only needs the item
tooltip entries for the new map items and the existing role-selection frame.
A future optional add-on can display a boss checklist or minimap markers, but
that is polish, not required for the slice to function.

Natural wings are data-only slices: each has its own `item_entry`, entrance,
and required boss list. Internal slices for long dungeons such as Uldaman can
use the same tables once a validated interior start coordinate is chosen; the
current set deliberately uses stock wing entrances.

## Configuration

`conf/mod-dungeon-maps.conf.dist`:

| Key | Default | Meaning |
|---|---:|---|
| `DungeonMaps.Enable` | 1 | master switch |
| `DungeonMaps.ReturnItemEntry` | 92001 | return item template |
| `DungeonMaps.ScalingEnable` | 1 | scale hostile creatures in dungeon-map instances |
| `DungeonMaps.LootScalingEnable` | 1 | replace gear drops with level-appropriate pools |
| `DungeonMaps.BossSatchelEnable` | 1 | award a Fine Satchel per required boss |
| `DungeonMaps.Debug` | 0 | module debug logging |

## Data

| File | Content |
|---|---|
| `data/sql/world/base/dungeon_maps_10_schema.sql` | dungeon, boss, and loot-pool tables |
| `data/sql/world/base/dungeon_maps_11_migrate_item_entry.sql` | conditional upgrade from the old unique-map schema |
| `data/sql/world/base/dungeon_maps_20_dungeons.sql` | item-keyed dungeon/wing definitions |
| `data/sql/world/base/dungeon_maps_25_bosses.sql` | required boss entries |
| `data/sql/world/base/dungeon_maps_30_items.sql` | custom map items `92000`/`92002`-`92015` and return item `92001` |
| `data/sql/world/base/dungeon_maps_40_spell_scripts.sql` | binds spell `54318` to `spell_dungeon_maps_item_cast` |
| `data/sql/world/base/dungeon_maps_60_loot_pool.sql` | generated level-bracket gear pools |

The characters table `character_dungeon_map_return` is created by the module
at startup (`CREATE TABLE IF NOT EXISTS`) and stores, per return item GUID:
owner, return map/instance/position/orientation, issued map/instance, and
creation timestamp.

The item DBC patcher reads `dungeon_maps_30_items.sql`; adding or removing a map
item requires rerunning `scripts/item-dbc/patch_item_dbc.py` for the client.

## Files

```
conf/mod-dungeon-maps.conf.dist
data/sql/world/base/dungeon_maps_10_schema.sql
data/sql/world/base/dungeon_maps_11_migrate_item_entry.sql
data/sql/world/base/dungeon_maps_20_dungeons.sql
data/sql/world/base/dungeon_maps_25_bosses.sql
data/sql/world/base/dungeon_maps_30_items.sql
data/sql/world/base/dungeon_maps_40_spell_scripts.sql
data/sql/world/base/dungeon_maps_60_loot_pool.sql
src/DungeonMaps.cpp
src/dungeon_maps.h
src/dungeon_maps_loader.cpp
```
