-- mod-dungeon-maps: completion reward chest template.
--
-- Entry 5000200 is free (mod-survivor owns 5000000 and mod-faction-invasion
-- owns 5000100). The module summons this template at runtime; it is never
-- placed from a spawn point.
--
-- Why the values matter:
--
--   * Data0 (chest.lockId) = 43. The client opens a chest through the stock
--     opening spell, and Spell::CheckCast refuses lockId 0 for OPEN_LOCK; a
--     zero lock leaves the chest visible but unclickable. 43 is the stock
--     no-skill kneeling-open lock used by ordinary crates.
--   * Data1 (chest.lootId) = 0. Player::SendLoot only clears and regenerates
--     a chest's loot when the template has a non-zero lootId, so a zero
--     lootId preserves the loot the module fills in before the chest is
--     opened.
--   * Data3 (chest.consumable) = 1. The core deletes the chest once its loot
--     is released; the module's summon lifetime covers an unopened chest.
--   * Data15 (chest.groupLootRules) = 1. The chest is shared by the dungeon
--     party, so the core's normal group loot rules and rolls apply.
--   * Data10 (losOK) = 1 and Data12 (notInCombat) = 1 match stock chests.
--   * gameobject_template_addon.mingold/maxgold stay 0: Player::SendLoot calls
--     generateMoneyLoot for every gameobject, so non-zero values here would
--     overwrite the module's own gold.
--
-- displayId 259 is the stock chest model used by Battered/Tattered/Solid
-- Chests; no client DBC or patch is needed.

DELETE FROM `gameobject_template` WHERE `entry` = 5000200;
DELETE FROM `gameobject_template_addon` WHERE `entry` = 5000200;

INSERT INTO `gameobject_template`
(`entry`, `type`, `displayId`, `name`, `IconName`, `castBarCaption`, `unk1`, `size`,
 `Data0`, `Data1`, `Data2`, `Data3`, `Data4`, `Data5`, `Data6`, `Data7`, `Data8`, `Data9`,
 `Data10`, `Data11`, `Data12`, `Data13`, `Data14`, `Data15`, `Data16`, `Data17`, `Data18`,
 `Data19`, `Data20`, `Data21`, `Data22`, `Data23`, `AIName`, `ScriptName`, `VerifiedBuild`)
VALUES
(5000200, 3, 259, 'Dungeon Reward Cache', '', '', '', 1,
 43, 0, 0, 1, 0, 0, 0, 0, 0, 0,
 1, 0, 1, 0, 0, 1, 0, 0, 0,
 0, 0, 0, 0, 0, '', '', 12340);

INSERT INTO `gameobject_template_addon`
(`entry`, `faction`, `flags`, `mingold`, `maxgold`, `artkit0`, `artkit1`, `artkit2`, `artkit3`)
VALUES
(5000200, 0, 0, 0, 0, 0, 0, 0, 0);
