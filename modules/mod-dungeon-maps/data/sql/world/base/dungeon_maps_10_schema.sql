-- mod-dungeon-maps: world definition tables.
--
-- All module SQL under data/sql/world/base is applied by the DB updater in
-- filename order with state MODULE. The schema and seed files are re-runnable:
-- seed files DELETE their scope and INSERT, and tables are created with
-- IF NOT EXISTS.
--
-- dungeon  : one row per LFG dungeon entry (normal or heroic).
-- slice    : a layout snapshot shared by the normal/heroic entries of that
--            layout; start coordinates and unlock level live here.
-- slice_boss: ordered required encounters for a slice, keyed by the
--            DungeonEncounter.dbc encounter id so spell-credited events work.
-- item     : maps a custom item entry to a dungeon, slice and quality tier.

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

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_slice`
(
    `slice_key`    VARCHAR(96)  NOT NULL,
    `layout_key`   VARCHAR(64)  NOT NULL,
    `name`         VARCHAR(100) NOT NULL,
    `start_x`      FLOAT        NOT NULL,
    `start_y`      FLOAT        NOT NULL,
    `start_z`      FLOAT        NOT NULL,
    `start_o`      FLOAT        NOT NULL DEFAULT 0,
    `unlock_level` TINYINT UNSIGNED NOT NULL,
    `enabled`      TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (`slice_key`),
    KEY `layout_key` (`layout_key`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_slice_boss`
(
    `slice_key`           VARCHAR(96)  NOT NULL,
    `encounter_id`        INT UNSIGNED NOT NULL,
    `heroic_encounter_id` INT UNSIGNED NOT NULL DEFAULT 0,
    `boss_entry`          INT UNSIGNED NOT NULL DEFAULT 0,
    `boss_name`           VARCHAR(100) NOT NULL,
    `boss_order`          TINYINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`slice_key`, `encounter_id`),
    KEY `encounter_id` (`encounter_id`),
    KEY `heroic_encounter_id` (`heroic_encounter_id`),
    KEY `boss_entry` (`boss_entry`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_item`
(
    `item_entry`  INT UNSIGNED NOT NULL,
    `dungeon_key` VARCHAR(64)  NOT NULL,
    `slice_key`   VARCHAR(96)  NOT NULL,
    `quality`     TINYINT UNSIGNED NOT NULL,
    PRIMARY KEY (`item_entry`),
    UNIQUE KEY `dungeon_slice_quality` (`dungeon_key`, `slice_key`, `quality`),
    KEY `slice_key` (`slice_key`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_pool`
(
    `bracket` TINYINT UNSIGNED NOT NULL,
    `quality` ENUM('common','uncommon','rare','epic') NOT NULL,
    `item_id` INT UNSIGNED NOT NULL,
    PRIMARY KEY (`bracket`, `quality`, `item_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_chest_pool`
(
    `level` TINYINT UNSIGNED NOT NULL,
    `quality` ENUM('common','uncommon','rare','epic') NOT NULL,
    `item_id` INT UNSIGNED NOT NULL,
    PRIMARY KEY (`level`, `quality`, `item_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
