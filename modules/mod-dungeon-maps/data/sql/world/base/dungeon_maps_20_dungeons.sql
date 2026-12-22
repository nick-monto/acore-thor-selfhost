-- mod-dungeon-maps: item-keyed dungeon and wing definitions.
--
-- Coordinates come from the stock `areatrigger_teleport` and
-- `lfg_dungeon_template` rows. `reference_level` is the dungeon's native level
-- anchor; the live run scales creatures to the party average and uses this
-- value for loot/tier context.

DELETE FROM `mod_dungeon_maps_dungeon`;

INSERT INTO `mod_dungeon_maps_dungeon`
    (`dungeon_key`, `name`, `item_entry`, `map_id`, `entrance_x`, `entrance_y`, `entrance_z`,
     `entrance_o`, `reference_level`, `enabled`)
VALUES
    ('deadmines', 'The Deadmines', 92000, 36, -16.4, -383.07, 61.78, 1.86, 18, 1),
    ('scarlet_graveyard', 'Scarlet Monastery: Graveyard', 92002, 189, 1688.99, 1053.48, 18.6775, 0.00117, 33, 1),
    ('scarlet_library', 'Scarlet Monastery: Library', 92003, 189, 255.346, -209.09, 18.6773, 6.26656, 35, 1),
    ('scarlet_armory', 'Scarlet Monastery: Armory', 92004, 189, 1610.83, -323.433, 18.6738, 6.28022, 38, 1),
    ('scarlet_cathedral', 'Scarlet Monastery: Cathedral', 92005, 189, 855.683, 1321.5, 18.6709, 0.001747, 40, 1),
    ('maraudon_orange', 'Maraudon: Orange Crystals', 92006, 349, 1019.69, -458.31, -43.43, 0.31, 46, 1),
    ('maraudon_purple', 'Maraudon: Purple Crystals', 92007, 349, 752.91, -616.53, -33.11, 1.37, 46, 1),
    ('maraudon_pristine', 'Maraudon: Pristine Waters', 92008, 349, 495.702, 17.3372, -96.3128, 3.11854, 48, 1),
    ('dire_maul_east', 'Dire Maul: East Wing', 92009, 429, 44.4499, -154.822, -2.71201, 0, 57, 1),
    ('dire_maul_west', 'Dire Maul: West Wing', 92010, 429, -62.9658, 159.867, -3.46206, 3.14788, 58, 1),
    ('dire_maul_north', 'Dire Maul: North Wing', 92011, 429, 255.249, -16.0561, -2.58737, 4.7, 60, 1),
    ('stratholme_main', 'Stratholme: Main Gate', 92012, 329, 3395.09, -3380.25, 142.702, 0.1, 58, 1),
    ('stratholme_service', 'Stratholme: Service Entrance', 92013, 329, 3593.15, -3646.56, 138.5, 5.33, 60, 1),
    ('gnomeregan_main', 'Gnomeregan: Main Entrance', 92014, 90, -332.22, -2.28, -150.86, 2.77, 28, 1),
    ('gnomeregan_depot', 'Gnomeregan: Train Depot', 92015, 90, -736.51, 2.71, -249.99, 3.14, 30, 1);
