-- mod-faction-invasion: the reward chest template.
--
-- The ground carrier is the stock Invisible Stalker (entry 15214); the module
-- overrides its faction (14, hostile to players), display (11686), unit flags
-- and movement at summon time, so no new creature template is needed.
--
-- Entry 5000100 is free (mod-survivor owns 5000000).
--
-- Why the values matter:
--
--   * Data0 (chest.lockId) = 43. The client opens a chest through the stock
--     opening spell, and Spell::CheckCast refuses lockId 0 for OPEN_LOCK; a
--     zero lock leaves the chest visible but unclickable. 43 is the stock
--     no-skill kneeling-open lock used by ordinary crates.
--   * Data1 (chest.lootId) = 0. Player::SendLoot only clears and regenerates a
--     chest's loot when the template has a non-zero lootId, so a zero lootId is
--     what preserves the loot the module filled in before the chest is opened.
--   * Data3 (chest.consumable) = 1. The core deletes the chest once its loot is
--     released; the module's own expiry sweep only has to cover an unopened
--     chest.
--   * Data15 (chest.groupLootRules) = 0: this is a solo chest, there is
--     nothing to roll.
--   * Data2 (chest.chestRestockTime) = 0: no restock timer.
--   * gameobject_template_addon.mingold/maxgold stay 0: Player::SendLoot calls
--     generateMoneyLoot for every gameobject, so a non-zero value here would
--     overwrite the module's own reward. Gold is paid once by the module.
--
-- displayId 4093 is the stock "Mangled Human Remains" model the Survivor
-- container already uses; a reward chest can be re-skinned by changing only
-- this row.

DELETE FROM `gameobject_template` WHERE `entry` = 5000100;
DELETE FROM `gameobject_template_addon` WHERE `entry` = 5000100;

INSERT INTO `gameobject_template`
(`entry`, `type`, `displayId`, `name`, `IconName`, `castBarCaption`, `unk1`, `size`,
 `Data0`, `Data1`, `Data2`, `Data3`, `Data4`, `Data5`, `Data6`, `Data7`, `Data8`, `Data9`,
 `Data10`, `Data11`, `Data12`, `Data13`, `Data14`, `Data15`, `Data16`, `Data17`, `Data18`,
 `Data19`, `Data20`, `Data21`, `Data22`, `Data23`, `AIName`, `ScriptName`, `VerifiedBuild`)
VALUES
(5000100, 3, 4093, 'Invasion Cache', '', '', '', 1,
 43, 0, 0, 1, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, '', '', 12340);

INSERT INTO `gameobject_template_addon`
(`entry`, `faction`, `flags`, `mingold`, `maxgold`, `artkit0`, `artkit1`, `artkit2`, `artkit3`)
VALUES
(5000100, 0, 0, 0, 0, 0, 0, 0, 0);

-- Arrival spawner: one themed object at the invasion center for about 30
-- seconds. It is cosmetic (type 5, no script, no loot, no interaction) and is
-- deleted when the event ends if it has not already expired.
DELETE FROM `mod_faction_invasion_spawner`;
DELETE FROM `gameobject_template` WHERE `entry` BETWEEN 5000131 AND 5000140;
DELETE FROM `gameobject_template_addon` WHERE `entry` BETWEEN 5000131 AND 5000140;

INSERT INTO `mod_faction_invasion_spawner` (`theme_key`, `gameobject_entry`, `duration_sec`) VALUES
('scourge', 5000131, 30),
('legion', 5000132, 30),
('elemental', 5000133, 30),
('dragonkin', 5000134, 30),
('scarlet', 5000135, 30),
('troll', 5000136, 30),
('ogre', 5000137, 30),
('naga', 5000138, 30),
('darkiron', 5000139, 30),
('murloc', 5000140, 30);

INSERT INTO `gameobject_template`
(`entry`, `type`, `displayId`, `name`, `IconName`, `castBarCaption`, `unk1`, `size`,
 `Data0`, `Data1`, `Data2`, `Data3`, `Data4`, `Data5`, `Data6`, `Data7`, `Data8`, `Data9`,
 `Data10`, `Data11`, `Data12`, `Data13`, `Data14`, `Data15`, `Data16`, `Data17`, `Data18`,
 `Data19`, `Data20`, `Data21`, `Data22`, `Data23`, `AIName`, `ScriptName`, `VerifiedBuild`)
VALUES
(5000131, 5, 7358, 'Invasion Scourge Soul Portal', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000132, 5, 1327, 'Invasion Legion Summoning Portal', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000133, 5, 6333, 'Invasion Elemental Fire Rift', '', '', '', 1.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000134, 5, 7395, 'Invasion Dragonkin Brood Nest', '', '', '', 1.2,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000135, 5, 8090, 'Invasion Scarlet Signal Brazier', '', '', '', 1.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000136, 5, 652, 'Invasion Troll Spirit Shrine', '', '', '', 2.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000137, 5, 343, 'Invasion Ogre Summoning Rune', '', '', '', 2.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000138, 5, 7344, 'Invasion Naga Tidal Altar', '', '', '', 1.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000139, 5, 4076, 'Invasion Dark Iron Ritual Altar', '', '', '', 1.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000140, 5, 402, 'Invasion Murloc Tide Altar', '', '', '', 1.5,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340);

-- Faction camp accents. Each entry is a self-contained generic gameobject
-- (type 5, no script, no loot, no interaction) reusing a stock display model;
-- the module summons four to six of the theme's entries around the invasion
-- center and deletes them when the event ends.
DELETE FROM `mod_faction_invasion_accent`;
DELETE FROM `gameobject_template` WHERE `entry` BETWEEN 5000110 AND 5000130;
DELETE FROM `gameobject_template_addon` WHERE `entry` BETWEEN 5000110 AND 5000130;

INSERT INTO `mod_faction_invasion_accent` (`theme_key`, `gameobject_entry`, `weight`) VALUES
('scourge', 5000110, 1),
('scourge', 5000111, 1),
('legion', 5000112, 1),
('legion', 5000113, 1),
('elemental', 5000114, 1),
('elemental', 5000115, 1),
('dragonkin', 5000116, 1),
('dragonkin', 5000117, 1),
('scarlet', 5000118, 1),
('scarlet', 5000119, 1),
('troll', 5000120, 1),
('troll', 5000121, 1),
('troll', 5000122, 1),
('ogre', 5000123, 1),
('ogre', 5000124, 1),
('naga', 5000125, 1),
('naga', 5000126, 1),
('darkiron', 5000127, 1),
('darkiron', 5000128, 1),
('murloc', 5000129, 1),
('murloc', 5000130, 1);

INSERT INTO `gameobject_template`
(`entry`, `type`, `displayId`, `name`, `IconName`, `castBarCaption`, `unk1`, `size`,
 `Data0`, `Data1`, `Data2`, `Data3`, `Data4`, `Data5`, `Data6`, `Data7`, `Data8`, `Data9`,
 `Data10`, `Data11`, `Data12`, `Data13`, `Data14`, `Data15`, `Data16`, `Data17`, `Data18`,
 `Data19`, `Data20`, `Data21`, `Data22`, `Data23`, `AIName`, `ScriptName`, `VerifiedBuild`)
VALUES
(5000110, 5, 4092, 'Invasion Scourge Banner', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000111, 5, 4271, 'Invasion Plague Cauldron', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000112, 5, 4095, 'Invasion Legion Torch', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000113, 5, 674, 'Invasion Summoning Circle', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000114, 5, 7927, 'Invasion Crystal Formation', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000115, 5, 474, 'Invasion Ritual Brazier', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000116, 5, 7395, 'Invasion Dragonkin Nest', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000117, 5, 7784, 'Invasion Dragon Egg', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000118, 5, 9516, 'Invasion Crusader Statue', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000119, 5, 9012, 'Invasion Crusader Banner', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000120, 5, 7954, 'Invasion Troll Totem', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000121, 5, 7955, 'Invasion Troll Skull Pile', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000122, 5, 8126, 'Invasion Troll Spike Line', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000123, 5, 6957, 'Invasion Ogre Banner', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000124, 5, 216, 'Invasion Ogre Cauldron', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000125, 5, 4853, 'Invasion Naga Shrine', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000126, 5, 6852, 'Invasion Naga Seashell', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000127, 5, 9405, 'Invasion Dark Iron Altar', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000128, 5, 2610, 'Invasion Dark Iron Remains', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000129, 5, 676, 'Invasion Murloc Cage', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340),
(5000130, 5, 6853, 'Invasion Murloc Seashell', '', '', '', 1,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
 0, 0, 0, 0, '', '', 12340);

INSERT INTO `gameobject_template_addon`
(`entry`, `faction`, `flags`, `mingold`, `maxgold`, `artkit0`, `artkit1`, `artkit2`, `artkit3`)
VALUES
(5000131, 0, 0, 0, 0, 0, 0, 0, 0),
(5000132, 0, 0, 0, 0, 0, 0, 0, 0),
(5000133, 0, 0, 0, 0, 0, 0, 0, 0),
(5000134, 0, 0, 0, 0, 0, 0, 0, 0),
(5000135, 0, 0, 0, 0, 0, 0, 0, 0),
(5000136, 0, 0, 0, 0, 0, 0, 0, 0),
(5000137, 0, 0, 0, 0, 0, 0, 0, 0),
(5000138, 0, 0, 0, 0, 0, 0, 0, 0),
(5000139, 0, 0, 0, 0, 0, 0, 0, 0),
(5000140, 0, 0, 0, 0, 0, 0, 0, 0),
(5000110, 0, 0, 0, 0, 0, 0, 0, 0),
(5000111, 0, 0, 0, 0, 0, 0, 0, 0),
(5000112, 0, 0, 0, 0, 0, 0, 0, 0),
(5000113, 0, 0, 0, 0, 0, 0, 0, 0),
(5000114, 0, 0, 0, 0, 0, 0, 0, 0),
(5000115, 0, 0, 0, 0, 0, 0, 0, 0),
(5000116, 0, 0, 0, 0, 0, 0, 0, 0),
(5000117, 0, 0, 0, 0, 0, 0, 0, 0),
(5000118, 0, 0, 0, 0, 0, 0, 0, 0),
(5000119, 0, 0, 0, 0, 0, 0, 0, 0),
(5000120, 0, 0, 0, 0, 0, 0, 0, 0),
(5000121, 0, 0, 0, 0, 0, 0, 0, 0),
(5000122, 0, 0, 0, 0, 0, 0, 0, 0),
(5000123, 0, 0, 0, 0, 0, 0, 0, 0),
(5000124, 0, 0, 0, 0, 0, 0, 0, 0),
(5000125, 0, 0, 0, 0, 0, 0, 0, 0),
(5000126, 0, 0, 0, 0, 0, 0, 0, 0),
(5000127, 0, 0, 0, 0, 0, 0, 0, 0),
(5000128, 0, 0, 0, 0, 0, 0, 0, 0),
(5000129, 0, 0, 0, 0, 0, 0, 0, 0),
(5000130, 0, 0, 0, 0, 0, 0, 0, 0);
