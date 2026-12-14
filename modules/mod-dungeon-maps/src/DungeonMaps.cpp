/*
 * mod-dungeon-maps - implementation.
 *
 * Phase 3: load the Deadmines definition, persist per-item return records in
 * the characters database, and handle the two custom items through their
 * stock Hearthstone spell cast.
 *
 * Both items borrow spell 8690 for the ten-second cast bar and visual. The
 * two ItemScript handlers validate the request before the cast starts and
 * return false so the normal spell cast is prepared. The spell script bound
 * to 8690 only replaces the homebind teleport when the cast item is one of
 * our two items; a real Hearthstone keeps the stock behavior.
 *
 * Map use allocates a fresh Deadmines instance, binds the online party (and
 * its leader) temporarily to that instance, creates the instance map, records
 * each member's return item with the issued instance id, and teleports the
 * party to the configured entrance. Creature scaling is a later phase.
 */

#include "dungeon_maps.h"

#include <algorithm>
#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "Config.h"
#include "DatabaseEnv.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "Group.h"
#include "GroupReference.h"
#include "InstanceSaveMgr.h"
#include "Item.h"
#include "LFGMgr.h"
#include "Log.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "SpellScript.h"

namespace
{
    DungeonMaps::Config _config;
    std::map<std::string, DungeonMaps::Dungeon> _dungeons;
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
        _config.MapItemEntry = sConfigMgr->GetOption<uint32>("DungeonMaps.MapItemEntry", 92000);
        _config.ReturnItemEntry = sConfigMgr->GetOption<uint32>("DungeonMaps.ReturnItemEntry", 92001);
        _config.Debug = sConfigMgr->GetOption<bool>("DungeonMaps.Debug", false);
    }

    void LoadData()
    {
        _dungeons.clear();

        QueryResult result = WorldDatabase.Query(
            "SELECT `dungeon_key`, `name`, `map_id`, `entrance_x`, `entrance_y`, `entrance_z`, "
            "`entrance_o`, `reference_level`, `enabled` "
            "FROM `mod_dungeon_maps_dungeon` ORDER BY `dungeon_key`");
        if (!result)
        {
            LOG_WARN("module", "mod-dungeon-maps: mod_dungeon_maps_dungeon is empty; no dungeon can be used");
            return;
        }

        do
        {
            Field* fields = result->Fetch();

            Dungeon dungeon;
            dungeon.Key = fields[0].Get<std::string>();
            dungeon.Name = fields[1].Get<std::string>();
            dungeon.MapId = fields[2].Get<uint32>();
            dungeon.EntranceX = fields[3].Get<float>();
            dungeon.EntranceY = fields[4].Get<float>();
            dungeon.EntranceZ = fields[5].Get<float>();
            dungeon.EntranceO = fields[6].Get<float>();
            dungeon.ReferenceLevel = static_cast<uint8>(fields[7].Get<uint32>());
            dungeon.Enabled = fields[8].Get<uint8>() != 0;

            if (dungeon.Key.empty() || dungeon.MapId == 0 || dungeon.ReferenceLevel == 0 ||
                dungeon.ReferenceLevel > 80)
            {
                LOG_ERROR("module",
                          "mod-dungeon-maps: skipping invalid dungeon row '{}' (map {}, reference level {})",
                          dungeon.Key, dungeon.MapId, dungeon.ReferenceLevel);
                continue;
            }

            _dungeons.emplace(dungeon.Key, dungeon);
        } while (result->NextRow());

        LOG_INFO("module", "mod-dungeon-maps: loaded {} dungeon definition(s)", _dungeons.size());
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
    }

    Dungeon const* FindDungeon(std::string const& key)
    {
        auto it = _dungeons.find(key);
        return it == _dungeons.end() ? nullptr : &it->second;
    }
}

namespace
{
    constexpr uint32 kMaxPartySize = 5;
    constexpr char const* kDungeonKey = "deadmines";
    constexpr uint8 kRoleMask = static_cast<uint8>(
        lfg::PLAYER_ROLE_TANK | lfg::PLAYER_ROLE_HEALER | lfg::PLAYER_ROLE_DAMAGE);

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
        ItemPosCountVec Dest;
    };

    struct BindTarget
    {
        ObjectGuid Guid;
        Player* PlayerPtr = nullptr;
        uint32 PreviousInstanceId = 0;
    };

    uint32 NowEpoch()
    {
        return static_cast<uint32>(std::time(nullptr));
    }

    void RollbackBindings(std::vector<BindTarget> const& bound, uint32 mapId, InstanceSave* save)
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
                it->Guid, mapId, DUNGEON_DIFFICULTY_NORMAL, true, it->PlayerPtr);
        }

        if (save)
            sInstanceSaveMgr->DeleteInstanceSaveIfNeeded(save, false);
    }

    void DestroyReturnItems(std::vector<std::pair<Player*, Item*>> const& created)
    {
        for (auto const& entry : created)
        {
            if (!entry.first || !entry.second)
                continue;
            uint32 count = 1;
            entry.first->DestroyItemCount(entry.second, count, true);
        }
    }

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

    uint8 RoleBitsFor(Player* member)
    {
        if (!member)
            return 0;

        uint8 roles = static_cast<uint8>(sLFGMgr->GetRoles(member->GetGUID()) & kRoleMask);
        if (roles)
            return roles;

        if (Group* group = member->GetGroup())
        {
            for (Group::MemberSlot const& slot : group->GetMemberSlots())
            {
                if (slot.guid == member->GetGUID())
                    return static_cast<uint8>(slot.roles & kRoleMask);
            }
        }

        return 0;
    }

    bool BuildPartyPlans(Player* user, std::vector<PartyMemberPlan>& plans,
                         DungeonMaps::Dungeon const*& dungeon, std::string& reason)
    {
        plans.clear();
        dungeon = nullptr;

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

        dungeon = DungeonMaps::FindDungeon(kDungeonKey);
        if (!dungeon || !dungeon->Enabled)
        {
            reason = "The configured dungeon is unavailable.";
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

            uint8 role = RoleBitsFor(member);
            if (!role)
            {
                reason = multiMember
                    ? "Every party member must select a dungeon finder role before using a dungeon map."
                    : "Select a dungeon finder role before using a dungeon map.";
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

            InventoryResult result = member->CanStoreNewItem(
                NULL_BAG, NULL_SLOT, plan.Dest, config.ReturnItemEntry, 1);
            if (result != EQUIP_ERR_OK)
            {
                reason = multiMember
                    ? "Every party member needs a free inventory slot for a return item."
                    : "You need a free inventory slot for the return item.";
                return false;
            }

            plans.push_back(std::move(plan));
        }

        return true;
    }

    bool ValidateMapUse(Player* user, Item* item, std::string& reason)
    {
        if (!item || item->GetEntry() != DungeonMaps::GetConfig().MapItemEntry)
        {
            reason = "This is not a dungeon map.";
            return false;
        }

        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        return BuildPartyPlans(user, plans, dungeon, reason);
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

        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(DungeonMaps::HearthstoneSpellId))
            Spell::SendCastResult(player, spellInfo, 0, SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW);
    }

    bool ExecuteMapItemUse(Player* user, Item* item, Spell* spell)
    {
        std::string reason;
        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        if (!BuildPartyPlans(user, plans, dungeon, reason))
        {
            Notify(user, reason);
            return false;
        }

        if (!item || item->GetEntry() != DungeonMaps::GetConfig().MapItemEntry)
        {
            Notify(user, "This is not a dungeon map.");
            return false;
        }

        MapEntry const* mapEntry = sMapStore.LookupEntry(dungeon->MapId);
        if (!mapEntry || !mapEntry->IsDungeon() ||
            !sObjectMgr->GetInstanceTemplate(dungeon->MapId) ||
            !MapMgr::IsValidMapCoord(dungeon->MapId, dungeon->EntranceX, dungeon->EntranceY,
                                     dungeon->EntranceZ, dungeon->EntranceO))
        {
            Notify(user, "The configured dungeon entrance is unavailable.");
            return false;
        }

        std::vector<BindTarget> targets;
        auto addBindTarget = [&targets, dungeon](ObjectGuid guid, Player* player) -> bool
        {
            if (guid.IsEmpty())
                return true;

            for (BindTarget const& target : targets)
                if (target.Guid == guid)
                    return true;

            InstancePlayerBind* existing = sInstanceSaveMgr->PlayerGetBoundInstance(
                guid, dungeon->MapId, DUNGEON_DIFFICULTY_NORMAL);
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

        if (Group* group = user->GetGroup())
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
            dungeon->MapId, instanceId, DUNGEON_DIFFICULTY_NORMAL);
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
                RollbackBindings(bound, dungeon->MapId, save);
                Notify(user, "Could not bind every party member to the dungeon instance.");
                return false;
            }
            bound.push_back(target);
        }

        Map* instanceMap = sMapMgr->CreateMap(dungeon->MapId, user);
        if (!instanceMap || instanceMap->GetInstanceId() != instanceId)
        {
            RollbackBindings(bound, dungeon->MapId, save);
            Notify(user, "Could not create a fresh instance of " + dungeon->Name + ".");
            return false;
        }

        for (PartyMemberPlan const& plan : plans)
        {
            if (sMapMgr->PlayerCannotEnter(dungeon->MapId, plan.Member, false) != Map::CAN_ENTER)
            {
                RollbackBindings(bound, dungeon->MapId, save);
                Notify(user, "A party member cannot enter " + dungeon->Name + " right now.");
                return false;
            }
        }

        std::vector<std::pair<Player*, Item*>> created;
        uint32 const createdTs = NowEpoch();

        for (PartyMemberPlan const& plan : plans)
        {
            Item* returnItem = plan.Member->StoreNewItem(
                plan.Dest, DungeonMaps::GetConfig().ReturnItemEntry, true);
            if (!returnItem)
            {
                DestroyReturnItems(created);
                RollbackBindings(bound, dungeon->MapId, save);
                Notify(user, "Could not create a return item for every party member; the map was not used.");
                return false;
            }

            created.emplace_back(plan.Member, returnItem);
            // Raw SQL through DirectExecute: character item statements are
            // async-only and cannot ride a synchronous DirectCommitTransaction.
            CharacterDatabase.DirectExecute(
                "INSERT INTO `character_dungeon_map_return` "
                "(`item_guid`, `owner_guid`, `return_map`, `return_instance`, `return_x`, `return_y`, "
                "`return_z`, `return_o`, `issued_map`, `issued_instance`, `created_ts`) "
                "VALUES ({},{},{},{},{},{},{},{},{},{},{})",
                returnItem->GetGUID().GetCounter(), plan.Member->GetGUID().GetCounter(),
                plan.ReturnMap, plan.ReturnInstance, plan.ReturnX, plan.ReturnY, plan.ReturnZ,
                plan.ReturnO, dungeon->MapId, instanceId, createdTs);
        }

        for (auto const& entry : created)
            entry.first->SendNewItem(entry.second, 1, true, false);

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
        for (PartyMemberPlan const& plan : plans)
        {
            uint32 const teleportOptions = plan.Member == user ? TELE_TO_SPELL : 0;
            if (plan.Member->TeleportTo(
                    dungeon->MapId, dungeon->EntranceX, dungeon->EntranceY,
                    dungeon->EntranceZ, dungeon->EntranceO, teleportOptions))
            {
                ++teleported;
                continue;
            }

            LOG_ERROR("module",
                      "mod-dungeon-maps: could not teleport {} to fresh instance {} of map {}",
                      plan.Member->GetName(), instanceId, dungeon->MapId);
            Notify(plan.Member, "Could not teleport you into " + dungeon->Name + ".");
        }

        if (teleported == 0)
        {
            DestroyReturnItems(created);
            RollbackBindings(bound, dungeon->MapId, save);
            if (!user->AddItem(mapEntryId, 1))
                LOG_ERROR("module", "mod-dungeon-maps: could not refund dungeon map {} to {}",
                          mapEntryId, user->GetName());
            Notify(user, "Could not teleport the party into the dungeon; the map was not used.");
            return false;
        }

        if (teleported == plans.size())
            Notify(user, "Dungeon map used; the party has entered " + dungeon->Name + ".");
        else
            Notify(user, "Dungeon map used, but not every party member could be teleported.");

        if (DungeonMaps::GetConfig().Debug)
        {
            LOG_DEBUG("module",
                      "mod-dungeon-maps: map {} used by {} for party of {} in fresh instance {} of map {}",
                      mapEntryId, user->GetName(), created.size(), instanceId, dungeon->MapId);
        }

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
                CharacterDatabase.DirectExecute(
                    "INSERT INTO `character_dungeon_map_return` "
                    "(`item_guid`, `owner_guid`, `return_map`, `return_instance`, `return_x`, `return_y`, "
                    "`return_z`, `return_o`, `issued_map`, `issued_instance`, `created_ts`) "
                    "VALUES ({},{},{},{},{},{},{},{},{},{},{})",
                    replacement->GetGUID().GetCounter(), ownerGuid,
                    record.ReturnMap, record.ReturnInstance, record.ReturnX, record.ReturnY, record.ReturnZ,
                    record.ReturnO, record.IssuedMap, record.IssuedInstance, record.CreatedTs);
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

    class DungeonMapItemScript : public ItemScript
    {
    public:
        DungeonMapItemScript() : ItemScript("item_dungeon_maps_map") { }

        bool OnUse(Player* player, Item* item, SpellCastTargets const& /*targets*/) override
        {
            std::string reason;
            if (!ValidateMapUse(player, item, reason))
            {
                RejectItemUse(player, item, reason);
                return true;
            }

            return false;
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

            return false;
        }

        bool OnRemove(Player* player, Item* item) override
        {
            if (player && item && item->GetEntry() == DungeonMaps::GetConfig().ReturnItemEntry)
                DeleteReturnRecord(item->GetGUID().GetCounter(), player->GetGUID().GetCounter());
            return false;
        }
    };

    class spell_dungeon_maps_hearthstone : public SpellScript
    {
        PrepareSpellScript(spell_dungeon_maps_hearthstone);

        void HandleHit(SpellEffIndex effIndex)
        {
            Unit* caster = GetCaster();
            Player* player = caster ? caster->ToPlayer() : nullptr;
            Item* item = GetCastItem();
            if (!player || !item)
                return;

            DungeonMaps::Config const& config = DungeonMaps::GetConfig();
            bool const isMap = item->GetEntry() == config.MapItemEntry;
            bool const isReturn = item->GetEntry() == config.ReturnItemEntry;
            if (!isMap && !isReturn)
                return;

            PreventHitDefaultEffect(effIndex);

            if (GetHitUnit() != caster)
                return;

            if (isMap)
                ExecuteMapItemUse(player, item, GetSpell());
            else
                ExecuteReturnItemUse(player, item, GetSpell());
        }

        void Register() override
        {
            OnEffectHitTarget += SpellEffectFn(
                spell_dungeon_maps_hearthstone::HandleHit,
                EFFECT_0, SPELL_EFFECT_TELEPORT_UNITS);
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
        }

        void OnStartup() override
        {
            DungeonMaps::EnsureSchema();
        }
    };
}

void AddDungeonMapsScripts()
{
    new DungeonMapsWorldScript();
    new DungeonMapItemScript();
    new DungeonReturnItemScript();
    RegisterSpellScript(spell_dungeon_maps_hearthstone);
}
