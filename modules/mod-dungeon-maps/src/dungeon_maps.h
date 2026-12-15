/*
 * mod-dungeon-maps - shared declarations.
 *
 * Phase 3: configuration, the Deadmines dungeon definition loaded from
 * `mod_dungeon_maps_dungeon`, the characters return-record table, fresh
 * instance creation and party entry, add-on role selection, and the duplicate
 * Hearthstone spell id shared by the map and return items.
 * Creature scaling remains a later phase.
 */

#ifndef MOD_DUNGEON_MAPS_H
#define MOD_DUNGEON_MAPS_H

#include <cstdint>
#include <string>

namespace DungeonMaps
{
    // Duplicate stock Hearthstone spell: ten-second cast bar and visual 220,
    // dummy effect, and no category cooldown. Using 54318 keeps the stock
    // Hearthstone spell 8690 untouched by this module's SpellScript.
    constexpr uint32_t DungeonMapSpellId = 54318;

    struct Config
    {
        bool Enable              = true;
        uint32_t MapItemEntry    = 92000;
        uint32_t ReturnItemEntry = 92001;
        bool Debug               = false;
    };

    struct Dungeon
    {
        std::string Key;
        std::string Name;
        uint32_t MapId           = 0;
        float EntranceX         = 0.0f;
        float EntranceY         = 0.0f;
        float EntranceZ         = 0.0f;
        float EntranceO         = 0.0f;
        uint8_t ReferenceLevel  = 0;
        bool Enabled            = false;
    };

    Config& GetConfig();
    void LoadConfig();
    void LoadData();
    void EnsureSchema();
    Dungeon const* FindDungeon(std::string const& key);
}

#endif // MOD_DUNGEON_MAPS_H
