-- mod-dungeon-maps: world definition tables.
--
-- All module SQL under data/sql/world/base is applied by the DB updater in
-- filename order with state MODULE. The schema and seed files are re-runnable:
-- seed files DELETE their scope and INSERT, and tables are created with
-- IF NOT EXISTS.

CREATE TABLE IF NOT EXISTS `mod_dungeon_maps_dungeon`
(
    `dungeon_key`    VARCHAR(32)  NOT NULL,
    `name`           VARCHAR(64)  NOT NULL,
    `map_id`         INT UNSIGNED NOT NULL,
    `entrance_x`     FLOAT        NOT NULL,
    `entrance_y`     FLOAT        NOT NULL,
    `entrance_z`     FLOAT        NOT NULL,
    `entrance_o`     FLOAT        NOT NULL DEFAULT 0,
    `reference_level` TINYINT UNSIGNED NOT NULL,
    `enabled`        TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (`dungeon_key`),
    UNIQUE KEY `uniq_dungeon_map` (`map_id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
