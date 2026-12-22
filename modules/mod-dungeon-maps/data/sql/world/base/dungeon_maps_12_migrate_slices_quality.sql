-- mod-dungeon-maps: replace legacy dungeon/boss tables with the
-- layout/slice/item model.
--
-- Older revisions used two different `mod_dungeon_maps_dungeon` shapes:
-- the original entrance-keyed table and the later item-keyed table.  Both
-- lack `lfg_dungeon_id`; the new shape moves items into
-- `mod_dungeon_maps_item` and start positions into `mod_dungeon_maps_slice`.
-- These tables are seed-only (no player data), so an old shape is dropped and
-- the new seed files that follow repopulate it.  A fresh database already has
-- the new shape from `dungeon_maps_10_schema.sql`; this migration is a no-op
-- there.

SET @old_dungeon_shape = (
    SELECT COUNT(*)
    FROM `information_schema`.`COLUMNS`
    WHERE `TABLE_SCHEMA` = DATABASE()
      AND `TABLE_NAME` = 'mod_dungeon_maps_dungeon'
      AND `COLUMN_NAME` = 'lfg_dungeon_id'
);
SET @drop_old_dungeon = IF(
    @old_dungeon_shape = 0,
    'DROP TABLE IF EXISTS `mod_dungeon_maps_dungeon`',
    'SET @dungeon_maps_migration_noop = 1'
);
PREPARE dungeon_maps_stmt FROM @drop_old_dungeon;
EXECUTE dungeon_maps_stmt;
DEALLOCATE PREPARE dungeon_maps_stmt;

DROP TABLE IF EXISTS `mod_dungeon_maps_boss`;

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_dungeon`
(
    `dungeon_key`     VARCHAR(64)  NOT NULL,
    `lfg_dungeon_id`  INT UNSIGNED NOT NULL,
    `layout_key`      VARCHAR(64)  NOT NULL,
    `name`            VARCHAR(100) NOT NULL,
    `map_id`          INT UNSIGNED NOT NULL,
    `difficulty`      TINYINT UNSIGNED NOT NULL DEFAULT 0,
    `unlock_level`    TINYINT UNSIGNED NOT NULL,
    `reference_level` TINYINT UNSIGNED NOT NULL,
    `enabled`         TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (`dungeon_key`),
    UNIQUE KEY `lfg_dungeon_id` (`lfg_dungeon_id`),
    KEY `layout_key` (`layout_key`),
    KEY `map_id` (`map_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
