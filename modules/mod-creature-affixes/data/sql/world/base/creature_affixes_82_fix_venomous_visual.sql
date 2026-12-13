-- mod-creature-affixes: use a small stock green glow for Venomous.
--
-- 35468 is "Seed of Revitalization Entangling Roots Visual" and its vines fill
-- the screen. 20371 "Tag: Green Glow" is the small stock aura already used by
-- of the Serpent; the client knows it, so no Spell.dbc patch is needed. This
-- statement is idempotent and sorts after 81_fix_area_radius.sql.

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 20371
WHERE `modifier_key` = 'venomous'
  AND `sort_order` = 3
  AND `role` = 'visual'
  AND `spell_id` = 35468;
