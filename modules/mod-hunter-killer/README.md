# mod-hunter-killer

Random open-world pseudo-PvP hunts. A real player is warned **"You are being hunted."**, force-flagged for PvP, and pursued by opposite-faction Playerbot hunters created on demand.

## How it runs

- `WorldScript::OnUpdate` rolls each eligible real player every `HunterKiller.CheckIntervalSec`. Eligible means alive, out of combat, at or above `HunterKiller.MinTargetLevel` (default 20), in the open world, not in a battleground/arena/dungeon, not in a Playerbots PvP-prohibited zone/area, and not already hunting or on cooldown.
- A hunt creates one hunter per online group member on the same map/instance, including mercenary bots, capped by `HunterKiller.MaxHunters`.
- Each hunter is a disposable character on a dedicated `hkbot` account pool. The module chooses an opposite-faction race and a valid class, saves the character, and logs it in through `RandomPlayerbotMgr::AddPlayerBot`.
- On login, `PlayerbotFactory::Randomize` sets the hunter to `target level + 3` (capped at 80) and gears it around the target's average equipped item level ±25%. At hunter levels 60/70/80 the equipment pass instead draws from `mod_hunter_killer_raid_item`, generated from the pinned core's raid loot tables for all raid tiers available at that level.
- When a hunter is defeated, `HunterKiller.VeteranStoreChancePercent` determines whether its profile is stored in `character_hunter_killer_veteran` for that target character. Stored veterans keep their name, race, class, gender and team, and return on a later hunt for the same target with a gear-score bonus based on their training rank. A veteran that dies and fails the storage roll is removed; one that survives a hunt remains stored.
- The world thread (`WorldScript::OnUpdate`) owns all cross-map and lifecycle work: waiting for character inserts, building the bot, teleporting it to a collision-checked point 200-260 yards from the target in any direction (so the hunter has to close the distance), force-flagging PvP, and logging out/deleting it. The persistent `PLAYER_FLAGS_IN_PVP` flag and `UNIT_BYTE2_FLAG_PVP` are both set and reasserted, so the flag survives the teleport acknowledgement and zone update. `AllMapScript::OnMapUpdate` only keeps `MoveChase(target, 4.0f)` active for a hunter already on the target's map and instance until Playerbot's `pvp`/combat AI engages; it runs after `Player::Update` and the Playerbot AI tick.
- A dead hunter is handled by `mod-survivor` (`Survivor.BotDropContainer = 1`), which creates the no-mail loot container. `mod-hunter-killer` queues cleanup; the next world update logs the bot out, calls `Survivor::ForgetPendingBotGear`, and deletes the disposable character. A pending Playerbot login is given a bounded grace period before deletion so the asynchronous login callback cannot resurrect an orphan.
- The hunt ends when all hunters die, the target dies, the target logs out or changes map/instance, or `HunterKiller.HuntTimeoutMinutes` expires. When a hunter kills the target, it stays for a short victory emote (random spit, fart, sit/stand on the corpse, or salute) before the deferred logout/deletion removes it. The target keeps the natural PvP timer.
- Only Survivor-flagged characters can open the hunter's container, matching the rest of `mod-survivor` and giving players a reason to opt into Survivor mode.

## Configuration

The shipped file is `conf/mod-hunter-killer.conf.dist`; the live file is `etc/modules/mod-hunter-killer.conf`.

| Key | Default | Meaning |
|---|---:|---|
| `HunterKiller.Enable` | 1 | master switch |
| `HunterKiller.CheckIntervalSec` | 60 | random check interval per eligible player |
| `HunterKiller.ChancePercent` | 5 | chance per check; 0 leaves GM starts only |
| `HunterKiller.CooldownMinutes` | 30 | per-player cooldown after a hunt ends |
| `HunterKiller.MaxHunters` | 5 | cap on hunters in one hunt |
| `HunterKiller.MinTargetLevel` | 20 | minimum target level for random hunts; 0 disables the minimum |
| `HunterKiller.LevelOffset` | 3 | hunter level above target, capped at 80 |
| `HunterKiller.GearVariancePercent` | 25 | non-raid average item-level variance |
| `HunterKiller.VeteranEnable` | 1 | store defeated hunters as veterans and return them later |
| `HunterKiller.VeteranStoreChancePercent` | 25 | chance per defeated hunter to store its veteran profile |
| `HunterKiller.VeteranGearBonusPercent` | 10 | gear-score bonus per veteran training rank |
| `HunterKiller.VeteranMaxRank` | 5 | maximum veteran training rank |
| `HunterKiller.VeteranMaxPerTarget` | 5 | maximum stored veteran profiles per target |
| `HunterKiller.HuntTimeoutMinutes` | 15 | maximum hunt duration |
| `HunterKiller.AccountPoolSize` | 4 | dedicated hunter accounts (10 character slots each) |
| `HunterKiller.AccountPrefix` | `hkbot` | login-account prefix |
| `HunterKiller.AccountPassword` | `hunterkiller` | password used when provisioning a missing account |
| `HunterKiller.Debug` | 0 | debug logging |

## Commands

- `.hunterkiller start` — GM: start a hunt on the command player immediately.
- `.hunterkiller stop` — GM: end active hunts; hunters are cleaned up on the next map update.
- `.hunterkiller status` — show active hunts.

## Dependencies

- `mod-playerbots` — bot login, AI, `PlayerbotFactory`, and the `pvp` strategy.
- `mod-survivor` — `Survivor.BotDropContainer = 1` leaves the bot's gear in a no-mail container; `Survivor::ForgetPendingBotGear` clears the deferred re-gear queue for a deleted hunter.
- Character DB: `character_hunter_killer_veteran` is created by `mod-hunter-killer` at startup; no module SQL update is required.
- Module SQL: `data/sql/world/base/hunter_killer_10_raid_items.sql`, generated by `scripts/hunter-killer/gen_hunter_killer.py --core ../azerothcore-wotlk`. `--check` is run by `module-checks.yml`.

## Verification boundary

Offline checks cover C++ syntax, module wiring, SQL generation, and config/installer surfaces. Live acceptance still needs a running server with Playerbots and a real client: confirm the warning and PvP flag, the 200-260 yard full-circle spawn, pursuit, combat, the victory emote before cleanup, Survivor container creation, deferred bot logout, character deletion, veteran storage, and a stored veteran returning with a higher gear score on a later hunt.
