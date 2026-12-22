# mod-creature-affixes

The server-side creature prefix/affix system.

## Definitions

`mod_creature_affixes_modifier` is the static pool. The table, the three proof
rows and the expanded pool ship in:

- `data/sql/world/base/creature_affixes_10_schema.sql`
- `data/sql/world/base/creature_affixes_20_modifiers.sql`
- `data/sql/world/base/creature_affixes_80_expanded_pool.sql`

The worldserver loads the table once at startup (`Manager::LoadModifiers`) and
keeps per-spawn rolls in memory. The table is not written on spawn, death or
respawn; editing a row requires a restart. A row is only rollable when its
`effect` value is implemented in `CreatureAffixes.cpp`, or when it uses
`effect = 'none'` and gets its behavior from the effect-spell table below.

## Effect spells

`mod_creature_affixes_modifier_effect` attaches permanent spells to a modifier:

- `role = 'aura'`: a stat, periodic damage, proc or transform aura.
- `role = 'visual'`: a spell used only for its visual.

`carrier_spell` remains the one visible dummy marker the add-on hides. Effect
spells are applied with `AddAura` and removed by the creature's caster GUID,
so a natural aura with the same spell id survives. The loader rejects passive
or non-permanent effect rows at startup.

Stock spells are preferred where they are already level-scaled. The candidate
stat and trigger auras (`100200`, `100201`, `100202`, `100203`, `100205`) are
server-only `spell_dbc` rows: no visual, no icon, and
`DO_NOT_DISPLAY|DO_NOT_LOG`, so the client has nothing to draw while the server
applies the effect. The miasma is a server-only area aura. `100206` is a
server-only damage spell too: its row carries the stock `SpellVisualID` `9966`,
but a visual id inside a custom `spell_dbc` row is server-side data only. The
client has no `Spell.dbc` row for `100206`, so no gas and no Fel Lightning
impact is proven or expected to draw; a client `Spell.dbc` row is required
before either can be claimed. The visible gas comes from the separate stock
spell `25039`, which the client already knows, in the modifier's `visual` row.

## Initial rows

| Modifier | Kind | Client-visible carrier | Effect |
| --- | --- | --- | --- |
| `Vicious` | Prefix | `69737` CP Test Spell 2 | +12% physical damage |
| `Gilded` | Prefix | `67828` Dummy Riding Aura | one extra creature loot roll |
| `of the Bear` | Affix | `71432` Mote of Anger | +15% maximum health, in addition to the universal modifier bonus |

## Complex proof rows

| Modifier | Kind | Carrier | Effect spells |
| --- | --- | --- | --- |
| `Zombified` | Prefix | `34463` Debug Debuff | `100200` melee haste −20%, movement −40%; `100201` health −20%; `100203` miasma area aura; `100207` attack damage +30%; `25039` gas visual |
| `of the Corruption` | Affix | `29479` Unscathed (DND) | `100202` attack speed +20%, `100205` Fel Lightning proc, `60451` Corruption of Time visual |

`100203` is a permanent 10-yard enemy area aura. It deals 2% of each victim's
maximum health every 3 seconds below level 10, 4% at levels 10–19, and 6% at
level 20 and above. `ZombifiedMiasmaAuraScript` sets that step from the victim's
level before each tick; the row's base amount is the 2% fallback. `100200` slows
movement by 40% and melee haste by 20%; `100207` adds 30% physical attack
damage to offset those penalties. `100205` is a 40% melee proc that triggers
`100206`: `4 + 2 × (mob level − 1)` shadow/fire direct damage. A level 1 mob
deals 4 (proc) and a level 80 mob deals 162. The old stock `12187`/`44537`
damage spells are not used.

All custom `spell_dbc` rows set `EquippedItemClass = -1`; the column default
`0` is an item-class requirement and breaks normal casts with
`SPELL_FAILED_EQUIPPED_ITEM_CLASS`.

## Expanded pool

The pool now has fifteen prefixes and fifteen affixes. Five of each are complex
rows made from two or three stat/area auras plus a stock visual:

| Kind | Simple | Complex |
| --- | --- | --- |
| Prefix | Vicious, Gilded, Cruel, Sturdy, Frenzied, Sluggish, Arcane, Warded, Swift, Blessed | Zombified, Feral, Blazing, Frostbound, Venomous |
| Affix | of the Bear, of the Ox, of the Wolf, of the Falcon, of the Turtle, of the Serpent, of the Moon, of the Boar, of the Wraith, of the Colossus | of the Corruption, of the Inferno, of the Glacier, of the Plague, of the Storm |

Gilded gains the stock `57718` Harpoon Loot Sparkles visual. The other complex
rows use `46940`, `45421`, `40158`, `20371`, `51195`, `47706`, `49702` and
`55845`; all are stock permanent visuals, so the client needs no Spell.dbc
patch. Feral uses `46940` `Blood Slobber` (`SavageryGlow_High`); the original `35471` was
the Seed of Revitalization Giant Insect Swarm visual, whose model filled the
screen. Venomous uses `20371` `Tag: Green Glow`; the original `35468` was the
Seed of Revitalization Entangling Roots visual, whose vines filled the screen.
of the Storm uses `55845` `Power Spark`; the original `45213` Storm Cloud was
too dense and obscured the host creature.
The data-driven simple rows use one hidden custom aura (100300–100312) plus one
stock visual cue; Vicious, Gilded and of the Bear keep their native effects. No
new database schema or client DBC rows are introduced.

## Universal modifier bonus

Every applied prefix and affix adds +20% maximum health, +20% experience
yield and a 1.20x multiplier on each creature-loot chance. The health and XP
bonuses are additive per modifier: one modifier gives +20%, a prefix plus an
affix gives +40%. The loot multiplier is `1 + 0.20` per modifier, so one
modifier is 1.20x and both are 1.40x; it scales the rolled chance, it does not
add percentage points. The health bonus is folded into the creature's base
health before its effect auras are applied, so `Zombified`'s -20% frailty and
`Sturdy`'s +15% Vitality Surge still act on top of the baseline. The XP
multiplier applies to the killing blow's XP for every player rewarded for the
kill.

The base prefix and affix roll chances are scaled by
`CreatureAffixes.ModifierChanceMultiplier` (default 0.45), so the shipped 10%
base becomes 4.5% and modifiers are 55% rarer than the listed base (40% rarer
than the previous 0.75 setting). `SizeChance` is independent.

| Simple modifier | Stock visual cue |
| --- | --- |
| Vicious | Frenzied Bloodthirst Visual |
| Cruel | Tag: Red Glow |
| Sturdy | PS Engineering - Arena Aura Gold |
| Frenzied | Enrage |
| Sluggish | Dazed and Confused |
| Arcane | Arcane State |
| Warded | Cosmetic - Arcane Force Shield (Blue) |
| Swift | Cosmetic - Combat Whirlwind |
| Blessed | Light Essence Aura |
| of the Bear | Essence of Earth |
| of the Ox | Power Spark |
| of the Wolf | Frenzied Bloodthirst Visual |
| of the Falcon | Essence of Wind |
| of the Turtle | Cosmetic - Divine Shield Blue |
| of the Serpent | Tag: Green Glow |
| of the Moon | Beam (Blue) |
| of the Boar | Light Essence Aura |
| of the Wraith | Cosmetic - Purple Ghost Aura |
| of the Colossus | Wild Growth |

The custom effect spell ids are server-only: the client has no `Spell.dbc`
rows for `100200`–`100203` or `100205`–`100207`, so the stock combat log has
no name or tooltip for those ticks. Verify the miasma on the player health
bar; a client `Spell.dbc` patch is needed for combat-log text. A stock-spell
substitute would put the effect in client data at the cost of changing the
spell ids.

The carriers are stock permanent dummy auras with no spell visual and no
world-database references. They must stay client-visible:
`SPELL_ATTR0_DO_NOT_DISPLAY` (Attributes `0x80`) and
`SPELL_ATTR1_NO_AURA_ICON` (AttributesEx `0x10000000`) both remove the aura
from `UnitAura` as well as the UI, so the add-on cannot read it. The add-on
reads the names through `UnitAura` and hides the carriers' target-frame
buttons; the data file must use the same names.

`creature_affixes_30_visible_carriers.sql` moves a database that already applied
the old hidden seed; its guards leave an operator's own carrier choice alone.

The carrier rows added by `creature_affixes_80_expanded_pool.sql` follow the
same visibility rule. The add-on marker table contains all thirty carrier
names and every stock visual name.

## Hidden size layer

The size layer rolls independently of prefix/affix; a creature may have both.
It never receives a marker aura, so the add-on does not show it.

| Layer | Scale |
| --- | --- |
| Tiny | `0.70`–`0.85` |
| Giant | `1.15`–`1.30` |

`Creature::SetObjectScale` updates `OBJECT_FIELD_SCALE_X`,
`UNIT_FIELD_BOUNDINGRADIUS` and `UNIT_FIELD_COMBATREACH` together
(`Creature.cpp:3591-3607`), so the visual size, hit-box and melee reach stay in
sync. `Creature::Respawn` can reset the display after `OnCreatureSelectLevel`;
the module re-applies the stored size factor from `OnDisplayIdChange` and
`OnCreatureAddWorld`.

Size rolls only on outdoor maps by default.

## Client add-on

`Creature::SetName` changes the server-side name used by logs and scripts, but
the 3.3.5a client resolves creature names from entry-keyed query data, so a
live `SetName` does not update the target frame. The add-on composes the
target/focus header from the carrier auras as `%prefix %name %affix`; the
carrier auras themselves stay hidden. For nameplates, the native adapter
publishes each `CGNamePlateFrame` GUID and the add-on asks this module over a
`CAFF labels` add-on whisper for the labels belonging to that GUID. Stock
clients without the adapter keep the target/mouseover fallback.

The add-on hides the carriers' target-frame buttons and has no aura tooltip
hooks. Marker auras still exist so that suppression and the header labels have
a stable, client-visible name to match; the carrier name maps to a display
label in `CreatureAffixes_Data.lua`.

## Eligibility

Only world-spawned creatures (`creature.GetSpawnId() != 0`) are considered.
The module skips critters, civilians, quest givers, vendors, trainers, totems,
vehicles, pets, dungeon bosses and world bosses.

## Configuration

`conf/mod-creature-affixes.conf.dist` is installed as
`<prefix>/etc/modules/mod-creature-affixes.conf`. The world script reads it in
`OnAfterConfigLoad`, so `.reload config` applies chance, drop and size settings
without a restart. Modifier rows are loaded once at world startup; restart after editing
`mod_creature_affixes_modifier`.

## GM test command

```text
.affix show
.affix set vicious bear giant
.affix set gilded none tiny
.affix set zombified corrupted
.affix set none none none
```

`show` prints the selected creature's current and base names, prefix, affix,
size factor, maximum health, native/current scale, bounding radius and combat
reach. `set` forces a state on the selected creature; the size argument is
optional and defaults to `none`.

## Loader

Folder `mod-creature-affixes` -> loader symbol
`Addmod_creature_affixesScripts` in `src/creature_affixes_loader.cpp`.
