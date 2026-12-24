/*
 * mod-dungeon-maps - implementation.
 *
 * LFG-entry and slice definitions, role selection through the companion add-on,
 * fresh instance creation, completion-chest return beacons, party/role/quality-
 * aware creature scaling, bracket loot replacement, exact-level chest gear,
 * encounter-based required-boss tracking with satchel rewards, map drops and
 * completion rewards.
 */

#include "dungeon_maps.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../../mod-creature-affixes/src/creature_affixes.h"

#include "Chat.h"
#include "Config.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "GameObject.h"
#include "GlobalScript.h"
#include "Group.h"
#include "GroupReference.h"
#include "InstanceSaveMgr.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "LFGMgr.h"
#include "LootMgr.h"
#include "Log.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "SpellScript.h"
#include "Timer.h"

namespace
{
    struct RunMemberInfo
    {
        uint8 Role = 0;
        uint8 Level = 1;
    };

    struct DungeonRun
    {
        std::string Key;
        std::string SliceKey;
        uint32 ItemEntry = 0;
        uint8 Quality = 0;
        uint32 MapId = 0;
        uint32 InstanceId = 0;
        ObjectGuid OwnerGuid;
        uint8 EffectiveLevel = 1;
        uint8 PartySize = 0;
        uint8 Tanks = 0;
        uint8 Healers = 0;
        uint8 Damages = 0;
        std::set<uint32> PartyGuids;
        std::map<uint32, RunMemberInfo> Members;
        std::set<uint32> RequiredEncounters;
        std::set<uint32> DefeatedEncounters;
        bool Completed = false;
        bool Cursed = false;
        bool PerfectRun = true;
        uint32 StartedAtMs = 0;
        std::vector<uint8> Modifiers;
    };

    enum class MapModifier : uint8
    {
        Berserk = 0,
        Ironhide,
        GlassCannon,
        Bloodied,
        Unstable,
        Count,
    };

    struct MapModifierInfo
    {
        char const* Name;
        char const* Description;
        float HealthMultiplier;
        float DamageMultiplier;
        float RewardMultiplier;
        float AffixMultiplier;
    };

    static constexpr MapModifierInfo kMapModifiers[] =
    {
        {"Berserk", "Creatures deal 25% more damage and have 10% less health.",
         0.90f, 1.25f, 1.00f, 1.00f},
        {"Ironhide", "Creatures have 30% more health and deal 15% less damage.",
         1.30f, 0.85f, 1.00f, 1.00f},
        {"Glass Cannon", "Creatures deal 40% more damage, have 25% less health, and drop richer rewards.",
         0.75f, 1.40f, 1.15f, 1.00f},
        {"Bloodied", "Creatures have 15% more health and damage; rewards are 15% richer.",
         1.15f, 1.15f, 1.15f, 1.00f},
        {"Unstable", "Creature affixes are much more likely; rewards are 10% richer.",
         1.00f, 1.00f, 1.10f, 1.75f},
    };

    struct RunModifierTotals
    {
        float Health = 1.0f;
        float Damage = 1.0f;
        float Reward = 1.0f;
        float Affix = 1.0f;
    };

    DungeonMaps::Config _config;
    std::map<std::string, DungeonMaps::Dungeon> _dungeons;
    std::map<std::string, DungeonMaps::Slice> _slices;
    std::map<uint32, DungeonMaps::Item> _items;
    std::map<std::string, std::vector<std::string>> _layoutSlices;
    std::map<std::pair<uint32, uint32>, DungeonRun> _runs;
    std::mutex _runsMutex;
    std::map<std::pair<uint8, uint8>, std::vector<uint32>> _lootPools;
    std::map<std::pair<uint8, uint8>, std::vector<uint32>> _chestLootPools;
    std::set<Loot const*> _goldScaledLoot;
    std::mutex _lootGoldMutex;
    std::set<uint32> _pendingEjectGuids;
    std::set<uint32> _pendingBeaconGuids;
    std::mutex _pendingMutex;

    float QualityScalingMultiplier(uint8 quality)
    {
        static constexpr float values[] = {1.0f, 1.10f, 1.25f, 1.45f};
        return values[std::min<uint8>(quality, 3)];
    }

    float QualityRewardMultiplier(uint8 quality)
    {
        static constexpr float values[] = {1.0f, 1.10f, 1.25f, 1.50f};
        return values[std::min<uint8>(quality, 3)];
    }

    float QualityAffixMultiplier(uint8 quality)
    {
        static constexpr float values[] = {1.0f, 1.5f, 2.0f, 3.0f};
        return values[std::min<uint8>(quality, 3)];
    }

    char const* MapModifierName(uint8 id)
    {
        if (id >= static_cast<uint8>(MapModifier::Count))
            return "Unknown";
        return kMapModifiers[id].Name;
    }

    char const* MapModifierDescription(uint8 id)
    {
        if (id >= static_cast<uint8>(MapModifier::Count))
            return "";
        return kMapModifiers[id].Description;
    }

    uint32 RunParSeconds(DungeonRun const& run)
    {
        uint32 const bossCount = std::max<uint32>(
            1, static_cast<uint32>(run.RequiredEncounters.size()));
        return 300 + 180 * bossCount;
    }

    uint32 RunElapsedSeconds(DungeonRun const& run)
    {
        if (!run.StartedAtMs)
            return 0;
        return getMSTimeDiff(run.StartedAtMs, getMSTime()) / 1000;
    }

    RunModifierTotals GetRunModifierTotals(DungeonRun const& run)
    {
        RunModifierTotals totals;
        if (!_config.MapModifiersEnable)
            return totals;

        for (uint8 id : run.Modifiers)
        {
            if (id >= static_cast<uint8>(MapModifier::Count))
                continue;
            MapModifierInfo const& modifier = kMapModifiers[id];
            totals.Health *= modifier.HealthMultiplier;
            totals.Damage *= modifier.DamageMultiplier;
            totals.Reward *= modifier.RewardMultiplier;
            totals.Affix *= modifier.AffixMultiplier;
        }

        if (run.Cursed)
        {
            totals.Health *= 1.15f;
            totals.Damage *= 1.15f;
            totals.Reward *= 1.25f;
            totals.Affix *= 1.25f;
        }

        return totals;
    }

    float RunAffixMultiplier(DungeonRun const& run)
    {
        float multiplier = _config.QualityEffectsEnable
            ? QualityAffixMultiplier(run.Quality) : 1.0f;
        if (_config.MapModifiersEnable)
            multiplier *= GetRunModifierTotals(run).Affix;
        return multiplier;
    }

    float RunRewardMultiplier(DungeonRun const& run)
    {
        float multiplier = _config.QualityEffectsEnable
            ? QualityRewardMultiplier(run.Quality) : 1.0f;
        if (_config.MapModifiersEnable)
            multiplier *= GetRunModifierTotals(run).Reward;
        return multiplier;
    }

    void RollMapModifiers(DungeonRun& run)
    {
        run.Modifiers.clear();
        if (!_config.MapModifiersEnable)
        {
            run.Cursed = false;
            return;
        }

        uint32 count = 0;
        switch (std::min<uint8>(run.Quality, 3))
        {
            case 1:
                count = urand(0, 99) < 50 ? 1 : 0;
                break;
            case 2:
                count = 1;
                break;
            case 3:
                count = 2;
                break;
            default:
                break;
        }
        if (run.Cursed)
            ++count;

        uint8 pool[static_cast<size_t>(MapModifier::Count)] = {0, 1, 2, 3, 4};
        for (uint32 i = 0; i < static_cast<uint32>(MapModifier::Count); ++i)
        {
            uint32 const j = urand(i, static_cast<uint32>(MapModifier::Count) - 1);
            std::swap(pool[i], pool[j]);
        }

        count = std::min<uint32>(count, static_cast<uint32>(MapModifier::Count));
        for (uint32 i = 0; i < count; ++i)
            run.Modifiers.push_back(pool[i]);
    }

    std::string BuildModifierSummary(DungeonRun const& run)
    {
        std::string summary;
        if (run.Cursed)
            summary = "Cursed";
        for (uint8 id : run.Modifiers)
        {
            if (!summary.empty())
                summary += ", ";
            summary += MapModifierName(id);
        }
        return summary;
    }

    std::string BuildModifierDetails(DungeonRun const& run)
    {
        std::string details;
        auto append = [&details](std::string const& text)
        {
            if (!details.empty())
                details += "; ";
            details += text;
        };

        if (run.Cursed)
            append("Cursed (+1 modifier; stronger enemies; richer rewards)");
        for (uint8 id : run.Modifiers)
            append(std::string(MapModifierName(id)) + " (" + MapModifierDescription(id) + ")");
        return details;
    }
}

namespace DungeonMaps
{
    Config& GetConfig()
    {
        return _config;
    }

    void LoadConfig()
    {
        _config.Enable = sConfigMgr->GetOption<bool>("DungeonMaps.Enable", true);
        _config.ReturnItemEntry = sConfigMgr->GetOption<uint32>("DungeonMaps.ReturnItemEntry", 92001);
        _config.ChestEntry = sConfigMgr->GetOption<uint32>("DungeonMaps.ChestEntry", 5000200);
        _config.ChestLifetimeSeconds = std::clamp(
            sConfigMgr->GetOption<uint32>("DungeonMaps.ChestLifetimeSeconds", 600), 1u, 86400u);
        _config.ScalingEnable = sConfigMgr->GetOption<bool>("DungeonMaps.ScalingEnable", true);
        _config.LootScalingEnable = sConfigMgr->GetOption<bool>("DungeonMaps.LootScalingEnable", true);
        _config.BossSatchelEnable = sConfigMgr->GetOption<bool>("DungeonMaps.BossSatchelEnable", true);
        _config.QualityEffectsEnable = sConfigMgr->GetOption<bool>("DungeonMaps.QualityEffectsEnable", true);
        _config.MapModifiersEnable = sConfigMgr->GetOption<bool>("DungeonMaps.MapModifiersEnable", true);
        _config.MapDropEnable = sConfigMgr->GetOption<bool>("DungeonMaps.MapDropEnable", true);
        _config.MapDropNormalChance = std::clamp(
            sConfigMgr->GetOption<float>("DungeonMaps.MapDropNormalChance", 0.5f), 0.0f, 100.0f);
        _config.MapDropEliteChance = std::clamp(
            sConfigMgr->GetOption<float>("DungeonMaps.MapDropEliteChance", 2.0f), 0.0f, 100.0f);
        _config.MapDropBossChance = std::clamp(
            sConfigMgr->GetOption<float>("DungeonMaps.MapDropBossChance", 10.0f), 0.0f, 100.0f);
        _config.CompletionRewardEnable = sConfigMgr->GetOption<bool>("DungeonMaps.CompletionRewardEnable", true);
        _config.Debug = sConfigMgr->GetOption<bool>("DungeonMaps.Debug", false);
    }

    void LoadData()
    {
        _dungeons.clear();
        _slices.clear();
        _items.clear();
        _layoutSlices.clear();

        if (QueryResult dungeonResult = WorldDatabase.Query(
                "SELECT `dungeon_key`, `lfg_dungeon_id`, `layout_key`, `name`, `map_id`, "
                "`difficulty`, `unlock_level`, `reference_level`, `enabled` "
                "FROM `mod_dungeon_maps_dungeon` ORDER BY `dungeon_key`"))
        {
            do
            {
                Field* fields = dungeonResult->Fetch();
                Dungeon dungeon;
                dungeon.Key = fields[0].Get<std::string>();
                dungeon.LfgDungeonId = fields[1].Get<uint32>();
                dungeon.LayoutKey = fields[2].Get<std::string>();
                dungeon.Name = fields[3].Get<std::string>();
                dungeon.MapId = fields[4].Get<uint32>();
                dungeon.Difficulty = fields[5].Get<uint8>();
                dungeon.UnlockLevel = static_cast<uint8>(fields[6].Get<uint32>());
                dungeon.ReferenceLevel = static_cast<uint8>(fields[7].Get<uint32>());
                dungeon.Enabled = fields[8].Get<uint8>() != 0;

                if (dungeon.Key.empty() || dungeon.LfgDungeonId == 0 || dungeon.LayoutKey.empty() ||
                    dungeon.MapId == 0 || dungeon.Difficulty > 1 || dungeon.UnlockLevel == 0 ||
                    dungeon.UnlockLevel > 80 || dungeon.ReferenceLevel == 0 ||
                    dungeon.ReferenceLevel > 80)
                {
                    LOG_ERROR("module",
                              "mod-dungeon-maps: skipping invalid dungeon row '{}' (map {}, difficulty {}, unlock {}, reference {})",
                              dungeon.Key, dungeon.MapId, dungeon.Difficulty,
                              dungeon.UnlockLevel, dungeon.ReferenceLevel);
                    continue;
                }
                _dungeons.emplace(dungeon.Key, dungeon);
            } while (dungeonResult->NextRow());
        }
        else
        {
            LOG_WARN("module", "mod-dungeon-maps: mod_dungeon_maps_dungeon is empty; no dungeon can be used");
            return;
        }

        if (QueryResult sliceResult = WorldDatabase.Query(
                "SELECT `slice_key`, `layout_key`, `name`, `start_x`, `start_y`, `start_z`, "
                "`start_o`, `unlock_level`, `enabled` FROM `mod_dungeon_maps_slice` "
                "ORDER BY `layout_key`, `slice_key`"))
        {
            do
            {
                Field* fields = sliceResult->Fetch();
                Slice slice;
                slice.Key = fields[0].Get<std::string>();
                slice.LayoutKey = fields[1].Get<std::string>();
                slice.Name = fields[2].Get<std::string>();
                slice.StartX = fields[3].Get<float>();
                slice.StartY = fields[4].Get<float>();
                slice.StartZ = fields[5].Get<float>();
                slice.StartO = fields[6].Get<float>();
                slice.UnlockLevel = static_cast<uint8>(fields[7].Get<uint32>());
                slice.Enabled = fields[8].Get<uint8>() != 0;

                if (slice.Key.empty() || slice.LayoutKey.empty() || slice.Name.empty() ||
                    !std::isfinite(slice.StartX) || !std::isfinite(slice.StartY) ||
                    !std::isfinite(slice.StartZ) || !std::isfinite(slice.StartO) ||
                    slice.UnlockLevel == 0 || slice.UnlockLevel > 80)
                {
                    LOG_ERROR("module",
                              "mod-dungeon-maps: skipping invalid slice row '{}' (layout {}, unlock {})",
                              slice.Key, slice.LayoutKey, slice.UnlockLevel);
                    continue;
                }
                _layoutSlices[slice.LayoutKey].push_back(slice.Key);
                _slices.emplace(slice.Key, slice);
            } while (sliceResult->NextRow());
        }

        if (QueryResult bossResult = WorldDatabase.Query(
                "SELECT `slice_key`, `encounter_id`, `heroic_encounter_id`, `boss_entry`, "
                "`boss_name`, `boss_order` FROM `mod_dungeon_maps_slice_boss` "
                "ORDER BY `slice_key`, `boss_order`, `encounter_id`"))
        {
            do
            {
                Field* fields = bossResult->Fetch();
                std::string const sliceKey = fields[0].Get<std::string>();
                uint32 const encounterId = fields[1].Get<uint32>();
                uint32 const heroicEncounterId = fields[2].Get<uint32>();
                uint32 const bossEntry = fields[3].Get<uint32>();
                std::string const bossName = fields[4].Get<std::string>();
                uint8 const bossOrder = fields[5].Get<uint8>();

                auto sliceIt = _slices.find(sliceKey);
                if (sliceIt == _slices.end())
                {
                    LOG_WARN("module", "mod-dungeon-maps: encounter {} references unknown slice '{}'",
                             encounterId, sliceKey);
                    continue;
                }
                if (!encounterId || !sDungeonEncounterStore.LookupEntry(encounterId))
                {
                    LOG_WARN("module", "mod-dungeon-maps: slice '{}' references missing encounter {}",
                             sliceKey, encounterId);
                    continue;
                }
                if (heroicEncounterId && !sDungeonEncounterStore.LookupEntry(heroicEncounterId))
                {
                    LOG_WARN("module", "mod-dungeon-maps: slice '{}' references missing heroic encounter {}",
                             sliceKey, heroicEncounterId);
                    continue;
                }
                if (bossEntry && !sObjectMgr->GetCreatureTemplate(bossEntry))
                {
                    LOG_WARN("module", "mod-dungeon-maps: slice '{}' references missing boss entry {}",
                             sliceKey, bossEntry);
                }
                sliceIt->second.Bosses.push_back(
                    {encounterId, heroicEncounterId, bossEntry, bossName, bossOrder});
            } while (bossResult->NextRow());
        }

        if (QueryResult itemResult = WorldDatabase.Query(
                "SELECT `item_entry`, `dungeon_key`, `slice_key`, `quality` "
                "FROM `mod_dungeon_maps_item` ORDER BY `item_entry`"))
        {
            do
            {
                Field* fields = itemResult->Fetch();
                Item item;
                item.ItemEntry = fields[0].Get<uint32>();
                item.DungeonKey = fields[1].Get<std::string>();
                item.SliceKey = fields[2].Get<std::string>();
                item.Quality = fields[3].Get<uint8>();

                auto dungeonIt = _dungeons.find(item.DungeonKey);
                auto sliceIt = _slices.find(item.SliceKey);
                if (dungeonIt == _dungeons.end() || sliceIt == _slices.end() ||
                    sliceIt->second.LayoutKey != dungeonIt->second.LayoutKey ||
                    item.Quality > 3 || !sObjectMgr->GetItemTemplate(item.ItemEntry))
                {
                    LOG_ERROR("module",
                              "mod-dungeon-maps: skipping invalid item row {} (dungeon '{}', slice '{}', quality {})",
                              item.ItemEntry, item.DungeonKey, item.SliceKey, item.Quality);
                    continue;
                }
                item.UnlockLevel = std::max(dungeonIt->second.UnlockLevel, sliceIt->second.UnlockLevel);
                _items.emplace(item.ItemEntry, item);
            } while (itemResult->NextRow());
        }

        for (auto const& entry : _dungeons)
        {
            if (_layoutSlices.find(entry.second.LayoutKey) == _layoutSlices.end())
            {
                LOG_WARN("module", "mod-dungeon-maps: dungeon '{}' has no slices for layout '{}'",
                         entry.first, entry.second.LayoutKey);
            }
        }

        LOG_INFO("module", "mod-dungeon-maps: loaded {} dungeon entries, {} slices, {} items",
                 _dungeons.size(), _slices.size(), _items.size());
    }

    void LoadLootPools()
    {
        _lootPools.clear();
        _chestLootPools.clear();

        static std::map<std::string, uint8> const qualityIndex =
        {
            {"common", 0}, {"uncommon", 1}, {"rare", 2}, {"epic", 3}
        };

        auto loadPools = [&qualityIndex](QueryResult const& result, uint8 maxKey,
                                         std::map<std::pair<uint8, uint8>, std::vector<uint32>>& pools)
        {
            if (!result)
                return;

            do
            {
                Field* fields = result->Fetch();
                uint8 const key = fields[0].Get<uint8>();
                std::string const quality = fields[1].Get<std::string>();
                uint32 const itemId = fields[2].Get<uint32>();
                auto const qit = qualityIndex.find(quality);
                if (key == 0 || key > maxKey || qit == qualityIndex.end() || !itemId)
                    continue;
                if (!sObjectMgr->GetItemTemplate(itemId))
                    continue;
                pools[{key, qit->second}].push_back(itemId);
            } while (result->NextRow());
        };

        QueryResult bracketResult = WorldDatabase.Query(
            "SELECT `bracket`, `quality`, `item_id` FROM `mod_dungeon_maps_pool` "
            "ORDER BY `bracket`, `quality`, `item_id`");
        if (!bracketResult)
            LOG_WARN("module", "mod-dungeon-maps: mod_dungeon_maps_pool is empty; loot scaling disabled");
        else
            loadPools(bracketResult, 16, _lootPools);

        QueryResult chestResult = WorldDatabase.Query(
            "SELECT `level`, `quality`, `item_id` FROM `mod_dungeon_maps_chest_pool` "
            "ORDER BY `level`, `quality`, `item_id`");
        if (!chestResult)
            LOG_WARN("module", "mod-dungeon-maps: mod_dungeon_maps_chest_pool is empty; chest gear uses bracket pools");
        else
            loadPools(chestResult, 80, _chestLootPools);

        LOG_INFO("module", "mod-dungeon-maps: loaded {} bracket loot pool(s), {} chest level pool(s)",
                 _lootPools.size(), _chestLootPools.size());
    }

    void EnsureSchema()
    {
        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS `character_dungeon_map_return` ("
            "`item_guid` INT UNSIGNED NOT NULL,"
            "`owner_guid` INT UNSIGNED NOT NULL,"
            "`return_map` INT UNSIGNED NOT NULL,"
            "`return_instance` INT UNSIGNED NOT NULL DEFAULT 0,"
            "`return_x` FLOAT NOT NULL,"
            "`return_y` FLOAT NOT NULL,"
            "`return_z` FLOAT NOT NULL,"
            "`return_o` FLOAT NOT NULL DEFAULT 0,"
            "`issued_map` INT UNSIGNED NOT NULL,"
            "`issued_instance` INT UNSIGNED NOT NULL DEFAULT 0,"
            "`created_ts` INT UNSIGNED NOT NULL,"
            "PRIMARY KEY (`item_guid`)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");

        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS `character_dungeon_map_member` ("
            "`owner_guid` INT UNSIGNED NOT NULL,"
            "`issued_map` INT UNSIGNED NOT NULL,"
            "`issued_instance` INT UNSIGNED NOT NULL,"
            "`return_map` INT UNSIGNED NOT NULL,"
            "`return_instance` INT UNSIGNED NOT NULL DEFAULT 0,"
            "`return_x` FLOAT NOT NULL,"
            "`return_y` FLOAT NOT NULL,"
            "`return_z` FLOAT NOT NULL,"
            "`return_o` FLOAT NOT NULL DEFAULT 0,"
            "`pending_eject` TINYINT UNSIGNED NOT NULL DEFAULT 0,"
            "`pending_beacon` TINYINT UNSIGNED NOT NULL DEFAULT 0,"
            "`beacon_granted` TINYINT UNSIGNED NOT NULL DEFAULT 0,"
            "`created_ts` INT UNSIGNED NOT NULL,"
            "PRIMARY KEY (`owner_guid`)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");
    }

    Dungeon const* FindDungeon(std::string const& key)
    {
        auto it = _dungeons.find(key);
        return it == _dungeons.end() ? nullptr : &it->second;
    }

    Slice const* FindSlice(std::string const& key)
    {
        auto it = _slices.find(key);
        return it == _slices.end() ? nullptr : &it->second;
    }

    Item const* FindItem(uint32_t itemEntry)
    {
        auto it = _items.find(itemEntry);
        return it == _items.end() ? nullptr : &it->second;
    }
}

namespace
{
    constexpr uint32 kMaxPartySize = 5;
    constexpr char const* kAddonPrefix = "DMAP";
    constexpr uint32 kRoleSelectionTimeoutSeconds = 180;
    constexpr uint32 kLootBagBaseEntry = 91000;
    constexpr uint32 kLootBagTiers = 4;
    constexpr uint32 kLootBagBrackets = 16;
    constexpr uint32 kLootBagFineTier = 2;

    struct ReturnRecord
    {
        uint32 ItemGuid = 0;
        uint32 OwnerGuid = 0;
        uint32 ReturnMap = 0;
        uint32 ReturnInstance = 0;
        float ReturnX = 0.0f;
        float ReturnY = 0.0f;
        float ReturnZ = 0.0f;
        float ReturnO = 0.0f;
        uint32 IssuedMap = 0;
        uint32 IssuedInstance = 0;
        uint32 CreatedTs = 0;
    };

    struct MemberRecord
    {
        uint32 OwnerGuid = 0;
        uint32 IssuedMap = 0;
        uint32 IssuedInstance = 0;
        uint32 ReturnMap = 0;
        uint32 ReturnInstance = 0;
        float ReturnX = 0.0f;
        float ReturnY = 0.0f;
        float ReturnZ = 0.0f;
        float ReturnO = 0.0f;
        bool PendingEject = false;
        bool PendingBeacon = false;
        bool BeaconGranted = false;
        uint32 CreatedTs = 0;
    };

    struct PartyMemberPlan
    {
        Player* Member = nullptr;
        uint8 Role = 0;
        uint32 ReturnMap = 0;
        uint32 ReturnInstance = 0;
        float ReturnX = 0.0f;
        float ReturnY = 0.0f;
        float ReturnZ = 0.0f;
        float ReturnO = 0.0f;
    };

    struct BindTarget
    {
        ObjectGuid Guid;
        Player* PlayerPtr = nullptr;
        uint32 PreviousInstanceId = 0;
    };

    struct PendingRoleSelection
    {
        ObjectGuid OwnerGuid;
        ObjectGuid ItemGuid;
        uint32 MapItemEntry = 0;
        std::vector<ObjectGuid> Members;
        std::map<ObjectGuid, uint8> Roles;
        bool Casting = false;
        bool Cursed = false;
        uint32 CreatedTs = 0;
    };

    std::map<ObjectGuid, PendingRoleSelection> _roleSelections;
    std::mutex _roleSelectionsMutex;

    uint32 NowEpoch()
    {
        return static_cast<uint32>(std::time(nullptr));
    }

    void RollbackBindings(std::vector<BindTarget> const& bound, uint32 mapId, InstanceSave* save,
                          Difficulty difficulty)
    {
        for (auto it = bound.rbegin(); it != bound.rend(); ++it)
        {
            if (it->PreviousInstanceId != 0)
            {
                if (InstanceSave* previous = sInstanceSaveMgr->GetInstanceSave(it->PreviousInstanceId))
                {
                    sInstanceSaveMgr->PlayerBindToInstance(it->Guid, previous, false, it->PlayerPtr);
                    continue;
                }
            }

            sInstanceSaveMgr->PlayerUnbindInstance(
                it->Guid, mapId, difficulty, true, it->PlayerPtr);
        }

        if (save)
            sInstanceSaveMgr->DeleteInstanceSaveIfNeeded(save, false);
    }

    struct DifficultyGuard
    {
        Group* GroupPtr = nullptr;
        Difficulty PreviousGroup = DUNGEON_DIFFICULTY_NORMAL;
        std::vector<std::pair<Player*, Difficulty>> PreviousPlayers;
        bool Active = false;

        void Apply(Group* group, std::vector<PartyMemberPlan> const& plans, Difficulty difficulty)
        {
            GroupPtr = group;
            if (group)
            {
                PreviousGroup = group->GetDifficulty(false);
                group->SetDungeonDifficulty(difficulty);
            }
            else
            {
                for (PartyMemberPlan const& plan : plans)
                {
                    if (!plan.Member)
                        continue;
                    PreviousPlayers.emplace_back(plan.Member, plan.Member->GetDungeonDifficulty());
                    plan.Member->SetDungeonDifficulty(difficulty);
                }
            }
            Active = true;
        }

        ~DifficultyGuard()
        {
            Restore();
        }

        void Restore()
        {
            if (!Active)
                return;
            if (GroupPtr)
                GroupPtr->SetDungeonDifficulty(PreviousGroup);
            else
            {
                for (auto const& entry : PreviousPlayers)
                    if (entry.first)
                        entry.first->SetDungeonDifficulty(entry.second);
            }
            Active = false;
        }

        void Commit()
        {
            Active = false;
        }
    };

    bool LoadReturnRecord(uint32 itemGuid, uint32 ownerGuid, ReturnRecord& record)
    {
        QueryResult result = CharacterDatabase.Query(
            "SELECT `return_map`, `return_instance`, `return_x`, `return_y`, `return_z`, `return_o`, "
            "`issued_map`, `issued_instance`, `created_ts` "
            "FROM `character_dungeon_map_return` "
            "WHERE `item_guid` = {} AND `owner_guid` = {} LIMIT 1",
            itemGuid, ownerGuid);
        if (!result)
            return false;

        Field* fields = result->Fetch();
        record.ItemGuid = itemGuid;
        record.OwnerGuid = ownerGuid;
        record.ReturnMap = fields[0].Get<uint32>();
        record.ReturnInstance = fields[1].Get<uint32>();
        record.ReturnX = fields[2].Get<float>();
        record.ReturnY = fields[3].Get<float>();
        record.ReturnZ = fields[4].Get<float>();
        record.ReturnO = fields[5].Get<float>();
        record.IssuedMap = fields[6].Get<uint32>();
        record.IssuedInstance = fields[7].Get<uint32>();
        record.CreatedTs = fields[8].Get<uint32>();
        return true;
    }

    void DeleteReturnRecord(uint32 itemGuid, uint32 ownerGuid)
    {
        CharacterDatabase.DirectExecute(
            "DELETE FROM `character_dungeon_map_return` WHERE `item_guid` = {} AND `owner_guid` = {}",
            itemGuid, ownerGuid);
    }

    void InsertReturnRecord(uint32 itemGuid, uint32 ownerGuid,
                            uint32 returnMap, uint32 returnInstance,
                            float x, float y, float z, float o,
                            uint32 issuedMap, uint32 issuedInstance, uint32 createdTs)
    {
        CharacterDatabase.DirectExecute(
            "INSERT INTO `character_dungeon_map_return` "
            "(`item_guid`, `owner_guid`, `return_map`, `return_instance`, `return_x`, `return_y`, "
            "`return_z`, `return_o`, `issued_map`, `issued_instance`, `created_ts`) "
            "VALUES ({},{},{},{},{},{},{},{},{},{},{})",
            itemGuid, ownerGuid, returnMap, returnInstance, x, y, z, o,
            issuedMap, issuedInstance, createdTs);
    }

    bool LoadMemberRecord(uint32 ownerGuid, MemberRecord& record)
    {
        QueryResult result = CharacterDatabase.Query(
            "SELECT `issued_map`, `issued_instance`, `return_map`, `return_instance`, "
            "`return_x`, `return_y`, `return_z`, `return_o`, `pending_eject`, "
            "`pending_beacon`, `beacon_granted`, `created_ts` "
            "FROM `character_dungeon_map_member` WHERE `owner_guid` = {} LIMIT 1",
            ownerGuid);
        if (!result)
            return false;

        Field* fields = result->Fetch();
        record.OwnerGuid = ownerGuid;
        record.IssuedMap = fields[0].Get<uint32>();
        record.IssuedInstance = fields[1].Get<uint32>();
        record.ReturnMap = fields[2].Get<uint32>();
        record.ReturnInstance = fields[3].Get<uint32>();
        record.ReturnX = fields[4].Get<float>();
        record.ReturnY = fields[5].Get<float>();
        record.ReturnZ = fields[6].Get<float>();
        record.ReturnO = fields[7].Get<float>();
        record.PendingEject = fields[8].Get<uint8>() != 0;
        record.PendingBeacon = fields[9].Get<uint8>() != 0;
        record.BeaconGranted = fields[10].Get<uint8>() != 0;
        record.CreatedTs = fields[11].Get<uint32>();
        return true;
    }

    void SaveMemberRecord(uint32 ownerGuid, uint32 issuedMap, uint32 issuedInstance,
                          uint32 returnMap, uint32 returnInstance,
                          float x, float y, float z, float o, uint32 createdTs)
    {
        CharacterDatabase.DirectExecute(
            "REPLACE INTO `character_dungeon_map_member` "
            "(`owner_guid`, `issued_map`, `issued_instance`, `return_map`, `return_instance`, "
            "`return_x`, `return_y`, `return_z`, `return_o`, `pending_eject`, `pending_beacon`, "
            "`beacon_granted`, `created_ts`) "
            "VALUES ({},{},{},{},{},{},{},{},{},0,0,0,{})",
            ownerGuid, issuedMap, issuedInstance, returnMap, returnInstance,
            x, y, z, o, createdTs);

        std::lock_guard<std::mutex> lock(_pendingMutex);
        _pendingEjectGuids.erase(ownerGuid);
        _pendingBeaconGuids.erase(ownerGuid);
    }

    void DeleteMemberRecord(uint32 ownerGuid)
    {
        CharacterDatabase.DirectExecute(
            "DELETE FROM `character_dungeon_map_member` WHERE `owner_guid` = {}", ownerGuid);

        std::lock_guard<std::mutex> lock(_pendingMutex);
        _pendingEjectGuids.erase(ownerGuid);
        _pendingBeaconGuids.erase(ownerGuid);
    }

    void SetMemberPendingEject(uint32 ownerGuid)
    {
        CharacterDatabase.DirectExecute(
            "UPDATE `character_dungeon_map_member` SET `pending_eject` = 1 WHERE `owner_guid` = {}",
            ownerGuid);
    }

    void SetMemberBeaconState(uint32 ownerGuid, bool pending, bool granted)
    {
        CharacterDatabase.DirectExecute(
            "UPDATE `character_dungeon_map_member` SET `pending_beacon` = {}, `beacon_granted` = {} "
            "WHERE `owner_guid` = {}",
            uint32(pending ? 1 : 0), uint32(granted ? 1 : 0), ownerGuid);
    }

    void RecalculateRunParty(DungeonRun& run)
    {
        run.PartySize = static_cast<uint8>(run.Members.size());
        run.Tanks = 0;
        run.Healers = 0;
        run.Damages = 0;
        uint32 levelSum = 0;
        for (auto const& entry : run.Members)
        {
            levelSum += entry.second.Level;
            switch (entry.second.Role)
            {
                case lfg::PLAYER_ROLE_TANK:
                    ++run.Tanks;
                    break;
                case lfg::PLAYER_ROLE_HEALER:
                    ++run.Healers;
                    break;
                case lfg::PLAYER_ROLE_DAMAGE:
                    ++run.Damages;
                    break;
                default:
                    break;
            }
        }

        if (run.PartySize)
            run.EffectiveLevel = static_cast<uint8>(
                std::clamp<uint32>(levelSum / run.PartySize, 1, 80));
    }

    void RegisterRun(DungeonMaps::Item const& item, DungeonMaps::Dungeon const& dungeon,
                     DungeonMaps::Slice const& slice, uint32 instanceId,
                     std::vector<PartyMemberPlan> const& plans, ObjectGuid ownerGuid,
                     bool cursed)
    {
        DungeonRun run;
        run.Key = dungeon.Key;
        run.SliceKey = slice.Key;
        run.ItemEntry = item.ItemEntry;
        run.Quality = item.Quality;
        run.MapId = dungeon.MapId;
        run.InstanceId = instanceId;
        run.OwnerGuid = ownerGuid;
        run.Cursed = cursed && _config.MapModifiersEnable;
        run.StartedAtMs = getMSTime();

        for (PartyMemberPlan const& plan : plans)
        {
            uint32 const guid = plan.Member->GetGUID().GetCounter();
            run.PartyGuids.insert(guid);
            run.Members[guid] = RunMemberInfo{plan.Role, plan.Member->GetLevel()};
        }
        RecalculateRunParty(run);
        for (DungeonMaps::SliceBoss const& boss : slice.Bosses)
        {
            uint32 const encounterId = dungeon.Difficulty && boss.HeroicEncounterId
                ? boss.HeroicEncounterId : boss.EncounterId;
            if (encounterId)
                run.RequiredEncounters.insert(encounterId);
        }
        RollMapModifiers(run);

        CreatureAffixes::Manager::instance().SetInstanceRollMultiplier(
            run.MapId, run.InstanceId, RunAffixMultiplier(run));

        LOG_INFO("module",
                 "mod-dungeon-maps: registered run {} slice {} map {} instance {} level {} party {} "
                 "(tank {} healer {} damage {}) cursed {} modifiers [{}]",
                 run.Key, run.SliceKey, run.MapId, run.InstanceId,
                 uint32(run.EffectiveLevel), uint32(run.PartySize),
                 uint32(run.Tanks), uint32(run.Healers), uint32(run.Damages),
                 run.Cursed ? "yes" : "no", BuildModifierSummary(run));

        std::lock_guard<std::mutex> lock(_runsMutex);
        _runs[{run.MapId, run.InstanceId}] = std::move(run);
    }

    void UnregisterRun(uint32 mapId, uint32 instanceId)
    {
        CreatureAffixes::Manager::instance().ClearInstanceRollMultiplier(mapId, instanceId);
        std::lock_guard<std::mutex> lock(_runsMutex);
        _runs.erase({mapId, instanceId});
    }

    bool GetRun(uint32 mapId, uint32 instanceId, DungeonRun& run)
    {
        std::lock_guard<std::mutex> lock(_runsMutex);
        auto it = _runs.find({mapId, instanceId});
        if (it == _runs.end())
            return false;
        run = it->second;
        return true;
    }

    void RemoveRunMemberByGuid(uint32 ownerGuid, uint32 mapId, uint32 instanceId)
    {
        bool empty = false;
        {
            std::lock_guard<std::mutex> lock(_runsMutex);
            auto it = _runs.find({mapId, instanceId});
            if (it == _runs.end())
                return;

            it->second.PartyGuids.erase(ownerGuid);
            it->second.Members.erase(ownerGuid);
            RecalculateRunParty(it->second);
            empty = it->second.Members.empty();
        }

        if (empty)
            UnregisterRun(mapId, instanceId);
    }

    uint8 LevelBracket(uint8 level)
    {
        if (level <= 1)
            return 1;
        return std::min<uint8>(static_cast<uint8>(kLootBagBrackets),
                               static_cast<uint8>((level - 1) / 5 + 1));
    }

    uint32 SatchelItemForLevel(uint8 level)
    {
        uint8 const bracket = LevelBracket(level);
        uint32 const fineEntry = kLootBagBaseEntry + (bracket - 1) * kLootBagTiers + kLootBagFineTier;
        if (sObjectMgr->GetItemTemplate(fineEntry))
            return fineEntry;

        // The loot-bag custom SQL is optional on an older realm; fall back to
        // the stock leveling satchels so boss rewards still land.
        static constexpr uint32 stockSatchels[] = {51999, 52000, 52001, 52002, 52003, 52004, 52005};
        uint8 index = 6;
        if (level <= 29)
            index = 0;
        else if (level <= 40)
            index = 1;
        else if (level <= 49)
            index = 2;
        else if (level <= 56)
            index = 3;
        else if (level <= 61)
            index = 4;
        else if (level <= 65)
            index = 5;
        return stockSatchels[index];
    }

    bool BuildPartyPlans(Player* user, uint32 mapItemEntry, std::vector<PartyMemberPlan>& plans,
                         DungeonMaps::Item const*& itemDef, DungeonMaps::Dungeon const*& dungeon,
                         DungeonMaps::Slice const*& slice, std::string& reason,
                         std::map<ObjectGuid, uint8> const* selectedRoles = nullptr,
                         bool requireRoles = false)
    {
        plans.clear();
        itemDef = nullptr;
        dungeon = nullptr;
        slice = nullptr;

        DungeonMaps::Config const& config = DungeonMaps::GetConfig();
        if (!config.Enable)
        {
            reason = "Dungeon maps are disabled.";
            return false;
        }

        if (!user || !user->IsInWorld() || !user->IsAlive() || !user->GetMap())
        {
            reason = "You cannot use a dungeon map right now.";
            return false;
        }

        if (user->InBattleground() || user->InArena())
        {
            reason = "Dungeon maps cannot be used in a battleground or arena.";
            return false;
        }

        if (user->GetInstanceId() != 0)
        {
            reason = "Dungeon maps cannot be used while inside an instance.";
            return false;
        }

        if (!sObjectMgr->GetItemTemplate(config.ReturnItemEntry))
        {
            reason = "The dungeon return item is not configured.";
            return false;
        }

        itemDef = DungeonMaps::FindItem(mapItemEntry);
        if (!itemDef)
        {
            reason = "This dungeon map is unavailable.";
            return false;
        }
        dungeon = DungeonMaps::FindDungeon(itemDef->DungeonKey);
        slice = DungeonMaps::FindSlice(itemDef->SliceKey);
        if (!dungeon || !dungeon->Enabled || !slice || !slice->Enabled)
        {
            reason = "This dungeon map is unavailable.";
            return false;
        }
        if (user->GetLevel() < itemDef->UnlockLevel)
        {
            reason = "You must be level " + std::to_string(itemDef->UnlockLevel) +
                     " to use this dungeon map.";
            return false;
        }

        std::vector<Player*> members;
        if (Group* group = user->GetGroup())
        {
            if (group->isRaidGroup())
            {
                reason = "Dungeon maps require a party of at most five players.";
                return false;
            }

            for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
            {
                if (Player* member = itr->GetSource())
                    members.push_back(member);
            }
        }
        else
        {
            members.push_back(user);
        }

        if (std::find(members.begin(), members.end(), user) == members.end())
            members.push_back(user);

        if (members.empty() || members.size() > kMaxPartySize)
        {
            reason = "Dungeon maps require a party of 1 to 5 online players.";
            return false;
        }

        bool const multiMember = members.size() > 1;
        for (Player* member : members)
        {
            if (!member || !member->IsInWorld() || !member->IsAlive() || !member->GetMap() ||
                member->IsInFlight() || member->IsBeingTeleported() ||
                member->InBattleground() || member->InArena() || member->GetInstanceId() != 0)
            {
                reason = multiMember
                    ? "Every party member must be online, alive and outside an instance to use a dungeon map."
                    : "You cannot use a dungeon map right now.";
                return false;
            }

            uint8 role = 0;
            if (selectedRoles)
            {
                auto const it = selectedRoles->find(member->GetGUID());
                if (it != selectedRoles->end())
                    role = it->second;
            }

            if (requireRoles && !role)
            {
                reason = multiMember
                    ? "Every party member must choose a dungeon map role."
                    : "Choose a dungeon map role to use the map.";
                return false;
            }

            PartyMemberPlan plan;
            plan.Member = member;
            plan.Role = role;
            plan.ReturnMap = member->GetMapId();
            plan.ReturnInstance = member->GetInstanceId();
            plan.ReturnX = member->GetPositionX();
            plan.ReturnY = member->GetPositionY();
            plan.ReturnZ = member->GetPositionZ();
            plan.ReturnO = member->GetOrientation();
            plans.push_back(std::move(plan));
        }

        return true;
    }

    bool ValidateReturnUse(Player* player, Item* item, ReturnRecord& record, std::string& reason)
    {
        DungeonMaps::Config const& config = DungeonMaps::GetConfig();
        if (!config.Enable)
        {
            reason = "Dungeon maps are disabled.";
            return false;
        }

        if (!player || !player->IsInWorld() || !player->IsAlive() || !item)
        {
            reason = "You cannot use that return item right now.";
            return false;
        }

        if (item->GetEntry() != config.ReturnItemEntry)
        {
            reason = "This is not a dungeon return item.";
            return false;
        }

        if (item->GetOwnerGUID() != player->GetGUID())
        {
            reason = "This return item does not belong to you.";
            return false;
        }

        if (player->IsBeingTeleported() || player->IsInFlight())
        {
            reason = "You cannot use that return item right now.";
            return false;
        }

        if (!LoadReturnRecord(item->GetGUID().GetCounter(), player->GetGUID().GetCounter(), record))
        {
            reason = "This return item has no stored location.";
            return false;
        }

        if (record.IssuedInstance == 0 ||
            player->GetMapId() != record.IssuedMap ||
            player->GetInstanceId() != record.IssuedInstance)
        {
            reason = "This return item can only be used inside its dungeon.";
            return false;
        }

        return true;
    }

    void Notify(Player* player, std::string const& message)
    {
        if (player && !message.empty())
            player->SendSystemMessage(message);
    }

    void RejectItemUse(Player* player, Item* item, std::string const& message)
    {
        Notify(player, message);
        if (!player)
            return;

        if (item)
            player->SendEquipError(EQUIP_ERR_NONE, item, nullptr);

        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(DungeonMaps::DungeonMapSpellId))
            Spell::SendCastResult(player, spellInfo, 0, SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW);
    }

    uint8 RoleFromToken(std::string const& token)
    {
        if (token == "tank")
            return lfg::PLAYER_ROLE_TANK;
        if (token == "healer")
            return lfg::PLAYER_ROLE_HEALER;
        if (token == "damage")
            return lfg::PLAYER_ROLE_DAMAGE;
        return 0;
    }

    char const* RoleLabel(uint8 role)
    {
        switch (role)
        {
            case lfg::PLAYER_ROLE_TANK: return "Tank";
            case lfg::PLAYER_ROLE_HEALER: return "Healer";
            case lfg::PLAYER_ROLE_DAMAGE: return "Damage";
            default: return "Unknown";
        }
    }

    void SendAddon(Player* player, std::string const& body)
    {
        if (!player)
            return;

        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_WHISPER, LANG_ADDON, player, player,
                                     std::string(kAddonPrefix) + "\t" + body);
        player->SendDirectMessage(&data);
    }

    void CloseRoleMenu(Player* player)
    {
        if (player)
            SendAddon(player, "close");
    }

    void SendRoleMenu(Player* player, bool isOwner)
    {
        if (!player || !player->GetSession())
            return;

        SendAddon(player, isOwner ? "role\towner" : "role");
        Notify(player, "Choose your role for the dungeon map.");
    }

    std::string BuildTrackerPayload(DungeonRun const& run)
    {
        DungeonMaps::Dungeon const* dungeon = DungeonMaps::FindDungeon(run.Key);
        DungeonMaps::Slice const* slice = DungeonMaps::FindSlice(run.SliceKey);
        if (!dungeon || !slice)
            return {};

        std::string const title = !slice->Name.empty() ? slice->Name : dungeon->Name;

        uint32 total = 0;
        uint32 done = 0;
        std::string bosses;
        for (DungeonMaps::SliceBoss const& boss : slice->Bosses)
        {
            uint32 const encounterId = dungeon->Difficulty && boss.HeroicEncounterId
                ? boss.HeroicEncounterId : boss.EncounterId;
            if (!encounterId)
                continue;

            ++total;
            bool const defeated = run.DefeatedEncounters.count(encounterId) != 0;
            if (defeated)
                ++done;
            bosses += "\t" + boss.BossName + "|" + (defeated ? "1" : "0");
        }

        return "tracker\t" + title + "\t" + std::to_string(done) + "/" +
               std::to_string(total) + bosses;
    }

    std::string BuildModifierPayload(DungeonRun const& run)
    {
        std::string payload = "mods";
        if (run.Cursed)
            payload += "\tCursed";
        for (uint8 id : run.Modifiers)
            payload += std::string("\t") + MapModifierName(id);
        return payload;
    }

    std::string BuildRunStatusPayload(DungeonRun const& run)
    {
        return "run\t" + std::to_string(RunElapsedSeconds(run)) + "\t" +
               (run.PerfectRun ? "1" : "0") + "\t" + std::to_string(RunParSeconds(run));
    }

    void SendTracker(Player* player, Map* map, DungeonRun const& run)
    {
        if (!player || !map)
            return;

        std::string const payload = BuildTrackerPayload(run);
        if (!payload.empty())
            SendAddon(player, payload);
        SendAddon(player, BuildModifierPayload(run));
        SendAddon(player, BuildRunStatusPayload(run));
    }

    void SendTrackerToRun(Map* map, DungeonRun const& run)
    {
        if (!map)
            return;

        for (MapReference const& ref : map->GetPlayers())
        {
            Player* member = ref.GetSource();
            if (!member || !member->IsInWorld() ||
                member->GetInstanceId() != run.InstanceId ||
                !run.PartyGuids.count(member->GetGUID().GetCounter()))
                continue;
            SendTracker(member, map, run);
        }
    }

    std::vector<ObjectGuid> PruneExpiredRoleSelections()
    {
        std::vector<ObjectGuid> expired;
        uint32 const now = NowEpoch();
        std::lock_guard<std::mutex> lock(_roleSelectionsMutex);
        for (auto it = _roleSelections.begin(); it != _roleSelections.end();)
        {
            uint32 const created = it->second.CreatedTs;
            if (now > created && now - created > kRoleSelectionTimeoutSeconds)
            {
                expired.insert(expired.end(), it->second.Members.begin(), it->second.Members.end());
                it = _roleSelections.erase(it);
            }
            else
                ++it;
        }
        return expired;
    }

    void NotifyExpiredRoleSelections(std::vector<ObjectGuid> const& expired)
    {
        for (ObjectGuid const& guid : expired)
        {
            if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
            {
                CloseRoleMenu(player);
                Notify(player, "Dungeon map role selection expired.");
            }
        }
    }

    void CancelRoleSelection(ObjectGuid ownerGuid, std::string const& message)
    {
        std::vector<ObjectGuid> members;
        {
            std::lock_guard<std::mutex> lock(_roleSelectionsMutex);
            auto it = _roleSelections.find(ownerGuid);
            if (it != _roleSelections.end())
            {
                members = it->second.Members;
                _roleSelections.erase(it);
            }
        }

        for (ObjectGuid const& guid : members)
        {
            if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
            {
                CloseRoleMenu(player);
                Notify(player, message);
            }
        }
    }

    bool TakeRoleSelection(ObjectGuid ownerGuid, std::map<ObjectGuid, uint8>& roles, bool& cursed)
    {
        std::lock_guard<std::mutex> lock(_roleSelectionsMutex);
        auto it = _roleSelections.find(ownerGuid);
        if (it == _roleSelections.end())
            return false;

        roles = it->second.Roles;
        cursed = it->second.Cursed;
        _roleSelections.erase(it);
        return true;
    }

    bool BeginRoleSelection(Player* user, Item* item, std::string& reason)
    {
        if (!item || !DungeonMaps::FindItem(item->GetEntry()))
        {
            reason = "This is not a dungeon map.";
            return false;
        }

        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Item const* itemDef = nullptr;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        DungeonMaps::Slice const* slice = nullptr;
        if (!BuildPartyPlans(user, item->GetEntry(), plans, itemDef, dungeon, slice, reason))
            return false;

        PendingRoleSelection pending;
        pending.OwnerGuid = user->GetGUID();
        pending.ItemGuid = item->GetGUID();
        pending.MapItemEntry = item->GetEntry();
        pending.CreatedTs = NowEpoch();
        for (PartyMemberPlan const& plan : plans)
        {
            pending.Members.push_back(plan.Member->GetGUID());
            pending.Roles[plan.Member->GetGUID()] = 0;
        }

        NotifyExpiredRoleSelections(PruneExpiredRoleSelections());

        {
            std::lock_guard<std::mutex> lock(_roleSelectionsMutex);
            for (auto const& entry : _roleSelections)
            {
                for (ObjectGuid const& memberGuid : pending.Members)
                {
                    if (std::find(entry.second.Members.begin(), entry.second.Members.end(), memberGuid) !=
                        entry.second.Members.end())
                    {
                        reason = "A dungeon map role selection is already in progress for your party.";
                        return false;
                    }
                }
            }

            _roleSelections[pending.OwnerGuid] = pending;
        }

        for (PartyMemberPlan const& plan : plans)
            SendRoleMenu(plan.Member, plan.Member && plan.Member->GetGUID() == pending.OwnerGuid);
        return true;
    }

    bool StartMapCast(PendingRoleSelection const& selection, std::string& reason)
    {
        Player* owner = ObjectAccessor::FindConnectedPlayer(selection.OwnerGuid);
        if (!owner || !owner->IsInWorld() || !owner->IsAlive() || !owner->GetMap())
        {
            reason = "The dungeon map owner is no longer available.";
            return false;
        }

        Item* item = owner->GetItemByGuid(selection.ItemGuid);
        if (!item || item->GetEntry() != selection.MapItemEntry)
        {
            reason = "The dungeon map is no longer in your inventory.";
            return false;
        }

        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Item const* itemDef = nullptr;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        DungeonMaps::Slice const* slice = nullptr;
        if (!BuildPartyPlans(owner, selection.MapItemEntry, plans, itemDef, dungeon, slice, reason,
                             &selection.Roles, true))
            return false;

        SpellCastResult const result = owner->CastSpell(
            owner, DungeonMaps::DungeonMapSpellId, false, item);
        if (result != SPELL_CAST_OK)
        {
            reason = "Could not start the dungeon map cast.";
            LOG_DEBUG("module", "mod-dungeon-maps: cast start failed for {} (result {})",
                      owner->GetName(), uint32(result));
            return false;
        }

        Notify(owner, "Roles chosen; casting the dungeon map.");
        return true;
    }

    void HandleRoleSelection(Player* player, uint8 role, bool cursed)
    {
        if (!player || !role)
            return;

        NotifyExpiredRoleSelections(PruneExpiredRoleSelections());

        ObjectGuid ownerGuid;
        PendingRoleSelection snapshot;
        bool alreadyChosen = false;
        bool allChosen = false;
        {
            std::lock_guard<std::mutex> lock(_roleSelectionsMutex);
            for (auto& entry : _roleSelections)
            {
                PendingRoleSelection& session = entry.second;
                if (std::find(session.Members.begin(), session.Members.end(), player->GetGUID()) ==
                    session.Members.end())
                    continue;

                ownerGuid = entry.first;
                // Only the map owner chooses the cursed modifier; member menus
                // never show the checkbox, but ignore a stray flag defensively.
                if (player->GetGUID() == entry.first)
                    session.Cursed = cursed;
                if (session.Casting || session.Roles[player->GetGUID()] != 0)
                {
                    alreadyChosen = true;
                    break;
                }

                session.Roles[player->GetGUID()] = role;
                allChosen = true;
                for (ObjectGuid const& memberGuid : session.Members)
                {
                    if (session.Roles[memberGuid] == 0)
                    {
                        allChosen = false;
                        break;
                    }
                }

                if (allChosen)
                {
                    session.Casting = true;
                    snapshot = session;
                }
                break;
            }
        }

        CloseRoleMenu(player);
        if (ownerGuid.IsEmpty())
        {
            Notify(player, "No dungeon map role selection is active.");
            return;
        }
        if (alreadyChosen)
        {
            Notify(player, "You have already chosen a role for this dungeon map.");
            return;
        }

        Notify(player, std::string("Role selected: ") + RoleLabel(role) + ".");
        if (!allChosen)
            return;

        std::string reason;
        if (!StartMapCast(snapshot, reason))
        {
            CancelRoleSelection(ownerGuid, reason.empty() ? "Could not start the dungeon map." : reason);
            return;
        }

        for (ObjectGuid const& memberGuid : snapshot.Members)
        {
            if (Player* member = ObjectAccessor::FindConnectedPlayer(memberGuid))
                CloseRoleMenu(member);
        }
    }

    bool HandleAddonChat(Player* player, uint32 type, uint32 language, std::string& msg, Player* receiver)
    {
        if (!player || player != receiver || language != LANG_ADDON || type != CHAT_MSG_WHISPER)
            return true;

        constexpr char const* prefix = "DMAP\trole\t";
        static constexpr size_t prefixLength = sizeof("DMAP\trole\t") - 1;
        if (msg.compare(0, prefixLength, prefix) != 0)
            return true;

        std::string const payload = msg.substr(prefixLength);
        std::string token = payload;
        bool cursed = false;
        if (size_t const tab = payload.find('\t'); tab != std::string::npos)
        {
            token = payload.substr(0, tab);
            std::string const flag = payload.substr(tab + 1);
            cursed = flag == "1" || flag == "cursed";
        }
        if (uint8 const role = RoleFromToken(token))
            HandleRoleSelection(player, role, cursed);
        return false;
    }

    bool ExecuteMapItemUse(Player* user, Item* item, Spell* spell)
    {
        if (!item || !DungeonMaps::FindItem(item->GetEntry()))
        {
            Notify(user, "This is not a dungeon map.");
            return false;
        }

        std::map<ObjectGuid, uint8> selectedRoles;
        bool cursed = false;
        if (!TakeRoleSelection(user->GetGUID(), selectedRoles, cursed))
        {
            Notify(user, "Dungeon map role selection is no longer active.");
            return false;
        }

        std::string reason;
        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Item const* itemDef = nullptr;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        DungeonMaps::Slice const* slice = nullptr;
        if (!BuildPartyPlans(user, item->GetEntry(), plans, itemDef, dungeon, slice, reason,
                             &selectedRoles, true))
        {
            Notify(user, reason);
            return false;
        }

        MapEntry const* mapEntry = sMapStore.LookupEntry(dungeon->MapId);
        if (!mapEntry || !mapEntry->IsDungeon() ||
            !sObjectMgr->GetInstanceTemplate(dungeon->MapId) ||
            !MapMgr::IsValidMapCoord(dungeon->MapId, slice->StartX, slice->StartY,
                                     slice->StartZ, slice->StartO))
        {
            Notify(user, "The configured dungeon entrance is unavailable.");
            return false;
        }

        Difficulty const difficulty = dungeon->Difficulty
            ? DUNGEON_DIFFICULTY_HEROIC : DUNGEON_DIFFICULTY_NORMAL;
        Group* group = user->GetGroup();
        DifficultyGuard difficultyGuard;
        difficultyGuard.Apply(group, plans, difficulty);

        std::vector<BindTarget> targets;
        auto addBindTarget = [&targets, dungeon, difficulty](ObjectGuid guid, Player* player) -> bool
        {
            if (guid.IsEmpty())
                return true;

            for (BindTarget const& target : targets)
                if (target.Guid == guid)
                    return true;

            InstancePlayerBind* existing = sInstanceSaveMgr->PlayerGetBoundInstance(
                guid, dungeon->MapId, difficulty);
            if (existing && existing->perm)
                return false;

            BindTarget target;
            target.Guid = guid;
            target.PlayerPtr = player;
            target.PreviousInstanceId = existing && existing->save
                ? existing->save->GetInstanceId() : 0;
            targets.push_back(target);
            return true;
        };

        for (PartyMemberPlan const& plan : plans)
        {
            if (!addBindTarget(plan.Member->GetGUID(), plan.Member))
            {
                Notify(user,
                       "A party member is permanently bound to another instance of this dungeon.");
                return false;
            }
        }

        if (group)
        {
            ObjectGuid const leaderGuid = group->GetLeaderGUID();
            if (!addBindTarget(leaderGuid, ObjectAccessor::FindConnectedPlayer(leaderGuid)))
            {
                Notify(user,
                       "The party leader is permanently bound to another instance of this dungeon.");
                return false;
            }
        }

        uint32 const instanceId = sMapMgr->GenerateInstanceId();
        InstanceSave* save = sInstanceSaveMgr->AddInstanceSave(
            dungeon->MapId, instanceId, difficulty);
        if (!save)
        {
            Notify(user, "Could not create a fresh dungeon instance.");
            return false;
        }

        std::vector<BindTarget> bound;
        bound.reserve(targets.size());
        for (BindTarget const& target : targets)
        {
            sInstanceSaveMgr->PlayerCreateBoundInstancesMaps(target.Guid);
            if (!sInstanceSaveMgr->PlayerBindToInstance(
                    target.Guid, save, false, target.PlayerPtr))
            {
                RollbackBindings(bound, dungeon->MapId, save, difficulty);
                Notify(user, "Could not bind every party member to the dungeon instance.");
                return false;
            }
            bound.push_back(target);
        }

        RegisterRun(*itemDef, *dungeon, *slice, instanceId, plans, user->GetGUID(), cursed);

        Map* instanceMap = sMapMgr->CreateMap(dungeon->MapId, user);
        if (!instanceMap || instanceMap->GetInstanceId() != instanceId ||
            instanceMap->GetDifficulty() != difficulty)
        {
            UnregisterRun(dungeon->MapId, instanceId);
            RollbackBindings(bound, dungeon->MapId, save, difficulty);
            Notify(user, "Could not create a fresh instance of " + slice->Name + ".");
            return false;
        }

        for (PartyMemberPlan const& plan : plans)
        {
            if (sMapMgr->PlayerCannotEnter(dungeon->MapId, plan.Member, false) != Map::CAN_ENTER)
            {
                UnregisterRun(dungeon->MapId, instanceId);
                RollbackBindings(bound, dungeon->MapId, save, difficulty);
                Notify(user, "A party member cannot enter " + slice->Name + " right now.");
                return false;
            }
        }

        uint32 const createdTs = NowEpoch();
        for (PartyMemberPlan const& plan : plans)
        {
            SaveMemberRecord(plan.Member->GetGUID().GetCounter(), dungeon->MapId, instanceId,
                             plan.ReturnMap, plan.ReturnInstance, plan.ReturnX, plan.ReturnY,
                             plan.ReturnZ, plan.ReturnO, createdTs);
        }

        // Destroy the map before the far teleport so the client receives the
        // inventory update while the caster is still in world.
        uint32 const mapEntryId = item->GetEntry();
        uint32 itemCount = 1;
        user->DestroyItemCount(item, itemCount, true);
        if (spell)
        {
            spell->m_CastItem = nullptr;
            spell->m_castItemGUID.Clear();
        }

        size_t teleported = 0;
        std::vector<Player*> failed;
        for (PartyMemberPlan const& plan : plans)
        {
            uint32 const teleportOptions = plan.Member == user ? TELE_TO_SPELL : 0;
            if (plan.Member->TeleportTo(
                    dungeon->MapId, slice->StartX, slice->StartY,
                    slice->StartZ, slice->StartO, teleportOptions))
            {
                ++teleported;
                continue;
            }

            LOG_ERROR("module",
                      "mod-dungeon-maps: could not teleport {} to fresh instance {} of map {}",
                      plan.Member->GetName(), instanceId, dungeon->MapId);
            Notify(plan.Member, "Could not teleport you into " + slice->Name + ".");
            failed.push_back(plan.Member);
        }

        for (Player* member : failed)
        {
            uint32 const guid = member->GetGUID().GetCounter();
            DeleteMemberRecord(guid);
            RemoveRunMemberByGuid(guid, dungeon->MapId, instanceId);
        }

        if (teleported == 0)
        {
            UnregisterRun(dungeon->MapId, instanceId);
            RollbackBindings(bound, dungeon->MapId, save, difficulty);
            if (!user->AddItem(mapEntryId, 1))
                LOG_ERROR("module", "mod-dungeon-maps: could not refund dungeon map {} to {}",
                          mapEntryId, user->GetName());
            Notify(user, "Could not teleport the party into the dungeon; the map was not used.");
            return false;
        }

        if (teleported == plans.size())
            Notify(user, "Dungeon map used; the party has entered " + slice->Name + ".");
        else
            Notify(user, "Dungeon map used, but not every party member could be teleported.");

        if (DungeonMaps::GetConfig().Debug)
        {
            LOG_DEBUG("module",
                      "mod-dungeon-maps: map {} used by {} for party of {} in fresh instance {} of map {}",
                      mapEntryId, user->GetName(), plans.size(), instanceId, dungeon->MapId);
        }

        // The worldport acknowledgement resolves the destination instance from
        // the player's/group's current difficulty, so the successful map use
        // leaves the group set to the map's difficulty.
        difficultyGuard.Commit();
        return true;
    }

    bool ExecuteReturnItemUse(Player* player, Item* item, Spell* spell)
    {
        ReturnRecord record;
        std::string reason;
        if (!ValidateReturnUse(player, item, record, reason))
        {
            Notify(player, reason);
            return false;
        }

        uint32 const itemGuid = item->GetGUID().GetCounter();
        uint32 const ownerGuid = player->GetGUID().GetCounter();
        uint32 const itemEntry = item->GetEntry();

        // Destroy before the far teleport so the client receives the inventory
        // update while the caster is still in world. OnRemove deletes the row.
        uint32 itemCount = 1;
        player->DestroyItemCount(item, itemCount, true);
        if (spell)
        {
            spell->m_CastItem = nullptr;
            spell->m_castItemGUID.Clear();
        }

        if (!player->TeleportTo(record.ReturnMap, record.ReturnX, record.ReturnY,
                                record.ReturnZ, record.ReturnO, TELE_TO_SPELL))
        {
            ItemPosCountVec dest;
            Item* replacement = nullptr;
            if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemEntry, 1) == EQUIP_ERR_OK)
                replacement = player->StoreNewItem(dest, itemEntry, true);

            if (replacement)
            {
                InsertReturnRecord(replacement->GetGUID().GetCounter(), ownerGuid,
                                   record.ReturnMap, record.ReturnInstance, record.ReturnX,
                                   record.ReturnY, record.ReturnZ, record.ReturnO,
                                   record.IssuedMap, record.IssuedInstance, record.CreatedTs);
                player->SendNewItem(replacement, 1, true, false);
            }
            else
            {
                LOG_ERROR("module",
                          "mod-dungeon-maps: could not restore return item {} for {} after teleport failure",
                          itemEntry, player->GetName());
            }

            Notify(player, "Could not teleport to your stored location.");
            return false;
        }

        SendAddon(player, "tracker_clear");
        Notify(player, "Returned to your original location.");
        if (DungeonMaps::GetConfig().Debug)
        {
            LOG_DEBUG("module",
                      "mod-dungeon-maps: return item {} used by {} to map {} ({:.1f},{:.1f},{:.1f})",
                      itemGuid, player->GetName(), record.ReturnMap,
                      record.ReturnX, record.ReturnY, record.ReturnZ);
        }

        return true;
    }

    void NotifyRunPlayers(Map* map, DungeonRun const& run, std::string const& message)
    {
        if (!map || message.empty())
            return;

        for (MapReference const& ref : map->GetPlayers())
        {
            Player* member = ref.GetSource();
            if (!member || !member->IsInWorld() || member->isDead() ||
                member->GetInstanceId() != run.InstanceId ||
                !run.PartyGuids.count(member->GetGUID().GetCounter()))
                continue;
            member->SendSystemMessage(message);
        }
    }

    uint8 PickWeightedQuality(uint8 const weights[4], bool shiftUp = false)
    {
        // The shift moves 20% of each tier's weight one tier higher while
        // keeping the total weight unchanged. It is applied to reward quality
        // rolls (chest gear, map drops, completion maps), not to gold or XP.
        uint32 adjusted[4] =
        {
            weights[0], weights[1], weights[2], weights[3]
        };
        if (shiftUp)
        {
            uint32 const moved[3] =
            {
                adjusted[0] * 20 / 100,
                adjusted[1] * 20 / 100,
                adjusted[2] * 20 / 100
            };
            adjusted[0] -= moved[0];
            adjusted[1] = adjusted[1] - moved[1] + moved[0];
            adjusted[2] = adjusted[2] - moved[2] + moved[1];
            adjusted[3] += moved[2];
        }

        uint32 total = 0;
        for (uint8 quality = 0; quality < 4; ++quality)
            total += adjusted[quality];
        if (total == 0)
            return 3;

        uint32 const roll = urand(0, total - 1);
        total = 0;
        for (uint8 quality = 0; quality < 4; ++quality)
        {
            total += adjusted[quality];
            if (roll < total)
                return quality;
        }
        return 3;
    }

    uint32 PickRandomMapItem(Player* player, uint8 quality)
    {
        if (!player)
            return 0;

        uint32 totalWeight = 0;
        std::vector<std::pair<uint32, uint32>> candidates;
        for (auto const& entry : _items)
        {
            DungeonMaps::Item const& item = entry.second;
            if (item.Quality != quality || item.UnlockLevel > player->GetLevel())
                continue;

            auto const dungeonIt = _dungeons.find(item.DungeonKey);
            auto const sliceIt = _slices.find(item.SliceKey);
            if (dungeonIt == _dungeons.end() || sliceIt == _slices.end() ||
                !dungeonIt->second.Enabled || !sliceIt->second.Enabled)
                continue;

            int const difference = std::abs(
                static_cast<int>(dungeonIt->second.ReferenceLevel) -
                static_cast<int>(player->GetLevel()));
            uint32 const weight = static_cast<uint32>(
                std::max(1, 30 - std::min(difference, 29)));
            totalWeight += weight;
            candidates.emplace_back(entry.first, weight);
        }

        if (candidates.empty() || totalWeight == 0)
            return 0;

        uint32 roll = urand(0, totalWeight - 1);
        for (auto const& candidate : candidates)
        {
            if (roll < candidate.second)
                return candidate.first;
            roll -= candidate.second;
        }
        return 0;
    }

    struct BracketConsumables
    {
        uint32 Cloth;
        uint32 Bandage;
        uint32 HealingPotion;
        uint32 ManaPotion;
    };

    static constexpr BracketConsumables kBracketConsumables[16] =
    {
        {2589,  1251,  118,   2455},
        {2589,  2581,  118,   2455},
        {2592,  3530,  858,   3385},
        {2592,  3531,  858,   3385},
        {4306,  6450,  929,   3827},
        {4306,  6451,  929,   3827},
        {4338,  8544,  1710,  6149},
        {4338,  8545,  1710,  6149},
        {14047, 14529, 3928,  13443},
        {14047, 14530, 3928,  13443},
        {14047, 21990, 13446, 13444},
        {14047, 21991, 13446, 13444},
        {21877, 34721, 22829, 22832},
        {21877, 34722, 22829, 22832},
        {33470, 34722, 33447, 33448},
        {33470, 34722, 33447, 33448}
    };

    static constexpr uint32 kChestGoldMin[16] =
    {
        2000, 3000, 5000, 10000, 18000, 28000, 40000, 60000,
        85000, 120000, 180000, 250000, 350000, 500000, 700000, 1000000
    };

    static constexpr uint32 kChestGoldMax[16] =
    {
        4000, 6000, 9000, 18000, 30000, 45000, 65000, 95000,
        130000, 180000, 280000, 380000, 520000, 750000, 1050000, 1500000
    };

    static constexpr uint8 kChestGearWeights[4][4] =
    {
        {65, 28, 6, 1},
        {40, 42, 15, 3},
        {20, 40, 30, 10},
        {8, 27, 45, 20}
    };

    float SliceRewardMultiplier(uint32 bossCount)
    {
        bossCount = std::max<uint32>(1, bossCount);
        return 1.0f + 0.10f * float(std::min<uint32>(bossCount - 1, 4));
    }

    std::vector<Player*> RunPartyPlayers(Map* map, DungeonRun const& run)
    {
        std::vector<Player*> party;
        if (!map)
            return party;

        for (MapReference const& ref : map->GetPlayers())
        {
            Player* member = ref.GetSource();
            if (member && member->IsInWorld() && run.PartyGuids.count(member->GetGUID().GetCounter()))
                party.push_back(member);
        }
        return party;
    }

    bool MemberCanUseGear(ItemTemplate const* proto, Player const* member)
    {
        if (!proto || !member || member->CanUseItem(proto) != EQUIP_ERR_OK)
            return false;

        if (proto->Class == ITEM_CLASS_WEAPON)
            return proto->SubClass < MAX_ITEM_SUBCLASS_WEAPON &&
                   (member->GetWeaponProficiency() & (1u << proto->SubClass)) != 0;

        if (proto->Class == ITEM_CLASS_ARMOR &&
            proto->SubClass >= ITEM_SUBCLASS_ARMOR_CLOTH &&
            proto->SubClass <= ITEM_SUBCLASS_ARMOR_SHIELD)
            return proto->SubClass < MAX_ITEM_SUBCLASS_ARMOR &&
                   (member->GetArmorProficiency() & (1u << proto->SubClass)) != 0;

        return true;
    }

    uint8 HighestArmorSubClass(Player const* member)
    {
        uint8 highest = 0;
        for (uint32 subclass = ITEM_SUBCLASS_ARMOR_CLOTH; subclass <= ITEM_SUBCLASS_ARMOR_PLATE; ++subclass)
            if (member->GetArmorProficiency() & (1u << subclass))
                highest = static_cast<uint8>(subclass);
        return highest;
    }

    uint32 GearWeight(ItemTemplate const* proto, std::vector<Player*> const& party)
    {
        if (!proto)
            return 0;

        uint32 usable = 0;
        uint32 primaryArmor = 0;
        for (Player* member : party)
        {
            if (!MemberCanUseGear(proto, member))
                continue;

            ++usable;
            if (proto->Class == ITEM_CLASS_ARMOR &&
                proto->SubClass >= ITEM_SUBCLASS_ARMOR_CLOTH &&
                proto->SubClass <= ITEM_SUBCLASS_ARMOR_PLATE &&
                proto->SubClass == HighestArmorSubClass(member))
                ++primaryArmor;
        }

        if (usable == 0)
            return 1;
        return 1 + usable + primaryArmor * 2;
    }

    uint32 PickChestGearItem(Player* lootOwner, Map* map, DungeonRun const& run, uint8 level, uint8 quality)
    {
        std::vector<Player*> party = RunPartyPlayers(map, run);
        if (party.empty() && lootOwner)
            party.push_back(lootOwner);

        uint8 const bracket = LevelBracket(level);
        auto pickFromQuality = [&](uint8 q) -> uint32
        {
            std::vector<uint32> const* pool = nullptr;
            auto const chestIt = _chestLootPools.find({level, q});
            if (chestIt != _chestLootPools.end() && !chestIt->second.empty())
                pool = &chestIt->second;
            else
            {
                auto const bracketIt = _lootPools.find({bracket, q});
                if (bracketIt != _lootPools.end() && !bracketIt->second.empty())
                    pool = &bracketIt->second;
            }
            if (!pool)
                return 0;

            uint32 totalWeight = 0;
            std::vector<std::pair<uint32, uint32>> candidates;
            for (uint32 itemId : *pool)
            {
                ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemId);
                uint32 const weight = GearWeight(proto, party);
                if (!weight)
                    continue;
                totalWeight += weight;
                candidates.emplace_back(itemId, weight);
            }
            if (totalWeight == 0)
                return 0;

            uint32 roll = urand(0, totalWeight - 1);
            for (auto const& candidate : candidates)
            {
                if (roll < candidate.second)
                    return candidate.first;
                roll -= candidate.second;
            }
            return 0;
        };

        if (uint32 const itemId = pickFromQuality(quality))
            return itemId;
        for (int q = int(quality) - 1; q >= 0; --q)
            if (uint32 const itemId = pickFromQuality(static_cast<uint8>(q)))
                return itemId;
        for (uint8 q = quality + 1; q < 4; ++q)
            if (uint32 const itemId = pickFromQuality(q))
                return itemId;
        return 0;
    }

    void AddChestLootItem(Loot& loot, uint32 itemId, uint32 count)
    {
        if (!itemId || !count || !sObjectMgr->GetItemTemplate(itemId))
            return;

        count = std::min<uint32>(count, 255);
        LootStoreItem storeItem(itemId, 0, 100.0f, false, LOOT_MODE_DEFAULT, 0,
                                static_cast<int32>(count), static_cast<uint8>(count));
        loot.AddItem(storeItem);
    }

    GameObject* SpawnCompletionChest(Map* map, DungeonRun const& run, WorldObject* source,
                                     Player* lootOwner, uint32 completionMapEntry)
    {
        if (!map || !lootOwner || !_config.ChestEntry)
            return nullptr;

        DungeonMaps::Slice const* slice = DungeonMaps::FindSlice(run.SliceKey);
        float x = lootOwner->GetPositionX();
        float y = lootOwner->GetPositionY();
        float z = lootOwner->GetPositionZ();
        float o = lootOwner->GetOrientation();
        if (slice)
        {
            x = slice->StartX;
            y = slice->StartY;
            z = slice->StartZ;
            o = slice->StartO;
        }
        if (source && source->GetMap() == map)
        {
            x = source->GetPositionX();
            y = source->GetPositionY();
            z = source->GetPositionZ();
            o = source->GetOrientation();
        }

        GameObject* go = map->SummonGameObject(_config.ChestEntry, x, y, z, o,
                                               0.0f, 0.0f, 0.0f, 0.0f,
                                               std::max<uint32>(1, _config.ChestLifetimeSeconds));
        if (!go)
            return nullptr;

        go->SetLootRecipient(map);
        go->ResetAllowedLooters();
        for (Player* member : RunPartyPlayers(map, run))
            go->AddAllowedLooter(member->GetGUID());
        if (!go->HasAllowedLooter(lootOwner->GetGUID()))
            go->AddAllowedLooter(lootOwner->GetGUID());

        go->loot.clear();
        go->loot.loot_type = LOOT_CORPSE;
        go->loot.sourceWorldObjectGUID = go->GetGUID();
        go->loot.sourceGameObject = go;
        go->loot.lootOwnerGUID = lootOwner->GetGUID();

        uint8 const bracket = LevelBracket(run.EffectiveLevel);
        uint8 const bracketIndex = std::min<uint8>(static_cast<uint8>(bracket - 1), 15);
        uint8 const quality = std::min<uint8>(run.Quality, 3);
        uint32 const bossCount = std::max<uint32>(1, static_cast<uint32>(run.RequiredEncounters.size()));
        bool const perfect = run.PerfectRun;
        bool const timed = RunElapsedSeconds(run) <= RunParSeconds(run);
        float const bonusMultiplier = (perfect ? 1.15f : 1.0f) * (timed ? 1.15f : 1.0f);
        float const rewardMultiplier = RunRewardMultiplier(run) *
            SliceRewardMultiplier(bossCount) * bonusMultiplier;
        uint32 const minGold = static_cast<uint32>(float(kChestGoldMin[bracketIndex]) * rewardMultiplier);
        uint32 const maxGold = static_cast<uint32>(float(kChestGoldMax[bracketIndex]) * rewardMultiplier);
        go->loot.gold = urand(minGold, std::max(minGold, maxGold));

        BracketConsumables const& consumables = kBracketConsumables[bracketIndex];
        uint32 const clothCount = std::min<uint32>(20, 4 + 2 * bossCount + 2 * quality);
        uint32 const bandageCount = std::min<uint32>(20, 2 + bossCount + quality);
        uint32 const potionCount = std::min<uint32>(10, 1 + (bossCount + 1) / 2 + (quality >= 2 ? 1 : 0));
        AddChestLootItem(go->loot, consumables.Cloth, clothCount);
        AddChestLootItem(go->loot, consumables.Bandage, bandageCount);
        AddChestLootItem(go->loot, consumables.HealingPotion, potionCount);
        AddChestLootItem(go->loot, consumables.ManaPotion, potionCount);

        uint32 const gearRolls = 1 + std::min<uint32>(2, (bossCount - 1) / 2) +
            (quality >= 3 ? 1 : 0) + ((perfect || timed) ? 1 : 0);
        for (uint32 i = 0; i < gearRolls; ++i)
        {
            uint8 const gearQuality = PickWeightedQuality(kChestGearWeights[quality], true);
            if (uint32 const itemId = PickChestGearItem(lootOwner, map, run, run.EffectiveLevel, gearQuality))
                AddChestLootItem(go->loot, itemId, 1);
        }

        if (completionMapEntry)
            AddChestLootItem(go->loot, completionMapEntry, 1);

        go->loot.unlootedCount = static_cast<uint8>(
            std::min<size_t>(go->loot.items.size(), static_cast<size_t>(255)));
        return go;
    }

    bool HasPendingEjectCached(uint32 ownerGuid)
    {
        std::lock_guard<std::mutex> lock(_pendingMutex);
        return _pendingEjectGuids.count(ownerGuid) != 0;
    }

    bool HasPendingBeaconCached(uint32 ownerGuid)
    {
        std::lock_guard<std::mutex> lock(_pendingMutex);
        return _pendingBeaconGuids.count(ownerGuid) != 0;
    }

    void AddPendingEjectCache(uint32 ownerGuid)
    {
        std::lock_guard<std::mutex> lock(_pendingMutex);
        _pendingEjectGuids.insert(ownerGuid);
    }

    void ClearPendingEjectCache(uint32 ownerGuid)
    {
        std::lock_guard<std::mutex> lock(_pendingMutex);
        _pendingEjectGuids.erase(ownerGuid);
    }

    void AddPendingBeaconCache(uint32 ownerGuid)
    {
        std::lock_guard<std::mutex> lock(_pendingMutex);
        _pendingBeaconGuids.insert(ownerGuid);
    }

    void ClearPendingBeaconCache(uint32 ownerGuid)
    {
        std::lock_guard<std::mutex> lock(_pendingMutex);
        _pendingBeaconGuids.erase(ownerGuid);
    }

    bool HasPendingEject(Player* player)
    {
        if (!player)
            return false;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        if (HasPendingEjectCached(ownerGuid))
            return true;

        MemberRecord record;
        if (LoadMemberRecord(ownerGuid, record) && record.PendingEject)
        {
            AddPendingEjectCache(ownerGuid);
            return true;
        }
        return false;
    }

    void RefreshMemberState(Player* player)
    {
        if (!player)
            return;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        MemberRecord record;
        bool const hasRecord = LoadMemberRecord(ownerGuid, record);
        std::lock_guard<std::mutex> lock(_pendingMutex);
        if (hasRecord && record.PendingEject)
            _pendingEjectGuids.insert(ownerGuid);
        else
            _pendingEjectGuids.erase(ownerGuid);
        if (hasRecord && record.PendingBeacon)
            _pendingBeaconGuids.insert(ownerGuid);
        else
            _pendingBeaconGuids.erase(ownerGuid);
    }

    void RemoveReturnBeaconsForInstance(Player* player, uint32 issuedMap, uint32 issuedInstance)
    {
        if (!player || !issuedInstance)
            return;

        QueryResult result = CharacterDatabase.Query(
            "SELECT `item_guid` FROM `character_dungeon_map_return` "
            "WHERE `owner_guid` = {} AND `issued_map` = {} AND `issued_instance` = {}",
            player->GetGUID().GetCounter(), issuedMap, issuedInstance);
        if (!result)
            return;

        std::vector<uint32> itemGuids;
        do
        {
            itemGuids.push_back(result->Fetch()[0].Get<uint32>());
        } while (result->NextRow());

        for (uint32 itemGuid : itemGuids)
        {
            if (Item* item = player->GetItemByGuid(ObjectGuid::Create<HighGuid::Item>(itemGuid)))
                player->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
            else
                CharacterDatabase.DirectExecute(
                    "DELETE FROM `character_dungeon_map_return` WHERE `item_guid` = {} AND `owner_guid` = {}",
                    itemGuid, player->GetGUID().GetCounter());
        }
    }

    bool TryGrantReturnBeacon(Player* player, MemberRecord const& record)
    {
        if (!player || !player->IsInWorld() || !_config.ReturnItemEntry ||
            !sObjectMgr->GetItemTemplate(_config.ReturnItemEntry))
            return false;

        ItemPosCountVec dest;
        if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, _config.ReturnItemEntry, 1) != EQUIP_ERR_OK)
            return false;

        Item* item = player->StoreNewItem(dest, _config.ReturnItemEntry, true);
        if (!item)
            return false;

        InsertReturnRecord(item->GetGUID().GetCounter(), player->GetGUID().GetCounter(),
                           record.ReturnMap, record.ReturnInstance, record.ReturnX, record.ReturnY,
                           record.ReturnZ, record.ReturnO, record.IssuedMap, record.IssuedInstance,
                           record.CreatedTs ? record.CreatedTs : NowEpoch());
        player->SendNewItem(item, 1, true, false);
        Notify(player, "You receive a dungeon return beacon.");
        return true;
    }

    bool TryDeliverPendingBeacon(Player* player)
    {
        if (!player || !player->IsInWorld() || !_config.ReturnItemEntry)
            return false;

        ItemPosCountVec dest;
        if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, _config.ReturnItemEntry, 1) != EQUIP_ERR_OK)
            return false;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        MemberRecord record;
        if (!LoadMemberRecord(ownerGuid, record) || !record.PendingBeacon || record.BeaconGranted)
        {
            ClearPendingBeaconCache(ownerGuid);
            return false;
        }

        Map* map = player->FindMap();
        if (!map || !map->IsDungeon() ||
            map->GetId() != record.IssuedMap ||
            map->GetInstanceId() != record.IssuedInstance)
            return false;

        if (!TryGrantReturnBeacon(player, record))
            return false;

        SetMemberBeaconState(ownerGuid, false, true);
        ClearPendingBeaconCache(ownerGuid);
        return true;
    }

    void DistributeRunBeacons(Map* map, DungeonRun const& run)
    {
        if (!_config.Enable || !map || !map->IsDungeon() || !run.Completed)
            return;

        for (Player* member : RunPartyPlayers(map, run))
        {
            uint32 const ownerGuid = member->GetGUID().GetCounter();
            MemberRecord record;
            if (!LoadMemberRecord(ownerGuid, record) ||
                record.IssuedMap != run.MapId ||
                record.IssuedInstance != run.InstanceId ||
                record.PendingEject || record.BeaconGranted)
                continue;

            if (TryGrantReturnBeacon(member, record))
            {
                SetMemberBeaconState(ownerGuid, false, true);
                ClearPendingBeaconCache(ownerGuid);
            }
            else
            {
                if (!record.PendingBeacon)
                    Notify(member, "Free a bag slot; your dungeon return beacon will be delivered automatically.");
                SetMemberBeaconState(ownerGuid, true, false);
                AddPendingBeaconCache(ownerGuid);
            }
        }
    }

    void DistributeChestBeacons(GameObject* chest)
    {
        if (!_config.Enable || !chest)
            return;

        Map* map = chest->GetMap();
        if (!map || !map->IsDungeon())
            return;

        DungeonRun run;
        if (!GetRun(map->GetId(), map->GetInstanceId(), run))
            return;
        DistributeRunBeacons(map, run);
    }

    void CleanupMemberIfOutside(Player* player)
    {
        if (!player || !player->IsInWorld())
            return;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        MemberRecord record;
        if (!LoadMemberRecord(ownerGuid, record))
        {
            ClearPendingBeaconCache(ownerGuid);
            return;
        }

        if (record.PendingEject)
            return;

        Map* map = player->FindMap();
        if (map && map->IsDungeon() &&
            map->GetId() == record.IssuedMap &&
            map->GetInstanceId() == record.IssuedInstance)
            return;

        RemoveRunMemberByGuid(ownerGuid, record.IssuedMap, record.IssuedInstance);
        DeleteMemberRecord(ownerGuid);
        RemoveReturnBeaconsForInstance(player, record.IssuedMap, record.IssuedInstance);
    }

    bool ApplyPendingEject(Player* player)
    {
        if (!_config.Enable || !player || !player->IsInWorld())
            return false;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        MemberRecord record;
        if (!LoadMemberRecord(ownerGuid, record) || !record.PendingEject)
        {
            ClearPendingEjectCache(ownerGuid);
            return false;
        }

        if (player->IsBeingTeleported() || player->IsInFlight())
            return false;

        if (player->isDead())
        {
            player->ResurrectPlayer(1.0f, false);
            if (player->isDead())
            {
                LOG_ERROR("module",
                          "mod-dungeon-maps: could not resurrect {} for dungeon ejection",
                          player->GetName());
                DeleteMemberRecord(ownerGuid);
                player->RepopAtGraveyard();
                return false;
            }
            player->SpawnCorpseBones();
        }

        RemoveReturnBeaconsForInstance(player, record.IssuedMap, record.IssuedInstance);
        bool const teleported = player->TeleportTo(
            record.ReturnMap, record.ReturnX, record.ReturnY, record.ReturnZ, record.ReturnO);
        if (!teleported)
            LOG_ERROR("module",
                      "mod-dungeon-maps: could not return {} to entry map {} after release",
                      player->GetName(), record.ReturnMap);

        RemoveRunMemberByGuid(ownerGuid, record.IssuedMap, record.IssuedInstance);
        DeleteMemberRecord(ownerGuid);
        if (!teleported)
            player->RepopAtGraveyard();
        Notify(player, teleported ? "You have been returned to your dungeon entry location."
                                  : "Could not return you to your dungeon entry location.");
        return teleported;
    }

    void QueueReleaseEjection(Player* player)
    {
        if (!_config.Enable || !player || !player->isDead())
            return;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        MemberRecord record;
        if (!LoadMemberRecord(ownerGuid, record) || record.PendingEject)
            return;

        Map* map = player->FindMap();
        if (!map || map->GetId() != record.IssuedMap ||
            map->GetInstanceId() != record.IssuedInstance)
            return;

        SetMemberPendingEject(ownerGuid);
        AddPendingEjectCache(ownerGuid);
        RemoveRunMemberByGuid(ownerGuid, record.IssuedMap, record.IssuedInstance);
        LOG_INFO("module",
                 "mod-dungeon-maps: {} released inside map {} instance {}; queued return to map {}",
                 player->GetName(), record.IssuedMap, record.IssuedInstance, record.ReturnMap);
    }

    void ResetLootGoldState(Loot const* loot)
    {
        if (!loot)
            return;
        std::lock_guard<std::mutex> lock(_lootGoldMutex);
        _goldScaledLoot.erase(loot);
    }

    bool GiveMapItem(Player* player, uint32 itemEntry, std::string const& message)
    {
        if (!player || !itemEntry || !sObjectMgr->GetItemTemplate(itemEntry))
            return false;

        ItemPosCountVec dest;
        if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemEntry, 1) != EQUIP_ERR_OK)
        {
            Notify(player, "Your bags are full; the dungeon map was not delivered.");
            return false;
        }

        Item* item = player->StoreNewItem(dest, itemEntry, true);
        if (!item)
            return false;

        player->SendNewItem(item, 1, true, false);
        if (!message.empty())
            Notify(player, message);
        return true;
    }

    class DungeonMapItemScript : public ItemScript
    {
    public:
        DungeonMapItemScript() : ItemScript("item_dungeon_maps_map") { }

        bool OnUse(Player* player, Item* item, SpellCastTargets const& /*targets*/) override
        {
            std::string reason;
            if (!BeginRoleSelection(player, item, reason))
            {
                RejectItemUse(player, item, reason);
            }
            return true;
        }

        bool OnRemove(Player* player, Item* item) override
        {
            if (player && item && DungeonMaps::FindItem(item->GetEntry()))
                CancelRoleSelection(player->GetGUID(), "");
            return false;
        }
    };

    class DungeonMapsPlayerScript : public PlayerScript
    {
    public:
        DungeonMapsPlayerScript() : PlayerScript("mod-dungeon-maps-player") { }

        [[nodiscard]] bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 language, std::string& msg,
                                              Player* receiver) override
        {
            return HandleAddonChat(player, type, language, msg, receiver);
        }

        void OnPlayerBeforeSendLoot(Player* player, ObjectGuid /*lootGuid*/, Loot* loot) override
        {
            DungeonMaps::OnBeforeSendLoot(player, loot);
        }

        void OnPlayerCreatureKillCredit(Player* /*player*/, Creature* killed) override
        {
            DungeonMaps::OnCreatureLootReset(killed);
            DungeonMaps::OnCreatureKilled(killed);
        }

        void OnPlayerGiveXP(Player* player, uint32& amount, Unit* victim, uint8 xpSource) override
        {
            DungeonMaps::OnPlayerGiveXP(player, amount, victim, xpSource);
        }

        void OnPlayerMapChanged(Player* player) override
        {
            DungeonMaps::OnPlayerMapChanged(player);
        }

        void OnPlayerJustDied(Player* player) override
        {
            DungeonMaps::OnPlayerJustDied(player);
        }

        void OnPlayerReleasedGhost(Player* player) override
        {
            DungeonMaps::OnPlayerReleasedGhost(player);
        }

        void OnPlayerUpdate(Player* player, uint32 /*p_time*/) override
        {
            DungeonMaps::OnPlayerUpdate(player);
        }

        void OnPlayerLogin(Player* player) override
        {
            DungeonMaps::OnPlayerLogin(player);
        }

        [[nodiscard]] bool OnPlayerCanRepopAtGraveyard(Player* player) override
        {
            return DungeonMaps::OnPlayerCanRepopAtGraveyard(player);
        }
    };

    class DungeonMapsGlobalScript : public GlobalScript
    {
    public:
        DungeonMapsGlobalScript()
            : GlobalScript("mod-dungeon-maps-global",
                           { GLOBALHOOK_ON_AFTER_UPDATE_ENCOUNTER_STATE })
        {
        }

        void OnAfterUpdateEncounterState(Map* map, EncounterCreditType type, uint32 creditEntry,
                                         Unit* source, Difficulty /*difficulty_fixed*/,
                                         std::list<DungeonEncounter const*> const* encounters,
                                         uint32 /*dungeonCompleted*/, bool /*updated*/) override
        {
            if (!map || !encounters)
                return;

            for (DungeonEncounter const* encounter : *encounters)
            {
                if (encounter && encounter->creditType == type &&
                    encounter->creditEntry == creditEntry)
                {
                    DungeonMaps::OnEncounterCompleted(map, encounter->dbcEntry->id, source);
                }
            }
        }
    };

    class DungeonMapsSpellCancelScript : public AllSpellScript
    {
    public:
        DungeonMapsSpellCancelScript() : AllSpellScript("mod-dungeon-maps-spell-cancel") { }

        void OnSpellCastCancel(Spell* /*spell*/, Unit* caster, SpellInfo const* spellInfo, bool /*bySelf*/) override
        {
            if (!caster || !spellInfo || spellInfo->Id != DungeonMaps::DungeonMapSpellId)
                return;
            if (Player* player = caster->ToPlayer())
                CancelRoleSelection(player->GetGUID(), "Dungeon map cast cancelled.");
        }
    };

    class DungeonReturnItemScript : public ItemScript
    {
    public:
        DungeonReturnItemScript() : ItemScript("item_dungeon_maps_return") { }

        bool OnUse(Player* player, Item* item, SpellCastTargets const& /*targets*/) override
        {
            ReturnRecord record;
            std::string reason;
            if (!ValidateReturnUse(player, item, record, reason))
            {
                RejectItemUse(player, item, reason);
                return true;
            }

            SpellCastResult const result = player->CastSpell(
                player, DungeonMaps::DungeonMapSpellId, false, item);
            if (result != SPELL_CAST_OK)
            {
                RejectItemUse(player, item, "Could not start the return cast.");
                return true;
            }

            return true;
        }

        bool OnRemove(Player* player, Item* item) override
        {
            if (player && item && item->GetEntry() == DungeonMaps::GetConfig().ReturnItemEntry)
                DeleteReturnRecord(item->GetGUID().GetCounter(), player->GetGUID().GetCounter());
            return false;
        }
    };

    class spell_dungeon_maps_item_cast : public SpellScript
    {
        PrepareSpellScript(spell_dungeon_maps_item_cast);

        void HandleCast()
        {
            Unit* caster = GetCaster();
            Player* player = caster ? caster->ToPlayer() : nullptr;
            Item* item = GetCastItem();
            if (!player || !item)
                return;

            DungeonMaps::Config const& config = DungeonMaps::GetConfig();
            bool const isMap = DungeonMaps::FindItem(item->GetEntry()) != nullptr;
            bool const isReturn = item->GetEntry() == config.ReturnItemEntry;
            if (!isMap && !isReturn)
                return;

            if (isMap)
                ExecuteMapItemUse(player, item, GetSpell());
            else
                ExecuteReturnItemUse(player, item, GetSpell());
        }

        void Register() override
        {
            OnCast += SpellCastFn(spell_dungeon_maps_item_cast::HandleCast);
        }
    };

    class DungeonMapsMapScript : public AllMapScript
    {
    public:
        DungeonMapsMapScript() : AllMapScript("mod-dungeon-maps-map", { ALLMAPHOOK_ON_DESTROY_MAP }) { }

        void OnDestroyMap(Map* map) override
        {
            DungeonMaps::OnDestroyMap(map);
        }
    };

    class DungeonMapsCreatureScript : public AllCreatureScript
    {
    public:
        DungeonMapsCreatureScript() : AllCreatureScript("mod-dungeon-maps-creature") { }

        void OnCreatureCalculateStatScale(Creature* creature, CreatureStatScale& scale) override
        {
            DungeonMaps::OnCreatureCalculateStatScale(creature, scale);
        }
    };

    class DungeonMapsLootScript : public MiscScript
    {
    public:
        DungeonMapsLootScript()
            : MiscScript("mod-dungeon-maps-loot", { MISCHOOK_ON_AFTER_LOOT_TEMPLATE_PROCESS }) { }

        void OnAfterLootTemplateProcess(Loot* loot, LootTemplate const* /*tab*/, LootStore const& store,
                                        Player* lootOwner, bool /*personal*/, bool /*noEmptyError*/,
                                        uint16 /*lootMode*/) override
        {
            DungeonMaps::OnAfterLootTemplateProcess(loot, store, lootOwner);
        }
    };

    class DungeonMapsWorldScript : public WorldScript
    {
    public:
        DungeonMapsWorldScript()
            : WorldScript("mod-dungeon-maps-world",
                          { WORLDHOOK_ON_AFTER_CONFIG_LOAD,
                            WORLDHOOK_ON_BEFORE_WORLD_INITIALIZED,
                            WORLDHOOK_ON_STARTUP })
        {
        }

        void OnAfterConfigLoad(bool /*reload*/) override
        {
            DungeonMaps::LoadConfig();
        }

        void OnBeforeWorldInitialized() override
        {
            DungeonMaps::LoadData();
            DungeonMaps::LoadLootPools();
        }

        void OnStartup() override
        {
            DungeonMaps::EnsureSchema();
        }
    };
}

namespace DungeonMaps
{
    void OnDestroyMap(Map* map)
    {
        if (!map)
            return;
        UnregisterRun(map->GetId(), map->GetInstanceId());
    }

    bool IsPlayerInActiveRun(Player* player)
    {
        if (!player)
            return false;

        Map* map = player->FindMap();
        if (!map || !map->IsDungeon())
            return false;

        std::lock_guard<std::mutex> lock(_runsMutex);
        auto it = _runs.find({map->GetId(), map->GetInstanceId()});
        return it != _runs.end() &&
               it->second.PartyGuids.count(player->GetGUID().GetCounter()) != 0;
    }

    bool ShouldSuspendDeathRules(Player* player)
    {
        return IsPlayerInActiveRun(player) || HasPendingEject(player);
    }

    void OnPlayerMapChanged(Player* player)
    {
        if (!player)
            return;

        CleanupMemberIfOutside(player);

        Map* map = player->FindMap();
        if (!map || !map->IsDungeon())
        {
            SendAddon(player, "tracker_clear");
            return;
        }

        DungeonRun run;
        if (!GetRun(map->GetId(), map->GetInstanceId(), run) ||
            !run.PartyGuids.count(player->GetGUID().GetCounter()))
        {
            SendAddon(player, "tracker_clear");
            return;
        }

        SendTracker(player, map, run);
        std::string const modifiers = BuildModifierDetails(run);
        if (!modifiers.empty())
            Notify(player, "Dungeon map modifiers: " + modifiers + ".");
    }

    void OnPlayerJustDied(Player* player)
    {
        if (!_config.Enable || !player)
            return;

        Map* map = player->FindMap();
        if (!map || !map->IsDungeon())
            return;

        DungeonRun run;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(_runsMutex);
            auto it = _runs.find({map->GetId(), map->GetInstanceId()});
            if (it == _runs.end() ||
                !it->second.PartyGuids.count(player->GetGUID().GetCounter()) ||
                !it->second.PerfectRun)
                return;

            it->second.PerfectRun = false;
            run = it->second;
            changed = true;
        }

        if (!changed)
            return;

        NotifyRunPlayers(map, run, "A party member died; Perfect Run lost.");
        SendTrackerToRun(map, run);
    }

    void OnPlayerReleasedGhost(Player* player)
    {
        QueueReleaseEjection(player);
    }

    void OnPlayerUpdate(Player* player)
    {
        if (!_config.Enable || !player || !player->IsInWorld())
            return;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        if (HasPendingEjectCached(ownerGuid))
        {
            ApplyPendingEject(player);
            return;
        }

        if (HasPendingBeaconCached(ownerGuid))
            TryDeliverPendingBeacon(player);
    }

    void OnPlayerLogin(Player* player)
    {
        if (!_config.Enable || !player)
            return;

        uint32 const ownerGuid = player->GetGUID().GetCounter();
        RefreshMemberState(player);

        if (HasPendingEjectCached(ownerGuid))
        {
            ApplyPendingEject(player);
            return;
        }

        CleanupMemberIfOutside(player);
        if (HasPendingBeaconCached(ownerGuid))
            TryDeliverPendingBeacon(player);
    }

    bool OnPlayerCanRepopAtGraveyard(Player* player)
    {
        return !HasPendingEject(player);
    }

    void OnCreatureCalculateStatScale(Creature* creature, CreatureStatScale& scale)
    {
        if (!_config.Enable || !_config.ScalingEnable || !creature ||
            creature->IsPet() || creature->IsGuardian() || creature->IsTotem())
            return;

        uint32 const mapId = creature->GetMapId();
        uint32 const instanceId = creature->GetInstanceId();
        MapEntry const* mapEntry = sMapStore.LookupEntry(mapId);
        if (!mapEntry || !mapEntry->IsDungeon() || !creature->IsHostileToPlayers())
        {
            if (_config.Debug)
                LOG_DEBUG("module",
                          "mod-dungeon-maps: skip scale for {} (entry {}) map {} instance {} dungeon {} hostile {}",
                          creature->GetName(), creature->GetEntry(), mapId, instanceId,
                          mapEntry && mapEntry->IsDungeon() ? "yes" : "no",
                          creature->IsHostileToPlayers() ? "yes" : "no");
            return;
        }

        DungeonRun run;
        if (!GetRun(mapId, instanceId, run) || !run.EffectiveLevel)
        {
            if (_config.Debug)
                LOG_DEBUG("module",
                          "mod-dungeon-maps: no run for creature {} (entry {}) map {} instance {} hostile {}",
                          creature->GetName(), creature->GetEntry(), mapId, instanceId,
                          creature->IsHostileToPlayers() ? "yes" : "no");
            return;
        }

        static constexpr float healthByParty[] = {0.0f, 0.45f, 0.60f, 0.75f, 0.88f, 1.0f};
        static constexpr float damageByParty[] = {0.0f, 0.40f, 0.55f, 0.70f, 0.85f, 1.0f};
        uint32 const partySize = std::clamp<uint32>(run.PartySize, 1u, kMaxPartySize);
        float health = healthByParty[partySize];
        float damage = damageByParty[partySize];
        // Missing roles adjust the enemy mix: a party without a damage dealer
        // gets less enemy health to chew through; without a tank or healer the
        // enemy hits less hard. A balanced five-player party gets no penalty.
        if (!run.Damages)
            health *= 0.85f;
        if (!run.Tanks)
            damage *= 0.85f;
        if (!run.Healers)
            damage *= 0.85f;

        float const qualityMultiplier = _config.QualityEffectsEnable
            ? QualityScalingMultiplier(run.Quality) : 1.0f;
        RunModifierTotals const modifierTotals = GetRunModifierTotals(run);
        health *= qualityMultiplier * modifierTotals.Health;
        damage *= qualityMultiplier * modifierTotals.Damage;

        // Deterministic per-spawn spread: every creature sits within +/-3
        // levels of the party average, clamped to the 1-80 level range.
        int32 const levelOffset = static_cast<int32>(creature->GetGUID().GetCounter() % 7) - 3;
        uint8 const creatureLevel = static_cast<uint8>(
            std::clamp<int32>(static_cast<int32>(run.EffectiveLevel) + levelOffset, 1, 80));

        scale.level = creatureLevel;
        scale.health = health;
        scale.mana = health;
        scale.damage = damage;
        scale.armor = 1.0f;
        scale.spellDamage = damage;
        scale.healing = damage;

        if (_config.Debug)
            LOG_DEBUG("module",
                      "mod-dungeon-maps: scaled {} (entry {}) map {} instance {} to level {} "
                      "(run {} offset {}) party {} tank {} healer {} damage {} health {:.2f} damage {:.2f}",
                      creature->GetName(), creature->GetEntry(), mapId, instanceId,
                      uint32(scale.level), uint32(run.EffectiveLevel), levelOffset,
                      uint32(run.PartySize), uint32(run.Tanks), uint32(run.Healers),
                      uint32(run.Damages), health, damage);
    }

    void OnAfterLootTemplateProcess(Loot* loot, LootStore const& store, Player* lootOwner)
    {
        if (!_config.Enable || !loot || !lootOwner || &store != &LootTemplates_Creature)
            return;

        ResetLootGoldState(loot);

        Map* map = lootOwner->GetMap();
        if (!map || map->IsBattlegroundOrArena())
            return;

        Creature* creature = ObjectAccessor::GetCreature(*lootOwner, loot->sourceWorldObjectGUID);
        if (!creature || !creature->IsHostileToPlayers())
            return;

        DungeonRun run;
        bool const hasRun = map->IsDungeon() &&
            GetRun(map->GetId(), map->GetInstanceId(), run) && run.EffectiveLevel;
        float const rewardMultiplier = hasRun ? RunRewardMultiplier(run) : 1.0f;

        if (hasRun && _config.LootScalingEnable && !_lootPools.empty())
        {
            uint8 const bracket = LevelBracket(run.EffectiveLevel);

            std::vector<LootItem> kept;
            kept.reserve(loot->items.size());
            for (LootItem const& item : loot->items)
            {
                ItemTemplate const* proto = sObjectMgr->GetItemTemplate(item.itemid);
                if (!proto || (proto->Class != ITEM_CLASS_WEAPON && proto->Class != ITEM_CLASS_ARMOR))
                    kept.push_back(item);
            }
            loot->items.swap(kept);
            for (size_t i = 0; i < loot->items.size(); ++i)
                loot->items[i].itemIndex = static_cast<uint32>(i);

            loot->unlootedCount = 0;
            for (LootItem const& item : loot->items)
            {
                ItemTemplate const* proto = sObjectMgr->GetItemTemplate(item.itemid);
                if (!item.needs_quest && item.conditions.empty() && proto &&
                    !proto->HasFlag(ITEM_FLAG_MULTI_DROP))
                    ++loot->unlootedCount;
            }

            auto addQuality = [&loot, bracket, rewardMultiplier](
                                  uint8 quality, uint8 rolls, float chance)
            {
                float const adjustedChance = std::clamp(chance * rewardMultiplier, 0.0f, 100.0f);
                if (frand(0.0f, 100.0f) >= adjustedChance)
                    return;

                auto const it = _lootPools.find({bracket, quality});
                if (it == _lootPools.end() || it->second.empty())
                    return;

                uint8 scaledRolls = rolls;
                if (rewardMultiplier > 1.0f &&
                    frand(0.0f, 100.0f) < (rewardMultiplier - 1.0f) * 100.0f)
                    ++scaledRolls;

                for (uint8 i = 0; i < scaledRolls; ++i)
                {
                    uint32 const itemId = it->second[urand(0, static_cast<uint32>(it->second.size() - 1))];
                    LootStoreItem storeItem(itemId, 0, 100.0f, false, LOOT_MODE_DEFAULT, 0, 1, 1);
                    loot->AddItem(storeItem);
                }
            };

            switch (creature->GetCreatureTemplate()->rank)
            {
                case CREATURE_ELITE_ELITE:
                    addQuality(1, 1, 60.0f);
                    addQuality(0, 1, 25.0f);
                    break;
                case CREATURE_ELITE_RAREELITE:
                    addQuality(2, 1, 75.0f);
                    addQuality(1, 1, 75.0f);
                    break;
                case CREATURE_ELITE_RARE:
                    addQuality(2, 1, 50.0f);
                    addQuality(1, 1, 50.0f);
                    break;
                case CREATURE_ELITE_WORLDBOSS:
                    addQuality(3, 1, 35.0f);
                    addQuality(2, 1, 100.0f);
                    addQuality(1, 1, 100.0f);
                    break;
                default:
                    addQuality(0, 1, 35.0f);
                    break;
            }
        }

        if (_config.MapDropEnable && !creature->IsCritter() && !creature->IsPet() &&
            !creature->IsTotem() && !creature->IsGuardian())
        {
            CreatureTemplate const* cinfo = creature->GetCreatureTemplate();
            if (!cinfo)
                return;

            bool const boss = creature->IsDungeonBoss() || creature->isWorldBoss() ||
                              cinfo->rank == CREATURE_ELITE_WORLDBOSS;
            bool const elite = !boss && (cinfo->rank == CREATURE_ELITE_ELITE ||
                                         cinfo->rank == CREATURE_ELITE_RAREELITE ||
                                         cinfo->rank == CREATURE_ELITE_RARE);
            float const chance = boss ? _config.MapDropBossChance
                : elite ? _config.MapDropEliteChance : _config.MapDropNormalChance;
            if (chance > 0.0f && frand(0.0f, 100.0f) < chance)
            {
                static constexpr uint8 normalWeights[4] = {80, 15, 4, 1};
                static constexpr uint8 eliteWeights[4] = {60, 25, 12, 3};
                static constexpr uint8 bossWeights[4] = {40, 30, 20, 10};
                uint8 const* weights = boss ? bossWeights : (elite ? eliteWeights : normalWeights);
                uint8 const quality = PickWeightedQuality(weights, true);
                if (uint32 const itemEntry = PickRandomMapItem(lootOwner, quality))
                {
                    LootStoreItem storeItem(itemEntry, 0, 100.0f, false, LOOT_MODE_DEFAULT, 0, 1, 1);
                    loot->AddItem(storeItem);
                }
            }
        }
    }

    void OnBeforeSendLoot(Player* player, Loot* loot)
    {
        if (!_config.Enable || !player || !loot)
            return;

        if (loot->sourceGameObject && loot->sourceGameObject->GetEntry() == _config.ChestEntry)
        {
            DistributeChestBeacons(loot->sourceGameObject);
            return;
        }

        if (loot->gold == 0 || loot->sourceGameObject)
            return;

        Map* map = player->GetMap();
        if (!map || !map->IsDungeon())
            return;

        DungeonRun run;
        if (!GetRun(map->GetId(), map->GetInstanceId(), run) ||
            !run.PartyGuids.count(player->GetGUID().GetCounter()))
            return;

        float const multiplier = RunRewardMultiplier(run);
        if (multiplier <= 1.0f)
            return;

        {
            std::lock_guard<std::mutex> lock(_lootGoldMutex);
            if (!_goldScaledLoot.insert(loot).second)
                return;
        }

        double const scaled = static_cast<double>(loot->gold) * multiplier;
        loot->gold = scaled >= static_cast<double>(std::numeric_limits<uint32>::max())
            ? std::numeric_limits<uint32>::max()
            : static_cast<uint32>(scaled + 0.5);
    }

    void OnCreatureLootReset(Creature* creature)
    {
        if (creature)
            ResetLootGoldState(&creature->loot);
    }

    void OnCreatureKilled(Creature* killed)
    {
        if (!_config.Enable || !killed)
            return;

        Map* map = killed->GetMap();
        if (!map || !map->IsDungeon())
            return;

        DungeonRun run;
        if (!GetRun(map->GetId(), map->GetInstanceId(), run))
            return;

        DungeonMaps::Dungeon const* dungeon = FindDungeon(run.Key);
        DungeonMaps::Slice const* slice = FindSlice(run.SliceKey);
        if (!dungeon || !slice)
            return;

        for (DungeonMaps::SliceBoss const& boss : slice->Bosses)
        {
            if (boss.BossEntry != killed->GetEntry())
                continue;

            uint32 const encounterId = dungeon->Difficulty && boss.HeroicEncounterId
                ? boss.HeroicEncounterId : boss.EncounterId;
            if (encounterId)
                OnEncounterCompleted(map, encounterId, killed);
            break;
        }
    }

    void OnEncounterCompleted(Map* map, uint32 encounterId, WorldObject* source)
    {
        if (!_config.Enable || !map || !map->IsDungeon() || !encounterId)
            return;

        DungeonRun run;
        bool justCompleted = false;
        {
            std::lock_guard<std::mutex> lock(_runsMutex);
            auto it = _runs.find({map->GetId(), map->GetInstanceId()});
            if (it == _runs.end())
                return;
            if (!it->second.RequiredEncounters.count(encounterId))
                return;
            if (!it->second.DefeatedEncounters.insert(encounterId).second)
                return;
            if (!it->second.Completed &&
                it->second.DefeatedEncounters.size() >= it->second.RequiredEncounters.size())
            {
                it->second.Completed = true;
                justCompleted = true;
            }
            run = it->second;
        }

        SendTrackerToRun(map, run);

        DungeonEncounterEntry const* encounter = sDungeonEncounterStore.LookupEntry(encounterId);
        std::string const bossName = encounter && encounter->encounterName[0]
            ? encounter->encounterName[0] : "Encounter";

        if (_config.BossSatchelEnable)
        {
            uint32 const satchelEntry = SatchelItemForLevel(run.EffectiveLevel);
            if (!sObjectMgr->GetItemTemplate(satchelEntry))
            {
                LOG_ERROR("module", "mod-dungeon-maps: satchel item {} does not exist", satchelEntry);
            }
            else
            {
                std::string const progress = std::to_string(run.DefeatedEncounters.size()) + "/" +
                                             std::to_string(run.RequiredEncounters.size());
                for (MapReference const& ref : map->GetPlayers())
                {
                    Player* member = ref.GetSource();
                    if (!member || !member->IsInWorld() ||
                        member->GetInstanceId() != run.InstanceId ||
                        !run.PartyGuids.count(member->GetGUID().GetCounter()))
                        continue;

                    ItemPosCountVec dest;
                    if (member->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, satchelEntry, 1) != EQUIP_ERR_OK)
                    {
                        Notify(member, "Your bags are full; the boss satchel was not delivered.");
                        continue;
                    }

                    if (::Item* satchel = member->StoreNewItem(dest, satchelEntry, true))
                    {
                        member->SendNewItem(satchel, 1, true, false);
                        Notify(member, bossName + " defeated (" + progress + "). You receive a Fine Satchel.");
                    }
                }
            }
        }

        if (!justCompleted)
            return;

        Dungeon const* dungeon = FindDungeon(run.Key);
        Slice const* slice = FindSlice(run.SliceKey);
        std::string const name = slice ? slice->Name : (dungeon ? dungeon->Name : run.Key);
        NotifyRunPlayers(map, run, "Dungeon map complete: " + name + ".");

        if (!_config.CompletionRewardEnable)
            return;

        bool const perfect = run.PerfectRun;
        bool const timed = RunElapsedSeconds(run) <= RunParSeconds(run);
        if (perfect && timed)
            NotifyRunPlayers(map, run, "Perfect Run and time trial! Bonus rewards unlocked.");
        else if (perfect)
            NotifyRunPlayers(map, run, "Perfect Run! Bonus rewards unlocked.");
        else if (timed)
            NotifyRunPlayers(map, run, "Time trial complete! Bonus rewards unlocked.");

        Player* owner = ObjectAccessor::FindConnectedPlayer(run.OwnerGuid);
        if (!owner || !owner->IsInWorld() || owner->GetInstanceId() != run.InstanceId)
            owner = nullptr;

        Player* lootOwner = owner;
        if (!lootOwner)
        {
            std::vector<Player*> party = RunPartyPlayers(map, run);
            if (!party.empty())
                lootOwner = party.front();
        }
        if (!lootOwner)
        {
            LOG_DEBUG("module", "mod-dungeon-maps: completion chest skipped; no party member is in instance {}",
                      run.InstanceId);
            return;
        }

        static constexpr uint8 completionWeights[4][4] =
        {
            {0, 75, 20, 5},
            {0, 60, 30, 10},
            {0, 40, 42, 18},
            {0, 20, 45, 35}
        };
        uint8 quality = PickWeightedQuality(completionWeights[std::min<uint8>(run.Quality, 3)], true);
        if (quality == 0)
            quality = 1;

        Player* mapPicker = owner ? owner : lootOwner;
        uint32 const rewardEntry = PickRandomMapItem(mapPicker, quality);
        if (GameObject* chest = SpawnCompletionChest(map, run, source, lootOwner, rewardEntry))
        {
            NotifyRunPlayers(map, run, "A dungeon reward chest has appeared.");
            LOG_INFO("module",
                     "mod-dungeon-maps: completion chest {} spawned for run {} in map {} instance {}",
                     chest->GetGUID().ToString(), run.Key, map->GetId(), run.InstanceId);
            return;
        }

        LOG_ERROR("module",
                  "mod-dungeon-maps: could not summon completion chest {} for run {} in map {} instance {}",
                  _config.ChestEntry, run.Key, map->GetId(), run.InstanceId);
        if (rewardEntry)
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(rewardEntry);
            std::string const rewardName = proto ? proto->Name1 : "a dungeon map";
            GiveMapItem(lootOwner, rewardEntry, "Completion reward: " + rewardName + ".");
        }
        DistributeRunBeacons(map, run);
    }

    void OnPlayerGiveXP(Player* player, uint32& amount, Unit* victim, uint8 xpSource)
    {
        if (!_config.Enable || !player || !victim ||
            xpSource != XPSOURCE_KILL)
            return;

        Creature* creature = victim->ToCreature();
        if (!creature || !creature->IsHostileToPlayers())
            return;

        Map* map = victim->GetMap();
        if (!map || !map->IsDungeon())
            return;

        DungeonRun run;
        if (!GetRun(map->GetId(), map->GetInstanceId(), run) ||
            !run.PartyGuids.count(player->GetGUID().GetCounter()))
            return;

        float const multiplier = RunRewardMultiplier(run);
        if (multiplier <= 1.0f)
            return;

        double const scaled = static_cast<double>(amount) * multiplier;
        amount = scaled >= static_cast<double>(std::numeric_limits<uint32>::max())
            ? std::numeric_limits<uint32>::max()
            : static_cast<uint32>(scaled + 0.5);
    }
}

void AddDungeonMapsScripts()
{
    new DungeonMapsWorldScript();
    new DungeonMapItemScript();
    new DungeonReturnItemScript();
    new DungeonMapsPlayerScript();
    new DungeonMapsGlobalScript();
    new DungeonMapsSpellCancelScript();
    new DungeonMapsMapScript();
    new DungeonMapsCreatureScript();
    new DungeonMapsLootScript();
    RegisterSpellScript(spell_dungeon_maps_item_cast);
}
