-- mod-dungeon-maps: upgrade the Phase 1 dungeon table to item-keyed variants.
--
-- The original table used UNIQUE KEY (map_id), which prevents multiple wings
-- of one map. This migration is intentionally conditional so a fresh install
-- (where dungeon_maps_10_schema.sql already created the new shape) and an
-- existing realm both end in the same state.

SET @drop_old_unique = (
    SELECT IF(
        COUNT(*) > 0,
        'ALTER TABLE `mod_dungeon_maps_dungeon` DROP INDEX `uniq_dungeon_map`',
        'SET @dungeon_maps_migration_noop = 1')
    FROM `information_schema`.`STATISTICS`
    WHERE `TABLE_SCHEMA` = DATABASE()
      AND `TABLE_NAME` = 'mod_dungeon_maps_dungeon'
      AND `INDEX_NAME` = 'uniq_dungeon_map'
);
PREPARE dungeon_maps_stmt FROM @drop_old_unique;
EXECUTE dungeon_maps_stmt;
DEALLOCATE PREPARE dungeon_maps_stmt;

SET @add_item_entry = (
    SELECT IF(
        COUNT(*) = 0,
        'ALTER TABLE `mod_dungeon_maps_dungeon` ADD COLUMN `item_entry` INT UNSIGNED NOT NULL DEFAULT 0 AFTER `name`',
        'SET @dungeon_maps_migration_noop = 1')
    FROM `information_schema`.`COLUMNS`
    WHERE `TABLE_SCHEMA` = DATABASE()
      AND `TABLE_NAME` = 'mod_dungeon_maps_dungeon'
      AND `COLUMN_NAME` = 'item_entry'
);
PREPARE dungeon_maps_stmt FROM @add_item_entry;
EXECUTE dungeon_maps_stmt;
DEALLOCATE PREPARE dungeon_maps_stmt;

SET @add_map_index = (
    SELECT IF(
        COUNT(*) = 0,
        'ALTER TABLE `mod_dungeon_maps_dungeon` ADD KEY `map_id` (`map_id`)',
        'SET @dungeon_maps_migration_noop = 1')
    FROM `information_schema`.`STATISTICS`
    WHERE `TABLE_SCHEMA` = DATABASE()
      AND `TABLE_NAME` = 'mod_dungeon_maps_dungeon'
      AND `INDEX_NAME` = 'map_id'
);
PREPARE dungeon_maps_stmt FROM @add_map_index;
EXECUTE dungeon_maps_stmt;
DEALLOCATE PREPARE dungeon_maps_stmt;

SET @add_item_index = (
    SELECT IF(
        COUNT(*) = 0,
        'ALTER TABLE `mod_dungeon_maps_dungeon` ADD KEY `item_entry` (`item_entry`)',
        'SET @dungeon_maps_migration_noop = 1')
    FROM `information_schema`.`STATISTICS`
    WHERE `TABLE_SCHEMA` = DATABASE()
      AND `TABLE_NAME` = 'mod_dungeon_maps_dungeon'
      AND `INDEX_NAME` = 'item_entry'
);
PREPARE dungeon_maps_stmt FROM @add_item_index;
EXECUTE dungeon_maps_stmt;
DEALLOCATE PREPARE dungeon_maps_stmt;
