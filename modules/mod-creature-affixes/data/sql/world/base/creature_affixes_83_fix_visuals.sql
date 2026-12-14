-- mod-creature-affixes: replace three stock visuals that exported poorly.
--
-- 45727 Display Blood Globe attaches a blood-globe object to the host.
-- 55928 Flame Sphere Visual replaces the host's idle animation with a flame
--       sphere (the reported "of the Inferno" animation break).
-- 70733 Stoneform left the host neutral and unselectable on live creatures.
--
-- Replacements are stock permanent dummy visuals with no mechanic, no target
-- flags and no spell animation:
--   20370 Tag: Red Glow                     (Cruel)
--   51195 Cosmetic - Low Poly Fire          (of the Inferno)
--   54273 PS Engineering - Arena Aura Gold  (Sturdy)
-- The guards keep the update idempotent and preserve an operator's own choice.

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 20370
WHERE `modifier_key` = 'cruel' AND `role` = 'visual' AND `spell_id` = 45727;

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 51195
WHERE `modifier_key` = 'inferno' AND `role` = 'visual' AND `spell_id` = 55928;

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 54273
WHERE `modifier_key` = 'sturdy' AND `role` = 'visual' AND `spell_id` = 70733;
