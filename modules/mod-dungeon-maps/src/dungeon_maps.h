/*
 * mod-dungeon-maps - shared declarations.
 *
 * LFG-entry-keyed dungeon definitions, layout slices, quality tiers, fresh
 * instance creation, party entry, completion-chest return beacons, party/role-
 * aware and quality-aware creature scaling, level-appropriate loot replacement,
 * encounter-based required-boss tracking, map drops and completion rewards.
 */

#ifndef MOD_DUNGEON_MAPS_H
#define MOD_DUNGEON_MAPS_H

#include <cstdint>
#include <string>
#include <vector>

class Creature;
class Loot;
class LootStore;
class Map;
class Player;
class Unit;
class WorldObject;
struct CreatureStatScale;

namespace DungeonMaps
{
    // Duplicate stock Hearthstone spell: ten-second cast bar and visual 220,
    // dummy effect, and no category cooldown. Using 54318 keeps the stock
    // Hearthstone spell 8690 untouched by this module's SpellScript.
    constexpr uint32_t DungeonMapSpellId = 54318;

    struct Config
    {
        bool Enable                   = true;
        uint32_t ReturnItemEntry      = 92001;
        uint32_t ChestEntry           = 5000200;
        uint32_t ChestLifetimeSeconds = 600;
        bool ScalingEnable            = true;
        bool LootScalingEnable        = true;
        bool BossSatchelEnable        = true;
        bool QualityEffectsEnable     = true;
        bool MapModifiersEnable        = true;
        bool MapDropEnable            = true;
        float MapDropNormalChance     = 0.5f;
        float MapDropEliteChance      = 2.0f;
        float MapDropBossChance       = 10.0f;
        bool CompletionRewardEnable   = true;
        bool Debug                    = false;
    };

    struct SliceBoss
    {
        uint32_t EncounterId       = 0;
        uint32_t HeroicEncounterId = 0;
        uint32_t BossEntry         = 0;
        std::string BossName;
        uint8_t Order              = 0;
    };

    struct Slice
    {
        std::string Key;
        std::string LayoutKey;
        std::string Name;
        float StartX             = 0.0f;
        float StartY             = 0.0f;
        float StartZ             = 0.0f;
        float StartO             = 0.0f;
        uint8_t UnlockLevel      = 1;
        bool Enabled             = false;
        std::vector<SliceBoss> Bosses;
    };

    struct Dungeon
    {
        std::string Key;
        uint32_t LfgDungeonId    = 0;
        std::string LayoutKey;
        std::string Name;
        uint32_t MapId           = 0;
        uint8_t Difficulty       = 0;
        uint8_t UnlockLevel      = 1;
        uint8_t ReferenceLevel   = 1;
        bool Enabled             = false;
    };

    struct Item
    {
        uint32_t ItemEntry       = 0;
        std::string DungeonKey;
        std::string SliceKey;
        uint8_t Quality          = 0;
        uint8_t UnlockLevel      = 1;
    };

    Config& GetConfig();
    void LoadConfig();
    void LoadData();
    void LoadLootPools();
    void EnsureSchema();
    Dungeon const* FindDungeon(std::string const& key);
    Slice const* FindSlice(std::string const& key);
    Item const* FindItem(uint32_t itemEntry);

    // True when the player is a party member inside an active dungeon-map run.
    // Used by mod-hardcore and mod-survivor to suspend their death rules while
    // the character is inside the map.
    bool IsPlayerInActiveRun(Player* player);

    // True while a dungeon-map death rule is suspended for this player:
    // either they are still in an active run, or they released inside a run
    // and are waiting for the deferred return-to-entry ejection.
    bool ShouldSuspendDeathRules(Player* player);

    void OnDestroyMap(Map* map);
    void OnPlayerMapChanged(Player* player);
    void OnPlayerReleasedGhost(Player* player);
    void OnPlayerJustDied(Player* player);
    void OnPlayerUpdate(Player* player);
    void OnPlayerLogin(Player* player);
    bool OnPlayerCanRepopAtGraveyard(Player* player);
    void OnCreatureCalculateStatScale(Creature* creature, CreatureStatScale& scale);
    void OnAfterLootTemplateProcess(Loot* loot, LootStore const& store, Player* lootOwner);
    void OnBeforeSendLoot(Player* player, Loot* loot);
    void OnCreatureLootReset(Creature* creature);
    void OnCreatureKilled(Creature* killed);
    void OnEncounterCompleted(Map* map, uint32_t encounterId, WorldObject* source = nullptr);
    void OnPlayerGiveXP(Player* player, uint32_t& amount, Unit* victim, uint8_t xpSource);
}

#endif // MOD_DUNGEON_MAPS_H
