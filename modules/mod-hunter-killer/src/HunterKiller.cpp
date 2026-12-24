/*
 * mod-hunter-killer - implementation.
 *
 * The module creates disposable opposite-faction Playerbot characters on
 * dedicated accounts, gives each one the target's level +3 and gear based on
 * the target's average equipped item level, and drives it toward the target
 * with a small pursuit controller. Playerbot's own pvp/combat strategy does
 * the fighting once the hunter is in combat.
 *
 * World-thread work: random trigger checks, character creation/login, and the
 * level/gear build after login. Map-thread work: teleport, PvP flags, pursuit,
 * and the deferred logout/delete after a hunter dies. The latter runs from
 * AllMapScript::OnMapUpdate, after Player::Update and the Playerbot AI tick,
 * so MoveChase() is not immediately overwritten by the bot's non-combat AI.
 *
 * Death containers belong to mod-survivor: Survivor.BotDropContainer=1 leaves
 * the bot's equipment and bags in a no-mail container on OnPlayerJustDied.
 * This module only queues the cleanup; the next map update logs the bot out,
 * clears its pending Survivor re-gear entry, and deletes the disposable
 * character.
 *
 * Defeated hunters can be stored in character_hunter_killer_veteran as
 * profiles tied to the target player. A later hunt recreates the stored
 * veteran with the same identity and a gear-score bonus based on its training
 * rank.
 */

#include "hunter_killer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "AccountMgr.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "Config.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Group.h"
#include "GroupReference.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotFactory.h"
#include "Playerbots.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "Timer.h"
#include "Util.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

using namespace Acore::ChatCommands;

// mod-survivor owns the bot re-gear queue. Declaring the one cleanup
// entry point here keeps this module's translation unit free of a sibling
// module's header, while the static build still links the definition.
namespace Survivor
{
    void ForgetPendingBotGear(uint32_t guidLow);
}

namespace
{
    constexpr uint32 kMaxCharactersPerHunterAccount = 10;
    constexpr uint32 kPursuitIntervalMs = 500;
    constexpr uint32 kPendingLoginTimeoutSec = 60;
    constexpr uint32 kPendingLoginGraceSec = 120;
    constexpr uint32 kPursuitStopDistance = 4;
    constexpr float kHunterSpawnMinDistance = 200.0f;
    constexpr float kHunterSpawnMaxDistance = 260.0f;
    constexpr float kPi = 3.14159265358979323846f;
    constexpr uint32 kCelebrationSitSteps = 6;
    constexpr uint32 kCelebrationStepMs = 700;
    constexpr uint32 kCelebrationOneShotMs = 3000;
    constexpr uint32 kCelebrationCleanupGraceMs = 500;

    HunterKiller::Config _config;

    struct VeteranProfile
    {
        uint32 targetGuidLow = 0;
        std::string targetName;
        std::string name;
        uint8 race = 0;
        uint8 cls = 0;
        uint8 gender = 0;
        uint8 team = 0;
        uint8 rank = 0;
        uint32 gearScore = 0;
        uint8 level = 0;
        uint32 createdTs = 0;
        uint32 lastSeenTs = 0;
    };

    struct RaidItem
    {
        uint32 entry = 0;
        uint8 itemClass = 0;
        uint8 itemSubclass = 0;
        uint8 inventoryType = 0;
        uint8 quality = 0;
        uint16 itemLevel = 0;
        uint8 requiredLevel = 0;
        int32 allowableClass = -1;
        int32 allowableRace = -1;
    };

    enum class HunterCelebration : uint8
    {
        Spit = 0,
        Fart,
        SitStand,
        Salute,
    };

    struct HunterState
    {
        uint32 targetGuidLow = 0;
        uint32 accountId = 0;
        uint32 createdSec = 0;
        uint32 loginRequestedSec = 0;
        uint32 cleanupNotBeforeMs = 0;
        uint32 lastPursuitMs = 0;
        bool loginSeen = false;
        bool built = false;
        bool teleported = false;
        bool dead = false;
        bool cleanupQueued = false;
        bool cleanupReady = false;
        bool veteran = false;
        bool celebrating = false;
        uint8 celebrateKind = 0;
        uint8 celebrateStep = 0;
        uint32 celebrateNextStepMs = 0;
        uint32 celebrateUntilMs = 0;
        uint8 veteranRank = 0;
        uint32 gearScore = 0;
    };

    struct HuntState
    {
        uint32 targetGuidLow = 0;
        uint32 mapId = 0;
        uint32 instanceId = 0;
        uint8 targetLevel = 0;
        uint32 targetAverageIlvl = 0;
        std::string targetName;
        uint32 expiresSec = 0;
        bool ended = false;
        std::vector<uint32> hunters;
    };

    std::recursive_mutex _mutex;
    std::unordered_map<uint32, HuntState> _hunts;
    std::unordered_map<uint32, HunterState> _hunters;
    std::unordered_map<uint32, uint32> _cooldowns;
    std::unordered_set<uint32> _startingTargets;
    std::vector<uint32> _accountIds;
    std::unordered_map<uint32, uint32> _accountCharacters;
    std::unordered_map<uint8, std::vector<RaidItem>> _raidItems;
    std::unordered_map<uint32, std::vector<VeteranProfile>> _veterans;
    uint32 _checkTimer = 0;

    uint32 NowSeconds()
    {
        return uint32(GameTime::GetGameTime().count());
    }

    // The persistent PvP toggle is what survives a teleport/zone update. Without
    // PLAYER_FLAGS_IN_PVP, the core clears the PvP byte in friendly territory
    // when the teleport acknowledgement arrives, leaving the hunter neutral.
    void EnsureHunterPvP(Player* player)
    {
        if (!player)
            return;

        bool const hadPersistentFlag = player->HasPlayerFlag(PLAYER_FLAGS_IN_PVP);
        if (!hadPersistentFlag)
            player->SetPlayerFlag(PLAYER_FLAGS_IN_PVP);
        if (!hadPersistentFlag || !player->IsPvP())
            player->UpdatePvP(true, true);
    }

    uint32 TextEmoteAnimation(uint32 textEmoteId, uint32 fallback)
    {
        EmotesTextEntry const* entry = sEmotesTextStore.LookupEntry(textEmoteId);
        if (entry && entry->textid && sEmotesStore.LookupEntry(entry->textid))
            return entry->textid;
        return fallback;
    }

    void PlayHunterCelebrationStep(Player* bot, HunterState const& hunter)
    {
        if (!bot)
            return;

        switch (static_cast<HunterCelebration>(hunter.celebrateKind))
        {
            case HunterCelebration::Spit:
                bot->HandleEmoteCommand(TextEmoteAnimation(TEXT_EMOTE_SPIT, EMOTE_ONESHOT_RUDE));
                break;
            case HunterCelebration::Fart:
                bot->HandleEmoteCommand(TextEmoteAnimation(TEXT_EMOTE_FART, EMOTE_ONESHOT_LAUGH));
                break;
            case HunterCelebration::SitStand:
                bot->SetStandState(hunter.celebrateStep % 2 == 0
                    ? UNIT_STAND_STATE_SIT
                    : UNIT_STAND_STATE_STAND);
                break;
            case HunterCelebration::Salute:
                bot->HandleEmoteCommand(EMOTE_ONESHOT_SALUTE);
                break;
        }
    }

    void StartHunterCelebrationLocked(HuntState& hunt, uint32 nowMs)
    {
        hunt.ended = true;
        for (uint32 hunterGuidLow : hunt.hunters)
        {
            auto it = _hunters.find(hunterGuidLow);
            if (it == _hunters.end())
                continue;

            HunterState& hunter = it->second;
            if (hunter.dead || !hunter.built || !hunter.teleported || hunter.celebrating)
                continue;

            HunterCelebration const kind = static_cast<HunterCelebration>(urand(0, 3));
            hunter.celebrating = true;
            hunter.celebrateKind = uint8(kind);
            hunter.celebrateStep = 0;
            hunter.celebrateNextStepMs = nowMs;
            hunter.celebrateUntilMs = nowMs + (kind == HunterCelebration::SitStand
                ? kCelebrationSitSteps * kCelebrationStepMs + kCelebrationStepMs
                : kCelebrationOneShotMs);
            hunter.cleanupNotBeforeMs = hunter.celebrateUntilMs;
        }
    }

    void WaitForCharacterDatabase(uint32 seconds)
    {
        auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        while (CharacterDatabase.QueueSize() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    bool IsRealSessionPlayer(Player* player)
    {
        return player && player->IsInWorld() && player->GetSession() &&
               !player->GetSession()->IsHeadless();
    }

    uint32 AverageEquippedItemLevel(Player* player)
    {
        if (!player)
            return 0;

        uint32 sum = 0;
        uint32 count = 0;
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        {
            if (slot == EQUIPMENT_SLOT_BODY || slot == EQUIPMENT_SLOT_TABARD)
                continue;

            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            {
                if (ItemTemplate const* proto = item->GetTemplate())
                {
                    sum += proto->ItemLevel;
                    ++count;
                }
            }
        }

        return count ? sum / count : 0;
    }

    uint32 CurrentGearScore(Player* player)
    {
        if (!player)
            return 0;

        uint32 const gearScore = PlayerbotAI::GetMixedGearScore(player, false, false, 12);
        if (gearScore)
            return gearScore;

        uint32 const ilvl = AverageEquippedItemLevel(player);
        return ilvl ? PlayerbotFactory::CalcMixedGearScore(ilvl, ITEM_QUALITY_EPIC) : 0;
    }

    void EnsureVeteranSchema()
    {
        CharacterDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS `character_hunter_killer_veteran` ("
            "`target_guid` INT UNSIGNED NOT NULL,"
            "`target_name` VARCHAR(12) NOT NULL DEFAULT '',"
            "`name` VARCHAR(12) NOT NULL,"
            "`race` TINYINT UNSIGNED NOT NULL,"
            "`class` TINYINT UNSIGNED NOT NULL,"
            "`gender` TINYINT UNSIGNED NOT NULL,"
            "`team` TINYINT UNSIGNED NOT NULL,"
            "`rank` TINYINT UNSIGNED NOT NULL DEFAULT 1,"
            "`gear_score` INT UNSIGNED NOT NULL DEFAULT 0,"
            "`level` TINYINT UNSIGNED NOT NULL DEFAULT 1,"
            "`created_ts` INT UNSIGNED NOT NULL DEFAULT 0,"
            "`last_seen_ts` INT UNSIGNED NOT NULL DEFAULT 0,"
            "PRIMARY KEY (`target_guid`,`name`)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci");
    }

    uint32 CountGroupMembers(Player* target)
    {
        if (!target)
            return 0;

        Group* group = target->GetGroup();
        if (!group)
            return 1;

        uint32 count = 0;
        for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
        {
            Player* member = itr->GetSource();
            if (member && member->IsInWorld() && member->GetMapId() == target->GetMapId() &&
                member->GetInstanceId() == target->GetInstanceId())
                ++count;
        }

        return std::max<uint32>(1, count);
    }

    bool FindHunterSpawnPoint(Map* map, Player* target, float& x, float& y, float& z)
    {
        if (!map || !target)
            return false;

        float const targetX = target->GetPositionX();
        float const targetY = target->GetPositionY();
        float const targetZ = target->GetPositionZ();

        for (uint32 attempt = 0; attempt < 96; ++attempt)
        {
            // Spawn in any direction around the player, far enough away that the
            // hunter has to close the distance and the approach builds tension.
            float const angle = frand(0.0f, 2.0f * kPi);
            float const distance = frand(kHunterSpawnMinDistance, kHunterSpawnMaxDistance);
            float const candidateX = targetX + std::cos(angle) * distance;
            float const candidateY = targetY + std::sin(angle) * distance;

            float ground = map->GetHeight(PHASEMASK_NORMAL, candidateX, candidateY, targetZ + 1000.0f, false, 2000.0f);
            if (!std::isfinite(ground))
                continue;

            float collision = map->GetHeight(PHASEMASK_NORMAL, candidateX, candidateY, targetZ + 1000.0f, true, 2000.0f);
            if (std::isfinite(collision) && collision > ground + 0.5f)
                continue;

            if (map->IsInWater(PHASEMASK_NORMAL, candidateX, candidateY, ground, 2.0f))
                continue;

            if (map->GetZoneId(PHASEMASK_NORMAL, candidateX, candidateY, ground) != target->GetZoneId())
                continue;

            x = candidateX;
            y = candidateY;
            z = ground;
            return true;
        }

        return false;
    }

    bool CanEquipArmorType(Player* bot, ItemTemplate const* proto)
    {
        switch (proto->SubClass)
        {
            case ITEM_SUBCLASS_ARMOR_PLATE:
                return bot->HasSkill(SKILL_PLATE_MAIL);
            case ITEM_SUBCLASS_ARMOR_MAIL:
                return bot->HasSkill(SKILL_MAIL);
            case ITEM_SUBCLASS_ARMOR_LEATHER:
                return bot->HasSkill(SKILL_LEATHER);
            case ITEM_SUBCLASS_ARMOR_CLOTH:
                return bot->HasSkill(SKILL_CLOTH);
            case ITEM_SUBCLASS_ARMOR_SHIELD:
                return bot->HasSkill(SKILL_SHIELD);
            default:
                return true;
        }
    }

    bool CanEquipWeaponClass(Player* bot, ItemTemplate const* proto)
    {
        switch (bot->getClass())
        {
            case CLASS_PRIEST:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_WAND ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER;
            case CLASS_MAGE:
            case CLASS_WARLOCK:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_WAND ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD;
            case CLASS_WARRIOR:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_POLEARM ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_GUN ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_CROSSBOW ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_BOW ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_THROWN ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_FIST ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF;
            case CLASS_PALADIN:
            case CLASS_DEATH_KNIGHT:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_POLEARM ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD;
            case CLASS_SHAMAN:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_FIST ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF;
            case CLASS_DRUID:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_POLEARM;
            case CLASS_HUNTER:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_BOW ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD2 ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_FIST ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_GUN ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_CROSSBOW ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_STAFF ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_POLEARM;
            case CLASS_ROGUE:
                return proto->SubClass == ITEM_SUBCLASS_WEAPON_DAGGER ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_SWORD ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_FIST ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_MACE ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_GUN ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_CROSSBOW ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_BOW ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_THROWN ||
                       proto->SubClass == ITEM_SUBCLASS_WEAPON_AXE;
            default:
                return true;
        }
    }

    bool CanUseRaidItem(Player* bot, ItemTemplate const* proto)
    {
        if (!bot || !proto)
            return false;

        if (bot->CanUseItem(proto) != EQUIP_ERR_OK)
            return false;

        if (proto->Class == ITEM_CLASS_ARMOR)
            return CanEquipArmorType(bot, proto);

        if (proto->Class == ITEM_CLASS_WEAPON)
            return CanEquipWeaponClass(bot, proto);

        return false;
    }

    bool SlotAccepts(uint8 slot, uint8 inventoryType)
    {
        switch (slot)
        {
            case EQUIPMENT_SLOT_HEAD:      return inventoryType == INVTYPE_HEAD;
            case EQUIPMENT_SLOT_NECK:      return inventoryType == INVTYPE_NECK;
            case EQUIPMENT_SLOT_SHOULDERS: return inventoryType == INVTYPE_SHOULDERS;
            case EQUIPMENT_SLOT_CHEST:     return inventoryType == INVTYPE_CHEST || inventoryType == INVTYPE_ROBE;
            case EQUIPMENT_SLOT_WAIST:     return inventoryType == INVTYPE_WAIST;
            case EQUIPMENT_SLOT_LEGS:      return inventoryType == INVTYPE_LEGS;
            case EQUIPMENT_SLOT_FEET:      return inventoryType == INVTYPE_FEET;
            case EQUIPMENT_SLOT_WRISTS:    return inventoryType == INVTYPE_WRISTS;
            case EQUIPMENT_SLOT_HANDS:     return inventoryType == INVTYPE_HANDS;
            case EQUIPMENT_SLOT_FINGER1:
            case EQUIPMENT_SLOT_FINGER2:   return inventoryType == INVTYPE_FINGER;
            case EQUIPMENT_SLOT_TRINKET1:
            case EQUIPMENT_SLOT_TRINKET2:  return inventoryType == INVTYPE_TRINKET;
            case EQUIPMENT_SLOT_BACK:      return inventoryType == INVTYPE_CLOAK;
            case EQUIPMENT_SLOT_MAINHAND:
                return inventoryType == INVTYPE_WEAPON ||
                       inventoryType == INVTYPE_2HWEAPON ||
                       inventoryType == INVTYPE_WEAPONMAINHAND;
            case EQUIPMENT_SLOT_OFFHAND:
                return inventoryType == INVTYPE_WEAPON ||
                       inventoryType == INVTYPE_SHIELD ||
                       inventoryType == INVTYPE_WEAPONOFFHAND ||
                       inventoryType == INVTYPE_HOLDABLE;
            case EQUIPMENT_SLOT_RANGED:
                return inventoryType == INVTYPE_RANGED ||
                       inventoryType == INVTYPE_THROWN ||
                       inventoryType == INVTYPE_RANGEDRIGHT ||
                       inventoryType == INVTYPE_RELIC;
            default:
                return false;
        }
    }

    void EquipRaidGear(Player* bot, uint8 level, uint32 gearScoreLimit = 0, bool preferHighScore = false)
    {
        auto it = _raidItems.find(level);
        if (it == _raidItems.end() || it->second.empty())
            return;

        std::unordered_set<uint32> used;

        auto equipSlot = [&](uint8 slot)
        {
            std::vector<RaidItem const*> candidates;
            for (RaidItem const& item : it->second)
            {
                if (used.count(item.entry) || !SlotAccepts(slot, item.inventoryType))
                    continue;
                if (gearScoreLimit &&
                    PlayerbotFactory::CalcMixedGearScore(item.itemLevel, item.quality) > gearScoreLimit)
                    continue;

                ItemTemplate const* proto = sObjectMgr->GetItemTemplate(item.entry);
                if (!CanUseRaidItem(bot, proto))
                    continue;

                candidates.push_back(&item);
            }

            if (candidates.empty())
                return;

            if (preferHighScore)
            {
                std::stable_sort(candidates.begin(), candidates.end(),
                                 [](RaidItem const* a, RaidItem const* b)
                                 {
                                     return PlayerbotFactory::CalcMixedGearScore(a->itemLevel, a->quality) >
                                            PlayerbotFactory::CalcMixedGearScore(b->itemLevel, b->quality);
                                 });
            }
            else
            {
                for (size_t i = candidates.size(); i > 1; --i)
                {
                    uint32 j = urand(0, uint32(i - 1));
                    std::swap(candidates[i - 1], candidates[j]);
                }
            }

            if (bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                bot->DestroyItem(INVENTORY_SLOT_BAG_0, slot, true);

            for (RaidItem const* item : candidates)
            {
                uint16 dest = 0;
                if (bot->CanEquipNewItem(slot, dest, item->entry, false) != EQUIP_ERR_OK)
                    continue;

                bot->EquipNewItem(dest, item->entry, true);
                used.insert(item->entry);
                return;
            }
        };

        static uint8 const armorSlots[] =
        {
            EQUIPMENT_SLOT_HEAD, EQUIPMENT_SLOT_NECK, EQUIPMENT_SLOT_SHOULDERS,
            EQUIPMENT_SLOT_CHEST, EQUIPMENT_SLOT_WAIST, EQUIPMENT_SLOT_LEGS,
            EQUIPMENT_SLOT_FEET, EQUIPMENT_SLOT_WRISTS, EQUIPMENT_SLOT_HANDS,
            EQUIPMENT_SLOT_BACK, EQUIPMENT_SLOT_FINGER1, EQUIPMENT_SLOT_FINGER2,
            EQUIPMENT_SLOT_TRINKET1, EQUIPMENT_SLOT_TRINKET2
        };

        for (uint8 slot : armorSlots)
            equipSlot(slot);

        equipSlot(EQUIPMENT_SLOT_MAINHAND);
        equipSlot(EQUIPMENT_SLOT_OFFHAND);
        equipSlot(EQUIPMENT_SLOT_RANGED);
        bot->DurabilityRepairAll(false, 1.0f, false);
    }

    uint8 HunterRaceGender(uint8 race, uint8 gender)
    {
        uint8 base = 0;
        switch (race)
        {
            case RACE_GNOME:        base = 2; break;
            case RACE_DWARF:        base = 4; break;
            case RACE_NIGHTELF:     base = 6; break;
            case RACE_DRAENEI:      base = 8; break;
            case RACE_ORC:          base = 10; break;
            case RACE_TROLL:        base = 12; break;
            case RACE_TAUREN:       base = 14; break;
            case RACE_BLOODELF:     base = 16; break;
            case RACE_HUMAN:
            case RACE_UNDEAD_PLAYER:
            default:                base = 0; break;
        }

        return uint8(base + (gender >= GENDER_NONE ? uint8(GENDER_MALE) : gender));
    }

    std::string PickHunterName(uint8 race, uint8 gender)
    {
        uint8 const raceGender = HunterRaceGender(race, gender);

        for (uint32 attempt = 0; attempt < 8; ++attempt)
        {
            QueryResult result = CharacterDatabase.Query(
                "SELECT n.name FROM playerbots_names n "
                "LEFT OUTER JOIN characters c ON c.name = n.name "
                "LEFT OUTER JOIN character_hunter_killer_veteran v ON v.name = n.name "
                "WHERE c.guid IS NULL AND v.name IS NULL AND n.gender = {} ORDER BY RAND() LIMIT 1",
                uint32(raceGender));
            if (!result)
                return {};

            std::string name = result->Fetch()[0].Get<std::string>();
            if (ObjectMgr::CheckPlayerName(name, true) != CHAR_NAME_SUCCESS)
                continue;
            if (!sCharacterCache->GetCharacterGuidByName(name).IsEmpty())
                continue;
            return name;
        }

        return {};
    }

    uint32 PickHunterAccount()
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        for (uint32 accountId : _accountIds)
        {
            if (_accountCharacters[accountId] < kMaxCharactersPerHunterAccount)
                return accountId;
        }
        return 0;
    }

    std::vector<VeteranProfile> SelectVeterans(uint32 targetGuidLow, TeamId hunterTeam, uint32 maxCount)
    {
        std::vector<VeteranProfile> selected;
        if (!_config.VeteranEnable || !maxCount)
            return selected;

        std::lock_guard<std::recursive_mutex> guard(_mutex);
        auto it = _veterans.find(targetGuidLow);
        if (it == _veterans.end())
            return selected;

        for (VeteranProfile const& profile : it->second)
        {
            if (profile.team != uint8(hunterTeam) ||
                Player::TeamIdForRace(profile.race) != hunterTeam)
                continue;
            selected.push_back(profile);
        }

        std::sort(selected.begin(), selected.end(),
                  [](VeteranProfile const& a, VeteranProfile const& b)
                  {
                      if (a.rank != b.rank)
                          return a.rank > b.rank;
                      if (a.gearScore != b.gearScore)
                          return a.gearScore > b.gearScore;
                      return a.name < b.name;
                  });

        if (selected.size() > maxCount)
            selected.resize(maxCount);
        return selected;
    }

    bool UpsertVeteran(VeteranProfile const& profile)
    {
        VeteranProfile stored = profile;
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            auto& list = _veterans[profile.targetGuidLow];
            auto it = std::find_if(list.begin(), list.end(),
                                   [&profile](VeteranProfile const& existing)
                                   {
                                       return existing.name == profile.name;
                                   });
            if (it != list.end())
            {
                stored.createdTs = it->createdTs;
                *it = stored;
            }
            else
            {
                if (list.size() >= _config.VeteranMaxPerTarget)
                    return false;
                list.push_back(stored);
            }
        }

        std::string targetName = stored.targetName;
        std::string name = stored.name;
        CharacterDatabase.EscapeString(targetName);
        CharacterDatabase.EscapeString(name);
        CharacterDatabase.Execute(
            "INSERT INTO `character_hunter_killer_veteran` "
            "(`target_guid`,`target_name`,`name`,`race`,`class`,`gender`,`team`,`rank`,`gear_score`,`level`,`created_ts`,`last_seen_ts`) "
            "VALUES ({}, '{}', '{}', {}, {}, {}, {}, {}, {}, {}, {}, {}) "
            "ON DUPLICATE KEY UPDATE `target_name`=VALUES(`target_name`), `race`=VALUES(`race`), "
            "`class`=VALUES(`class`), `gender`=VALUES(`gender`), `team`=VALUES(`team`), "
            "`rank`=VALUES(`rank`), `gear_score`=VALUES(`gear_score`), `level`=VALUES(`level`), "
            "`last_seen_ts`=VALUES(`last_seen_ts`)",
            stored.targetGuidLow, targetName, name, uint32(stored.race), uint32(stored.cls),
            uint32(stored.gender), uint32(stored.team), uint32(stored.rank), stored.gearScore,
            uint32(stored.level), stored.createdTs, stored.lastSeenTs);
        return true;
    }

    void DeleteVeteran(uint32 targetGuidLow, std::string const& name)
    {
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            auto it = _veterans.find(targetGuidLow);
            if (it != _veterans.end())
            {
                auto& list = it->second;
                list.erase(std::remove_if(list.begin(), list.end(),
                                          [&name](VeteranProfile const& profile)
                                          {
                                              return profile.name == name;
                                          }),
                           list.end());
                if (list.empty())
                    _veterans.erase(it);
            }
        }

        std::string escaped = name;
        CharacterDatabase.EscapeString(escaped);
        CharacterDatabase.Execute(
            "DELETE FROM `character_hunter_killer_veteran` WHERE `target_guid` = {} AND `name` = '{}'",
            targetGuidLow, escaped);
    }

    void HandleHunterDefeat(Player* hunter, HunterState const& state, HuntState const& hunt)
    {
        if (!_config.VeteranEnable || !hunter || !state.built || !state.gearScore)
            return;

        bool const store = urand(1, 100) <= _config.VeteranStoreChancePercent;
        if (!store)
        {
            if (state.veteran)
                DeleteVeteran(hunt.targetGuidLow, hunter->GetName());
            return;
        }

        VeteranProfile profile;
        profile.targetGuidLow = hunt.targetGuidLow;
        profile.targetName = hunt.targetName;
        profile.name = hunter->GetName();
        profile.race = hunter->getRace();
        profile.cls = hunter->getClass();
        profile.gender = hunter->getGender();
        profile.team = uint8(Player::TeamIdForRace(profile.race));
        profile.rank = state.veteran
            ? uint8(std::min<uint32>(uint32(state.veteranRank) + 1, _config.VeteranMaxRank))
            : 1;
        if (!profile.rank)
            profile.rank = 1;
        profile.gearScore = state.gearScore;
        profile.level = hunter->GetLevel();
        profile.lastSeenTs = NowSeconds();
        profile.createdTs = profile.lastSeenTs;

        if (!UpsertVeteran(profile) && _config.Debug)
            LOG_DEBUG("module", "mod-hunter-killer: veteran cap reached for target {}; {} was not stored",
                      hunt.targetGuidLow, profile.name);
        else if (_config.Debug)
            LOG_DEBUG("module", "mod-hunter-killer: stored veteran {} for target {} (rank {}, gear score {})",
                      profile.name, hunt.targetGuidLow, uint32(profile.rank), profile.gearScore);
    }

    bool CreateHunterCharacterWithIdentity(uint32 accountId, uint8 race, uint8 cls, uint8 gender,
                                           std::string const& name, ObjectGuid& outGuid)
    {
        if (!accountId || name.empty())
            return false;

        ObjectGuid::LowType const guidLow = sObjectMgr->GetGenerator<HighGuid::Player>().Generate();
        ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(guidLow);

        WorldSession* session = new WorldSession(accountId, "", 0x0, nullptr, SEC_PLAYER,
                                                  EXPANSION_WRATH_OF_THE_LICH_KING, time_t(0), LOCALE_enUS,
                                                  0, false, false, 0);
        Player* player = new Player(session);
        player->GetMotionMaster()->Initialize();

        CharacterCreateInfo createInfo(name, race, cls, gender, 0, 0, 0, 0, 0);
        if (!player->Create(guidLow, &createInfo))
        {
            player->CleanupsBeforeDelete();
            delete player;
            delete session;
            return false;
        }

        player->setCinematic(2);
        player->SetAtLoginFlag(AT_LOGIN_NONE);
        if (cls == CLASS_DEATH_KNIGHT)
            player->learnSpell(50977, false);

        player->SaveToDB(true, false);
        WaitForCharacterDatabase(5);
        sCharacterCache->AddCharacterCacheEntry(guid, accountId, name, gender, race, cls, player->GetLevel());

        outGuid = guid;
        player->CleanupsBeforeDelete();
        delete player;
        delete session;
        return true;
    }

    bool CreateHunterCharacter(uint32 accountId, TeamId team, uint8 targetLevel, ObjectGuid& outGuid,
                               std::string& outName, VeteranProfile const* profile = nullptr)
    {
        if (!accountId)
            return false;

        uint32 const disabledRaces = sWorld->getIntConfig(CONFIG_CHARACTER_CREATING_DISABLED_RACEMASK);
        uint32 const disabledClasses = sWorld->getIntConfig(CONFIG_CHARACTER_CREATING_DISABLED_CLASSMASK);

        if (profile)
        {
            if (!profile->race || !profile->cls || profile->gender >= GENDER_NONE ||
                profile->team != uint8(team) || Player::TeamIdForRace(profile->race) != team)
                return false;
            if ((disabledRaces & (1u << (profile->race - 1))) ||
                (disabledClasses & (1u << (profile->cls - 1))))
                return false;
            if (profile->cls == CLASS_DEATH_KNIGHT && targetLevel < 55)
                return false;
            if (!sChrClassesStore.LookupEntry(profile->cls) ||
                !sObjectMgr->GetPlayerInfo(profile->race, profile->cls))
                return false;
            if (ObjectMgr::CheckPlayerName(profile->name, true) != CHAR_NAME_SUCCESS ||
                !sCharacterCache->GetCharacterGuidByName(profile->name).IsEmpty())
                return false;

            if (!CreateHunterCharacterWithIdentity(accountId, profile->race, profile->cls, profile->gender,
                                                   profile->name, outGuid))
                return false;
            outName = profile->name;
            return true;
        }

        static uint8 const allianceRaces[] =
        {
            RACE_HUMAN, RACE_DWARF, RACE_NIGHTELF, RACE_GNOME, RACE_DRAENEI
        };
        static uint8 const hordeRaces[] =
        {
            RACE_ORC, RACE_UNDEAD_PLAYER, RACE_TAUREN, RACE_TROLL, RACE_BLOODELF
        };
        static uint8 const classes[] =
        {
            CLASS_WARRIOR, CLASS_PALADIN, CLASS_HUNTER, CLASS_ROGUE, CLASS_PRIEST,
            CLASS_SHAMAN, CLASS_MAGE, CLASS_WARLOCK, CLASS_DRUID, CLASS_DEATH_KNIGHT
        };

        uint8 const* races = team == TEAM_ALLIANCE ? allianceRaces : hordeRaces;
        size_t const raceCount = team == TEAM_ALLIANCE ? (sizeof(allianceRaces) / sizeof(allianceRaces[0]))
                                                       : (sizeof(hordeRaces) / sizeof(hordeRaces[0]));

        for (uint32 attempt = 0; attempt < 32; ++attempt)
        {
            uint8 const race = races[urand(0, uint32(raceCount - 1))];
            if (disabledRaces & (1u << (race - 1)))
                continue;

            uint8 const cls = classes[urand(0, uint32(sizeof(classes) / sizeof(classes[0]) - 1))];
            if (disabledClasses & (1u << (cls - 1)))
                continue;
            if (cls == CLASS_DEATH_KNIGHT && targetLevel < 55)
                continue;
            if (!sChrClassesStore.LookupEntry(cls))
                continue;
            if (!sObjectMgr->GetPlayerInfo(race, cls))
                continue;

            uint8 const gender = urand(0, 1) ? GENDER_MALE : GENDER_FEMALE;
            std::string name = PickHunterName(race, gender);
            if (name.empty())
                continue;

            if (!CreateHunterCharacterWithIdentity(accountId, race, cls, gender, name, outGuid))
                continue;

            outName = name;
            return true;
        }

        return false;
    }

    void BuildHunter(Player* bot, uint8 targetLevel, uint32 targetAverageIlvl,
                     bool veteran, uint8 veteranRank, uint32 veteranGearScore)
    {
        if (!bot)
            return;

        PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
        if (!botAI)
            return;

        if (bot->GetGroup())
            bot->RemoveFromGroup();
        botAI->SetMaster(nullptr);

        bool const raidLevel = targetLevel == 60 || targetLevel == 70 || targetLevel == 80;
        uint32 const baseIlvl = targetAverageIlvl ? targetAverageIlvl : uint32(targetLevel);
        uint32 const baselineGearScore = baseIlvl
            ? PlayerbotFactory::CalcMixedGearScore(baseIlvl, ITEM_QUALITY_EPIC) : 0;
        uint32 gearScoreLimit = 0;
        if (veteran)
        {
            uint32 const baseline = std::max(veteranGearScore, baselineGearScore);
            float const bonus = 1.0f + float(veteranRank) * float(_config.VeteranGearBonusPercent) / 100.0f;
            gearScoreLimit = std::max<uint32>(1, uint32(std::round(float(baseline) * bonus)));
        }
        else if (!raidLevel)
        {
            float const variance = float(_config.GearVariancePercent) / 100.0f;
            float const factor = 1.0f - variance + 2.0f * variance * frand(0.0f, 1.0f);
            uint32 const ilvl = std::max<uint32>(1, uint32(std::round(float(baseIlvl) * factor)));
            gearScoreLimit = PlayerbotFactory::CalcMixedGearScore(ilvl, ITEM_QUALITY_EPIC);
        }

        PlayerbotFactory factory(bot, targetLevel, ITEM_QUALITY_EPIC, gearScoreLimit);
        factory.Randomize(false);

        if (raidLevel)
            EquipRaidGear(bot, targetLevel, gearScoreLimit, veteran);

        botAI = GET_PLAYERBOT_AI(bot);
        if (botAI)
        {
            botAI->SetMaster(nullptr);
            botAI->ChangeStrategy("-grind,-rpg,-new rpg,-move random,-travel,-follow,-bg", BOT_STATE_NON_COMBAT);
            botAI->ChangeStrategy("+pvp", BOT_STATE_NON_COMBAT);
        }

        EnsureHunterPvP(bot);
        bot->StopMoving();
        bot->SetFullHealth();
        if (bot->GetMaxPower(POWER_MANA) > 0)
            bot->SetPower(POWER_MANA, bot->GetMaxPower(POWER_MANA));
    }

    void CleanupHunter(uint32 hunterGuidLow)
    {
        uint32 accountId = 0;
        uint32 targetGuidLow = 0;
        uint32 loginRequestedSec = 0;
        uint32 cleanupNotBeforeMs = 0;
        bool loginSeen = false;
        bool cleanupReady = false;
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            auto it = _hunters.find(hunterGuidLow);
            if (it == _hunters.end())
                return;
            accountId = it->second.accountId;
            targetGuidLow = it->second.targetGuidLow;
            loginRequestedSec = it->second.loginRequestedSec;
            cleanupNotBeforeMs = it->second.cleanupNotBeforeMs;
            loginSeen = it->second.loginSeen;
            cleanupReady = it->second.cleanupReady;
        }

        if (!cleanupReady || (cleanupNotBeforeMs && getMSTime() < cleanupNotBeforeMs))
            return;

        ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(hunterGuidLow);
        Player* bot = ObjectAccessor::FindConnectedPlayer(guid);
        if (bot)
        {
            {
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                auto it = _hunters.find(hunterGuidLow);
                if (it != _hunters.end())
                    it->second.loginSeen = true;
            }

            sRandomPlayerbotMgr.LogoutPlayerBot(guid);
            if (ObjectAccessor::FindConnectedPlayer(guid))
            {
                // The playerbot manager refused to release the session; try again next tick.
                return;
            }
        }
        else if (!loginSeen && NowSeconds() < loginRequestedSec + kPendingLoginGraceSec)
        {
            // AddPlayerBot() is asynchronous. Deleting the character before the
            // login callback resolves can let the queued login load it back as an
            // orphan, so wait for the callback to either log the bot in or fail.
            return;
        }

        Survivor::ForgetPendingBotGear(hunterGuidLow);
        if (accountId)
            Player::DeleteFromDB(hunterGuidLow, accountId, true, true);

        std::lock_guard<std::recursive_mutex> guard(_mutex);
        _hunters.erase(hunterGuidLow);
        if (accountId)
        {
            auto used = _accountCharacters.find(accountId);
            if (used != _accountCharacters.end() && used->second)
                --used->second;
        }

        auto huntIt = _hunts.find(targetGuidLow);
        if (huntIt == _hunts.end())
            return;

        HuntState& hunt = huntIt->second;
        hunt.hunters.erase(std::remove(hunt.hunters.begin(), hunt.hunters.end(), hunterGuidLow), hunt.hunters.end());
        if (hunt.hunters.empty())
        {
            uint32 const now = NowSeconds();
            _cooldowns[targetGuidLow] = now + _config.CooldownMinutes * 60;
            _hunts.erase(huntIt);
        }
    }

    void ProcessHunterCelebration(uint32 hunterGuidLow)
    {
        HunterState state;
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            auto it = _hunters.find(hunterGuidLow);
            if (it == _hunters.end() || !it->second.celebrating)
                return;
            state = it->second;
        }

        Player* bot = ObjectAccessor::FindConnectedPlayer(
            ObjectGuid::Create<HighGuid::Player>(hunterGuidLow));
        uint32 const nowMs = getMSTime();
        bool const sitStand = static_cast<HunterCelebration>(state.celebrateKind) ==
            HunterCelebration::SitStand;
        bool const finished = !bot || !bot->IsInWorld() || bot->isDead() || bot->IsBeingTeleported() ||
            nowMs >= state.celebrateUntilMs ||
            (sitStand && state.celebrateStep >= kCelebrationSitSteps);
        if (finished)
        {
            if (bot && bot->IsInWorld() && !bot->isDead())
            {
                bot->SetStandState(UNIT_STAND_STATE_STAND);
                bot->ClearEmoteState();
            }

            std::lock_guard<std::recursive_mutex> guard(_mutex);
            auto it = _hunters.find(hunterGuidLow);
            if (it != _hunters.end() && it->second.celebrating)
            {
                it->second.celebrating = false;
                it->second.cleanupNotBeforeMs = nowMs + kCelebrationCleanupGraceMs;
                it->second.cleanupReady = true;
            }
            return;
        }

        // One-shot emotes play once and then wait out their animation.
        if (!sitStand && state.celebrateStep > 0)
            return;
        if (nowMs < state.celebrateNextStepMs)
            return;

        if (state.celebrateStep == 0)
        {
            bot->AttackStop();
            bot->StopMoving();
            Player* target = ObjectAccessor::FindConnectedPlayer(
                ObjectGuid::Create<HighGuid::Player>(state.targetGuidLow));
            if (target && target->IsInWorld())
                bot->SetFacingToObject(target);
        }

        bot->StopMoving();
        PlayHunterCelebrationStep(bot, state);

        std::lock_guard<std::recursive_mutex> guard(_mutex);
        auto it = _hunters.find(hunterGuidLow);
        if (it != _hunters.end() && it->second.celebrating)
        {
            it->second.celebrateStep = uint8(state.celebrateStep + 1);
            it->second.celebrateNextStepMs = nowMs + kCelebrationStepMs;
        }
    }

    void MarkHuntEnded(uint32 targetGuidLow, bool targetDied = false)
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        auto it = _hunts.find(targetGuidLow);
        if (it == _hunts.end() || it->second.ended)
            return;

        if (targetDied)
            StartHunterCelebrationLocked(it->second, getMSTime());
        else
            it->second.ended = true;
    }

    void ProcessPendingManagement()
    {
        struct PendingBuild
        {
            uint32 hunterGuidLow;
            uint8 targetLevel;
            uint32 targetAverageIlvl;
            bool veteran;
            uint8 veteranRank;
            uint32 veteranGearScore;
        };

        std::vector<PendingBuild> builds;
        std::vector<uint32> teleports;
        std::vector<uint32> celebrations;
        std::vector<uint32> cleanup;
        uint32 const now = NowSeconds();

        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);

            for (auto& [targetGuidLow, hunt] : _hunts)
            {
                (void)targetGuidLow;
                Player* target = ObjectAccessor::FindConnectedPlayer(
                    ObjectGuid::Create<HighGuid::Player>(hunt.targetGuidLow));
                bool const targetDied = target && target->IsInWorld() && target->isDead();
                bool end = hunt.ended || now >= hunt.expiresSec;
                if (!target || !target->IsInWorld() || targetDied ||
                    target->GetMapId() != hunt.mapId || target->GetInstanceId() != hunt.instanceId ||
                    sPlayerbotAIConfig.IsPvpProhibited(target->GetZoneId(), target->GetAreaId()))
                    end = true;

                if (end)
                {
                    if (!hunt.ended)
                    {
                        if (targetDied)
                            StartHunterCelebrationLocked(hunt, getMSTime());
                        else
                            hunt.ended = true;
                    }

                    for (uint32 hunterGuidLow : hunt.hunters)
                    {
                        auto it = _hunters.find(hunterGuidLow);
                        if (it == _hunters.end())
                            continue;

                        if (it->second.celebrating)
                        {
                            it->second.cleanupQueued = true;
                            it->second.cleanupReady = false;
                            if (it->second.cleanupNotBeforeMs < it->second.celebrateUntilMs)
                                it->second.cleanupNotBeforeMs = it->second.celebrateUntilMs;
                            continue;
                        }

                        bool const wasDead = it->second.dead;
                        it->second.dead = true;
                        it->second.cleanupQueued = true;
                        if (!wasDead)
                            it->second.cleanupReady = true;
                    }
                }
            }

            for (auto& [hunterGuidLow, hunter] : _hunters)
            {
                if (hunter.celebrating)
                    celebrations.push_back(hunterGuidLow);
                if (hunter.cleanupQueued || hunter.dead)
                {
                    cleanup.push_back(hunterGuidLow);
                    continue;
                }

                auto huntIt = _hunts.find(hunter.targetGuidLow);
                if (huntIt == _hunts.end() || huntIt->second.ended)
                {
                    hunter.cleanupQueued = true;
                    hunter.cleanupReady = true;
                    cleanup.push_back(hunterGuidLow);
                    continue;
                }

                Player* bot = ObjectAccessor::FindConnectedPlayer(
                    ObjectGuid::Create<HighGuid::Player>(hunterGuidLow));
                if (!bot)
                {
                    if (hunter.loginSeen ||
                        (!hunter.built && now >= hunter.createdSec + kPendingLoginTimeoutSec))
                    {
                        hunter.cleanupQueued = true;
                        hunter.cleanupReady = true;
                        cleanup.push_back(hunterGuidLow);
                    }
                    continue;
                }

                hunter.loginSeen = true;
                if (!bot->IsInWorld() || bot->IsBeingTeleported())
                    continue;

                if (!hunter.built)
                {
                    if (GET_PLAYERBOT_AI(bot))
                        builds.push_back(PendingBuild{hunterGuidLow, huntIt->second.targetLevel,
                                                      huntIt->second.targetAverageIlvl, hunter.veteran,
                                                      hunter.veteranRank, hunter.gearScore});
                }
                else if (!hunter.teleported)
                {
                    teleports.push_back(hunterGuidLow);
                }
            }
        }

        for (PendingBuild const& entry : builds)
        {
            Player* bot = ObjectAccessor::FindConnectedPlayer(
                ObjectGuid::Create<HighGuid::Player>(entry.hunterGuidLow));
            if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported() || !GET_PLAYERBOT_AI(bot))
                continue;

            BuildHunter(bot, entry.targetLevel, entry.targetAverageIlvl, entry.veteran,
                        entry.veteranRank, entry.veteranGearScore);
            uint32 const gearScore = CurrentGearScore(bot);

            {
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                auto it = _hunters.find(entry.hunterGuidLow);
                if (it != _hunters.end())
                {
                    it->second.built = true;
                    it->second.loginSeen = true;
                    it->second.gearScore = gearScore;
                }
            }

            if (_config.Debug)
                LOG_DEBUG("module", "mod-hunter-killer: built hunter {} at level {} (gear score {}, veteran {})",
                          bot->GetName(), uint32(entry.targetLevel), gearScore, entry.veteran ? "yes" : "no");
        }

        for (uint32 hunterGuidLow : teleports)
        {
            uint32 targetGuidLow = 0;
            {
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                auto it = _hunters.find(hunterGuidLow);
                if (it == _hunters.end())
                    continue;
                targetGuidLow = it->second.targetGuidLow;
            }

            Player* bot = ObjectAccessor::FindConnectedPlayer(
                ObjectGuid::Create<HighGuid::Player>(hunterGuidLow));
            Player* target = ObjectAccessor::FindConnectedPlayer(
                ObjectGuid::Create<HighGuid::Player>(targetGuidLow));
            if (!bot || !target || !bot->IsInWorld() || !target->IsInWorld() ||
                bot->IsBeingTeleported() || target->isDead())
                continue;

            if (bot->GetMapId() == target->GetMapId() && bot->GetInstanceId() == target->GetInstanceId())
            {
                EnsureHunterPvP(bot);
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                auto it = _hunters.find(hunterGuidLow);
                if (it != _hunters.end())
                {
                    it->second.teleported = true;
                    it->second.lastPursuitMs = 0;
                }
                continue;
            }

            Map* map = target->GetMap();
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;
            if (!map || !FindHunterSpawnPoint(map, target, x, y, z))
                continue;

            EnsureHunterPvP(bot);
            if (bot->TeleportTo(target->GetMapId(), x, y, z, frand(0.0f, 6.28318530718f)))
            {
                EnsureHunterPvP(bot);
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                auto it = _hunters.find(hunterGuidLow);
                if (it != _hunters.end())
                {
                    it->second.teleported = true;
                    it->second.lastPursuitMs = 0;
                }
            }
        }

        for (uint32 hunterGuidLow : celebrations)
            ProcessHunterCelebration(hunterGuidLow);

        for (uint32 hunterGuidLow : cleanup)
            CleanupHunter(hunterGuidLow);
    }

    bool EligibleForRandomHunt(Player* player)
    {
        if (!IsRealSessionPlayer(player) || !player->IsAlive() || player->IsInCombat() || player->IsBeingTeleported())
            return false;
        if (player->GetLevel() < _config.MinTargetLevel)
            return false;
        if (player->IsGameMaster() || player->InBattleground() || player->InArena())
            return false;

        Map* map = player->GetMap();
        if (!map || map->IsDungeon() || map->IsBattlegroundOrArena())
            return false;

        if (sPlayerbotAIConfig.IsPvpProhibited(player->GetZoneId(), player->GetAreaId()))
            return false;

        uint32 const guidLow = player->GetGUID().GetCounter();
        uint32 const now = NowSeconds();
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        if (_hunts.find(guidLow) != _hunts.end() || _startingTargets.count(guidLow))
            return false;

        auto cd = _cooldowns.find(guidLow);
        return cd == _cooldowns.end() || now >= cd->second;
    }
}

namespace HunterKiller
{
    Config& GetConfig()
    {
        return _config;
    }

    void LoadConfig()
    {
        _config.Enable = sConfigMgr->GetOption<bool>("HunterKiller.Enable", true);
        _config.CheckIntervalSec = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.CheckIntervalSec", 60), 1u, 3600u);
        _config.ChancePercent = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.ChancePercent", 5), 0u, 100u);
        _config.CooldownMinutes = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.CooldownMinutes", 30), 0u, 1440u);
        _config.MaxHunters = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.MaxHunters", 5), 1u, 10u);
        _config.MinTargetLevel = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.MinTargetLevel", 20), 0u, 80u);
        _config.LevelOffset = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.LevelOffset", 3), 0u, 5u);
        _config.GearVariancePercent = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.GearVariancePercent", 25), 0u, 100u);
        _config.VeteranEnable = sConfigMgr->GetOption<bool>("HunterKiller.VeteranEnable", true);
        _config.VeteranStoreChancePercent = std::clamp(
            sConfigMgr->GetOption<uint32>("HunterKiller.VeteranStoreChancePercent", 25), 0u, 100u);
        _config.VeteranGearBonusPercent = std::clamp(
            sConfigMgr->GetOption<uint32>("HunterKiller.VeteranGearBonusPercent", 10), 0u, 100u);
        _config.VeteranMaxRank = std::clamp(
            sConfigMgr->GetOption<uint32>("HunterKiller.VeteranMaxRank", 5), 1u, 20u);
        _config.VeteranMaxPerTarget = std::clamp(
            sConfigMgr->GetOption<uint32>("HunterKiller.VeteranMaxPerTarget", 5), 1u, 10u);
        _config.HuntTimeoutMinutes = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.HuntTimeoutMinutes", 15), 1u, 120u);
        _config.AccountPoolSize = std::clamp(sConfigMgr->GetOption<uint32>("HunterKiller.AccountPoolSize", 4), 1u, 16u);
        _config.AccountPrefix = sConfigMgr->GetOption<std::string>("HunterKiller.AccountPrefix", "hkbot");
        _config.AccountPassword = sConfigMgr->GetOption<std::string>("HunterKiller.AccountPassword", "hunterkiller");
        _config.Debug = sConfigMgr->GetOption<bool>("HunterKiller.Debug", false);
    }

    void LoadRaidItems()
    {
        _raidItems.clear();

        QueryResult result = WorldDatabase.Query(
            "SELECT `level`, `item_entry`, `item_class`, `item_subclass`, `inventory_type`, `quality`, "
            "`item_level`, `required_level`, `allowable_class`, `allowable_race` "
            "FROM `mod_hunter_killer_raid_item` ORDER BY `level`, `item_entry`");
        if (!result)
        {
            LOG_WARN("module", "mod-hunter-killer: mod_hunter_killer_raid_item is empty; raid gear falls back to PlayerbotFactory");
            return;
        }

        do
        {
            Field* fields = result->Fetch();
            uint8 const level = fields[0].Get<uint8>();
            if (level != 60 && level != 70 && level != 80)
                continue;

            RaidItem item;
            item.entry = fields[1].Get<uint32>();
            item.itemClass = fields[2].Get<uint8>();
            item.itemSubclass = fields[3].Get<uint8>();
            item.inventoryType = fields[4].Get<uint8>();
            item.quality = fields[5].Get<uint8>();
            item.itemLevel = fields[6].Get<uint16>();
            item.requiredLevel = fields[7].Get<uint8>();
            item.allowableClass = fields[8].Get<int32>();
            item.allowableRace = fields[9].Get<int32>();
            _raidItems[level].push_back(item);
        } while (result->NextRow());

        LOG_INFO("module", "mod-hunter-killer: loaded {} level-60, {} level-70, {} level-80 raid items",
                 _raidItems[60].size(), _raidItems[70].size(), _raidItems[80].size());
    }

    void LoadVeterans()
    {
        EnsureVeteranSchema();
        CharacterDatabase.DirectExecute(
            "DELETE v FROM `character_hunter_killer_veteran` v "
            "LEFT JOIN `characters` c ON c.guid = v.target_guid "
            "WHERE c.guid IS NULL");

        std::unordered_map<uint32, std::vector<VeteranProfile>> loaded;
        uint32 count = 0;
        if (QueryResult result = CharacterDatabase.Query(
                "SELECT `target_guid`, `target_name`, `name`, `race`, `class`, `gender`, `team`, "
                "`rank`, `gear_score`, `level`, `created_ts`, `last_seen_ts` "
                "FROM `character_hunter_killer_veteran` "
                "ORDER BY `target_guid`, `rank` DESC, `gear_score` DESC, `name`"))
        {
            do
            {
                Field* fields = result->Fetch();
                VeteranProfile profile;
                profile.targetGuidLow = fields[0].Get<uint32>();
                profile.targetName = fields[1].Get<std::string>();
                profile.name = fields[2].Get<std::string>();
                profile.race = fields[3].Get<uint8>();
                profile.cls = fields[4].Get<uint8>();
                profile.gender = fields[5].Get<uint8>();
                profile.team = fields[6].Get<uint8>();
                profile.rank = fields[7].Get<uint8>();
                profile.gearScore = fields[8].Get<uint32>();
                profile.level = fields[9].Get<uint8>();
                profile.createdTs = fields[10].Get<uint32>();
                profile.lastSeenTs = fields[11].Get<uint32>();
                if (!profile.targetGuidLow || !profile.race || !profile.cls ||
                    profile.gender >= GENDER_NONE || profile.name.empty())
                    continue;
                if (!profile.rank)
                    profile.rank = 1;
                loaded[profile.targetGuidLow].push_back(profile);
                ++count;
            } while (result->NextRow());
        }

        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            _veterans.swap(loaded);
        }

        LOG_INFO("module", "mod-hunter-killer: loaded {} stored veteran hunter(s)", count);
    }

    void EnsureAccounts()
    {
        _accountIds.clear();
        if (_config.AccountPrefix.empty())
        {
            LOG_ERROR("module", "mod-hunter-killer: HunterKiller.AccountPrefix is empty");
            return;
        }

        uint32 created = 0;
        uint32 cleaned = 0;
        for (uint32 i = 0; i < _config.AccountPoolSize; ++i)
        {
            std::string const name = Acore::StringFormat("{}{}", _config.AccountPrefix, i);
            if (AccountMgr::GetId(name))
                continue;

            AccountOpResult const result = sAccountMgr->CreateAccount(name, _config.AccountPassword);
            if (result == AOR_OK)
                ++created;
            else if (result != AOR_NAME_ALREADY_EXIST)
                LOG_ERROR("module", "mod-hunter-killer: could not create hunter account {} (result {})", name, uint32(result));
        }

        if (created)
        {
            auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (LoginDatabase.QueueSize() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        for (uint32 i = 0; i < _config.AccountPoolSize; ++i)
        {
            std::string const name = Acore::StringFormat("{}{}", _config.AccountPrefix, i);
            uint32 const accountId = AccountMgr::GetId(name);
            if (accountId)
                _accountIds.push_back(accountId);
            else
                LOG_ERROR("module", "mod-hunter-killer: hunter account {} is missing after provisioning", name);
        }

        // A crash between character creation and deletion would otherwise leave
        // orphaned hunter characters occupying the dedicated account slots.
        for (uint32 accountId : _accountIds)
        {
            QueryResult result = CharacterDatabase.Query("SELECT `guid` FROM `characters` WHERE `account` = {}", accountId);
            if (!result)
                continue;

            std::vector<uint32> orphaned;
            do
            {
                orphaned.push_back(result->Fetch()[0].Get<uint32>());
            } while (result->NextRow());

            for (uint32 guid : orphaned)
            {
                Player::DeleteFromDB(guid, accountId, true, true);
                ++cleaned;
            }
        }

        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            _accountCharacters.clear();
            for (uint32 accountId : _accountIds)
                _accountCharacters[accountId] = 0;
        }

        if (cleaned)
        {
            auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (CharacterDatabase.QueueSize() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        LOG_INFO("module", "mod-hunter-killer: {} hunter account(s) ready ({} characters cleaned)",
                 _accountIds.size(), cleaned);
    }

    bool StartHunt(Player* player, bool force, std::string& message)
    {
        if (!_config.Enable)
        {
            message = "mod-hunter-killer is disabled";
            return false;
        }

        if (!IsRealSessionPlayer(player) || !player->IsAlive() || player->IsBeingTeleported() ||
            player->InBattleground() || player->InArena() || !player->GetMap() ||
            player->GetMap()->IsDungeon() || player->GetMap()->IsBattlegroundOrArena() ||
            sPlayerbotAIConfig.IsPvpProhibited(player->GetZoneId(), player->GetAreaId()))
        {
            message = "the command player is not in an eligible open-world area";
            return false;
        }

        if (!force && player->GetLevel() < _config.MinTargetLevel)
        {
            message = Acore::StringFormat("hunts require target level {} or higher",
                                          _config.MinTargetLevel);
            return false;
        }

        uint32 const targetGuidLow = player->GetGUID().GetCounter();
        uint32 const now = NowSeconds();
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            if (_hunts.find(targetGuidLow) != _hunts.end() || _startingTargets.count(targetGuidLow))
            {
                message = "that player is already being hunted";
                return false;
            }

            if (!force)
            {
                auto cd = _cooldowns.find(targetGuidLow);
                if (cd != _cooldowns.end() && now < cd->second)
                {
                    message = Acore::StringFormat("hunt cooldown active ({}s remaining)",
                                                  cd->second - now);
                    return false;
                }
            }

            if (_accountIds.empty())
            {
                message = "no dedicated hunter accounts are available";
                return false;
            }

            _startingTargets.insert(targetGuidLow);
        }

        uint8 const targetLevel = uint8(std::min<int32>(80, int32(player->GetLevel()) + int32(_config.LevelOffset)));
        uint32 const targetAverageIlvl = AverageEquippedItemLevel(player);
        uint32 const hunterCount = std::min<uint32>(_config.MaxHunters, CountGroupMembers(player));
        TeamId const targetTeam = player->GetTeamId(true);
        TeamId const hunterTeam = targetTeam == TEAM_ALLIANCE ? TEAM_HORDE : TEAM_ALLIANCE;

        HuntState hunt;
        hunt.targetGuidLow = targetGuidLow;
        hunt.mapId = player->GetMapId();
        hunt.instanceId = player->GetInstanceId();
        hunt.targetLevel = targetLevel;
        hunt.targetAverageIlvl = targetAverageIlvl;
        hunt.targetName = player->GetName();
        hunt.expiresSec = now + _config.HuntTimeoutMinutes * 60;

        std::vector<VeteranProfile> veterans = SelectVeterans(targetGuidLow, hunterTeam, hunterCount);
        size_t nextVeteran = 0;
        uint32 veteranCount = 0;
        std::vector<HunterState> createdHunters;
        for (uint32 i = 0; i < hunterCount; ++i)
        {
            uint32 const accountId = PickHunterAccount();
            if (!accountId)
                break;

            VeteranProfile const* veteran = nullptr;
            if (nextVeteran < veterans.size())
                veteran = &veterans[nextVeteran++];

            ObjectGuid guid;
            std::string name;
            bool usedVeteran = false;
            if (veteran)
            {
                usedVeteran = CreateHunterCharacter(accountId, hunterTeam, targetLevel, guid, name, veteran);
                if (!usedVeteran && _config.Debug)
                    LOG_DEBUG("module", "mod-hunter-killer: stored veteran {} could not be recreated for account {}",
                              veteran->name, accountId);
            }
            if (!usedVeteran && !CreateHunterCharacter(accountId, hunterTeam, targetLevel, guid, name))
            {
                LOG_ERROR("module", "mod-hunter-killer: could not create a hunter character for account {}", accountId);
                continue;
            }

            HunterState hunter;
            hunter.targetGuidLow = targetGuidLow;
            hunter.accountId = accountId;
            hunter.createdSec = now;
            hunter.loginRequestedSec = now;
            hunter.veteran = usedVeteran;
            if (usedVeteran)
            {
                hunter.veteranRank = veteran->rank;
                hunter.gearScore = veteran->gearScore;
                ++veteranCount;
            }

            {
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                ++_accountCharacters[accountId];
            }
            createdHunters.push_back(hunter);
            hunt.hunters.push_back(guid.GetCounter());
        }

        if (createdHunters.empty())
        {
            {
                std::lock_guard<std::recursive_mutex> guard(_mutex);
                _startingTargets.erase(targetGuidLow);
            }
            message = "could not create any hunter characters";
            return false;
        }

        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            if (_hunts.find(targetGuidLow) != _hunts.end())
            {
                _startingTargets.erase(targetGuidLow);
                for (size_t i = 0; i < createdHunters.size(); ++i)
                {
                    ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(hunt.hunters[i]);
                    sRandomPlayerbotMgr.LogoutPlayerBot(guid);
                    Survivor::ForgetPendingBotGear(hunt.hunters[i]);
                    Player::DeleteFromDB(hunt.hunters[i], createdHunters[i].accountId, true, true);
                    auto used = _accountCharacters.find(createdHunters[i].accountId);
                    if (used != _accountCharacters.end() && used->second)
                        --used->second;
                }
                message = "that player is already being hunted";
                return false;
            }

            _hunts[targetGuidLow] = hunt;
            for (size_t i = 0; i < createdHunters.size(); ++i)
            {
                uint32 const guidLow = hunt.hunters[i];
                _hunters[guidLow] = createdHunters[i];
            }
            _startingTargets.erase(targetGuidLow);
        }

        for (size_t i = 0; i < createdHunters.size(); ++i)
        {
            ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(hunt.hunters[i]);
            sRandomPlayerbotMgr.AddPlayerBot(guid, 0);
        }

        player->UpdatePvP(true, true);
        player->SendSystemMessage("You are being hunted.");

        message = Acore::StringFormat("hunt started for {} ({} hunter(s), level {})",
                                      player->GetName(), uint32(createdHunters.size()), uint32(targetLevel));
        LOG_INFO("module", "mod-hunter-killer: hunt started for {} (guid {}), {} hunter(s), {} veteran(s), level {}",
                 player->GetName(), targetGuidLow, uint32(createdHunters.size()), veteranCount,
                 uint32(targetLevel));
        return true;
    }

    void StopHunts(std::string& message)
    {
        size_t count = 0;
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            for (auto& [targetGuidLow, hunt] : _hunts)
            {
                (void)targetGuidLow;
                if (!hunt.ended)
                {
                    hunt.ended = true;
                    ++count;
                }
            }
        }

        message = count ? Acore::StringFormat("stopping {} active hunt(s)", uint32(count))
                        : "no active hunts";
    }

    std::string Status()
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        if (_hunts.empty())
            return "no active hunts";

        std::string out = Acore::StringFormat("{} active hunt(s)", uint32(_hunts.size()));
        for (auto const& [targetGuidLow, hunt] : _hunts)
        {
            out += Acore::StringFormat("\n- target {} on map {} instance {}: {} hunter(s), level {}",
                                       targetGuidLow, hunt.mapId, hunt.instanceId,
                                       uint32(hunt.hunters.size()), uint32(hunt.targetLevel));
        }
        return out;
    }

    void Update(uint32 diff)
    {
        if (!_config.Enable)
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            for (auto& [targetGuidLow, hunt] : _hunts)
            {
                (void)targetGuidLow;
                hunt.ended = true;
            }
        }
        else
        {
            _checkTimer += diff;
            if (_checkTimer >= _config.CheckIntervalSec * 1000)
            {
                _checkTimer = 0;
                if (_config.ChancePercent)
                {
                    std::vector<Player*> candidates;
                    for (auto const& [accountId, session] : sWorldSessionMgr->GetAllSessions())
                    {
                        (void)accountId;
                        Player* player = session ? session->GetPlayer() : nullptr;
                        if (EligibleForRandomHunt(player))
                            candidates.push_back(player);
                    }

                    for (Player* player : candidates)
                    {
                        if (urand(1, 100) > _config.ChancePercent)
                            continue;

                        std::string message;
                        if (!StartHunt(player, false, message) && _config.Debug)
                            LOG_DEBUG("module", "mod-hunter-killer: random start skipped for {}: {}",
                                      player ? player->GetName() : "<null>", message);
                    }
                }
            }
        }

        ProcessPendingManagement();
    }

    void OnMapUpdate(Map* map, uint32 /*diff*/)
    {
        if (!map || !_config.Enable)
            return;

        struct Snapshot
        {
            uint32 targetGuidLow;
            uint32 mapId;
            uint32 instanceId;
            std::vector<uint32> hunters;
        };

        std::vector<Snapshot> snapshots;
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            for (auto const& [targetGuidLow, hunt] : _hunts)
            {
                if (hunt.ended || hunt.mapId != map->GetId() || hunt.instanceId != map->GetInstanceId())
                    continue;

                snapshots.push_back(Snapshot{targetGuidLow, hunt.mapId, hunt.instanceId, hunt.hunters});
            }
        }

        for (Snapshot const& snapshot : snapshots)
        {
            Player* target = ObjectAccessor::FindConnectedPlayer(
                ObjectGuid::Create<HighGuid::Player>(snapshot.targetGuidLow));
            bool const targetDied = target && target->IsInWorld() && target->isDead();
            if (!target || !target->IsInWorld() || targetDied ||
                target->GetMapId() != snapshot.mapId || target->GetInstanceId() != snapshot.instanceId ||
                sPlayerbotAIConfig.IsPvpProhibited(target->GetZoneId(), target->GetAreaId()))
            {
                MarkHuntEnded(snapshot.targetGuidLow, targetDied);
                continue;
            }

            if (!target->IsPvP())
                target->UpdatePvP(true, true);

            for (uint32 hunterGuidLow : snapshot.hunters)
            {
                HunterState state;
                {
                    std::lock_guard<std::recursive_mutex> guard(_mutex);
                    auto it = _hunters.find(hunterGuidLow);
                    if (it == _hunters.end())
                        continue;
                    state = it->second;
                }

                if (state.dead || state.cleanupQueued || !state.built || !state.teleported)
                    continue;

                Player* bot = ObjectAccessor::FindConnectedPlayer(
                    ObjectGuid::Create<HighGuid::Player>(hunterGuidLow));
                if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported() || bot->isDead())
                    continue;

                EnsureHunterPvP(bot);

                // Teleports and cleanup belong to the world thread. This map
                // thread only chases a bot already standing on the target's map
                // and in the target's instance.
                if (bot->GetMapId() != target->GetMapId() || bot->GetInstanceId() != target->GetInstanceId())
                    continue;

                if (bot->GetVictim() == target)
                    continue;

                uint32 const nowMs = getMSTime();
                if (nowMs - state.lastPursuitMs < kPursuitIntervalMs)
                    continue;

                bot->GetMotionMaster()->MoveChase(target, float(kPursuitStopDistance));
                {
                    std::lock_guard<std::recursive_mutex> guard(_mutex);
                    auto it = _hunters.find(hunterGuidLow);
                    if (it != _hunters.end())
                        it->second.lastPursuitMs = nowMs;
                }
            }
        }
    }

    void OnPlayerJustDied(Player* player)
    {
        if (!player)
            return;

        uint32 const guidLow = player->GetGUID().GetCounter();
        bool handleDefeat = false;
        HunterState hunterState;
        HuntState huntState;
        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);
            auto hunterIt = _hunters.find(guidLow);
            if (hunterIt != _hunters.end())
            {
                bool const wasDead = hunterIt->second.dead;
                hunterIt->second.dead = true;
                hunterIt->second.cleanupQueued = true;
                hunterIt->second.cleanupReady = false;
                if (!wasDead && hunterIt->second.built && hunterIt->second.gearScore)
                {
                    auto huntIt = _hunts.find(hunterIt->second.targetGuidLow);
                    if (huntIt != _hunts.end() && !huntIt->second.ended)
                    {
                        hunterState = hunterIt->second;
                        huntState = huntIt->second;
                        handleDefeat = true;
                    }
                }
            }
            else
            {
                auto huntIt = _hunts.find(guidLow);
                if (huntIt != _hunts.end() && !huntIt->second.ended)
                    StartHunterCelebrationLocked(huntIt->second, getMSTime());
            }
        }

        if (handleDefeat)
            HandleHunterDefeat(player, hunterState, huntState);
    }

    void OnPlayerAfterUpdate(Player* player)
    {
        if (!player)
            return;

        uint32 const guidLow = player->GetGUID().GetCounter();
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        auto hunterIt = _hunters.find(guidLow);
        if (hunterIt != _hunters.end())
            hunterIt->second.cleanupReady = true;
    }

    void OnPlayerLogout(Player* player)
    {
        if (!player)
            return;

        uint32 const guidLow = player->GetGUID().GetCounter();
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        auto hunterIt = _hunters.find(guidLow);
        if (hunterIt != _hunters.end())
        {
            hunterIt->second.dead = true;
            hunterIt->second.cleanupQueued = true;
            hunterIt->second.cleanupReady = true;
            hunterIt->second.cleanupNotBeforeMs = getMSTime() + 1000;
            return;
        }

        auto huntIt = _hunts.find(guidLow);
        if (huntIt != _hunts.end())
            huntIt->second.ended = true;
    }
}

namespace
{
    class HunterKillerWorldScript : public WorldScript
    {
    public:
        HunterKillerWorldScript()
            : WorldScript("mod-hunter-killer-world",
                          { WORLDHOOK_ON_AFTER_CONFIG_LOAD,
                            WORLDHOOK_ON_STARTUP,
                            WORLDHOOK_ON_UPDATE })
        {
        }

        void OnAfterConfigLoad(bool /*reload*/) override
        {
            HunterKiller::LoadConfig();
        }

        void OnStartup() override
        {
            HunterKiller::LoadRaidItems();
            HunterKiller::EnsureAccounts();
            HunterKiller::LoadVeterans();
        }

        void OnUpdate(uint32 diff) override
        {
            HunterKiller::Update(diff);
        }
    };

    class HunterKillerMapScript : public AllMapScript
    {
    public:
        HunterKillerMapScript() : AllMapScript("mod-hunter-killer-map") { }

        void OnMapUpdate(Map* map, uint32 diff) override
        {
            HunterKiller::OnMapUpdate(map, diff);
        }
    };

    class HunterKillerPlayerScript : public PlayerScript
    {
    public:
        HunterKillerPlayerScript() : PlayerScript("mod-hunter-killer-player") { }

        void OnPlayerJustDied(Player* player) override
        {
            HunterKiller::OnPlayerJustDied(player);
        }

        void OnPlayerAfterUpdate(Player* player, uint32 /*diff*/) override
        {
            HunterKiller::OnPlayerAfterUpdate(player);
        }

        void OnPlayerLogout(Player* player) override
        {
            HunterKiller::OnPlayerLogout(player);
        }
    };

    class HunterKillerCommandScript : public CommandScript
    {
    public:
        HunterKillerCommandScript() : CommandScript("hunter_killer_commandscript") { }

        ChatCommandTable GetCommands() const override
        {
            static ChatCommandTable hunterKillerTable =
            {
                { "start",  HandleStart,  SEC_GAMEMASTER, Console::No },
                { "stop",   HandleStop,   SEC_GAMEMASTER, Console::No },
                { "status", HandleStatus, SEC_PLAYER,     Console::No },
            };

            static ChatCommandTable commandTable =
            {
                { "hunterkiller", hunterKillerTable },
            };

            return commandTable;
        }

        static bool HandleStart(ChatHandler* handler)
        {
            Player* player = handler->GetPlayer();
            if (!player)
                return false;

            std::string message;
            if (!HunterKiller::StartHunt(player, true, message))
            {
                handler->SendSysMessage(message);
                handler->SetSentErrorMessage(true);
                return false;
            }

            handler->SendSysMessage(message);
            return true;
        }

        static bool HandleStop(ChatHandler* handler)
        {
            std::string message;
            HunterKiller::StopHunts(message);
            handler->SendSysMessage(message);
            return true;
        }

        static bool HandleStatus(ChatHandler* handler)
        {
            handler->SendSysMessage(HunterKiller::Status());
            return true;
        }
    };
}

void AddHunterKillerScripts()
{
    new HunterKillerWorldScript();
    new HunterKillerMapScript();
    new HunterKillerPlayerScript();
    new HunterKillerCommandScript();
}
