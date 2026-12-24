/*
 * mod-hunter-killer - shared declarations.
 *
 * Random open-world hunts: a real player is told "You are being hunted.",
 * force-flagged for PvP, and one opposite-faction Playerbot hunter is created
 * for every online member of their group (capped by HunterKiller.MaxHunters).
 * Hunters are level +3, geared from the target's average item level +/-25%,
 * and use the raid loot-table pool at hunter levels 60/70/80.
 *
 * A hunter that dies is handled by mod-survivor (which leaves its gear in a
 * no-mail container); the next map update logs the bot out, drops any pending
 * survivor re-gear entry, and deletes the disposable character. When a hunter
 * kills its target it performs a short victory emote before that cleanup.
 *
 * Defeated hunters may be stored as veteran profiles tied to the target
 * character. A stored veteran is recreated on a later hunt for that target
 * with its previous gear score and a training-rank bonus.
 */

#ifndef MOD_HUNTER_KILLER_H
#define MOD_HUNTER_KILLER_H

#include <cstdint>
#include <string>

class Map;
class Player;

namespace HunterKiller
{
    struct Config
    {
        bool Enable                 = true;
        uint32_t CheckIntervalSec   = 60;
        uint32_t ChancePercent      = 5;
        uint32_t CooldownMinutes    = 30;
        uint32_t MaxHunters         = 5;
        uint32_t MinTargetLevel     = 20;
        uint32_t LevelOffset        = 3;
        uint32_t GearVariancePercent = 25;
        bool VeteranEnable          = true;
        uint32_t VeteranStoreChancePercent = 25;
        uint32_t VeteranGearBonusPercent = 10;
        uint32_t VeteranMaxRank     = 5;
        uint32_t VeteranMaxPerTarget = 5;
        uint32_t HuntTimeoutMinutes = 15;
        uint32_t AccountPoolSize    = 4;
        std::string AccountPrefix   = "hkbot";
        std::string AccountPassword = "hunterkiller";
        bool Debug                  = false;
    };

    Config& GetConfig();
    void LoadConfig();

    // World thread, once at startup after the module SQL has been applied.
    void LoadRaidItems();

    // WorldScript::OnStartup: create the veteran table and load stored
    // profiles from the character database.
    void LoadVeterans();

    // WorldScript::OnStartup: create the dedicated hunter accounts and
    // discard characters left behind by a previous process.
    void EnsureAccounts();

    // WorldScript::OnUpdate: random trigger checks and deferred bot setup.
    void Update(uint32_t diff);

    // AllMapScript::OnMapUpdate: teleport, pursue, timeout and cleanup.
    void OnMapUpdate(Map* map, uint32_t diff);

    // PlayerScript hooks.
    void OnPlayerJustDied(Player* player);
    void OnPlayerAfterUpdate(Player* player);
    void OnPlayerLogout(Player* player);

    // GM command surface.
    bool StartHunt(Player* player, bool force, std::string& message);
    void StopHunts(std::string& message);
    std::string Status();
}

#endif // MOD_HUNTER_KILLER_H
