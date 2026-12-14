-- mod-dungeon-maps: the fixed Phase 1 test dungeon.
--
-- The entrance coordinates come from the stock `areatrigger_teleport` row 78
-- ("DeadMines Entrance", map 36): -16.4, -383.07, 61.78, orientation 1.86.
-- ReferenceLevel is the party-average anchor used by the scaling formula.

DELETE FROM `mod_dungeon_maps_dungeon` WHERE `dungeon_key` = 'deadmines';

INSERT INTO `mod_dungeon_maps_dungeon`
    (`dungeon_key`, `name`, `map_id`, `entrance_x`, `entrance_y`, `entrance_z`, `entrance_o`, `reference_level`, `enabled`)
VALUES
    ('deadmines', 'The Deadmines', 36, -16.4, -383.07, 61.78, 1.86, 18, 1);
