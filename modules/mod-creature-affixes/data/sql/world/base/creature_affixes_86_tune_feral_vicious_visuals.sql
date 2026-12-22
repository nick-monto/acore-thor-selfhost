-- mod-creature-affixes: replace the Feral and Vicious stock visuals.
--
-- Feral used 18951 Spirit Particles (green), a green ghost state that read as
-- a spirit effect rather than a savage beast. 46940 Blood Slobber carries the
-- stock SavageryGlow_High hand effect, which reads as a feral physical threat.
-- Vicious used 72100 Blood Orb State Visual, which renders the red flag-cap
-- base model rather than a bloodthirsty effect. 71949 Frenzied Bloodthirst
-- Visual carries the red Plague Strike state and Mark of Blood attachment.
--
-- Both replacements are permanent dummy visuals with no gameplay effect. The
-- guards keep the update idempotent and preserve an operator's own choice.

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 46940
WHERE `modifier_key` = 'feral'
  AND `role` = 'visual'
  AND `spell_id` = 18951;

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 71949
WHERE `modifier_key` = 'vicious'
  AND `role` = 'visual'
  AND `spell_id` = 72100;
