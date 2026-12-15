/*
 * mod-dungeon-maps - shared declarations.
 *
 * Phase 3: configuration, the Deadmines dungeon definition loaded from
 * `mod_dungeon_maps_dungeon`, the characters return-record table, fresh
 * instance creation and party entry, role selection through the item's gossip
 * menu, and the stock Hearthstone spell id shared by the map and return items.
 * Creature scaling remains a later phase.
 */

#ifndef MOD_DUNGEON_MAPS_H
#define MOD_DUNGEON_MAPS_H

#include <cstdint>
#include <string>

namespace DungeonMaps
{
    // Stock Hearthstone cast: ten-second cast bar and visual 220. Both custom
    // items use this spell and the module's SpellScript intercepts the effect
    // only when the cast item is one of the two dungeon-map items.
    constexpr uint32_t HearthstoneSpellId = 8690;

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
