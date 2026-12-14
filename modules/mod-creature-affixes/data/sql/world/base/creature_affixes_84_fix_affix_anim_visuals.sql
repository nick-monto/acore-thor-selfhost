-- mod-creature-affixes: remove animation overrides from affix visuals.
--
-- Four stock visuals carried animation data in at least one SpellVisualKit
-- stage, so applying the visual could recalculate or replace the creature's
-- native animation:
--   71348 Gusty Prison          -> StateKit 13952 AnimID 474
--   30888 Star Beam             -> StateKit 6702  AnimID 124
--   70692 Shield of the Lich King -> CastKit 279 AnimID 54
--   58837 Icebound Fortitude    -> PrecastKit 194 AnimID 51 / CastKit 203 AnimID 54 / StateKit 10299 StartAnimID 0
--
-- Replacements are stock permanent dummy visuals whose kits have no AnimID,
-- no StartAnimID, and no AnimRate CharProc:
--   40156 Essence of Wind        -> StateKit 363  Cyclone_State.mdx
--   32840 Beam (Blue)            -> StateKit 6844 MoonBeamBlue_Impact_Base.mdx
--   45775 Cosmetic - Divine Shield Blue -> StateKit 8655 HolyDivineShieldBlue_State_Base.mdx
--   40189 Essence of Earth       -> StateKit 6428 EarthShield_State_Base.mdx
-- The guards keep the update idempotent and preserve an operator's own choice.

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 40156
WHERE `modifier_key` = 'falcon' AND `role` = 'visual' AND `spell_id` = 71348;

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 32840
WHERE `modifier_key` = 'moon' AND `role` = 'visual' AND `spell_id` = 30888;

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 45775
WHERE `modifier_key` = 'turtle' AND `role` = 'visual' AND `spell_id` = 70692;

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 40189
WHERE `modifier_key` = 'bear' AND `role` = 'visual' AND `spell_id` = 58837;
