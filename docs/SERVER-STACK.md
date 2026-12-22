# The server half: AzerothCore + playerbots on the Thor

Companion to [`LAUNCHER-HOSTING-DESIGN.md`](LAUNCHER-HOSTING-DESIGN.md). This document covers the server stack itself: what the Dad's MMO Lab flow builds and runs, how each piece maps to an on-device deployment, and what must be measured on hardware rather than assumed.

Confidence: **[V]** verified here from source, artifact or API, **[R]** reported, **[I]** inference.

---

## 1. Stack and pins

| Piece | Value | Evidence |
|---|---|---|
| Core | `github.com/mod-playerbots/azerothcore-wotlk`, branch **`Playerbot`** — the guide clones branch HEAD with **no commit pin**; inspection checkout was `8a4e76e` | `install-wow-wotlk.sh:1133-1136` [R]; at `8a4e76e` [V] |
| Bots | `github.com/mod-playerbots/mod-playerbots`, branch `master`, `--depth 1`, cloned into `<core>/modules/mod-playerbots` | `install-wow-wotlk.sh:1143-1163` [R]; at `d750b4b` [V] |
| Server data | `wowgaming/client-data` release **`v20.0`**, `Data.zip` = 1,196,168,257 B, sha256 `a3d4df635ae6c2c8f08052c32a79e0f806955150ad36b014a823dd08a32a4610`, unpacked into the data dir with a `data-version` stamp | `apps/installer/includes/functions.sh:156-185` [V] |
| Database (guide) | service `ac-database` running `mysql:8.4`, plus a separate `ac-db-import` service | `docker-compose.yml:9-11,27-29` [V] |
| Ports | 3306 DB, 3724 auth, 8085 world, 7878 SOAP (SOAP disabled by default) | `docker-compose.yml:8-160`, `worldserver.conf.dist:100` [V] |
| Build flags (guide) | `-G Ninja -DAPPS_BUILD=all -DTOOLS_BUILD=all -DSCRIPTS=static -DMODULES=static -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBoost_USE_STATIC_LIBS=ON`, clang + ccache | `apps/docker/Dockerfile`, guide §"What Happens During Install" [R] |

The core contains no Android-specific code and no `AC_PLATFORM_ANDROID` member (`AC_PLATFORM` only distinguishes Windows at `Config.cpp:708`, `Define.h:36-41`); the only `__ANDROID__` guards are upstream gSOAP portability fallbacks in `deps/gsoap/stdsoap2.{cpp,h}` [V]. There is also **no Linux aarch64 job in upstream CI** — the ubuntu matrices are x64 and `windows_build.yml` is x64 — although `macos_build.yml:28` runs on `macos-14` (Apple silicon), so arm64 compilation is exercised for macOS only, and no aarch64 Linux binary is published anywhere [V]. The aarch64 Linux binaries are ours to produce.

## 2. Where the server can live

| | Shape | Database | Assessment |
|---|---|---|---|
| **A1** | **Ubuntu arm64 rootfs under proot** (Termux + `proot-distro`, or a bundled rootfs in an app) with the distro's `mysql-server-8.0` (8.0.46 has arm64) and AzerothCore built for aarch64 | real MySQL 8 from the distro | **Closest to the guide**; avoids the MariaDB/MySQL-8 friction below; cost is proot's syscall overhead on a server [I] |
| **A2** | Termux-native: bionic `mariadb` package + AzerothCore built with the Android/NDK toolchain | MariaDB 11.x | No proot, native speed. The core's configure step requires a MySQL **client** ≥ 8.0 (`FindMySQL.cmake:54,63-64`), but that comparison is **numeric**, so MariaDB `10.x`/`11.x` sorts *above* `8.0` and passes — a patch is only needed if `mysql_config --version` prints a string that sorts lower (e.g. a `5.5.5-…` compatibility prefix). Unverified either way until a Termux build is attempted [I] |
| **B** | Inside the Thor WoW launcher app | any of the above | Needs the new platform subsystem described in the launcher design §4: no foreground service, one shared rootfs, UID-wide process sweeps [V] |
| **C** | Windows x64 server inside the launcher's existing Wine container | emulated MySQL | **No official prebuilt binaries**: upstream `azerothcore/azerothcore-wotlk` releases carry 0 assets and `mod-playerbots/*` has no releases at all; its Windows CI uploads no artifacts [V]. Community x64 zips exist (e.g. `onur/mod-playerbots-portable` v0.3.4, 352.8 MB, bundling a portable MySQL 8.0 and a `startup.exe` supervisor; forum repacks are login-gated) [R] — all x64, so the whole server *plus* its database would run under x86-64 emulation on a 16 GB handheld |
| **D** | Build the **SQLite-backed** AzerothCore fork instead of the MySQL one (`LonelyIceProject/azerothcore-wotlk`, described as "AzerothCore (Playerbot branch) with a SQLite backend, shared-library build and runtime plugins", GPL-2.0, publishes `linux-x64` and `windows-x64` bundles) | SQLite file | Removes `mysqld` entirely — the single hardest piece to host on Android — turning the server into one process plus a database file. **Unvetted**: single-maintainer fork, no independent reports, and its playerbots port has to be checked before relying on it [R] |

Recommendation: **A1** (or A2 if proot proves troublesome) for the first working stack, with **D** tracked as a possible much simpler long-term shape.

## 3. Server data: no client needed

The guide never extracts maps: the installer downloads prebuilt `dbc/`, `maps/`, `vmaps/` and `mmaps/` from `wowgaming/client-data` v20.0 (1.19 GB) and unpacks them into the data dir [V]. Consequences:

- The **server half needs no WoW client at all**; the client is only needed to play.
- The download is *stock* 3.3.5a data. That is correct for a stock core; a core with custom DBC rows would need its own tables (out of scope here).
- `Data.zip` is a plain archive: an app or script can download, verify the sha256 above, and unpack it without Docker.

## 4. Database

- Schemas: `acore_auth`, `acore_world`, `acore_characters` (+ `acore_playerbots` for the module) [V].
- Update policy: `Updates.EnableDatabases = 7` (world) and `1` (auth) [V]; the Docker flow turns in-server updates off and lets a dedicated `db-import` service populate first [R].
- Bootstrap order: empty schemas → import/populate base data → start authserver and worldserver.
- On arm64 use the distro package (`mysql-server-8.0` 8.0.46 arm64 exists); MySQL's own APT repo ships only amd64/i386 [V].
- Keep the DB off the SD card if the Thor's internal storage is available: InnoDB on a slow card plus the phantom-killer risk is a bad combination [I].

## 5. First run, realm pin, accounts

| Step | Value |
|---|---|
| Realm pin for on-device play | `UPDATE acore_auth.realmlist SET address='127.0.0.1', localAddress='127.0.0.1' WHERE id=1;` [R] |
| Admin account | `account create <NAME> <PASS>` then `account set gmlevel <NAME> 3 -1`, typed into the worldserver console (`AC>`) [R] |
| Ready signal | the worldserver logs `ready...`; the guide allows up to 1800 s on the first boot (base data import) and its desktop launcher waits 900 s while polling every 5 s [R] |
| Client pointer | the stock 3.3.5a client honours `Data/<locale>/realmlist.wtf` (`set realmlist 127.0.0.1`), so no glue patching is needed for a stock core [R] |

## 6. Bots

Defaults shipped by the module (at `d750b4b`) [V]:

| Key | Value |
|---|---|
| `Playerbots.Enabled` | 1 |
| `Playerbots.RandomBotAutologin` | 1 |
| `Playerbots.MinRandomBots` / `MaxRandomBots` | 500 / 500 |
| `Playerbots.BotActiveAlone` | 10 |

**The guide's bot overrides are inert today.** AzerothCore maps environment variables to conf keys as `AC_` + the key uppercased with `_` separators (comment at `Config.cpp:371-374`, transform at `:375-432`, `GetEnvVarName` at `:435-438`, lookup at `:440-448`), the override only rewrites keys that were actually loaded, and the module renamed its keys from `AiPlayerbot.*` to `Playerbots.*` in commit `ed54b459` (2026-10-06) — whose own commit message says the old `AC_AI_PLAYERBOT_*` overrides "aren't read any more" and an unmigrated server falls "back to 500 random bots" [V]. So `AC_AI_PLAYERBOT_MIN_RANDOM_BOTS` (what the guide writes) matches no loaded key and the shipped 500/500 stands; the working names are `AC_PLAYERBOTS_MIN_RANDOM_BOTS`, `AC_PLAYERBOTS_MAX_RANDOM_BOTS`, `AC_PLAYERBOTS_RANDOM_BOT_AUTOLOGIN` [V]. The local `mod-playerbots` checkout contains no `AiPlayerbot` config key at all — the only remnant is a stale comment in `data/sql/playerbots/updates/2026_04_28_00_playerbots_bis_gear.sql:4` and the legacy `ai_playerbot_texts*` tables [V].

Also inconsistent in the guide: it targets 2000 bots while `PlayerLimit = 1000` (`worldserver.conf.dist:911`) bounds concurrent sessions; its own manager documents `PlayerLimit ≥ MaxRandomBots + 400` for city bots [R].

Thor sizing: start near 50 online bots restricted to the home maps, measure the worldserver tick and RSS, then scale. 500 is a desktop figure and the device also has to render the client [I].

## 7. Supervision on Android

What the guide does: start the containers, poll logs until `ready...`, wait for the game process to exit, then `docker compose down`, with a 3 h keep-alive fallback and a one-button launcher [R].

The portable shape is the pattern, not the code: start (DB → auth → world), poll for the readiness line, keep the process group alive, stop in reverse order, restart on crash. On Android that needs a foreground service with a notification (in an app) or `termux-wake-lock` plus a supervisor loop (Termux), because a cached background process is frozen or killed by the platform [V/I].

## 8. What transfers from the guide

| Portable (reimplement anywhere) | Docker- or host-specific (must be replaced) |
|---|---|
| Repo cloning + module placement, conf file writes (`env/dist/etc` → `<confdir>`), ALE/module/SQL management logic | Docker engine, `docker compose`/`buildx`, registry access, the `docker` group privilege change, `systemctl` |
| Client-data download + `data-version` stamping; db-import step; realm pin SQL; console account creation | `docker cp`/`docker exec`/`docker compose logs` as the control plane |
| Readiness polling, keep-alive and auto-shutdown behaviour, timeouts | Host package-manager installs and SELinux volume labels |
| Playerbots/AH-bot conf keys and the module's own defaults | The VM/container resource isolation (the Thor has one shared 16 GB budget) |

## 9. Gates to verify on hardware

- **G1** aarch64 build of core + module succeeds (no upstream arm64 CI exists): record the exact toolchain, flags and build time. **Passed 2026-10-19** (run 39297183319): `ubuntu-24.04-arm`, `RelWithDebInfo`, static Boost, `-k 0`; build + install 49 min; artifact 159 MiB with `lib/libmysqlclient.so.21` bundled and `$ORIGIN/../lib` on the binaries.
- **G2** the database daemon (MySQL 8 in a rootfs, or Termux MariaDB with the configure check patched) initialises, survives backgrounding, and recovers after a kill.
- **G3** authserver + worldserver reach `ready...` on device; a real 3.3.5a client logs in on `127.0.0.1` and the realm pin is visible.
- **G4** bot scaling: tick time and RSS at 50 / 150 / 300 online bots; confirm `PlayerLimit` headroom.
- **G5** crash/restart behaviour: kill the worldserver and confirm the supervisor brings it back without corrupting the DB.

## 10. Creature gear (`mod-creature-gear`)

The `mod-creature-gear` module lives in this repository under `modules/mod-creature-gear` and is compiled into the server artifact as one target of `libmodules.a` (`-DMODULES=static`); the generated `ModulesLoader.cpp` calls `Addmod_creature_gearScripts()` (`src/creature_gear_loader.cpp`). It makes humanoids visibly wear gear and drop it, in three independent halves.

| Half | What it does | Client data / patch | Config key | Evidence |
|---|---|---|---|---|
| A — worn weapons | per-spawn weapon / shield / ranged pools via `creature_equip_template` + `creature.equipment_id = -1` where the spawn has no alternate entry, and pool row 1 where it has one (a spawn's equipment id is shared by every entry it can become; pure SQL data); the module additionally re-rolls the pool on entry/respawn for creatures covered by its own dataset | none — pure data/logic | `CreatureGear.Weapons.RerollOnRespawn` | `CreatureGearMgr.cpp` (`CreatureGearWeaponScript::OnCreatureAddWorld`), `data/sql/world/base/creature_gear_{20_weapon_pools,40_spawn_equipment}.sql` [V] |
| B — drops | a creature can drop the gear it is wearing (its spawn point's worn weapon slots + its outfit variant's eleven entries), with chance / quality / level / bind-on-equip filters, and never as a second copy of an item the loot table already rolled for that corpse | none — pure server-side logic | `CreatureGear.Drop.*` | `CreatureGearDrop.cpp` [V] |
| C — appearance | the eleven armour display slots are shown over the mirror-image packet; the module answers `CMSG_GET_MIRRORIMAGE_DATA` itself, so no core helper is needed | none — stock display ids, no client patch | `CreatureGear.Appearance.Enable` | `CreatureGearAppearance.cpp` [V] |

`CreatureGear.Enable = 0` disables all three halves; `CreatureGear.Debug = 1` logs each injected drop / prepared outfit. Every key is read by the module's `WorldScript::OnAfterConfigLoad`, so a change takes effect on `.reload config` without a restart (`conf/mod-creature-gear.conf.dist`).

**Outfit storage.** Phases B and C read one row per creature entry from the world table `mod_creature_gear_outfit`: `CreatureID` primary key, appearance bytes `Race` / `Gender` / `Class` / `Skin` / `Face` / `HairStyle` / `HairColor` / `FacialHair` (0 = "derive at runtime"), and eleven `ItemEntry1..11` in `SMSG_MIRRORIMAGE_DATA` slot order. The module resolves each entry to an `ItemDisplayInfo` id from `item_template` at load. The generated dataset leaves the appearance columns 0, so race comes from the creature's own baked display and class from `creature_template.unit_class` (`CreatureGearMgr.cpp`; `creature_gear_10_schema.sql`) [V].

**Armour variants.** `mod_creature_gear_outfit_variant` (`CreatureID` + `Variant` primary key, then `Head` / `Chest` / `Legs` / `Feet` / `Hands`) overrides those five slots with one row per variant; the module picks `spawnId % variantCount` and uses that same pick for the creature's drop, so each spawn point of an entry shows and drops its own five pieces while the other six slots stay per entry. A creature without variant rows keeps the outfit row as its single set. The variant count is `armour_variants` in `scripts/creature-gear/gear.toml` (shipped: 4), and the appearance bytes are sampled per spawn on top of the chosen variant (`CreatureGearMgr.cpp`; `creature_gear_35_outfit_variants.sql`) [V].

**Class rules.** Candidate pools are built per class. `scripts/creature-gear/gear.toml` holds one `[classes.N]` table per ChrClasses id with the weapon subclasses the class may use (cross-checked against the client's own `SkillLine.dbc` / `SkillLineAbility.dbc`), its armour chain with the level gates for mail and plate, whether it may carry a shield, and its stat focus (`melee` / `caster` / `either`, the two groups being the melee- and spell-specific rating ids from the core's `ItemModType`). The generator applies those together with `item_template.AllowableClass` to every weapon and armour candidate, emits only the weapon roles a class can fill — so a paladin gets two `creature_equip_template` rows, not three — and deletes the module's own unused pool IDs for those creatures, because the core resolves `equipment_id = -1` by picking among the rows present for the entry (`ObjectMgr.cpp:1463`). The validator re-derives every pool from the dumps and fails on any pick the creature's class could not use.

**Delivery.** The dataset is five generated files under `modules/mod-creature-gear/data/sql/world/base/` (`creature_gear_10_schema.sql`, `..._20_weapon_pools.sql`, `..._30_outfits.sql`, `..._35_outfit_variants.sql`, `..._40_spawn_equipment.sql`). `server-aarch64.yml` copies that tree into the artifact as `$PREFIX/src/modules/mod-creature-gear/data/sql`, i.e. under `SourceDirectory`; the core's DB updater discovers it with state `MODULE`, applies the files in unique file name order, and re-applies them when their content changes (their hashes live in the `updates` table). `thor-install.sh --status` checks the SQL tree and the conf, and its conf step restores the four activating keys if they drifted.

| Item | Value | Evidence |
|---|---|---|
| Module tree | `modules/mod-creature-gear` (`src/`, `conf/`, `data/sql/`) | repo [V] |
| Outfit table | `mod_creature_gear_outfit`, one row per creature entry, 11 `ItemEntry` columns | `data/sql/world/base/creature_gear_10_schema.sql` [V] |
| Outfit variant table | `mod_creature_gear_outfit_variant`, one row per (creature entry, variant), 5 armour slots | `data/sql/world/base/creature_gear_35_outfit_variants.sql` [V] |
| Class rules | `[classes.N]` per ChrClasses id: weapon subclasses, armour chain with the mail/plate level gates, shield flag, stat focus | `scripts/creature-gear/gear.toml`, proficiencies cross-checked against the client's `SkillLine.dbc`/`SkillLineAbility.dbc` [V] |
| Artifact SQL path | `$PREFIX/src/modules/mod-creature-gear/data/sql` (state `MODULE`, under `SourceDirectory`) | `server-aarch64.yml` "SQL sources" step; `thor-install.sh` [V] |
| Regenerate the dataset | `python3 scripts/creature-gear/gen_creature_gear.py --core <core> --out modules/mod-creature-gear/data/sql/world/base` then `python3 scripts/creature-gear/check_creature_gear.py --core <core>` | `scripts/creature-gear/*` [V] |
| Verified end-to-end | a real `worldserver` (pinned core + playerbots + this module, dev x86_64, `-DMODULES=static`) booted from a device-shaped tree against the smoke databases and the pinned client data: the updater re-applied the five `MODULE` files onto a database holding the previous dataset; `mod-creature-gear: loaded 1274 outfit row(s) and 5096 variant row(s) for 1274 creature(s)`, zero ERROR lines; 1274 outfit rows, 3527 pool rows (a class that fills two weapon roles gets two rows, and the pool file prunes its own stale IDs - `Loaded 14385 Equipment Templates` against the 14680 the previous dataset left), and every `creature` row of those entries at `equipment_id = -1` (9915) — the 48 spawns with an alternate entry are the exception since §14 of the design doc (18 pinned to pool row 1, 30 left without equipment) | dev-workstation run, **not a Thor measurement** [V] |

Regeneration is deterministic (same inputs, same bytes) and reads the pinned core's `data/sql/base/db_world/{creature_template,creature,item_template}.sql`; the policies live in `scripts/creature-gear/gear.toml`. `check_creature_gear.py` re-parses both the base dumps and the generated files and asserts every cross-file invariant, exiting non-zero with a precise message on the first failure. No client file enters this path. The client-visible outfit was not exercised by the boot (that needs a real 3.3.5a client), and the arm64/Thor device run is still unverified. The drop injection *was* exercised, without needing a player: a temporary probe build seeded a real `Loot` object with one of the creature's own worn items - what its loot table would have rolled for it - and ran the shipped injection against it six times; every run left the natural item alone and, on the creature with two eligible worn items, added the other one instead (see §9 and `pins.toml`; the arm64 workflow is the first device-path gate).

## 11. Hardcore (`mod-hardcore`)

`modules/mod-hardcore` is vendored from `maluramichael/mod-hardcore` at the commit in `pins.toml`; the local diff is recorded in `modules/mod-hardcore/UPSTREAM.md`. It is opt-in per character (`.hardcore on`), refuses bot-controlled sessions, writes `hardcore_flags` / `hardcore_deaths` in the characters database programmatically (no SQL tree), and defaults to `Hardcore.DeathPolicy = ghost`.

| Item | Value | Evidence |
|---|---|---|
| Death gate | `OnPlayerCanResurrect` returns false for a fallen character; every resurrection route goes through it | `Player.cpp:4566-4567`, `PlayerScript.h:838` [V] |
| Ghost policy | resurrection refused; `OnPlayerCanRepopAtGraveyard` is deliberately not overridden, so under-map/fatigue ghosts can reach a spirit healer | `Hardcore.cpp` [V] |
| Bot guard | `WorldSession::IsHeadless()` blocks `.hardcore on`; all enforcement hooks ignore headless sessions | `Hardcore.cpp`, `WorldSession.h:1234` [V] |
| Config | `$PREFIX/etc/modules/mod_hardcore.conf`; installer creates it with `DeathPolicy=ghost` and validates `ghost|archive|delete` | `thor-install.sh`, `server-aarch64.yml` [V] |
| Delivery | `server-aarch64.yml` copies the module before configure; `thor-install.sh --from-source` extracts it from this repository; CMake installs the conf; the no-SQL layout is intentional | `server-aarch64.yml`, `thor-install.sh` [V] |
| Verified | module sources pass a `-fsyntax-only` compile against the pinned core headers with the playerbots module present; full arm64/worldserver boot and the in-game death/relog path are still unverified | dev-workstation check, **not a Thor run** [V] |

The admin escape hatch is the database: delete the character's `hardcore_flags` row (or set `fallen = 0`) and restart/reload the module's cache on next startup. There is no `.hardcore off` command by design.

## 12. Survivor (`mod-survivor`)

`modules/mod-survivor` is an in-repo module (pinned by this repository's own ref in `pins.toml`, like
`mod-creature-gear`) and is compiled into the artifact as one target of `libmodules.a`. The generated
`ModulesLoader.cpp` calls `Addmod_survivorScripts()` - the folder name fixes the symbol, the convention
`mod-hardcore` already follows - and that loader is where the module registers its `PlayerScript` and
`GlobalScript` hooks. It is a second opt-in ruleset, one rung below Hardcore on a one-way
ladder (normal -> Survivor -> Hardcore, and normal -> Hardcore): on death the
equipped items and the bag contents are lifted into a lootable container at the death position,
the position is re-sent to the player's map add-on, and a bot-controlled death destroys and
re-rolls the gear instead of dropping it. Any Survivor-flagged character may open any death
container; a character that never opted in may open none. There is no ghost phase and no corpse
run: the character is revived alive at the closest graveyard, at full health, without
resurrection sickness, and the corpse is turned to bones, so the walk back is to the container.
Battleground and arena deaths keep the core's own handling, and a Hardcore-flagged death has its
gear left in a container with no revival at all. The mechanism, the core hooks it uses and their
evidence are in [`SURVIVOR-DESIGN.md`](SURVIVOR-DESIGN.md).

| Item | Value | Evidence |
|---|---|---|
| Loader symbol | `Addmod_survivorScripts()`, defined by the module at global scope (folder `mod-survivor`, `-` -> `_`) | `server-aarch64.yml` copies the tree before configure; `thor-install.sh --from-source` extracts it [V] |
| Config | `$PREFIX/etc/modules/mod-survivor.conf`, created from the shipped `mod-survivor.conf.dist`; eleven keys, `Survivor.Enable` through `Survivor.BotDropContainer`. CMake installs the `.dist`, the installer creates the live file and restores any key it cannot use | `server-aarch64.yml` asserts the `.dist` and `Survivor.Enable = 1`; `thor-install.sh` [V] |
| SQL | one world file, `data/sql/world/base/survivor_10_gameobject.sql`: the container template (entry `5000000`, type 3 chest, `displayId` 4093, `Data0` lootId 0, `Data2` consumable 1, zero gold) plus its `gameobject_template_addon` row. Packed as `$PREFIX/src/modules/mod-survivor/data/sql`, so the updater picks it up with state `MODULE` under `SourceDirectory` | `server-aarch64.yml` "SQL sources" step; `docs/SURVIVOR-DESIGN.md` §5.3 [V] |
| Tables | `survivor_flags`, `survivor_corpses` and `survivor_corpse_items` in the characters database, created programmatically at startup - deliberately no module SQL for them, because a failing module SQL file aborts the worldserver boot on this fork | `docs/SURVIVOR-DESIGN.md` §Schema [V] |
| Bot modifier | with `Survivor.ApplyToBots = 1` a bot death strips the equipped gear with `PlayerbotFactory::DestroyEquippedGear` and the bags with `PlayerbotFactory::InitBags(true)`, then re-rolls gear for the bot's own class, level and spec on its next `OnPlayerUpdate` with `PlayerbotFactory::AutoGear`; and with `Survivor.BotDropContainer = 1` (default) the taken gear is left in a lootable container that any Survivor-flagged character may open, written with `no_mail = 1` so it rots at expiry instead of being mailed | `PlayerbotFactory.cpp:3978-4003` [V] |
| Mode ladder | `.survivor on` refuses a Hardcore-flagged character (Hardcore is terminal); `.hardcore on` accepts a Survivor-flagged one, deletes its `survivor_flags` row (`ClearSurvivorFlag`) and reports that Survivor mode is dropped, so the ladder is one-way: normal -> Survivor -> Hardcore, and normal -> Hardcore. Each module reads the other's table directly and tolerates it being absent, so neither links the other | `modules/mod-hardcore/src/Hardcore.cpp`, `modules/mod-survivor/src/Survivor.cpp`, `docs/SURVIVOR-DESIGN.md` §5.9 [V] |
| Access rule | `OnAllowedToLootContainerCheck` denies every looter that is not Survivor-flagged and allows the rest, so any Survivor may open any death container (own, another player's, a bot's, a fallen Hardcore character's); the inverted boolean is handled explicitly | `docs/SURVIVOR-DESIGN.md` §5.6 [V] |
| Container restore | unclaimed rows are re-summoned map-wide (`WHERE map = ?`) when a Survivor-flagged character enters the map, not keyed on the owner, because the owner may never return (a bot that moved on, a fallen Hardcore character) | `docs/SURVIVOR-DESIGN.md` §5.5 [V] |
| Hardcore death container | a Hardcore-flagged death is caught in `Survivor::HandleDeath` before the Survivor flag: `DropGearAtDeath(..., noMail = true)` leaves the equipment and bags in a container at the death spot, announced when `Survivor.AnnounceDeaths = 1`; no revival is queued, `Hardcore.DeathPolicy` applies unchanged, and the `no_mail = 1` row rots at expiry instead of being mailed | `modules/mod-survivor/src/Survivor.cpp`, `docs/SURVIVOR-DESIGN.md` §5.9 [V] |
| Verified | what was checked is what `docs/SURVIVOR-DESIGN.md` §Verification lists (the core APIs against pin `8a4e76e`, the gameobject entry against the base dump). The in-game behaviour - the container at the death spot, the loot window, the map pin, the enchanted item coming back, and waking alive at the closest graveyard at full health with bones where the corpse was - needs a client session on the Thor and was **not** run in a client or on the Thor | **not a build, client or Thor run** |

## 13. Travel and death on a solo realm

Travel is three config keys plus the portal SQL patch, all of which ride the ordinary install; death needs nothing, because stock graveyard coverage on the two continents is already complete for open-world questing zones. The design and the per-row reasoning are in [`TRAVEL-PORTALS-DESIGN.md`](TRAVEL-PORTALS-DESIGN.md); [`GRAVEYARDS-DESIGN.md`](GRAVEYARDS-DESIGN.md) records the graveyard patch that was generated, reviewed and reverted before shipping — all 15 ids it would have added were sub-areas whose parent zone is already linked.

| Piece | Value | Evidence |
|---|---|---|
| Travel configuration | `worldserver.conf` gets `InstantFlightPaths = 2` (instant teleport, fare still charged, per-flight-master toggle kept), `AllFlightPaths = 1` (every taxi node known from login) and `TaxiFlightSpeed = 50.0` (the top of the core's clamp; anything above 50 is rejected and the 32 default stands). Written and logged by `write_configs()` in the installer. `--status` reads each back as `ok`/`bad` — a `TaxiFlightSpeed` gate of `(32, 50]`, so the stock `32.0` counts as not set — and `--repair` writes `2` / `1` / `50.0` back when any is wrong. `--check` is a pre-install dry run and reports none of this | `scripts/thor-install.sh:1245-1247`, `:1640-1674` [V]; `CONFIG_INSTANT_TAXI` at `Player.cpp:10578-10585`, `CONFIG_ALL_TAXI_PATHS` at `CharacterHandler.cpp:1055`, `CONFIG_TAXI_FLIGHT_SPEED` `Reloadable::Yes` and clamped `> 0.01 && <= 50` at `WorldConfig.cpp:265`, used at `WaypointMovementGenerator.cpp:716` [V] |
| Portal patch | `sql/custom/db_world/travel_portals_10_spawns.sql`, generated by `scripts/travel/gen_portals.py`: 16 `gameobject` spawns, guids 9800000-9800015, two per capital city at that city's own arrival point, casting the two same-faction cities on the other continent. Uses stock `gameobject_template` type-22 (GAMEOBJECT_TYPE_SPELLCASTER) entries — Stormwind 183325, Ironforge 176497, Darnassus 183317, Exodar 183321, Orgrimmar 183323, Undercity 183327, Thunder Bluff 183326, Silvermoon 183324 — whose `Data0` spell resolves through `spell_target_position`; no DBC, no new template, no module. The `DELETE` names those 16 guids explicitly, never a range, because the core seeds its gameobject guid allocator from `MAX(guid) + 1` and a range delete could later remove objects the server created. Seven of the eight templates carry Alliance 1732 or Horde 1735 in `gameobject_template_addon` and only Ironforge's 176497 is neutral; the use path does not test that faction, so it gates nothing | `travel_portals_10_spawns.sql` [V]; seven of the eight templates are already spawned in stock data (the Shattrath portals), Ironforge's 176497 only has its spell destination verified [V] |
| Delivery | This file (with the loot-bag ones) sits in the core's CUSTOM slot. The installer's `refresh_custom_sql()` fetches `sql/custom` from `SELF_REPO@SELF_REF` (default `main`) into `$SRC_DIR/data/sql` on every install and re-run, and `--from-source` extracts the same tree with the module sources, so a SQL change needs no rebuilt artifact — only a commit on the ref `SELF_REF` names. The updater keys `acore_world.updates` by `name` (columns `name, hash, state, timestamp, speed`) and, with the shipped `Updates.Redundancy = 1`, re-applies a CUSTOM file whose content changed. Every file begins with a `DELETE`, so re-application is idempotent; deleting the `updates` row or renaming the file is only needed with redundancy checking off. `--status` reports each family present or missing; `--check` does not run the checks at all | `scripts/thor-install.sh:1039-1132`, `:1831-1844`; `DBUpdater.cpp:98-195` [V] |
| Verified | the portal generator reproduces the committed bytes under `--check`; an independent re-parse of the portal SQL against the base dumps confirmed the 16 guids are free and in range, every template exists and is type 22, the destination maps match and the positions are sane. **Not** exercised in a client or on the Thor, and nothing about graveyards is claimed: the patch that would have added them no longer exists | `scripts/travel/gen_portals.py --check` [V]; client/Thor runs unverified |

## 14. Mercenaries (`mod-mercenaries`)

`modules/mod-mercenaries` is an in-repo module (pinned by this repository's own ref in `pins.toml`, like
`mod-creature-gear` and `mod-survivor`) and is compiled into the artifact as one target of
`libmodules.a`. The generated `ModulesLoader.cpp` calls `Addmod_mercenariesScripts()` — the folder name fixes
the symbol. It adds the one thing the playerbots pool has never had: a *party* the player chose.

A mercenary is a type-2 "AddClass" character recruited into the player's group, so it keeps its gear and
saves itself — all upstream behaviour. It does not gain XP: it is pinned to the level it was hired at
and exchanged as the player outgrows it. The module adds a roster, an innkeeper doorway with a
rotating pool, a ±2 level window, a per-mercenary archetype and that pin. On top of the archetype it draws
a per-mercenary temperament and voice — the combat and non-combat halves of a personality — and records
the mount and pet each mercenary ends up with on the roster. The study is
[`MERCENARY-SYSTEM-DESIGN.md`](MERCENARY-SYSTEM-DESIGN.md) and the plan is
[`MERCENARY-INTEGRATION-PLAN.md`](MERCENARY-INTEGRATION-PLAN.md).

| Item | Value | Evidence |
|---|---|---|
| Loader symbol | `Addmod_mercenariesScripts()`, defined at global scope by `src/mercenary_loader.cpp` (folder `mod-mercenaries`, `-` → `_`) | `modules/CMakeLists.txt:270-300` derives the symbol from the folder name; `server-aarch64.yml` copies the tree before configure [V] |
| Route | a module, not a patch: every module's `src` is in one shared include list and static modules build into one library, so `#include "Bot/PlayerbotMgr.h"` resolves; the hooks the feature needs all exist in the core (`PlayerScript::OnPlayerLogin` fires for bot sessions) | `modules/CMakeLists.txt:270-300`, `CharacterHandler.cpp:1126`, `Player.cpp:3428-3431` [V] |
| Config | `$PREFIX/etc/modules/mod-mercenaries.conf`, created from the shipped `mod-mercenaries.conf.dist`: `Mercenary.Enable`, `MaxMercenaries` (2), `LevelWindow` (2), `GainXP` (0), `OfferedPerPage` (12), `FeaturedMin`/`FeaturedMax` (10/15), `PoolRefreshMinMinutes`/`PoolRefreshMaxMinutes` (40/60), `AffinityMaxSteps` (2), `Debug`, one `Mercenary.Temperament.<class>.<spec_no>` pool per spec, plus the single global `Mercenary.Voice` pool. The spec and temperament tables are built in `OnStartup`, not at the first config load, because hook order between modules is not guaranteed and this module's conf may not be parsed yet when `OnAfterConfigLoad` runs; a reload rebuilds them on a running server. The temperament loader enumerates the keys the conf defines (`GetKeysByString`) instead of probing the class × spec grid, so an absent `<class>.<spec>` means that spec has no temperament and nothing is logged for it. On an existing install the installer back-fills every shipped pool key the live conf does not define (`mercenary_append_missing_conf`, append-only and idempotent), because the `.dist` is only copied when the live conf is missing | `server-aarch64.yml` asserts the `.dist`, `Mercenary.Enable = 1`, a temperament block and `Mercenary.FeaturedMin`; `thor-install.sh` restores any key outside its range and appends the missing pool keys [V] |
| Picker | two `AllCreatureScript` gossip hooks (`CanCreatureGossipHello`, `CanCreatureGossipSelect`), not a gameobject and not a `CreatureAI`: the hooks run for every creature and each gates itself on `UNIT_NPC_FLAG_INNKEEPER`, so an innkeeper with an AI of its own keeps it and still gets the line — `GetCreatureAI` could not, because it has to leave a creature's own AI alone, and 65 of the 125 innkeeper-flagged templates are `SmartAI`, Razor Hill's Innkeeper Grosk among them. The hello hook builds the menu with the core's own `PrepareGossipMenu` call, appends one line and sends it (`NPCHandler.cpp:188-193`), so the bind option and quest rows survive; a hello hook that returns true suppresses exactly that, which is why it makes the same call itself. No template row, no spawn, no `ScriptName`, no SQL — the line exists wherever an innkeeper does. A named `CreatureScript` cannot do this: it is database-bound, so the manager looks the name up in `script_name` and registers nothing without a row, and gossip is dispatched by the creature's own script id (`GetScriptById(creature->GetScriptId())`), which for an innkeeper is the core's `npc_innkeeper`. Action codes start at 1000 because a database gossip row's action is its `OptionType` and `GOSSIP_OPTION_MAX` is 21, so a range based at 1 would swallow the bind option; `CanCreatureGossipSelect` is handed the resolved action (`MiscHandler.cpp:200`), answers only the module's range, and returns false for every other row so the core still dispatches the innkeeper's own options (`MiscHandler.cpp:201`) | `modules/mod-mercenaries/src/MercenaryInnkeeper.cpp`, `NPCHandler.cpp:188-193`, `CreatureScript.cpp:24-41`, `ScriptMgr.h:817-885`, `MiscHandler.cpp:199-201`, `AllCreatureScript.h:67,79`, `GossipDef.h:33-57` [V] |
| Pool | the type-2 "AddClass" accounts from the **playerbots** database (`playerbots_account_type`, `account_type = 2`), joined to `characters` for guid, name, class, race and level, offline only. Read at startup, on a random 40-60 minute timer, and on demand if the pool is still empty (a boot can finish before playerbots has created the pool characters). Deliberately not `sRandomPlayerbotMgr.addclassCache`: that cache is only filled when `Playerbots.AddClassCommand` is on, and the installer turns it off to close the bypass around the party cap | `modules/mod-mercenaries/src/MercenaryMgr.cpp` `RefreshPool`, `RandomPlayerbotMgr.cpp:1803-1805` [V] |
| Featured draw | a player's **selection** is a random count in `[FeaturedMin, FeaturedMax]` dealt off a per-player deck: the eligible pool in a seeded Fisher-Yates order (SplitMix64, seeded from the player and a per-draw counter, so the global RNG is untouched) with a cursor that carries across cycles, so no face repeats until the deck is exhausted, then reshuffled. It is dealt **once per pool cycle, not once per open**: the first open after a pool refresh or a restart deals it, and every open until the next refresh shows the same mercenaries, so walking out of the inn and back in cannot reroll the crowd. A selection never straddles a reshuffle (the skipped tail goes into the next shuffle) and the previous selection's faces are dealt last after one, so no repeat lands in the next selection. A pool refresh reshuffles every deck and clears every selection; a logout drops neither, since the cycle owns them. A dealt counter that is no longer a candidate is skipped when it comes up, and a selection with nothing eligible left is dealt again. The rows are rebuilt from the selection on every open, so level, gear ratio and fee follow the player's own level, while spec stays a pure function of the two guids | `MercenaryMgr::SelectionFor`, `MercenaryMgr::MakeOffer` [V] |
| Roster table | `mercenary_roster` in the characters database, created programmatically at startup (`MercenaryMgr::EnsureSchema`, `CREATE TABLE IF NOT EXISTS`) — deliberately no module SQL for it, because a failing module SQL file aborts the worldserver boot on this fork, the same reason §13 gives | `modules/mod-mercenaries/src/MercenaryMgr.cpp` [V] |
| Level window | each pool mercenary's level is a pure function of the two guids: `ownerLevel ± Mercenary.LevelWindow`, clamped to 1..80 and floored at the heroic start level for death knights. Applied on recruit. It is also the band a mercenary is *current* in: one the player is more than that many levels ahead of is marked `fallen behind` in the inn's party row | `MercenaryMgr::DeriveLevel`, `MercenaryMgr::ApplyMercenary`, `MercenaryInnkeeper.cpp` [V] |
| Level pin | a mercenary stays at the level it was hired at (`mercenary_roster.target_level`). Two mechanisms: `PLAYER_FLAGS_NO_XP_GAIN` on the character unless `Mercenary.GainXP` is set, which `Player::GiveXP` checks first so no XP source gets through (kill credit, quests, exploration, battlegrounds); and a rebuild at the pinned level when something else moved it — playerbots rebuilds a type-2 bot at its master's level on login when the gap is more than three (`PlayerbotMgr.cpp:640`), and the module's drain runs after that pass | `MercenaryMgr::ApplyMercenary`, `Player.cpp:2409`, `PlayerbotMgr.cpp:640` [V] |
| Archetypes | one premade PvE spec (`PlayerbotFactory::InitTalentsBySpecNo`, `PlayerbotFactory.cpp:1802`), pinned so the mercenary is geared for the role and fights it; nothing else is restricted, so a mercenary keeps every ability its class and level give it. The mercenary's role is read off the spec name (`prot`/`bear`/`blood` → tank, `holy`/`resto`/`disc` → healer) | `modules/mod-mercenaries/src/MercenaryArchetype.cpp` [V] |
| Per-mercenary personality | two more draws from the same seed, so two mercenaries of one spec also differ in how they fight and how they talk. **Temperament** is a named profile from `Mercenary.Temperament.<class>.<spec_no>`, a comma-separated `+name`/`-name` list exactly as `PlayerbotAI::ChangeStrategy` takes it (`Relentless: +aggressive,+close`), applied to the combat engine. The loader enumerates the keys the conf defines rather than probing the class × spec grid, so a spec with no `Mercenary.Temperament` key simply has no temperament and boot logs nothing for it. **Voice** is a named profile from the one global `Mercenary.Voice` pool (`Talkative: +emote`, `Quiet: -emote`), applied to the non-combat engine; `emote` is the strategy that drives speech, `chat` is command handling and is deliberately left alone, and the global `Playerbots.RandomBotTalk`/`RandomBotEmote` gates still apply underneath, so a profile moves a mercenary inside what the server allows rather than around it. Both are applied at the end of `MercenaryMgr::ApplyMercenary`, after the build. On a mercenary's first build the engine is the role defaults (`tank face`, `behind`, `save mana`), but from the second login playerbots replays the strategy list it saved at logout (`PlayerbotMgr.cpp:572-574` → `PlayerbotRepository::Load`, which clears the combat state and re-applies the saved string), so the traits land on last session's list; `ApplyPool` therefore first undoes every dial another profile of the same pool names and the chosen one leaves undialled, then applies the chosen ones. A limit: a dial deleted from every profile of a pool is no longer named by that pool, so it survives until the mercenary is re-hired (or its stored list cleared). **Vanity** is read back after the build, where playerbots has just rolled a mount and a pet, and stored on `mercenary_roster` as `mount_spell` and `pet_name`, because the party row is drawn from the roster while the mercenary may be offline; the mount recorded is the fastest the mercenary owns (`MountSpeed`, the largest mount-speed aura, ties by lowest spell id), since `PlayerbotFactory::InitMounts` learns one mount per type and so a mercenary owns several. Deliberately not on the offer row, where before hiring there is nothing to promise | `modules/mod-mercenaries/src/MercenaryPersonality.cpp`, `MercenaryMgr::ApplyMercenary`, `mercenary_roster` (`mount_spell`, `pet_name`) [V] |
| Gear | a mercenary is equipped for its **pinned spec** at its own level, once. `ApplyMercenary` pins the spec first, rebuilds the AI's strategies from it (`ResetStrategies(false)` — the weight calculator's role test reads `STRATEGY_TYPE_*`, not the talent tab), then destroys the gear `Randomize` rolled for the random spec it picked, then runs `InitEquipment` with `StatsWeightCalculator` scoring against that strategy, plus ammo, enchants and gems and a durability repair — `PlayerbotFactory::AutoGear`'s sequence with the gear-score cap taken from the owner (`GetMixedGearScore(owner, topN = 12)`) times the mercenary's own gear ratio, so one mercenary arrives better geared than another; the ratio is triangular around the player's own score, `Mercenary.GearFloorPercent` to `Mercenary.GearCapPercent`. The roster's `built` flag makes this a one-time pass: after it, the mercenary keeps whatever it wears, including anything the player gives it, and playerbots' own level-up maintenance (`AutoMaintenanceOnLevelupAction` → `InitEquipment(true)`) keeps it tracking the pinned spec as it levels. A re-level (outside ±2) rebuilds and re-gears | `MercenaryMgr::ApplyMercenary`, `StatsWeightCalculator.cpp:50-64`, `PlayerbotFactory.cpp:2342`, `AutoGear` [V] |
| Hire fee | `Mercenary.HireFeePercent` of the **player's** level cubed, in copper — the price of a mercenary geared exactly like the player — times the mercenary's gear ratio, plus `Mercenary.HireFeeHeldPercent` of that again per mercenary already held. Level cubed is calibrated against the loot-bag money table, so a baseline hire is 10-20 minutes of ordinary farming at every level that matters, and the gear ratio moves it inside a band (default 0.85x-1.2x) that does not widen with level. Charged inside `MercenaryMgr::Recruit` after every check has passed, never through the gossip box, whose money the core deducts after the script hook and unconditionally; a mercenary this owner has already paid for at the level it is standing at is free to call back (`mercenary_roster.paid` + `target_level`), while taking the same mercenary on at a new level is a new hire | `MercenaryMgr::HireFee`, `MercenaryMgr::Recruit` [V] |
| Party cap | `Mercenary.MaxMercenaries` counts **mercenaries** only. `Playerbots.AddClassCommand = 0` (installer) makes `.playerbots bot addclass` GM-only, so the innkeeper picker is the only doorway and the cap cannot be sidestepped; strangers met in the world are ordinary random bots, are not counted, and remain the way to fill a five-player group | `PlayerbotMgr.cpp:1133-1137`, `scripts/thor-install.sh` [V] |
| Loot | mercenaries never compete: `Playerbots.LootNeedRollLevel = 0` (NEED → PASS), `Playerbots.LootGreedRollLevel = 0` (GREED → PASS), `Playerbots.FreeMethodLoot = 0` (no free-for-all looting) | `LootRollAction.cpp:88-93`, `LootAction.cpp:57`; installer writes all three [V] |
| Restore | `state = 1` roster rows are re-added with `AddPlayerBot` on the owner's login, and a mercenary's own login queues its level and archetype until it is in the world, so both survive a relog and a world-server restart | `MercenaryMgr::RestoreParty`, `MercenaryMgr::Update` [V] |
| Offline checks | `python3 scripts/mercenaries/check_mercenaries.py`, run by the workflow before the build: conf keys read by the code are defined, the installer's `MERCENARY_CONF_DEFAULTS` and the shipped conf agree in both directions, the picker is a `CreatureScript` gated on the innkeeper flag with action codes clear of the core's option range, the pool reads the playerbots account table rather than the addclass cache, nothing still refers to `Mercenary.ObeliskEntry`, the roster schema matches the columns written, the loader symbol matches the folder name, every personality dial is a name playerbots registers as a *strategy* (read from the base, class, raid and dungeon `Strategy` contexts only, so a trigger, action or value of that name fails), and pins/workflow/installer mention the module | `scripts/mercenaries/check_mercenaries.py`, `server-aarch64.yml` "Check the mercenary module's files agree" [V] |
| Verified | the offline checker passes and every module translation unit compiles (`scripts/syntax-check.sh`, `-fsyntax-only` against the pinned core's flags); the module has **not** been run on the Thor. The compile gate is `server-aarch64.yml`; the in-game steps are the plan's verification list | **not a build or Thor run** |

## 15. Faction invasions (`mod-faction-invasion`)

`modules/mod-faction-invasion` is an in-repo module (pinned by this repository's own ref in
`pins.toml`) and is compiled into the artifact as one target of `libmodules.a`. The generated
`ModulesLoader.cpp` calls `Addmod_faction_invasionScripts()`.

The world tick chooses a real player, their zone and a curated anchor, then hands the start to
`AllMapScript::OnMapUpdate`; summoning, despawning and GameObject deletion never run on the world
thread. The wave is 15-18 stock entries at the player's level +/-2, with at most three elites. Each
elite slot uses a generated rank-1 clone at `base + 700000` (the client's dragon frame is
entry-keyed), and the per-spawn `CreatureStatScale` supplies the real level, health, damage, armour,
spell power and healing. The mob loot is replaced in `OnAfterLootTemplateProcess`; the last killing
blow picks the winner, and the owner-only chest is filled by hand (`lootId=0`) and gated in the
inverted `OnAllowedToLootContainerCheck`.

| Item | Value | Evidence |
|---|---|---|
| Core patch | `patches/invasion-stat-scale.patch`: `CreatureStatScale`, `OnCreatureCalculateStatScale` in `Creature::SelectLevel`, `GetZoneMapBounds` | all three server workflows and `module-checks.yml` apply it; `scripts/thor-install.sh --from-source` uses `apply_core_patch` [V] |
| Config | `$PREFIX/etc/modules/mod-faction-invasion.conf`, created from the shipped `.dist`: `Enable`, `CheckIntervalSec`, `MinPlayers`, `ChancePercent`, `CooldownMinutes`, `DurationMinutes`, `ChestEntry`, `GroundCarrierEntry`, `ChestLifetimeMinutes`, `WinnerGraceMinutes`, `Announce`, `Debug` | `write-confs.sh` and both installers validate the same ranges [V] |
| SQL | `data/sql/world/base/faction_invasion_10_schema.sql` (seven world tables), `_20_themes`, `_30_creatures`, `_40_areas`, `_50_ground`, `_60_loot`, `_70_elite_clones` (267 rank-1 clones and companions), `_80_objects` (chest 5000100). Packed as `$PREFIX/src/modules/mod-faction-invasion/data/sql`; the updater applies it with state `MODULE` | `server-aarch64.yml`/`server-x86_64.yml`/`server-win64.yml` SQL steps [V] |
| Generator | `scripts/faction-invasion/gen_invasion.py --core <core>`; `--check` is in `module-checks.yml` | the generator reproduces the committed files [V] |
| Add-on | `Invasion` (`INVS`): zone alert, zone-map circle from the event's `WorldMapArea` bounds, minimap edge arrow. Installed by the launcher; `/invasion` opens the zone map | `acore-thor-launcher` assets + `installLocalAddons` [V] |
| Verified | core patch applies to the pin; all module translation units compile; module SQL is re-runnable; the generator `--check` passes; wiring check passes; Lua syntax compiles. **Not** exercised: a live realm spawn/loot/chest run and a real 3.3.5a client map/minimap render | local checks [V]; live/client unverified |

## 16. The same stack for a Windows host

The pins in §1 and the modules of §10-§15 ride a second artifact as well: `server-win64.yml`
builds the same core commit, the same module commits and the same custom SQL with MSVC on a
Windows x64 host, and `scripts/windows-install.ps1` installs them. Nothing in this document changes
for it; what changes is the host, and it is written up in [`WINDOWS-HOST.md`](WINDOWS-HOST.md).

One runtime difference belongs here, because it sits in the core's own configuration loader rather
than in the packaging: under `AC_PLATFORM_WINDOWS`, `ConfigMgr::GetConfigPath()` returns the
literal, CWD-relative `"configs/"` instead of the compile-time `_CONF_DIR` used on Linux
(`src/common/Configuration/Config.cpp:704-712`, Windows branch at `:709`), and module confs load
from `GetConfigPath() + "modules/"` (`:766`). So a Windows install's conf directory is
`<prefix>/configs` and `<prefix>/configs/modules` rather than the Thor's `<prefix>/etc` and
`<prefix>/etc/modules`, the servers have to be started with the working directory at the install
root, and the Thor's `_CONF_DIR` repair step has no counterpart there.
