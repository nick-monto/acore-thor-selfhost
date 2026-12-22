/*
 * mod-dungeon-maps - implementation.
 *
 * Phase 3: load the Deadmines definition, persist per-item return records in
 * the characters database, and handle the two custom items through their
 * stock Hearthstone spell cast.
 *
 * Both items borrow duplicate stock spell 54318 for the ten-second cast bar and
 * visual 220; stock spell 8690 is untouched. The map item opens an add-on role
 * selection frame first and starts the cast only after every party member
 * chooses; the return item validates before the cast starts. The spell script
 * bound to 54318 runs only when the cast item is one of our two items.
 *
 * Map use opens a role-selection frame for every online party member. Once all
 * members choose Tank, Healer or Damage, the map owner starts the cast. On
 * cast completion the map allocates a fresh Deadmines instance, binds the
 * party temporarily, creates per-member return items, and teleports the party
 * to the configured entrance. Creature scaling is a later phase.
 */

#include "dungeon_maps.h"

#include <algorithm>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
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
    constexpr char const* kAddonPrefix = "DMAP";
    constexpr uint32 kRoleSelectionTimeoutSeconds = 180;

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

    struct PendingRoleSelection
    {
        ObjectGuid OwnerGuid;
        ObjectGuid ItemGuid;
        uint32 MapItemEntry = 0;
        std::vector<ObjectGuid> Members;
        std::map<ObjectGuid, uint8> Roles;
        bool Casting = false;
        uint32 CreatedTs = 0;
    };

    std::map<ObjectGuid, PendingRoleSelection> _roleSelections;
    std::mutex _roleSelectionsMutex;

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

    bool BuildPartyPlans(Player* user, std::vector<PartyMemberPlan>& plans,
                         DungeonMaps::Dungeon const*& dungeon, std::string& reason,
                         std::map<ObjectGuid, uint8> const* selectedRoles = nullptr,
                         bool requireRoles = false)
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

    void SendRoleMenu(Player* player)
    {
        if (!player || !player->GetSession())
            return;

        SendAddon(player, "role");
        Notify(player, "Choose your role for the dungeon map.");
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

    bool TakeRoleSelection(ObjectGuid ownerGuid, std::map<ObjectGuid, uint8>& roles)
    {
        std::lock_guard<std::mutex> lock(_roleSelectionsMutex);
        auto it = _roleSelections.find(ownerGuid);
        if (it == _roleSelections.end())
            return false;

        roles = it->second.Roles;
        _roleSelections.erase(it);
        return true;
    }

    bool BeginRoleSelection(Player* user, Item* item, std::string& reason)
    {
        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        if (!BuildPartyPlans(user, plans, dungeon, reason))
            return false;

        if (!item || item->GetEntry() != DungeonMaps::GetConfig().MapItemEntry)
        {
            reason = "This is not a dungeon map.";
            return false;
        }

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
            SendRoleMenu(plan.Member);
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
        DungeonMaps::Dungeon const* dungeon = nullptr;
        if (!BuildPartyPlans(owner, plans, dungeon, reason, &selection.Roles, true))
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

    void HandleRoleSelection(Player* player, uint8 role)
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

        std::string const token = msg.substr(prefixLength);
        if (uint8 const role = RoleFromToken(token))
            HandleRoleSelection(player, role);
        return false;
    }

    bool ExecuteMapItemUse(Player* user, Item* item, Spell* spell)
    {
        if (!item || item->GetEntry() != DungeonMaps::GetConfig().MapItemEntry)
        {
            Notify(user, "This is not a dungeon map.");
            return false;
        }

        std::map<ObjectGuid, uint8> selectedRoles;
        if (!TakeRoleSelection(user->GetGUID(), selectedRoles))
        {
            Notify(user, "Dungeon map role selection is no longer active.");
            return false;
        }

        std::string reason;
        std::vector<PartyMemberPlan> plans;
        DungeonMaps::Dungeon const* dungeon = nullptr;
        if (!BuildPartyPlans(user, plans, dungeon, reason, &selectedRoles, true))
        {
            Notify(user, reason);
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
            if (!BeginRoleSelection(player, item, reason))
            {
                RejectItemUse(player, item, reason);
            }
            return true;
        }

        bool OnRemove(Player* player, Item* item) override
        {
            if (player && item && item->GetEntry() == DungeonMaps::GetConfig().MapItemEntry)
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
            bool const isMap = item->GetEntry() == config.MapItemEntry;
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
    new DungeonMapsPlayerScript();
    new DungeonMapsSpellCancelScript();
    RegisterSpellScript(spell_dungeon_maps_item_cast);
}
