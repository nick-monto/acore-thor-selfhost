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
  items; item `92001` is the return beacon granted by the completion chest.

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

## Map modifiers, cursed maps, and perfect runs

Each run rolls run-wide modifiers when the map is used. Common maps have none;
Uncommon maps have a 50% chance of one; Rare maps get one; Epic maps get two.
The owner can also check **Cursed** in the role dialog to add one modifier and
apply an extra 15% creature health/damage, 25% reward multiplier, and 25%
affix-pressure multiplier.

| Modifier | Creature health | Creature damage | Reward multiplier | Affix multiplier |
|---|---:|---:|---:|---:|
| Berserk | 0.90x | 1.25x | 1.00x | 1.00x |
| Ironhide | 1.30x | 0.85x | 1.00x | 1.00x |
| Glass Cannon | 0.75x | 1.40x | 1.15x | 1.00x |
| Bloodied | 1.15x | 1.15x | 1.15x | 1.00x |
| Unstable | 1.00x | 1.00x | 1.10x | 1.75x |

Reward multipliers apply to creature XP, gold, loot quality/quantity rolls, and
completion-chest gold; the affix multiplier stacks with the quality multiplier.
The server sends the rolled modifiers, run timer, and Perfect Run state to the
companion add-on and announces the modifier list when a player enters the run.

A run is a **Perfect Run** until any party member dies inside the instance.
Completing under the par time (300 seconds plus 180 seconds per required
encounter) is a **Time Trial** clear. Either achievement adds one gear roll to
the completion chest and a 15% gold bonus for each achievement earned.

## Client add-on

The companion `DungeonMaps` add-on rebuilds map-item tooltips and shows a
boss checklist, rolled modifiers, run timer, and Perfect Run state while inside
a dungeon-map instance. The server sends tracker updates on map entry, after
each required encounter, and when a party member dies, including heroic
encounter mappings. The role dialog shows a Cursed checkbox only to the map
owner.

## Scaling and rewards

- Party average level drives creature level with a deterministic per-spawn
  +/-3 level spread (clamped to 1-80); party size uses the existing
  health/damage tables, then missing damage roles reduce enemy health and
  missing tank/healer roles reduce enemy damage, before the quality multiplier.
- Deaths inside an active run suspend `mod-hardcore` and `mod-survivor` death
  consequences: the character keeps its ruleset flag and can still be battle
  resurrected or resurrected normally before releasing. Releasing the spirit
  while dead inside the run removes that character from the run and returns
  them alive to the location where they entered the dungeon; an ejected member
  forfeits the chest and return beacon. A solo release ends the run. The ruleset
  resumes once the character is back outside the instance.
- A logout/disconnect while dead inside a run is persisted and applies the same
  return-to-entry ejection on the next login; if no stored entry location is
  available, the core graveyard path is the fallback.
- Boss satchels are awarded per required encounter to every party member in
  the instance and remain unchanged.
- Completing the final required encounter spawns one shared **Dungeon Reward
  Cache** (`gameobject_template` entry `5000200`) at the final encounter
  position. The party can loot it with normal group loot rules; it despawns
  after `DungeonMaps.ChestLifetimeSeconds` (default 10 minutes) or immediately
  when emptied.
- Opening the cache grants one personal dungeon return beacon to each eligible
  party member present in the instance. Return beacons are no longer handed out
  when the map is used. If a member's bags are full, the beacon is delivered
  automatically once a slot opens. A member who released or left the run is not
  eligible. Existing return items from earlier runs remain usable.
- The cache contains gold, level-appropriate cloth, bandages and healing/mana
  potions, exact-level gear rolls from `mod_dungeon_maps_chest_pool`, and one
  completion dungeon map. Gold, consumable counts and gear roll count scale
  with map quality and the number of required bosses in the slice. Gear rolls
  are weighted toward items the party's armor and weapon proficiencies can use,
  with primary armor types weighted above off-type armor.
- Reward quality rolls (chest gear, map drops, and completion maps) move 20% of
  each tier's weight one tier higher. Gold and XP multipliers are unchanged.
- The completion map is always at least Uncommon and is picked with these
  quality weights after the 20% upward shift:

| Completed quality | Common | Uncommon | Rare | Epic |
|---|---:|---:|---:|---:|
| Common | 0% | 60% | 31% | 9% |
| Uncommon | 0% | 48% | 36% | 16% |
| Rare | 0% | 32% | 42% | 26% |
| Epic | 0% | 16% | 40% | 44% |

- Hostile creatures can drop map items: 0.5% normal, 2% elite, 10% boss by
  default.  Quality weights by source rank:

| Source | Common | Uncommon | Rare | Epic |
|---|---:|---:|---:|---:|
| Normal | 64% | 28% | 7% | 1% |
| Elite | 48% | 32% | 15% | 5% |
| Boss | 32% | 32% | 22% | 14% |

Unlocked dungeon selection is weighted toward the player's level using the
LFG target level; old unlocked maps stay eligible at lower weight.

## Configuration

| Key | Default | Meaning |
|---|---:|---|
| `DungeonMaps.Enable` | 1 | master switch |
| `DungeonMaps.ReturnItemEntry` | 92001 | return item template |
| `DungeonMaps.ChestEntry` | 5000200 | shared completion chest gameobject |
| `DungeonMaps.ChestLifetimeSeconds` | 600 | unopened chest lifetime in seconds |
| `DungeonMaps.ScalingEnable` | 1 | base party/role creature scaling |
| `DungeonMaps.LootScalingEnable` | 1 | replace gear drops with level pools |
| `DungeonMaps.BossSatchelEnable` | 1 | award a Fine Satchel per required encounter |
| `DungeonMaps.QualityEffectsEnable` | 1 | quality HP/damage, affix, loot, XP/gold multipliers |
| `DungeonMaps.MapModifiersEnable` | 1 | rolled run modifiers, cursed option, and their effects |
| `DungeonMaps.MapDropEnable` | 1 | hostile creatures can drop map items |
| `DungeonMaps.MapDropNormalChance` | 0.5 | normal creature drop percent |
| `DungeonMaps.MapDropEliteChance` | 2.0 | elite drop percent |
| `DungeonMaps.MapDropBossChance` | 10.0 | boss drop percent |
| `DungeonMaps.CompletionRewardEnable` | 1 | spawn the shared completion chest |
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
| `data/sql/world/base/dungeon_maps_50_objects.sql` | completion chest gameobject template |
| `data/sql/world/base/dungeon_maps_60_loot_pool.sql` | generated level-bracket creature pools and exact-level chest pools |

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
