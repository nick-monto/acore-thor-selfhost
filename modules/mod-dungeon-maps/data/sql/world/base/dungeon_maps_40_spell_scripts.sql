-- mod-dungeon-maps: bind the duplicate Hearthstone spell 54318 to the module's
-- script. Spell 8690 (real Hearthstone) is untouched. Delete any binding left
-- by the earlier 8690 build before inserting the current one.
--
-- The script only changes casts whose cast item is a configured dungeon map
-- item or the return item 92001.

DELETE FROM `spell_script_names`
WHERE `spell_id` = 8690
  AND `ScriptName` IN ('spell_dungeon_maps_hearthstone', 'spell_dungeon_maps_item_cast');

DELETE FROM `spell_script_names`
WHERE `spell_id` = 54318;

INSERT INTO `spell_script_names` (`spell_id`, `ScriptName`)
VALUES (54318, 'spell_dungeon_maps_item_cast')
ON DUPLICATE KEY UPDATE `ScriptName` = VALUES(`ScriptName`);
