/*
 * mod-dungeon-maps - shared declarations.
 *
 * Item-keyed dungeon definitions, fresh instance creation, party entry,
 * party/role-aware creature scaling, level-appropriate loot replacement, and
 * required-boss tracking with per-boss satchel rewards.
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
struct CreatureStatScale;

namespace DungeonMaps
{
    // Duplicate stock Hearthstone spell: ten-second cast bar and visual 220,
    // dummy effect, and no category cooldown. Using 54318 keeps the stock
    // Hearthstone spell 8690 untouched by this module's SpellScript.
    constexpr uint32_t DungeonMapSpellId = 54318;

    struct Config
    {
        bool Enable              = true;
        uint32_t ReturnItemEntry = 92001;
        bool ScalingEnable       = true;
        bool LootScalingEnable   = true;
        bool BossSatchelEnable   = true;
        bool Debug               = false;
    };

    struct Dungeon
    {
        std::string Key;
        std::string Name;
        uint32_t ItemEntry       = 0;
        uint32_t MapId           = 0;
        float EntranceX         = 0.0f;
        float EntranceY         = 0.0f;
        float EntranceZ         = 0.0f;
        float EntranceO         = 0.0f;
        uint8_t ReferenceLevel  = 0;
        bool Enabled            = false;
        std::vector<uint32_t> Bosses;
    };

    Config& GetConfig();
    void LoadConfig();
    void LoadData();
    void LoadLootPools();
    void EnsureSchema();
    Dungeon const* FindDungeon(std::string const& key);
    Dungeon const* FindDungeonByItem(uint32_t itemEntry);

    void OnDestroyMap(Map* map);
    void OnCreatureCalculateStatScale(Creature* creature, CreatureStatScale& scale);
    void OnAfterLootTemplateProcess(Loot* loot, LootStore const& store, Player* lootOwner);
    void OnPlayerCreatureKillCredit(Player* player, Creature* killed);
}

#endif // MOD_DUNGEON_MAPS_H
