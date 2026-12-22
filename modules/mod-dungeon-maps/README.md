# mod-dungeon-maps

Dungeon-map items open a fresh, scaled instance snapshot for a 1-5 player
party.  The catalog covers every normal and heroic 5-player LFG entry from the
3.3.5a Dungeon Finder (92 entries, excluding raids and seasonal holidays),
split into layout slices and four quality tiers.

## Catalog model

- **Dungeon entry** (`mod_dungeon_maps_dungeon`): one row per LFG entry. Normal
  and heroic entries are separate entries with the same `layout_key`.
- **Slice** (`mod_dungeon_maps_slice`): a start point and unlock level shared by
  the normal/heroic entries of one layout.
- **Required encounter** (`mod_dungeon_maps_slice_boss`): ordered
  `DungeonEncounter.dbc` encounter ids, with the matching heroic encounter id
  for dual-difficulty layouts. Tracking uses encounter completion rather than
  creature kills, so spell-credited events work.
- **Item** (`mod_dungeon_maps_item`): one custom item per dungeon entry, slice
  and quality tier. The current catalog has 92 entries, 105 slices and 592 map
  items; item `92001` is the return item.

### Slicing rules

- A layout with 1-3 credited bosses stays atomic.
- A layout with 4+ credited bosses is split into slices of 2-4 bosses, targeting
  about three.
- Existing LFG wings (Scarlet Monastery, Maraudon, Dire Maul, Stratholme,
  Blackrock Depths) are separate layouts.
- Scripted event dungeons that cannot start mid-sequence (Culling of
  Stratholme, Halls of Stone) and the vehicle-sequence Oculus stay atomic even
  at four bosses.
- Single-boss wings stay atomic; no multi-slice layout has a slice below two
  bosses.
- Optional bosses are excluded from completion but still drop loot. Cookie in
  the Deadmines is the initial explicit example.

Curated progression groups exist for Deadmines, Blackrock Depths Upper City,
Lower Blackrock Spire, Uldaman and Scholomance.  All other layouts are split by
the balanced chunker in `scripts/dungeon-maps/build_catalog.py`.

## Quality

Four qualities share the same unlock threshold as their dungeon/slice; quality
is a drop-rarity and difficulty axis, independent of heroic difficulty.

| Quality | Creature HP/Damage | Loot/XP/Gold | Affix chance |
|---|---:|---:|---:|
| Common | 1.00x | 1.00x | 1.0x |
| Uncommon | 1.10x | 1.10x | 1.5x |
| Rare | 1.25x | 1.25x | 2.0x |
| Epic | 1.45x | 1.50x | 3.0x |

The affix chance multiplier is applied per map instance through
`CreatureAffixes::Manager::SetInstanceRollMultiplier`; no modifiers are
guaranteed.  XP uses `OnPlayerGiveXP`, creature gold is scaled when the loot
window is sent, and loot replacement scales its quality/quantity rolls.

## Client add-on

The companion `DungeonMaps` add-on rebuilds map-item tooltips and shows a
boss checklist while inside a dungeon-map instance. The server sends tracker
updates on map entry and after each required encounter, including heroic
encounter mappings.

## Scaling and rewards

- Party average level drives creature level; party size and role mix use the
  existing health/damage tables, then the quality multiplier is applied.
- Boss satchels are awarded per required encounter to every party member in
  the instance.
- The completion map reward goes to the map owner only and is always at least
  Uncommon:

| Completed quality | Common | Uncommon | Rare | Epic |
|---|---:|---:|---:|---:|
| Common | 0% | 75% | 20% | 5% |
| Uncommon | 0% | 60% | 30% | 10% |
| Rare | 0% | 40% | 42% | 18% |
| Epic | 0% | 20% | 45% | 35% |

- Hostile creatures can drop map items: 0.5% normal, 2% elite, 10% boss by
  default.  Quality weights by source rank:

| Source | Common | Uncommon | Rare | Epic |
|---|---:|---:|---:|---:|
| Normal | 80% | 15% | 4% | 1% |
| Elite | 60% | 25% | 12% | 3% |
| Boss | 40% | 30% | 20% | 10% |

Unlocked dungeon selection is weighted toward the player's level using the
LFG target level; old unlocked maps stay eligible at lower weight.

## Configuration

| Key | Default | Meaning |
|---|---:|---|
| `DungeonMaps.Enable` | 1 | master switch |
| `DungeonMaps.ReturnItemEntry` | 92001 | return item template |
| `DungeonMaps.ScalingEnable` | 1 | base party/role creature scaling |
| `DungeonMaps.LootScalingEnable` | 1 | replace gear drops with level pools |
| `DungeonMaps.BossSatchelEnable` | 1 | award a Fine Satchel per required encounter |
| `DungeonMaps.QualityEffectsEnable` | 1 | quality HP/damage, affix, loot, XP/gold multipliers |
| `DungeonMaps.MapDropEnable` | 1 | hostile creatures can drop map items |
| `DungeonMaps.MapDropNormalChance` | 0.5 | normal creature drop percent |
| `DungeonMaps.MapDropEliteChance` | 2.0 | elite drop percent |
| `DungeonMaps.MapDropBossChance` | 10.0 | boss drop percent |
| `DungeonMaps.CompletionRewardEnable` | 1 | owner receives a completion map |
| `DungeonMaps.Debug` | 0 | module debug logging |

Using a map sets the party's dungeon difficulty to the map's difficulty
(normal or heroic) so the worldport acknowledgement resolves the intended
instance.  The setting is restored only if the map use fails.

## Data and generation

| File | Content |
|---|---|
| `data/sql/world/base/dungeon_maps_10_schema.sql` | current tables |
| `data/sql/world/base/dungeon_maps_12_migrate_slices_quality.sql` | conditional upgrade from the old item-keyed dungeon table |
| `data/sql/world/base/dungeon_maps_20_dungeons.sql` | 92 LFG entries |
| `data/sql/world/base/dungeon_maps_25_slices.sql` | 105 slices and required encounters |
| `data/sql/world/base/dungeon_maps_27_items.sql` | item-entry to dungeon/slice/quality map |
| `data/sql/world/base/dungeon_maps_30_items.sql` | 593 custom item templates |
| `data/sql/world/base/dungeon_maps_40_spell_scripts.sql` | binds spell 54318 to the map script |
| `data/sql/world/base/dungeon_maps_60_loot_pool.sql` | generated level-bracket gear pools |

The catalog is committed at `scripts/dungeon-maps/dungeon_maps_catalog.json`.
Rebuild it on a host with the client DBC extraction and the pinned core:

```sh
python3 scripts/dungeon-maps/build_catalog.py \
    --dbc-dir /path/to/dbc \
    --core ../azerothcore-wotlk
python3 scripts/dungeon-maps/gen_dungeon_maps.py --core ../azerothcore-wotlk
```

`gen_dungeon_maps.py --check` verifies the committed SQL without client files.
Pass `--addon-out` to regenerate the launcher's `DungeonMaps_Data.lua`.

The item DBC patcher reads `dungeon_maps_30_items.sql`; after changing the item
catalog, rerun `scripts/item-dbc/patch_item_dbc.py` for the client.
