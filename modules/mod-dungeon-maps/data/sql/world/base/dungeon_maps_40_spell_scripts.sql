-- mod-dungeon-maps: bind the Hearthstone spell to the module's script.
--
-- The script only changes casts whose cast item is 92000 or 92001. Real
-- Hearthstones and the other core uses of spell 8690 keep the stock teleport.
-- ON DUPLICATE KEY UPDATE keeps the binding authoritative across re-applies.

INSERT INTO `spell_script_names` (`spell_id`, `ScriptName`)
VALUES (8690, 'spell_dungeon_maps_hearthstone')
ON DUPLICATE KEY UPDATE `ScriptName` = VALUES(`ScriptName`);
