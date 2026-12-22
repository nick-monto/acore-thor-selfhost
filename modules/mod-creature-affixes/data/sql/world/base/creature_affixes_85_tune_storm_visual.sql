-- mod-creature-affixes: use a smaller stock visual for of the Storm.
--
-- 45213 is the dense Storm Cloud visual; it obscures the host at typical
-- creature sizes. 55845 Power Spark is a small stock electric-spark visual
-- that keeps the storm theme without covering the creature. The guard keeps
-- the update idempotent and preserves an operator's own visual choice.

UPDATE `mod_creature_affixes_modifier_effect`
SET `spell_id` = 55845
WHERE `modifier_key` = 'storm'
  AND `sort_order` = 3
  AND `role` = 'visual'
  AND `spell_id` = 45213;
