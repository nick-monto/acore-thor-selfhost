-- mod-dungeon-maps: custom item templates for the minimal slice.
--
-- 92000 is the dungeon map and 92001 is the per-player return item. Both rows
-- borrow stock item display ids (33399 = Crude Map, 6418 = Hearthstone), so
-- the client draws them once `scripts/item-dbc/patch_item_dbc.py` has added
-- the matching Item.dbc records.
--
-- Both items use stock spell 8690 (Hearthstone): its ten-second cast bar and
-- visual play on the client. `spell_dungeon_maps_hearthstone` is bound to 8690
-- in spell_script_names and replaces the homebind teleport with the module's
-- map/return effect only when the cast item is 92000 or 92001; a real
-- Hearthstone is untouched. `spellcharges_1 = 0` means the spell does not
-- consume the item, so the module consumes exactly one item only after its
-- own validation and state change succeeds. The explicit zero spell cooldown
-- fields override Hearthstone's 30-minute category cooldown, so a map cast
-- does not put the return item or another map on cooldown.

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
     'Opens a fresh instance of The Deadmines for the party.', 0, 0, 8690, 0, 0,
     0, 0, 0, 'item_dungeon_maps_map', 0, 0, 0, 12340),
    (92001, 15, 0, 'Return to Original Location', 6418, 1, 64, 0,
     1, 0, 0, 0, -1, -1, 1, 0, 0, 1, 0, 1,
     'Returns you to the location stored when your dungeon map was used.', 0, 0, 8690, 0, 0,
     0, 0, 0, 'item_dungeon_maps_return', 0, 0, 0, 12340);
