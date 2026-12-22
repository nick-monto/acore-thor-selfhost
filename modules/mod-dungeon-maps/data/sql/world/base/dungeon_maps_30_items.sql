-- mod-dungeon-maps: custom item templates for map items and the return item.
--
-- 92000 and 92002-92015 are dungeon/wing map items; 92001 is the per-player
-- return item. Every row borrows a stock item display id (33399 = Crude Map,
-- 6418 = Hearthstone), so the client draws them once
-- `scripts/item-dbc/patch_item_dbc.py` has added the matching Item.dbc records.
--
-- Every map and return item uses duplicate stock spell 54318 (Hearthstone cast
-- bar and visual 220, dummy effect, no category cooldown).
-- `spell_dungeon_maps_item_cast` is bound to 54318 in spell_script_names and
-- runs only when the cast item is one of these rows; stock Hearthstone spell
-- 8690 is untouched. `spellcharges_1 = 0` means the spell does not consume the
-- item, so the module consumes exactly one item only after its own validation
-- and state change succeeds.

DELETE FROM `item_template` WHERE `entry` BETWEEN 92000 AND 92099;

INSERT INTO `item_template`
    (`entry`, `class`, `subclass`, `name`, `displayid`, `Quality`, `Flags`, `FlagsExtra`,
     `BuyCount`, `BuyPrice`, `SellPrice`, `InventoryType`, `AllowableClass`, `AllowableRace`,
     `ItemLevel`, `RequiredLevel`, `maxcount`, `stackable`, `ContainerSlots`, `bonding`,
     `description`, `Material`, `sheath`, `spellid_1`, `spelltrigger_1`, `spellcharges_1`,
     `spellcooldown_1`, `spellcategory_1`, `spellcategorycooldown_1`, `ScriptName`,
     `minMoneyLoot`, `maxMoneyLoot`, `flagsCustom`, `VerifiedBuild`)
VALUES
    (92000, 15, 0, 'Dungeon Map: The Deadmines', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of The Deadmines for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92001, 15, 0, 'Return to Original Location', 6418, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 1, 0, 1,
     'Returns you to the location stored when your dungeon map was used.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_return', 0, 0, 0, 12340),
    (92002, 15, 0, 'Dungeon Map: Scarlet Monastery Graveyard', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Scarlet Monastery Graveyard for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92003, 15, 0, 'Dungeon Map: Scarlet Monastery Library', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Scarlet Monastery Library for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92004, 15, 0, 'Dungeon Map: Scarlet Monastery Armory', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Scarlet Monastery Armory for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92005, 15, 0, 'Dungeon Map: Scarlet Monastery Cathedral', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Scarlet Monastery Cathedral for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92006, 15, 0, 'Dungeon Map: Maraudon Orange Crystals', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Maraudon Orange Crystals for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92007, 15, 0, 'Dungeon Map: Maraudon Purple Crystals', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Maraudon Purple Crystals for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92008, 15, 0, 'Dungeon Map: Maraudon Pristine Waters', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Maraudon Pristine Waters for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92009, 15, 0, 'Dungeon Map: Dire Maul East Wing', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Dire Maul East Wing for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92010, 15, 0, 'Dungeon Map: Dire Maul West Wing', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Dire Maul West Wing for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92011, 15, 0, 'Dungeon Map: Dire Maul North Wing', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Dire Maul North Wing for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92012, 15, 0, 'Dungeon Map: Stratholme Main Gate', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Stratholme Main Gate for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92013, 15, 0, 'Dungeon Map: Stratholme Service Entrance', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Stratholme Service Entrance for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92014, 15, 0, 'Dungeon Map: Gnomeregan Main Entrance', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Gnomeregan Main Entrance for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92015, 15, 0, 'Dungeon Map: Gnomeregan Train Depot', 33399, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 20, 0, 0,
     'Opens a fresh instance of Gnomeregan Train Depot for the party.', 0, 0, 54318, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340);
