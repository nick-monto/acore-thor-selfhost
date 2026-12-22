# mod-mercenaries

Mercenaries: named bots you recruit at any innkeeper, keep in your party, and level alongside. The
design is in [docs/MERCENARY-SYSTEM-DESIGN.md](../../docs/MERCENARY-SYSTEM-DESIGN.md) and the integration plan
in [docs/MERCENARY-INTEGRATION-PLAN.md](../../docs/MERCENARY-INTEGRATION-PLAN.md).

A mercenary is a **type-2 "AddClass" character** from the playerbots pool — a real character on a real
account, in a real group. Everything that makes that work already exists upstream: the character
keeps its gear and saves itself. It does **not** gain XP — a mercenary is pinned to the level it was hired
at (see "A mercenary is what you hired" below). This module adds the six things the pool does not have:

1. **A roster** (`mercenary_roster`, characters database, created at startup by
   `MercenaryMgr::EnsureSchema`) so a recruited mercenary comes back after a relog and after a world-server
   restart. A dismissed row is kept, so re-recruiting the same mercenary gives the same mercenary. The table
   is created in code rather than by module SQL because a failing module SQL file aborts the boot
   on this fork (`docs/SERVER-STACK.md` §13).
2. **A doorway**: one extra gossip line on every innkeeper, with a paged picker. Recruiting and the
   party cap live there; a party row opens that mercenary's own page, where its orders and its dismissal
   now live (see "The mercenary page" below). The picker shows a random 10-15 of the pool per
   visit, not the whole pool — see below.
3. **A level window** (`Mercenary.LevelWindow`, default ±2). Each pool mercenary gets a stable level inside
   the window, derived from the player and mercenary guids, so offers vary instead of all snapping to the
   player's exact level. The same window is what makes a mercenary *current*: once the player is more
   than that many levels ahead of it, the party row at the inn says it has fallen behind.
4. **An archetype**: one premade PvE spec, pinned so the mercenary is geared for that role and fights
   it. The spec is the whole of the restriction: a mercenary keeps every ability its class and level
   give it. An earlier build also withheld the other specs' signature abilities and a per-mercenary
   subset of the spec's situational ones, which at low levels took away abilities a player expects a
   companion to have — a level-10 hunter missing Concussive Shot — so that was removed and is deferred.
   Two mercenaries of one spec still differ; see "Two mercenaries of one spec" below.
5. **Gear for that spec at its level.** The spec is pinned *before* the equipment pass, the AI's
   strategies are rebuilt from it, and the glyphs are re-rolled against its tab, because playerbots
   scores every candidate item against the bot's active strategy (`TankWarriorStrategy` carries
   `STRATEGY_TYPE_TANK`) — a mercenary equipped first and pinned second ends up a prot warrior in a fury
   two-hander with no shield. The pass is
   `PlayerbotFactory::AutoGear`'s sequence (equip, ammo, enchants and gems, durability) with the
   gear-score cap taken from the player, so a mercenary is never better geared than its owner. It runs
   once, recorded by the roster's `built` column: after that the mercenary keeps what it wears, and the
   pass only runs again if the level it was hired at has to be restored.
6. **A temperament, a voice, and the vanity that comes with them.** Two mercenaries of one spec already
   differ in what they carry; they now differ in how they fight and how they talk, and the mount and
   pet each one ends up with are read back onto the roster. See "How they fight, and how they talk"
   and "What they ride" below.

Those six are the model. What a player does with a mercenary afterwards — the page behind a party row and
the orders on it, the repair and restock, the retraining, and the affinity and voice lines a mercenary
keeps by being kept — is the rest of this document: "The mercenary page", "Upkeep: repair and restock",
"Retraining", "Affinity" and "What they say".

## Two mercenaries of one spec

Two mercenaries of one spec carry the same abilities, and are still different companions: they differ
in the level they are offered at, in their gear ratio, and in the two draws the next section describes —
their temperament and their voice. That is deliberate. The toolkit was the first thing this module
varied, and a mercenary missing an interrupt it should have had read as broken rather than as different,
so the spellbook restriction was removed and is deferred until there is a way to vary a toolkit that
does not take away abilities the player expects. A mercenary hired before the removal gets those
abilities back on its next login: `ApplyMercenary` runs the same trainer pass `Randomize` does for a
fresh build, which re-teaches what the class and level already allow and nothing else.

## How they fight, and how they talk

Two draws decide how a mercenary behaves, and both come
from the same seed as its level, spec and gear ratio, so a face keeps them for as long as its owner
keeps the face.

**Temperament** is the combat half. `Mercenary.Temperament.<class>.<spec_no>` is a pool of named profiles
per spec, and a profile is exactly what `PlayerbotAI::ChangeStrategy` takes: a label and a
comma-separated list of `+name` / `-name` tokens, such as the shipped
`Relentless: +aggressive,+close` against `Patient: +wait for attack`. Each mercenary is dealt one profile
from its own spec's pool and it is applied to the combat engine, so two fury warriors now differ in
how they fight as well as in what they carry. The loader enumerates the keys the conf actually
defines rather than probing the class × spec grid, so a spec with no `Mercenary.Temperament` key simply has
no temperament: nothing is rolled for it and boot stays quiet about it.

**Voice** is the non-combat half. It is one global pool, `Mercenary.Voice`, because small talk is not a
class skill: `Talkative: +emote` against `Quiet: -emote`, applied to the non-combat engine. `emote`
is the strategy that drives a bot's speech and emotes; `chat` is chat-command handling — `follow`,
`stay`, trade — and is deliberately not a voice dial, because a quiet mercenary must still obey.

A profile moves a mercenary *inside* the server's own allowance, not around it: the global
`Playerbots.RandomBotTalk` and `Playerbots.RandomBotEmote` gates still decide whether random bots
talk at all, so `Talkative` on a server with speech switched off changes nothing.

Names are checked twice, for the reason `Engine::addStrategy` gives: it ignores an unknown one without
a word, so a typo would be a silent no-op. A malformed profile is dropped with an error when the
pools load, and a `+name` the bot does not actually have is reported once, the first time a mercenary
draws it — one mistake shared by every mercenary, not one line per login. The offline check
(`scripts/mercenaries/check_mercenaries.py`) reads the Strategy contexts only — the base, class, raid and dungeon
`Strategy` contexts of the playerbots tree — because a name is a dial only if `GetStrategy` resolves
it: a trigger, action or value of the same name fails that check, and would have been dropped without
a word at runtime.

The picker row names the pair it is offering. Vanity below does not, because it does not exist yet at
that point.

### Where the traits land

On a mercenary's first build the traits land on the role defaults: `ResetStrategies` puts
`tank face` back on a tank, `behind` back on melee dps and `save mana` back on a healer, and the
mercenary's own build calls it too, to score gear against the pinned spec. The profiles are therefore
applied at the *end* of `MercenaryMgr::ApplyMercenary`, the one path every mercenary login passes through: after the
build and after the last strategy rebuild. A trait applied earlier in the build would be gone before
the mercenary ever fought.

From the second login that engine is no longer the role defaults. playerbots saves the strategy
list at logout and replays it on login (`PlayerbotMgr.cpp:572-574` → `PlayerbotRepository::Load`,
which clears the combat state and re-applies the saved string), so the trait lands on last session's
list carrying last session's trait. `MercenaryPersonality::Apply` therefore draws both profiles itself
and, through `ApplyPool`, undoes every dial that another profile of the *same pool* names and the
chosen one does not, before applying the chosen dials. Without that inverse pass, editing a pool
would never reach an already-hired mercenary: its stored list would keep the old trait for good.

The limit is worth knowing: a dial that is deleted from *every* profile of a pool is no longer named
by the pool, so nothing undoes it. It survives until the mercenary is re-hired or its stored strategy list
is cleared.

### What they say

`Mercenary.Voice` decides how a mercenary behaves between fights. `Mercenary.VoiceLine.<label>` decides what it
actually says, and the label is the voice it drew, so a line block belongs to a voice rather than to
a spec or a class.

A value is `event: text` chunks separated by `|`, and the events are `kill`, `death` and `dismiss` —
the three moments the module sees for itself. `MercenaryPersonality::Load` enumerates the keys the conf
defines with `GetKeysByString` rather than probing a fixed set, so a voice with no line block is
silent rather than an error. A block whose label is not in `Mercenary.Voice`, an event outside those three,
and an empty text are each logged and dropped at load. Text may not contain a `|`: the conf format
splits on it, so a line that needs one is not expressible.

The line is drawn from the `(owner, mercenary)` seed salted with the event — the same seed as the mercenary's
level, spec and temperament. A mercenary therefore says the same thing at the same moment every time, and
its death line is not its kill line again. The global RNG is never consulted: a hundred other things
move it, and the draw has to be reproducible from the two guids alone.

`MercenaryPersonality::SayLine` resolves the mercenary's voice and speaks through `bot->Say`, in the mercenary's own
faction language (`LANG_COMMON` for Alliance, `LANG_ORCISH` for Horde) — the same choice playerbots'
own say action makes (`SayAction.cpp:139`), so the other faction does not read a mercenary's line as
universal speech. Two scalars pace it:

- `Mercenary.VoiceKillChancePercent` (default 10) applies to kill lines only: `urand(1, 100)` above the
  chance and the mercenary says nothing, so `0` never speaks and `100` always does. A death or a farewell
  is rare enough to be said every time a line exists.
- `Mercenary.VoiceCooldownSeconds` (default 120) is per mercenary and per event, so a mercenary pulled into a fast
  fight cannot repeat one line and its kill line does not silence its farewell. The elapsed time is an
  unsigned subtraction, so the cooldown survives the millisecond counter wrapping.

The three call sites are `OnPlayerCreatureKill` (a mercenary landed the kill, event `kill`),
`OnPlayerJustDied` (event `death`, said before the mercenary is released — the last moment it is a player
in the world) and `MercenaryMgr::Dismiss` (event `dismiss`, said before the mercenary is released from the
party and its AI is put back to the defaults). Only a mercenary speaks: a real player's kills are the player's to narrate. The dial and the lines
are independent, so `Quiet` keeps its `death` line and says nothing on kills.

## What they ride

playerbots rolls a mercenary's mount and pet during the build, so neither is known before the mercenary exists
— it is not drawn from the seed, it is whatever the build rolled. The module therefore reads both
back after the build and records them on the roster row, `mount_spell` and `pet_name`, and the party
row draws them from there (`rides Black Stallion, with Wolf`): a mercenary in that list may be offline, so
there is no object to ask. A mercenary too low for a mount records 0, and an empty `pet_name` means no pet
— the row then says nothing rather than inventing one.

The recorded mount is the *fastest* one the mercenary owns, ranked by the largest mount-speed aura value
on the spell and tie-broken by the lowest spell id (`MercenaryMgr::FindMountSpell` with `MountSpeed`).
`PlayerbotFactory::InitMounts` learns one mount per type — slow, fast, flying slow, flying fast — so
a mercenary owns several, and the spell map has no order: taking the first hit would name whichever mount
the hash table happened to yield, which can change when the table rehashes and would rewrite the row
on every login.

They are deliberately not on the offer row. Before hiring there is nothing to promise, and a row
that promised a mount would be guessing at what the build will roll.

## A mercenary is what you hired

A mercenary does not level with its owner. It is pinned to the level it was offered at, and the pin is
enforced two ways:

- **No XP.** With `Mercenary.GainXP = 0` (the default) the mercenary carries the core's
  `PLAYER_FLAGS_NO_XP_GAIN` player flag. `Player::GiveXP` checks it before anything else, and every
  XP source in the core funnels through that one call — kill credit (`KillRewarder.cpp:185`), quests
  (`PlayerQuest.cpp:773`), exploration (`Player.cpp:6000`) and battlegrounds (`Player.cpp:6407`) —
  so there is no path around it. The flag lives on the character and is saved with it.
- **A level pin.** playerbots rebuilds a type-2 bot at its master's exact level on login when the gap
  is more than three (`PlayerbotMgr.cpp:640`), so the module applies the pin *after* that pass: the
  login drain runs on the world thread from `WorldScript::OnUpdate`, later than the bot's own login
  hook. A mercenary the snap moved is rebuilt at the level recorded in `mercenary_roster.target_level`.

`Mercenary.GainXP = 1` turns the whole thing off: the mercenary levels in the party, the roster follows its
level instead of holding it, and exchanging becomes a choice rather than something progression
forces.

So as the player levels, a mercenary falls behind by design. That is what the roster is for: the inn is
where you exchange it. A mercenary more than `Mercenary.LevelWindow` levels behind is marked `fallen behind` in
the party row, and hiring a level-appropriate replacement costs a fee — the same fee whether you
pick a new face or the same one, because taking the same mercenary on at a new level is a new build with
new gear. Re-hiring at the level it is already standing at stays free.

## The hire fee

The **baseline** is the player's own level cubed, in copper (`Mercenary.HireFeePercent`, default 100):
that is what a mercenary geared exactly like the player costs, and each mercenary already in the party adds
that much again (`Mercenary.HireFeeHeldPercent`, default 100 — so the second mercenary is twice the price).
Level cubed is calibrated against this server's own money supply, the loot-bag table in
`scripts/loot-bags/gen_loot_bags.py`: 80s at level 20, 2g 70s at 30, 6g 40s at 40, 21g 60s at 60,
51g 20s at 80 — ten to twenty minutes of ordinary farming at every level that matters, so the work
asked for stays constant instead of evaporating at 80 or being impossible at 10.

The **gear ratio** is what moves a mercenary off the baseline. It is the mercenary's strength in percent of the
player's gear score, and it is both the price multiplier and the ceiling the equipment pass is held
to (`GetMixedGearScore(owner) * ratio / 100`, per item). It is drawn per mercenary from the same seed as
its level and spec: triangular, with its peak exactly at 100, over
`[Mercenary.GearFloorPercent, Mercenary.GearCapPercent]` (defaults 85 and 120). So a mercenary geared like the player
costs the baseline, one a seventh weaker costs six sevenths of it, one a fifth stronger costs a fifth
more, and it really does arrive in that gear — the cap is a per-item score ceiling, and
playerbots picks from the ten levels below the mercenary at the best quality it can find, so the cap is
what decides which candidates pass.

The result is a band that does not move with level: a draw costs between 0.85x and 1.2x the baseline,
whatever the player's level, with a median exactly at the baseline and about two thirds of the mercenaries
within ±10% of it. The mercenary's own level is deliberately not in the price — inside the level window it
moves power less than the gear does, and pricing it made a level-20 draw twice as wide as a level-80
one.

The picker row says which way each mercenary went — `+20% gear`, `-11% gear` — beside the price. Gear score
itself stays invisible, as it is in the vanilla client, and the price is the number the player acts
on.

The price is on the picker row and in a confirmation box. The charge itself happens inside
`MercenaryMgr::Recruit`, after every check has passed, and not through the gossip box's money: the core
deducts box money *after* the script hook and unconditionally, so a recruit refused for a full party
would still be paid for, and an empty purse would still hire. A mercenary this owner has already paid for
at the level it is standing at is free to call back (the roster's `paid` column), so dismissing and
re-hiring to rearrange a party costs nothing. A hire at a *new* level is a new fee: the fee buys a
companion at that level, and a mercenary you have outgrown is a different companion.

## The mercenary page

A party row opens that mercenary's page, and dismissal lives there with everything else a mercenary can be
told to do, because the offers page has no rows to spare: the gossip packet carries at most sixteen
rows (`src/server/game/Entities/Creature/GossipDef.cpp:199-201`) and the server aborts on a 33rd
(`:43`), while the offers page is already at twelve offers plus two party rows plus two navigation
rows with two mercenaries. One page per mercenary has six rows and does not grow with the party.

The page names the mercenary on every row that acts on it, because the gossip title does not: a page of
bare "follow me" rows would be indistinguishable from the same page for the other companion. The
rows are retrain (with the level it would reach and its fee), follow me, break off, restock and
repair (with the fee), dismiss and back. The two orders are recall orders only: how a mercenary
engages is its temperament's business, so there is no "hold here" and no "attack my target" row to
fight the manner it was hired with. Back returns to the offers page the
player came from at the same page index — the page keeps the offers page's cursor untouched while it
is open — and a dismissal lands there too, because the mercenary the page was about is no longer in the
party. A menu that outlived the party it was drawn for is re-checked against the live roster on the
click, so a stale row goes back to the offers page instead of acting on a guid it no longer knows.

**What a dismissal does.** The mercenary leaves the party and stops being one at once. `ReleaseMercenary`
takes it out of the group, clears the playerbots master and rebuilds the engines on the default
strategies: the group and the master are the two things that keep a bot at someone's heels
(`PlayerbotAI::UpdateAIGroupMaster` re-derives the master from the group on every pass), and either one
left behind is enough for a dismissed mercenary to corpse-run and then walk back to the player who sacked
it. It then plays on as an ordinary bot for `Mercenary.DismissGraceSeconds` (default 300, `0` logs it out
on the spot) and leaves the server at the end of it, so the dismissal reads as walking away rather than a
despawn; re-recruiting it inside that window cancels the timer. The roster row is kept, so a mercenary
that comes back is the same character, with its gear, its spec and the affinity it earned.

**What a group removal does.** A mercenary removed through the native kick or leave path ends its
contract instead of remaining online as an ordinary bot. `GroupScript::OnRemoveMember` calls
`MercenaryMgr::HandleGroupRemoved`, which marks the roster row released, clears the playerbots master
and AI through `ReleaseMercenary`, and queues the logout for the next world update. The hook does not
log out inline because it runs inside `Group::RemoveMember`.

**What a death does.** A mercenary dies where it stands, says its death line, and the contract ends
with it. `MercenaryMgr::HandleMercenaryDeath` marks the roster row released and unbuilt, releases the
mercenary from the group, its master and the mercenary AI exactly as a dismissal does, and queues the
logout for the next world update. The logout is deferred rather than done in the hook because
`OnPlayerJustDied` runs inside `Player::Kill`: the rest of the death sequence and every other death
hook still hold that `Player`, and `LogoutPlayerBot` deletes the object.

The mercenary leaves nothing behind by itself - mod-survivor strips a bot's gear into the remains
container it summons at the death spot, the same container a Survivor's own death leaves, so the gear
of a fallen mercenary is there for whoever plays the ruleset to find (any Survivor-flagged character may
open any container, whoever the death was). That is why the row loses its built flag too: the gear it
died in is not on the character any more, so the next hire rebuilds it instead of handing the player a
naked companion. The roster keeps the face, its spec, its temperament and its affinity, and the paid
level is unchanged, so calling the same mercenary back costs nothing. With `Survivor.ApplyToBots` off
there is no container, and the mercenary is simply gone with its gear.

The action code carries both the mercenary and the verb, `1300 + party_row * 10 + verb`, because the page
is one mercenary rather than a position on a list; `Mercenary.MaxMercenaries` is clamped to four, so the whole range
is `1300..1339`. The two rows that spend money (retrain and restock) and the one that ends the
contract (dismiss) carry a confirmation box, and every box carries zero money: the charge happens
inside `MercenaryMgr` after its own checks, for the reason "The hire fee" gives. An order can be given
again, so the order rows ask nothing.

**Orders.** `MercenaryMgr::Order` forwards one verb through
`PlayerbotAI::HandleCommand(CHAT_MSG_WHISPER, verb, *player)` (`PlayerbotAI.h:638`) — the same entry
point a whisper from the owner reaches, with the owner as the sender, so playerbots' own
sender-is-owner check passes exactly as it does for a whisper. The verbs are playerbots' own whisper
vocabulary (`ChatCommandHandlerStrategy.cpp`): `follow`, `stay`, `attack` and `flee`. The page has
rows for `follow`, `stay` and `attack`; `Order` accepts all four, and refuses anything else rather
than passing it on — the string would otherwise be a second way into playerbots' command parser, and
one nobody reviewed.

Each order answers with the mercenary's name and what it did — "<name> falls in behind you.", "<name>
holds here.", "<name> takes your target.", "<name> breaks off." Every verb is legal in combat:
`stay` and `follow` are wanted exactly when a fight starts. A mercenary that is not in the world is told
so and nothing is queued, because an order is a moment, not a state.

## Upkeep: repair and restock

Repair and restock is one row and one price: the mercenary's gear comes back at full durability and the
supplies the factory would have given it are replaced. The order matters.

1. `DurabilityRepairAll(false, 1.0f, false)` puts every equipped item at full durability.
2. Every carried item in the item categories the factory replenishes is destroyed:
   `ITEM_CLASS_CONSUMABLE` with subclass potion, elixir, flask or food, plus `ITEM_CLASS_REAGENT`
   and `ITEM_CLASS_PROJECTILE`, over the backpack (`INVENTORY_SLOT_ITEM_START..END`) and every
   equipped bag (`INVENTORY_SLOT_BAG_START..END`, `Bag::GetBagSize`).
3. `PlayerbotFactory` at the mercenary's level runs `InitFood`, `InitPotions`, `InitReagents` and
   `InitAmmo`.

The purge is what makes the action idempotent. `InitFood` stores two stacks per food category per
call and `InitPotions` does the same, and both append; run on a mercenary that still carries its
supplies, the init alone would hand it a second copy of everything and slowly fill its bags. Purging
first means restocking twice in a row leaves the same food count, not double. Only the categories the
factory replenishes are cleared — containers, gear, quest items, glyphs and trade goods are untouched
— so a bag full of gear the player handed over keeps the gear and simply gets less back.

The fee is `Mercenary.ResupplyFeePercent` (default 100) of `player_level^2 * 10` copper: 40s at 20,
6g 40s at 80. It is charged to the player, checked before anything is touched, and refused when
unaffordable. A square rather than the hire's cube, because upkeep is paid many times over a level
and has to stay a small fraction of what the player earns at that level; `0` makes every restock
free. The action is allowed in combat — a wipe is when a restock is needed — and refused when the
module is off, when the mercenary is not this player's recruited mercenary, when it is not in the world, and
when it is dead.

## Retraining

A mercenary is pinned to the level it was hired at, and the deck deals only part of the pool per cycle,
so a companion the player has outgrown may not come round again for hours while its party slot stays
spent. Retraining keeps the *same character* — name, spec, temperament, voice, affinity — and
rebuilds it at the level it would be offered at now.

`MercenaryMgr::OfferFor` builds the offer the roster row would get at the player's current level: the same
bot, the level re-derived through `DeriveLevel`, the row's spec pinned back over the seed's draw
(with the name, the role and the temperament re-derived from the pinned spec, so the offer describes
one character rather than a blend of two), and the gear ratio from the
roster's base ratio. `Retrain` charges `HireFee` for that offer — the fee of hiring this mercenary at the
new level, gear ratio and held-party multiplier included — and refuses when the player cannot afford
it. It also refuses while the player is in combat.

Then it sets `target_level`, clears `built`, records `paid` when money moved, writes the row and
calls `ApplyMercenary` inline: the mercenary is in the world, so the build does not go through the login queue.
What the build replaces is what a re-hire at that level replaces — the equipped gear is destroyed and
built again for the new level. What the mercenary carries in its bags is not touched, so gear handed over
in a trade and never equipped survives, and the result message says so: "What it carries in its bags
is untouched; what it wears is replaced for the new level."

A mercenary already at the level the offer names is refused — "<name> is already trained for level N." —
and the row is drawn anyway: a row that appeared and disappeared under a menu sent a moment earlier
is worse than an honest refusal.

## Affinity

Everything else about a mercenary is fixed at hire time. Affinity is the one counter that moves with
play: a per-(owner, mercenary) point total in the roster's `affinity` column, credited on every kill and
every completed quest to **every recruited mercenary of that owner** — the mercenaries are the party, so they
bond together. A kill counts whether the owner or a mercenary landed it: `OnPlayerCreatureKill` resolves a
mercenary killer back to its owner, and `OnPlayerCreatureKillCredit` fires for the credited player of a
group kill, so a killing blow by a grouped mercenary credits the owner twice. That is deliberate —
affinity is a participation counter, not a score, and the bookkeeping to recognise the duplicate
would cost more than the step it saves. Quest completion comes from `OnPlayerCompleteQuest`, which
only ever fires for a real player's own turn-in.

Points are counted in whole steps of `Mercenary.AffinityStep` (default 100), and a step has one
effect: **it arrives better geared at its next build.** `ApplyMercenary` adds one
`Mercenary.AffinityGearPercent` (default 5) per step to the gear-score ceiling, capped at
`Mercenary.GearCapPercent`. The hire fee keeps the base ratio, so a veteran mercenary is geared
better than its price suggests — the reward for keeping it, not a tax on the player who does.

The step count is clamped to `Mercenary.AffinityMaxSteps` (default 2), because a bond that ran past
its own denominator would be buying nothing. That clamp is also the `M` in `bonded N/M` on the party
row and on the retrain row: the most any mercenary could earn.
A mercenary that has earned nothing keeps a bare row, since the suffix is a reward rather than a
baseline.

The write is the one thing affinity is careful about. Rows move in memory on every award and the
database is written only when the step count changes, because this runs once per kill on the world
thread and a kill must not cost a write. Points inside the current step are lost on a crash and
persisted by the next build, login or step. `Mercenary.AffinityEnabled = 0` freezes the counters and
makes the feature inert; nothing is deleted.

## The party cap

`Mercenary.MaxMercenaries` (default 2) counts **mercenaries**, not group members. The installer sets
`Playerbots.AddClassCommand = 0`, which makes `.playerbots bot addclass` GM-only, so the innkeeper
line is the only doorway to a pool mercenary. The picker therefore reads the pool itself — the type-2
accounts in `playerbots_account_type`, joined to `characters` — instead of
`sRandomPlayerbotMgr.addclassCache`, which is only filled when that command is on. Strangers met in the world are ordinary random bots, are not
counted, and are still the way to fill a five-player group — deliberately.

## Loot

Mercenaries never compete. The installer sets `Playerbots.LootNeedRollLevel = 0` (a bot's NEED becomes
PASS), `Playerbots.LootGreedRollLevel = 0` (GREED becomes PASS) and `Playerbots.FreeMethodLoot = 0`
(bots leave free-for-all corpses alone), so the player takes every drop under any loot method.

## How it works

| Piece | Where |
|---|---|
| Roster schema, I/O, offers, recruit/dismiss, orders, restock, retrain, affinity, the gear pass | `src/MercenaryMgr.cpp` |
| Spec pinning | `src/MercenaryArchetype.cpp` |
| Temperament and voice pools, their lines, and applying them | `src/MercenaryPersonality.cpp` |
| The innkeeper line, the offers page and the mercenary page | `src/MercenaryInnkeeper.cpp` |
| Login queue, the affinity hooks and the kill and death lines | `src/MercenaryScripts.cpp` |
| Loader symbol `Addmod_mercenariesScripts` | `src/mercenary_loader.cpp` |

Two hooks carry the behaviour. `PlayerScript::OnPlayerLogin` only *marks* a mercenary;
`WorldScript::OnUpdate` applies its level and archetype once it is in the world, which is what puts
that work after playerbots' own login pass — the pass that would otherwise rebuild the mercenary at
its owner's level. Nothing gates what a mercenary may learn: the spellbook restriction is gone, so
the only thing the spec decides is its talents and the gear scored against them.

## Configuration

`conf/mod-mercenaries.conf.dist`: `Mercenary.Enable`, `Mercenary.MaxMercenaries`, `Mercenary.LevelWindow`, `Mercenary.GainXP`,
`Mercenary.DismissGraceSeconds`,
`Mercenary.HireFeePercent`, `Mercenary.HireFeeHeldPercent`, `Mercenary.GearFloorPercent`, `Mercenary.GearCapPercent`,
`Mercenary.ResupplyFeePercent`, `Mercenary.OfferedPerPage`, `Mercenary.FeaturedMin`/`FeaturedMax`,
`Mercenary.PoolRefreshMinMinutes`/`PoolRefreshMaxMinutes`, `Mercenary.Debug`, the affinity scalars
`Mercenary.AffinityEnabled`, `Mercenary.AffinityKillPoints`, `Mercenary.AffinityQuestPoints`, `Mercenary.AffinityStep`,
`Mercenary.AffinityGearPercent` and `Mercenary.AffinityMaxSteps`, the voice scalars `Mercenary.VoiceKillChancePercent` and
`Mercenary.VoiceCooldownSeconds`, one `Mercenary.Voice` pool and one `Mercenary.VoiceLine.<label>` pool per voice,
and one `Mercenary.Temperament.<class>.<spec_no>` pool per spec. The shipped values are
`Mercenary.ResupplyFeePercent = 100`, `Mercenary.AffinityEnabled = 1`, `Mercenary.AffinityKillPoints = 10`,
`Mercenary.AffinityQuestPoints = 25`, `Mercenary.AffinityStep = 100`, `Mercenary.AffinityGearPercent = 5`,
`Mercenary.AffinityMaxSteps = 2`,
`Mercenary.VoiceKillChancePercent = 10` and `Mercenary.VoiceCooldownSeconds = 120`. The two shipped line pools
match the two shipped voice labels:
`Mercenary.VoiceLine.Talkative = kill: Well fought! | kill: Next one, then. | kill: That is how it is done. | death: Avenge me, friend. | dismiss: Until next time.`
and `Mercenary.VoiceLine.Quiet = death: ... | dismiss: *nods*`. The spec table is read from the config
manager once at startup rather than at the first config load, because hook order between modules is not
guaranteed and this module's own conf may not have been parsed yet when that hook runs; a reload
rebuilds both tables.

The pool keys are where an upgrade shows. `scripts/thor-install.sh` copies the `.dist` only when the
live conf is missing, so an install made before a pool shipped would keep a conf with no
`Mercenary.Temperament.*` block at all and `MercenaryPersonality::Load` would have nothing to roll from. The
installer therefore back-fills them (`mercenary_append_missing_conf`): every shipped `Mercenary.Voice`,
`Mercenary.VoiceLine.<label>` and `Mercenary.Temperament.<cls>.<spec>` line
the live conf does not define is appended with its shipped value, under a comment saying so. It is
append-only — no existing value is rewritten, and a pool the admin trimmed is left alone — and
idempotent: the second run appends nothing.

## The pool and the featured draw

The pool is every offline character on a type-2 AddClass account — about 150 with the installer's
`Playerbots.AddClassAccountPoolSize = 15`, both teams, every class. The module re-reads it at
startup, on a random 40-60 minute timer, and on demand if it is still empty (a boot can finish
before playerbots has created the pool characters).

Each player gets a **selection**: a random count in `[FeaturedMin, FeaturedMax]` (10-15) of the
pool, restricted to the player's team and to candidates that are neither in the party nor online. It
is dealt the first time the player opens the picker after a pool refresh or a server restart, and
kept from then on — opening the picker again, at any innkeeper, shows the same mercenaries at the same spec
until the pool is re-read. Recruiting one takes it out of the selection for good; dismissing it does
not put it back.

It **deals rather than samples**: `MercenaryMgr::SelectionFor` keeps a per-player deck — the eligible pool
in a shuffled order, with a cursor — and takes the selection off the top when it is dealt. No face
comes round again until the deck has been dealt out; a pool refresh reshuffles it.

Two rules keep cycles from blurring together. A selection never straddles a reshuffle — if the deck
cannot cover the whole selection it is reshuffled first, and the tail it skips goes back into the
next shuffle. And the faces of the previous selection are dealt *last* in a new order, so the one
moment a repeat could land in the very next selection does not. A dealt counter that has stopped
being a candidate (recruited, logged in, dropped by a refresh) is skipped when it comes up, so the
deck heals itself.

On a pool of ~75 eligible characters that is a face coming back after about six pool cycles.

The selection is the crowd, not the numbers: the rows are rebuilt from it on every open, so level,
gear ratio and hire fee follow the player's own level. Spec, temperament and voice stay a pure
function of the two guids, so a face you have seen keeps them whenever it comes back.

## Why there is no SQL

The line is two `AllCreatureScript` gossip hooks (`CanCreatureGossipHello`, `CanCreatureGossipSelect`)
gated on `UNIT_NPC_FLAG_INNKEEPER`,
so it needs no template row, no spawn and no `ScriptName`: it exists wherever an innkeeper does, and
nowhere else. A named `CreatureScript` cannot serve it: those are database-bound, so the manager looks
the name up in `script_name` and registers nothing when there is no row, and gossip is dispatched by
the creature's own script id, which for an innkeeper is the core's `npc_innkeeper`. The roster
table is created in code for the reason in item 1 above. The module ships no `data/sql` tree at all.
