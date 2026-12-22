/*
 * mod-creature-affixes - expanded modifier pool.
 *
 * Fifteen prefix and fifteen affix definitions are loaded from the world
 * database. Vicious, Gilded and of the Bear have native C++ effects; the
 * rest use permanent effect spells. Every applied prefix/affix also adds
 * +20% maximum health (folded into the base before effect auras), +20%
 * kill experience and a 1.20x creature-loot chance multiplier. Five rows
 * per kind combine several effects with a stock visual, including Zombified, Feral, Blazing,
 * Frostbound and Venomous on the prefix side and of the Corruption,
 * of the Inferno, of the Glacier, of the Plague and of the Storm on the
 * affix side. Every simple row also carries one stock visual cue; Gilded
 * uses a sparkle visual.
 *
 * The server writes the configured prefix and affix labels into the creature's
 * name, so the target frame and every nameplate carry them without a client
 * patch. The marker auras are stock client-visible permanent dummy spells with
 * no visual or database references; the client add-on uses their names only to
 * hide their target-frame buttons. Size never gets a marker or add-on data.
 *
 * Modifier definitions live in `mod_creature_affixes_modifier` and are loaded
 * once at world startup. Effect spells (stats, periodic damage, procs, visual)
 * live in `mod_creature_affixes_modifier_effect` and use the same permanent
 * aura lifecycle. Per-spawn state stays in memory.
 */

#ifndef MOD_CREATURE_AFFIXES_H
#define MOD_CREATURE_AFFIXES_H

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "AllCreatureScript.h"
#include "GlobalScript.h"
#include "ObjectGuid.h"
#include "MiscScript.h"
#include "UnitScript.h"
#include "WorldScript.h"

class Creature;
class CreatureTemplate;
class Loot;
class Player;
class Unit;
struct LootStore;
struct LootStoreItem;
struct LootTemplate;
struct SpellInfo;

namespace CreatureAffixes
{
    enum class Kind : uint8
    {
        Prefix,
        Affix,
    };

    enum class Effect : uint8
    {
        None,
        Vicious,
        Bear,
        Gilded,
    };

    enum class EffectRole : uint8
    {
        Aura,
        Visual,
    };

    struct EffectSpell
    {
        EffectRole role;
        uint32 spellId;
    };

    enum class Size : uint8
    {
        None,
        Tiny,
        Giant,
    };

    struct Modifier
    {
        std::string key;
        Kind kind;
        std::string label;
        uint32 carrierSpell;
        uint8 influence;
        Effect effect;
        float amount;
        std::vector<EffectSpell> effects;
    };

    struct Settings
    {
        bool enabled = true;
        bool debug = false;
        float prefixChance = 10.0f;
        float affixChance = 10.0f;
        float modifierChanceMultiplier = 0.75f;
        float dropChancePerModifier = 0.20f;
        float sizeChance = 10.0f;
        uint32 maxCombinedInfluence = 6;
        bool sizeOutdoorOnly = true;
        float tinyMin = 0.70f;
        float tinyMax = 0.85f;
        float giantMin = 1.15f;
        float giantMax = 1.30f;
    };

    struct State
    {
        int8 prefix = -1;
        int8 affix = -1;
        Size size = Size::None;
        float sizeFactor = 1.0f;
        uint32 baseMaxHealth = 0;
        std::string baseName;
        bool selectLevelApplied = false;
        bool markersApplied = false;
        bool markersPending = false;
        bool effectsApplied = false;
        bool effectsPending = false;
        bool statsPending = false;
        bool sizePending = false;
    };

    class Manager
    {
    public:
        static Manager& instance();

        void LoadConfig();
        void LoadModifiers();

        void OnCreatureSelectLevel(Creature* creature);
        void OnCreatureAddWorld(Creature* creature);
        void OnCreatureRemoveWorld(Creature* creature);
        void OnDisplayIdChange(Unit* unit);
        void OnUnitDeath(Unit* unit);
        void OnUnitUpdate(Unit* unit);

        void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage);
        void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo);

        void OnAfterLootTemplateProcess(Loot* loot, LootTemplate const* tab, LootStore const& store,
                                       Player* lootOwner, uint16 lootMode);
        bool OnItemRoll(Player const* player, LootStoreItem const* item, float& chance, Loot& loot,
                        LootStore const& store);

        // Dungeon-map quality pressure: multiply the prefix/affix roll chance
        // for creatures spawned in one map instance. 1.0 removes the override.
        void SetInstanceRollMultiplier(uint32 mapId, uint32 instanceId, float multiplier);
        void ClearInstanceRollMultiplier(uint32 mapId, uint32 instanceId);

        // GM test surface: force a state on the selected creature. Keys are the
        // Modifier::key values or "none"; size is "tiny", "giant" or "none".
        bool Force(Creature* creature, std::string const& prefixKey, std::string const& affixKey,
                   std::string const& sizeKey, std::string& message);
        std::string Describe(Creature* creature) const;

        // Client-side display labels for one spawn. The native nameplate bridge
        // supplies the GUID; the add-on asks for the labels over an add-on
        // whisper because 3.3.5a has no nameplate unit token.
        bool Labels(ObjectGuid guid, std::string& prefix, std::string& affix) const;

        // Number of prefix/affix modifiers on one spawn (0-2). The universal
        // +20% health, +20% kill XP and +20% loot chance scale with this count.
        uint32 ModifierCount(ObjectGuid guid) const;

        Modifier const* PrefixAt(int8 index) const;
        Modifier const* AffixAt(int8 index) const;

    private:
        Manager() = default;

        bool Eligible(Creature const* creature) const;
        bool Outdoor(Creature const* creature) const;
        bool RollPrefix(State& state, float chanceMultiplier) const;
        bool RollAffix(State& state, float chanceMultiplier) const;
        void RollSize(State& state) const;
        void Apply(Creature* creature, State& state);
        void ApplyName(Creature* creature, State& state);
        void ApplyStats(Creature* creature, State const& state);
        void ApplySize(Creature* creature, State const& state) const;
        void ApplyMarkers(Creature* creature, State& state);
        void RemoveMarkers(Creature* creature, State const& state) const;
        void ApplyEffects(Creature* creature, State& state);
        void RemoveEffects(Creature* creature, State const& state) const;
        State GetState(ObjectGuid guid) const;
        void StoreState(ObjectGuid guid, State const& state);
        void QueueUpdate(ObjectGuid guid);
        void MarkPending(ObjectGuid guid, State& state);
        void EraseState(ObjectGuid guid);
        Modifier const* Find(std::string const& key, Kind kind) const;
        std::string KeyList(Kind kind) const;

        Settings _settings;
        std::vector<Modifier> _modifiers;
        mutable std::mutex _mutex;
        std::map<std::pair<uint32, uint32>, float> _instanceRollMultipliers;
        std::unordered_map<uint64, State> _states;
        std::unordered_set<uint64> _pendingUpdates;
        std::atomic<uint32> _pendingCount{0};
    };

    // Scripts are instantiated once by AddCreatureAffixesScripts().
    class WorldScriptImpl : public WorldScript
    {
    public:
        WorldScriptImpl();
        void OnAfterConfigLoad(bool reload) override;
        void OnBeforeWorldInitialized() override;
    };

    class SpawnScript : public AllCreatureScript
    {
    public:
        SpawnScript();
        void OnCreatureSelectLevel(CreatureTemplate const* cinfo, Creature* creature) override;
        void OnCreatureAddWorld(Creature* creature) override;
        void OnCreatureRemoveWorld(Creature* creature) override;
    };

    class CombatScript : public UnitScript
    {
    public:
        CombatScript();
        void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override;
        void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo) override;
        void OnUnitDeath(Unit* unit, Unit* killer) override;
        void OnUnitUpdate(Unit* unit, uint32 diff) override;
    };

    class DisplayScript : public UnitScript
    {
    public:
        DisplayScript();
        void OnDisplayIdChange(Unit* unit, uint32 displayId) override;
    };

    class LootScript : public MiscScript
    {
    public:
        LootScript();
        void OnAfterLootTemplateProcess(Loot* loot, LootTemplate const* tab, LootStore const& store,
                                        Player* lootOwner, bool personal, bool noEmptyError,
                                        uint16 lootMode) override;
    };

    class LootRollScript : public GlobalScript
    {
    public:
        LootRollScript();
        bool OnItemRoll(Player const* player, LootStoreItem const* item, float& chance, Loot& loot,
                        LootStore const& store) override;
    };
}

#endif
