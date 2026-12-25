# write-confs.sh - this realm's conf opinions, in one place.
#
# Sourced, never executed. It is plain bash (not POSIX sh) and defines only functions and
# variables: no `set -e` of its own, no work at load time, so sourcing it twice is harmless and a
# caller keeps its own error handling.
#
# Callers:
#   - scripts/thor-install.sh, whose write_configs() maps the installer's variables to the WC_*
#     ones below and calls wc_write_all (it also uses the conf-defaults lists and the validator
#     helpers from run_checks);
#   - the Docker entrypoint, which has no installer helpers, so logging falls back to plain
#     stdout/stderr.
#
# The conf content is what matters here: the same keys, the same values and the same comments the
# installer has always written, so a realm started from the tarball and one started from the
# container get byte-identical configs.

if [ -n "${WC_WRITE_CONFS_LOADED:-}" ]; then return 0; fi
WC_WRITE_CONFS_LOADED=1

# Each of these calls the caller's function when it has one (the installer's log/warn/ok, which
# know about --check and formatting) and prints the same text itself when it does not.
wc_log()  { if [ "$(type -t log)"  = function ]; then log  "$*"; else printf '%s\n' "$*"; fi; }
wc_warn() { if [ "$(type -t warn)" = function ]; then warn "$*"; else printf 'warning: %s\n' "$*" >&2; fi; }
wc_ok()   { if [ "$(type -t ok)"   = function ]; then ok   "$*"; else printf 'ok    %s\n' "$*"; fi; }

# mod-survivor's conf keys with the values its shipped .dist carries, as KEY=DEFAULT. The module
# reads all eleven once at load, so a key that is absent or outside its range is silently replaced
# by the module's own fallback; wc_write_all() and the installer's run_checks() restore them from
# this one list.
SURVIVOR_CONF_DEFAULTS=(
    "Survivor.Enable=1"
    "Survivor.MinLevelToFlag=10"
    "Survivor.AnnounceDeaths=1"
    "Survivor.DropEquipped=1"
    "Survivor.DropBags=1"
    "Survivor.ContainerLifetimeDays=7"
    "Survivor.MarkOnMap=1"
    "Survivor.ContainerEntry=5000000"
    "Survivor.ApplyToBots=1"
    "Survivor.BotRegenOnDeath=1"
    "Survivor.BotDropContainer=1"
)
# mod-runewords's conf keys with the values its shipped .dist carries, as KEY=DEFAULT. The module
# reads all four once at load, so a key that is absent or outside its range is silently replaced by
# the module's own fallback; wc_write_all() and the installer's run_checks() restore them from this
# one list. SweepIntervalMs is the interval one player's bags are rescanned at, and the module
# floors it at 200 ms rather than refusing the value, so the floor is what the range below holds.
RUNEWORD_CONF_DEFAULTS=(
    "Runewords.Enable=1"
    "Runewords.SweepIntervalMs=1000"
    "Runewords.ApplyWhenDead=0"
    "Runewords.Announce=1"
)
# mod-creature-affixes's conf keys with the values its shipped .dist carries.
CREATURE_AFFIXES_CONF_DEFAULTS=(
    "CreatureAffixes.Enable=1"
    "CreatureAffixes.Debug=0"
    "CreatureAffixes.PrefixChance=10"
    "CreatureAffixes.AffixChance=10"
    "CreatureAffixes.ModifierChanceMultiplier=0.45"
    "CreatureAffixes.SizeChance=10"
    "CreatureAffixes.DropChancePerModifier=0.20"
    "CreatureAffixes.MaxCombinedInfluence=6"
    "CreatureAffixes.Size.OutdoorOnly=1"
    "CreatureAffixes.Size.TinyMin=0.70"
    "CreatureAffixes.Size.TinyMax=0.85"
    "CreatureAffixes.Size.GiantMin=1.15"
    "CreatureAffixes.Size.GiantMax=1.30"
)
# mod-faction-invasion's conf keys with the values its shipped .dist carries. Same contract as
# survivor: a key the module cannot use is silently replaced by its own fallback, so the installer
# restores only the values outside their ranges. A user-set ChancePercent=0 is deliberate (random
# starts off, the GM command still works) and is not a drift.
FACTION_INVASION_CONF_DEFAULTS=(
    "FactionInvasion.Enable=1"
    "FactionInvasion.CheckIntervalSec=60"
    "FactionInvasion.MinPlayers=1"
    "FactionInvasion.ChancePercent=5"
    "FactionInvasion.CooldownMinutes=15"
    "FactionInvasion.DurationMinutes=10"
    "FactionInvasion.ChestEntry=5000100"
    "FactionInvasion.GroundCarrierEntry=15214"
    "FactionInvasion.ChestLifetimeMinutes=30"
    "FactionInvasion.WinnerGraceMinutes=10"
    "FactionInvasion.Announce=1"
    "FactionInvasion.Debug=0"
)
# mod-dungeon-maps's conf keys with the values its shipped .dist carries.
DUNGEON_MAPS_CONF_DEFAULTS=(
    "DungeonMaps.Enable=1"
    "DungeonMaps.ReturnItemEntry=92001"
    "DungeonMaps.ChestEntry=5000200"
    "DungeonMaps.ChestLifetimeSeconds=600"
    "DungeonMaps.ScalingEnable=1"
    "DungeonMaps.LootScalingEnable=1"
    "DungeonMaps.BossSatchelEnable=1"
    "DungeonMaps.QualityEffectsEnable=1"
    "DungeonMaps.MapModifiersEnable=1"
    "DungeonMaps.MapDropEnable=1"
    "DungeonMaps.MapDropNormalChance=0.5"
    "DungeonMaps.MapDropEliteChance=2.0"
    "DungeonMaps.MapDropBossChance=10.0"
    "DungeonMaps.CompletionRewardEnable=1"
    "DungeonMaps.Debug=0"
)
# mod-hunter-killer's conf keys with the values its shipped .dist carries.
HUNTER_KILLER_CONF_DEFAULTS=(
    "HunterKiller.Enable=1"
    "HunterKiller.CheckIntervalSec=60"
    "HunterKiller.ChancePercent=5"
    "HunterKiller.CooldownMinutes=30"
    "HunterKiller.MaxHunters=5"
    "HunterKiller.MinTargetLevel=20"
    "HunterKiller.LevelOffset=3"
    "HunterKiller.GearVariancePercent=25"
    "HunterKiller.VeteranEnable=1"
    "HunterKiller.VeteranStoreChancePercent=25"
    "HunterKiller.VeteranGearBonusPercent=10"
    "HunterKiller.VeteranMaxRank=5"
    "HunterKiller.VeteranMaxPerTarget=5"
    "HunterKiller.HuntTimeoutMinutes=15"
    "HunterKiller.AccountPoolSize=4"
    "HunterKiller.AccountPrefix=hkbot"
    "HunterKiller.AccountPassword=hunterkiller"
    "HunterKiller.Debug=0"
)
# mod-mercenaries's conf keys with the values its shipped .dist carries, as KEY=DEFAULT. Same
# contract as the survivor list: a key outside its range is silently replaced by the module's own
# fallback, so wc_write_all() restores it from here.
MERCENARY_CONF_DEFAULTS=(
    "Mercenary.Enable=1"
    "Mercenary.MaxMercenaries=2"
    "Mercenary.LevelWindow=2"
    "Mercenary.GainXP=0"
    "Mercenary.DismissGraceSeconds=300"
    "Mercenary.Voice=Talkative: +emote | Quiet: -emote"
    "Mercenary.VoiceKillChancePercent=10"
    "Mercenary.VoiceCooldownSeconds=120"
    "Mercenary.HireFeePercent=100"
    "Mercenary.HireFeeHeldPercent=100"
    "Mercenary.GearFloorPercent=85"
    "Mercenary.GearCapPercent=120"
    "Mercenary.ResupplyFeePercent=100"
    "Mercenary.AffinityEnabled=1"
    "Mercenary.AffinityKillPoints=10"
    "Mercenary.AffinityQuestPoints=25"
    "Mercenary.AffinityStep=100"
    "Mercenary.AffinityGearPercent=5"
    "Mercenary.AffinityMaxSteps=2"
    "Mercenary.OfferedPerPage=12"
    "Mercenary.FeaturedMin=10"
    "Mercenary.FeaturedMax=15"
    "Mercenary.PoolRefreshMinMinutes=40"
    "Mercenary.PoolRefreshMaxMinutes=60"
    "Mercenary.Debug=0"
)

wc_conf_pair() {   # wc_conf_pair CONF_DIR NAME - print the live config file, creating it from NAME.conf.dist once
    local dist="$1/$2.conf.dist" live="$1/$2.conf"
    if [ ! -f "$live" ]; then
        [ -f "$dist" ] || { wc_warn "missing $dist (is the artifact complete?)"; return 1; }
        cp "$dist" "$live"
        printf 'created %s\n' "$live" >&2        # never on stdout: callers capture the path
    fi
    printf '%s' "$live"
}

wc_set_conf() {   # wc_set_conf FILE KEY VALUE - replace the first live "KEY = ..." line, else append
    local file="$1" key="$2" value="$3" tmp
    [ -f "$file" ] || { wc_warn "no such config file: $file"; return 1; }
    tmp="$(mktemp "${file}.XXXXXX")"
    awk -v k="$key" -v v="$value" '
        { line = $0
          if (!done && line !~ /^[[:space:]]*#/ && line ~ /=/) {
              key = line; sub(/[[:space:]]*=.*/, "", key)
              gsub(/^[[:space:]]+|[[:space:]]+$/, "", key)
              if (key == k) { print key " = " v; done = 1; next }
          }
          print
        }
        END { if (!done) print k " = " v }
    ' "$file" > "$tmp"
    cat "$tmp" > "$file"       # same inode, so owner and permissions survive
    rm -f "$tmp"
}

wc_get_conf() {   # wc_get_conf FILE KEY - print the live value (last uncommented definition)
    awk -v want="$2" '
        $0 !~ /^[[:space:]]*#/ && $0 ~ /=/ {
            key = $0; sub(/[[:space:]]*=.*/, "", key)
            gsub(/^[[:space:]]+|[[:space:]]+$/, "", key)
            if (key == want) { val = $0; sub(/^[^=]*=[[:space:]]*/, "", val); found = val }
        }
        END { if (found != "") print found }
    ' "$1"
}

# The value checkers below keep their unprefixed names: scripts/mercenaries/check_mercenaries.py
# reads mercenary_value_ok and MERCENARY_CONF_DEFAULTS out of this file with regexes.

mercenary_value_ok() {   # mercenary_value_ok KEY VALUE - true when VALUE is one mod-mercenaries accepts
    # Mercenary.Enable and Mercenary.Debug are 0|1, MaxMercenaries 0-4 (the gossip page has room for four party
    # rows), LevelWindow 0-10, OfferedPerPage 1-14, the featured count 1-50 each, the pool
    # refresh 1-1440 minutes each, the two fee percentages 0-10000 and 0-1000, and the gear
    # band 25-100 for the floor and 100-300 for the cap.
    local key="$1" val="$2"
    # A voice pool is a profile list, not a number - labels, strategies and `|` separators -
    # so it is settled here, before the numeric guard below can see it. A pool is any
    # non-empty value carrying a `:`; the module skips the profiles it cannot parse.
    if [ "$key" = Mercenary.Voice ]; then
        case "$val" in
            ?*:*) return 0 ;;
            *) return 1 ;;
        esac
    fi
    case "$val" in ''|*[!0-9]*) return 1 ;; esac
    case "$key" in
        Mercenary.Enable|Mercenary.Debug)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        Mercenary.MaxMercenaries)
            [ "$val" -ge 0 ] && [ "$val" -le 4 ] ;;
        Mercenary.LevelWindow)
            [ "$val" -ge 0 ] && [ "$val" -le 10 ] ;;
        Mercenary.GainXP)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        Mercenary.OfferedPerPage)
            [ "$val" -ge 1 ] && [ "$val" -le 14 ] ;;
        Mercenary.HireFeePercent)
            [ "$val" -ge 0 ] && [ "$val" -le 10000 ] ;;
        Mercenary.HireFeeHeldPercent)
            [ "$val" -ge 0 ] && [ "$val" -le 1000 ] ;;
        Mercenary.GearFloorPercent)
            [ "$val" -ge 25 ] && [ "$val" -le 100 ] ;;
        Mercenary.GearCapPercent)
            [ "$val" -ge 100 ] && [ "$val" -le 120 ] ;;
        Mercenary.ResupplyFeePercent)
            [ "$val" -ge 0 ] && [ "$val" -le 10000 ] ;;
        Mercenary.VoiceKillChancePercent)
            [ "$val" -ge 0 ] && [ "$val" -le 100 ] ;;
        Mercenary.VoiceCooldownSeconds)
            [ "$val" -ge 0 ] && [ "$val" -le 3600 ] ;;
        Mercenary.DismissGraceSeconds)
            # MercenaryMgr.cpp:170 clamps it to 0-3600; without this arm the shipped 300 fell to
            # the catch-all, so every install reported a drift it did not have and rewrote 300.
            [ "$val" -ge 0 ] && [ "$val" -le 3600 ] ;;
        Mercenary.AffinityEnabled)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        Mercenary.AffinityKillPoints|Mercenary.AffinityQuestPoints)
            [ "$val" -ge 0 ] && [ "$val" -le 1000 ] ;;
        Mercenary.AffinityStep)
            [ "$val" -ge 1 ] && [ "$val" -le 100000 ] ;;
        Mercenary.AffinityGearPercent)
            [ "$val" -ge 0 ] && [ "$val" -le 100 ] ;;
        Mercenary.AffinityMaxSteps)
            [ "$val" -ge 0 ] && [ "$val" -le 20 ] ;;
        Mercenary.FeaturedMin|Mercenary.FeaturedMax)
            [ "$val" -ge 1 ] && [ "$val" -le 50 ] ;;
        Mercenary.PoolRefreshMinMinutes|Mercenary.PoolRefreshMaxMinutes)
            [ "$val" -ge 1 ] && [ "$val" -le 1440 ] ;;
        *)
            return 1 ;;
    esac
}

survivor_value_ok() {   # survivor_value_ok KEY VALUE - true when VALUE is one the module accepts
    # The ranges are the ones mod-survivor's own conf comments state: the 0|1 switches, a minimum
    # flag level inside the level cap, a container lifetime in days, and a positive template entry.
    local key="$1" val="$2"
    case "$val" in ''|*[!0-9]*) return 1 ;; esac
    case "$key" in
        Survivor.Enable|Survivor.AnnounceDeaths|Survivor.DropEquipped|Survivor.DropBags|\
        Survivor.MarkOnMap|Survivor.ApplyToBots|Survivor.BotRegenOnDeath|Survivor.BotDropContainer)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        Survivor.MinLevelToFlag)
            [ "$val" -ge 1 ] && [ "$val" -le 80 ] ;;
        Survivor.ContainerLifetimeDays)
            [ "$val" -ge 1 ] && [ "$val" -le 365 ] ;;
        Survivor.ContainerEntry)
            [ "$val" -gt 0 ] ;;
        *) return 1 ;;
    esac
}

runeword_value_ok() {   # runeword_value_ok KEY VALUE - true when VALUE is one the module accepts
    # The ranges are the ones mod-runewords's own conf comments state: three 0|1 switches, and a
    # rescan interval from the module's own 200 ms floor up to a minute, so a typo pasted in ms
    # cannot turn the per-tick scan into a busy loop.
    local key="$1" val="$2"
    case "$val" in ''|*[!0-9]*) return 1 ;; esac
    case "$key" in
        Runewords.Enable|Runewords.ApplyWhenDead|Runewords.Announce)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        Runewords.SweepIntervalMs)
            [ "$val" -ge 200 ] && [ "$val" -le 60000 ] ;;
        *) return 1 ;;
    esac
}

creature_affixes_value_ok() {   # creature_affixes_value_ok KEY VALUE - true when VALUE is one the module accepts
    local key="$1" val="$2"
    case "$key" in
        CreatureAffixes.Enable|CreatureAffixes.Debug|CreatureAffixes.Size.OutdoorOnly)
            case "$val" in 0|1) return 0 ;; *) return 1 ;; esac ;;
        CreatureAffixes.PrefixChance|CreatureAffixes.AffixChance|CreatureAffixes.SizeChance)
            case "$val" in ''|*[!0-9.]*) return 1 ;; esac
            awk -v v="$val" 'BEGIN { exit !(v >= 0 && v <= 100) }' ;;
        CreatureAffixes.ModifierChanceMultiplier|CreatureAffixes.DropChancePerModifier)
            case "$val" in ''|*[!0-9.]*) return 1 ;; esac
            awk -v v="$val" 'BEGIN { exit !(v >= 0 && v <= 10) }' ;;
        CreatureAffixes.MaxCombinedInfluence)
            case "$val" in ''|*[!0-9]*) return 1 ;; esac
            [ "$val" -ge 0 ] && [ "$val" -le 20 ] ;;
        CreatureAffixes.Size.TinyMin|CreatureAffixes.Size.TinyMax)
            case "$val" in ''|*[!0-9.]*) return 1 ;; esac
            awk -v v="$val" 'BEGIN { exit !(v >= 0.05 && v <= 1) }' ;;
        CreatureAffixes.Size.GiantMin|CreatureAffixes.Size.GiantMax)
            case "$val" in ''|*[!0-9.]*) return 1 ;; esac
            awk -v v="$val" 'BEGIN { exit !(v >= 1 && v <= 2) }' ;;
        *) return 1 ;;
    esac
}

faction_invasion_value_ok() {   # faction_invasion_value_ok KEY VALUE - true when VALUE is one the module accepts
    local key="$1" val="$2"
    case "$val" in ''|*[!0-9]*) return 1 ;; esac
    case "$key" in
        FactionInvasion.Enable|FactionInvasion.Announce|FactionInvasion.Debug)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        FactionInvasion.ChancePercent)
            [ "$val" -ge 0 ] && [ "$val" -le 100 ] ;;
        FactionInvasion.CheckIntervalSec)
            [ "$val" -ge 1 ] && [ "$val" -le 3600 ] ;;
        FactionInvasion.MinPlayers)
            [ "$val" -ge 1 ] && [ "$val" -le 40 ] ;;
        FactionInvasion.CooldownMinutes)
            [ "$val" -ge 0 ] && [ "$val" -le 1440 ] ;;
        FactionInvasion.DurationMinutes)
            [ "$val" -ge 1 ] && [ "$val" -le 120 ] ;;
        FactionInvasion.ChestEntry|FactionInvasion.GroundCarrierEntry)
            [ "$val" -ge 1 ] && [ "$val" -le 10000000 ] ;;
        FactionInvasion.ChestLifetimeMinutes)
            [ "$val" -ge 1 ] && [ "$val" -le 1440 ] ;;
        FactionInvasion.WinnerGraceMinutes)
            [ "$val" -ge 0 ] && [ "$val" -le 1440 ] ;;
        *) return 1 ;;
    esac
}

dungeon_maps_value_ok() {   # dungeon_maps_value_ok KEY VALUE - true when VALUE is one the module accepts
    local key="$1" val="$2"
    case "$key" in
        DungeonMaps.MapDropNormalChance|DungeonMaps.MapDropEliteChance|DungeonMaps.MapDropBossChance)
            [[ "$val" =~ ^[0-9]+(\.[0-9]+)?$ ]] || return 1
            awk -v v="$val" 'BEGIN { exit !(v >= 0 && v <= 100) }'
            return $? ;;
    esac
    case "$val" in ''|*[!0-9]*) return 1 ;; esac
    case "$key" in
        DungeonMaps.Enable|DungeonMaps.Debug|DungeonMaps.ScalingEnable|DungeonMaps.LootScalingEnable|DungeonMaps.BossSatchelEnable|DungeonMaps.QualityEffectsEnable|DungeonMaps.MapModifiersEnable|DungeonMaps.MapDropEnable|DungeonMaps.CompletionRewardEnable)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        DungeonMaps.ReturnItemEntry|DungeonMaps.ChestEntry)
            [ "$val" -ge 1 ] && [ "$val" -le 10000000 ] ;;
        DungeonMaps.ChestLifetimeSeconds)
            [ "$val" -ge 1 ] && [ "$val" -le 86400 ] ;;
        *) return 1 ;;
    esac
}

hunter_killer_value_ok() {   # hunter_killer_value_ok KEY VALUE - true when VALUE is one the module accepts
    local key="$1" val="$2"
    case "$key" in
        HunterKiller.AccountPrefix|HunterKiller.AccountPassword)
            # Non-empty string values, settled before the numeric guard below.
            if [ -n "$val" ]; then return 0; else return 1; fi ;;
    esac
    case "$val" in ''|*[!0-9]*) return 1 ;; esac
    case "$key" in
        HunterKiller.Enable|HunterKiller.Debug|HunterKiller.VeteranEnable)
            [ "$val" -eq 0 ] || [ "$val" -eq 1 ] ;;
        HunterKiller.CheckIntervalSec)
            [ "$val" -ge 1 ] && [ "$val" -le 3600 ] ;;
        HunterKiller.ChancePercent|HunterKiller.GearVariancePercent)
            [ "$val" -ge 0 ] && [ "$val" -le 100 ] ;;
        HunterKiller.CooldownMinutes)
            [ "$val" -ge 0 ] && [ "$val" -le 1440 ] ;;
        HunterKiller.MaxHunters)
            [ "$val" -ge 1 ] && [ "$val" -le 10 ] ;;
        HunterKiller.MinTargetLevel)
            [ "$val" -ge 0 ] && [ "$val" -le 80 ] ;;
        HunterKiller.LevelOffset)
            [ "$val" -ge 0 ] && [ "$val" -le 5 ] ;;
        HunterKiller.HuntTimeoutMinutes)
            [ "$val" -ge 1 ] && [ "$val" -le 120 ] ;;
        HunterKiller.AccountPoolSize)
            [ "$val" -ge 1 ] && [ "$val" -le 16 ] ;;
        HunterKiller.VeteranStoreChancePercent|HunterKiller.VeteranGearBonusPercent)
            [ "$val" -ge 0 ] && [ "$val" -le 100 ] ;;
        HunterKiller.VeteranMaxRank)
            [ "$val" -ge 1 ] && [ "$val" -le 20 ] ;;
        HunterKiller.VeteranMaxPerTarget)
            [ "$val" -ge 1 ] && [ "$val" -le 10 ] ;;
        *) return 1 ;;
    esac
}

mercenary_append_missing_conf() {   # mercenary_append_missing_conf LIVE DIST - append the shipped keys LIVE lacks
    # The pool keys are lists, not scalars, so they stay out of MERCENARY_CONF_DEFAULTS: the checker
    # asserts that array and the conf agree key for key, and wc_set_conf would overwrite a pool the
    # admin had trimmed. But wc_conf_pair() only copies the .dist when the live conf is missing, so
    # an install made before the pools shipped keeps a conf with no Mercenary.Temperament.* block at
    # all, and MercenaryPersonality::Load then has nothing to roll from. Appending the missing keys
    # is the only repair that leaves every existing value alone. The module looks keys up by name,
    # so the additions can go at the end of a hand-edited file without disturbing it.
    local live="$1" dist="$2" line key added=0 pending
    [ -f "$live" ] && [ -f "$dist" ] || return 0
    pending="$(mktemp)"
    while IFS= read -r line || [ -n "$line" ]; do
        key="${line%%=*}"
        key="${key#"${key%%[![:space:]]*}"}"        # trim leading whitespace
        key="${key%"${key##*[![:space:]]}"}"        # and trailing
        case "$key" in
            Mercenary.Voice) ;;
            Mercenary.VoiceLine.*) ;;
            Mercenary.Temperament.[0-9]*.[0-9]*) ;;
            *) continue ;;                          # comments, blanks and every scalar key
        esac
        # An empty value counts as absent here, unlike for a scalar: a pool is never legitimately
        # empty (the module drops an empty one), and wc_get_conf() prints nothing for it.
        [ -z "$(wc_get_conf "$live" "$key")" ] || continue
        printf '%s\n' "$line" >> "$pending"
        added=$((added + 1))
    done < "$dist"
    if [ "$added" -gt 0 ]; then
        {
            printf '\n# Pool keys this file did not have: appended by the installer, values as shipped.\n'
            cat "$pending"
        } >> "$live"
        wc_ok "mod-mercenaries.conf: appended $added shipped pool keys (voice/temperament/blacklist/variant)"
    fi
    rm -f "$pending"
}

# conf_defaults FILE CHECK LABEL DEFAULT... - hold every scalar key this script knows to its shipped
# value, and keep the repair honest about why it was needed.
#
# A key the file does not have at all is not a bad value: the live conf was written by an older
# install and wc_conf_pair() deliberately never overwrites one, so an upgrade leaves the new keys
# absent. They are appended with the values the shipped .dist carries - which is what the module
# would have used anyway - and reported once, as a count, because ten "restoring the shipped
# default" lines for an upgrade that worked read like ten failures.
#
# A key that is present and out of range is a different matter and stays a warning per key: the
# module silently replaces an unusable value with its own default, so the file and the running
# server disagree until the file is fixed.
conf_defaults() {
    local file=$1 check=$2 label=$3; shift 3
    local default key val added=0 fixed=0
    for default in "$@"; do
        key="${default%%=*}"
        val="$(wc_get_conf "$file" "$key")"
        if [ -z "$val" ]; then
            wc_set_conf "$file" "$key" "${default#*=}"
            added=$((added + 1))
        elif ! "$check" "$key" "$val"; then
            wc_warn "$label: $key is '$val', restoring the shipped default ${default#*=}"
            wc_set_conf "$file" "$key" "${default#*=}"
            fixed=$((fixed + 1))
        fi
    done
    if [ "$added" -gt 0 ]; then
        wc_ok "$label: appended $added key(s) the live file did not have yet, values as shipped"
    fi
    if [ "$fixed" -gt 0 ]; then
        wc_ok "$label: restored $fixed drifted key(s) to their shipped defaults"
    fi
    return 0
}

# wc_write_all - write every conf for the realm. The caller sets, before calling:
#   WC_CONF_DIR   <root>/etc, where the .conf/.conf.dist files live (required)
#   WC_ROOT       <root>, for LogsDir and the log directory (required)
#   WC_SRC_DIR    the source checkout worldserver points SourceDirectory at
#   WC_DATA_DIR   the client data directory (default <root>/data)
#   WC_MYSQL_EXEC the mysql client the server runs SQL with
#   WC_DB_USER    / WC_DB_PASS   credentials in the three *DatabaseInfo strings
#   WC_BOTS       playerbots population (Min and Max)
#   WC_BOT_TICK_MS Playerbots.RandomBotUpdateInterval: how often the random-bot manager runs, and
#                   therefore what a large population costs in CPU. Unset leaves the dist value.
#   WC_HORDE_RATIO  percentage of random bots on the Horde side; Alliance is 100 minus it. Empty
#                   leaves the pair alone, which is what the Thor's set-ratio.sh relies on.
#   WC_BIND_IP    the worldserver/authserver bind address
#   WC_NEAR_BOTS, WC_NEAR_MIN_DISTANCE, WC_NEAR_VISIT_MIN, WC_NEAR_VISIT_MAX,
#   WC_NEAR_AWAY_MIN, WC_NEAR_AWAY_MAX  the playerbots near-player window
# It prints the same status lines the installer has always printed, and returns non-zero only on a
# real failure: a missing module conf is a warning, because an artifact built without that module is
# still a usable realm.
wc_write_all() {
    local ws as pb cg hc ei sv rw ca pw horde
    [ -n "${WC_DATA_DIR:-}" ] || WC_DATA_DIR="$WC_ROOT/data"
    # The database is local to the install on the Thor and on Windows, but a container reaches it
    # through the compose network, so the host and port are inputs like the credentials are.
    [ -n "${WC_DB_HOST:-}" ] || WC_DB_HOST=127.0.0.1
    [ -n "${WC_DB_PORT:-}" ] || WC_DB_PORT=3306

    ws="$(wc_conf_pair "$WC_CONF_DIR" worldserver)" || return 1
    as="$(wc_conf_pair "$WC_CONF_DIR" authserver)" || return 1
    wc_set_conf "$ws" DataDir                "\"$WC_DATA_DIR\""
    wc_set_conf "$ws" LogsDir                "\"$WC_ROOT/logs\""
    wc_set_conf "$ws" SourceDirectory        "\"$WC_SRC_DIR\""
    wc_set_conf "$ws" MySQLExecutable        "\"$WC_MYSQL_EXEC\""
    wc_set_conf "$ws" BindIP                 "\"$WC_BIND_IP\""
    wc_set_conf "$ws" WorldServerPort        8085
    # The realm is started headless by run.sh; the CLI prompt is readline, and at end of input it
    # reprints "AC>" in a loop. GM commands go in-game. Set 1 and start under tmux to get it back.
    wc_set_conf "$ws" Console.Enable         0
    wc_set_conf "$ws" Updates.EnableDatabases 7
    wc_set_conf "$ws" Updates.AutoSetup      1
    wc_set_conf "$ws" PlayerLimit            1000
    # Travel is dead time on a handheld. 2 = instant flight, but each flight master keeps a toggle so
    # the player can still fly normally; 1 = every taxi node known from login; 50.0 = the top of the
    # core's flight-speed clamp (values above 50 are rejected and fall back to the 32 default).
    wc_set_conf "$ws" InstantFlightPaths     2
    wc_set_conf "$ws" AllFlightPaths         1
    wc_set_conf "$ws" TaxiFlightSpeed        50.0
    wc_set_conf "$ws" LoginDatabaseInfo      "\"$WC_DB_HOST;$WC_DB_PORT;$WC_DB_USER;$WC_DB_PASS;acore_auth\""
    wc_set_conf "$ws" WorldDatabaseInfo      "\"$WC_DB_HOST;$WC_DB_PORT;$WC_DB_USER;$WC_DB_PASS;acore_world\""
    wc_set_conf "$ws" CharacterDatabaseInfo  "\"$WC_DB_HOST;$WC_DB_PORT;$WC_DB_USER;$WC_DB_PASS;acore_characters\""
    wc_log "worldserver.conf: InstantFlightPaths=$(wc_get_conf "$ws" InstantFlightPaths) AllFlightPaths=$(wc_get_conf "$ws" AllFlightPaths) TaxiFlightSpeed=$(wc_get_conf "$ws" TaxiFlightSpeed)"
    wc_set_conf "$as" LogsDir                "\"$WC_ROOT/logs\""
    wc_set_conf "$as" SourceDirectory        "\"$WC_SRC_DIR\""
    wc_set_conf "$as" MySQLExecutable        "\"$WC_MYSQL_EXEC\""
    wc_set_conf "$as" BindIP                 "\"$WC_BIND_IP\""
    wc_set_conf "$as" RealmServerPort        3724
    wc_set_conf "$as" Updates.EnableDatabases 1
    wc_set_conf "$as" Updates.AutoSetup      1
    wc_set_conf "$as" LoginDatabaseInfo      "\"$WC_DB_HOST;$WC_DB_PORT;$WC_DB_USER;$WC_DB_PASS;acore_auth\""

    if [ -f "$WC_CONF_DIR/modules/playerbots.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/playerbots.conf" ]; then
        pb="$(wc_conf_pair "$WC_CONF_DIR" modules/playerbots)"
        wc_set_conf "$pb" Playerbots.Enabled              1
        wc_set_conf "$pb" Playerbots.RandomBotAutologin    1
        wc_set_conf "$pb" Playerbots.MinRandomBots         "$WC_BOTS"
        wc_set_conf "$pb" Playerbots.MaxRandomBots         "$WC_BOTS"
        # The manager's tick: every pass walks the whole population, so this is the knob that
        # decides what N bots cost. 20 ms is the dist value and what the Thor runs; 500 bots at
        # 20 ms saturates a core on its own.
        if [ -n "${WC_BOT_TICK_MS:-}" ]; then
            case "${WC_BOT_TICK_MS}" in
                ''|*[!0-9]*) wc_warn "WC_BOT_TICK_MS must be a number of milliseconds, got '${WC_BOT_TICK_MS}'" ;;
                *) wc_set_conf "$pb" Playerbots.RandomBotUpdateInterval "$WC_BOT_TICK_MS" ;;
            esac
        fi
        # Faction split. Alliance is the remainder, so the pair always sums to 100 - the same rule
        # the Thor's set-ratio.sh applies, kept here so a container render and a device render
        # cannot disagree. WC_HORDE_RATIO is unset on the Thor, where set-ratio.sh owns the pair, so
        # the reference must stay nounset-safe: thor-install.sh runs under `set -u` and never defines
        # it. Unset (or empty) leaves whatever the file already holds.
        if [ -n "${WC_HORDE_RATIO:-}" ]; then
            # 10# so a leading zero stays decimal - 010 is ten, and 08 is eight rather than a bash
            # "value too great for base" abort in the middle of the render - and the digit test plus
            # the three-character bound keep a long or non-numeric value out of the arithmetic.
            case "${WC_HORDE_RATIO}" in
            *[!0-9]* | ????*) horde=-1 ;;
            *) horde=$((10#${WC_HORDE_RATIO})) ;;
            esac
            if [ "$horde" -lt 0 ] || [ "$horde" -gt 100 ]; then
                wc_warn "WC_HORDE_RATIO must be a percentage 0-100, got '${WC_HORDE_RATIO}'"
                return 1
            fi
            wc_set_conf "$pb" Playerbots.RandomBotHordeRatio    "$horde"
            wc_set_conf "$pb" Playerbots.RandomBotAllianceRatio "$((100 - horde))"
        fi
        # Solo-friendly default: keep the bot population level-appropriate for, and inside the zone
        # of, real players instead of spreading it over the whole world. The keys are ignored by an
        # unpatched playerbots build, so an older artifact still starts normally.
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayers              1
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersLevelRange    3
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersFollowInterval 120
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersMinDistance   "$WC_NEAR_MIN_DISTANCE"
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersSameFaction   1
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersMaxPerPlayer  "$WC_NEAR_BOTS"
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersZoneTraffic   1
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersZoneVisitMinTime "$WC_NEAR_VISIT_MIN"
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersZoneVisitMaxTime "$WC_NEAR_VISIT_MAX"
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersZoneAwayMinTime  "$WC_NEAR_AWAY_MIN"
        wc_set_conf "$pb" Playerbots.RandomBotNearPlayersZoneAwayMaxTime  "$WC_NEAR_AWAY_MAX"
        # The twin-ring keys are gone: bots stay in the player's zone instead of being placed in
        # rings around the player. Left in an older config they would look like they still do
        # something, so they are dropped here.
        sed -i -E '/^[[:space:]]*Playerbots\.RandomBotNearPlayers(Radius|InnerCount|OuterRadius|ZoneCount)[[:space:]]*=/d' "$pb"
        # Mercenary system (mod-mercenaries). The innkeeper picker is the only doorway to a pool mercenary, so
        # addclass stays a GM command; the pool is widened to fifteen accounts (about 150
        # characters across both teams and every class) because the picker shows a random 10-15
        # of them per visit, so a small pool would repeat; and mercenaries pass on every roll and leave
        # free-for-all corpses alone, so the loot-bag economy stays the player's.
        wc_set_conf "$pb" Playerbots.AddClassCommand         0
        wc_set_conf "$pb" Playerbots.AddClassAccountPoolSize 15
        wc_set_conf "$pb" Playerbots.LootNeedRollLevel       0
        wc_set_conf "$pb" Playerbots.LootGreedRollLevel      0
        wc_set_conf "$pb" Playerbots.FreeMethodLoot          0
        wc_set_conf "$pb" Playerbots.KeepAltsInGroup         1
        wc_set_conf "$pb" Playerbots.SummonWhenGroup         1
        wc_set_conf "$pb" PlayerbotsDatabaseInfo           "\"$WC_DB_HOST;$WC_DB_PORT;$WC_DB_USER;$WC_DB_PASS;acore_playerbots\""
        wc_set_conf "$pb" Playerbots.Updates.EnableDatabases 1
        wc_log "playerbots.conf: enabled=$(wc_get_conf "$pb" Playerbots.Enabled) bots=$(wc_get_conf "$pb" Playerbots.MaxRandomBots)"
    else
        wc_warn "no $WC_CONF_DIR/modules/playerbots.conf.dist - the artifact was built without the module, bots will not load"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-creature-gear.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-creature-gear.conf" ]; then
        cg="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-creature-gear)"
        # The shipped .dist already holds the intended values, so nothing is rewritten here unless
        # a key drifted; the four keys below are what makes all three halves of the module active.
        local cg_key cg_val
        for cg_key in CreatureGear.Enable CreatureGear.Drop.Enable \
                      CreatureGear.Appearance.Enable CreatureGear.Weapons.RerollOnRespawn; do
            cg_val="$(wc_get_conf "$cg" "$cg_key")"
            if [ "$cg_val" != "1" ]; then
                wc_warn "mod-creature-gear.conf: $cg_key is '$cg_val', restoring the shipped default 1"
                wc_set_conf "$cg" "$cg_key" 1
            fi
        done
        wc_log "mod-creature-gear.conf: Enable=$(wc_get_conf "$cg" CreatureGear.Enable) Drop.Enable=$(wc_get_conf "$cg" CreatureGear.Drop.Enable) Appearance.Enable=$(wc_get_conf "$cg" CreatureGear.Appearance.Enable) Weapons.RerollOnRespawn=$(wc_get_conf "$cg" CreatureGear.Weapons.RerollOnRespawn)"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-creature-gear.conf.dist - the artifact was built without the module, creatures keep their stock gear"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod_hardcore.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod_hardcore.conf" ]; then
        hc="$(wc_conf_pair "$WC_CONF_DIR" modules/mod_hardcore)"
        local hc_policy
        hc_policy="$(wc_get_conf "$hc" Hardcore.DeathPolicy)"
        case "$hc_policy" in
            ghost|archive|delete) ;;
            *)
                # The module itself falls back to ghost; make the file say so too.
                if [ -n "$hc_policy" ]; then
                    wc_warn "mod_hardcore.conf: unknown DeathPolicy '$hc_policy', restoring the shipped default ghost"
                fi
                wc_set_conf "$hc" Hardcore.DeathPolicy ghost
                hc_policy=ghost
                ;;
        esac
        wc_log "mod_hardcore.conf: Enable=$(wc_get_conf "$hc" Hardcore.Enable) DeathPolicy=$hc_policy"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod_hardcore.conf.dist - the artifact was built without the module, hardcore is unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-survivor.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-survivor.conf" ]; then
        sv="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-survivor)"
        # The shipped .dist already holds these values; each one is still read back, because a key
        # the module cannot use is silently replaced by the module's own default and a container on
        # the wrong gameobject entry simply never appears. Only a value outside its range is
        # rewritten - a deliberate 0 (ruleset off, no map marker, no bot re-roll) is left alone.
        conf_defaults "$sv" survivor_value_ok mod-survivor.conf "${SURVIVOR_CONF_DEFAULTS[@]}"
        wc_log "mod-survivor.conf: Enable=$(wc_get_conf "$sv" Survivor.Enable) MinLevelToFlag=$(wc_get_conf "$sv" Survivor.MinLevelToFlag) DropEquipped=$(wc_get_conf "$sv" Survivor.DropEquipped) DropBags=$(wc_get_conf "$sv" Survivor.DropBags) ApplyToBots=$(wc_get_conf "$sv" Survivor.ApplyToBots)"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-survivor.conf.dist - the artifact was built without the module, survivor mode is unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-runewords.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-runewords.conf" ]; then
        rw="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-runewords)"
        # The shipped .dist already holds these values; each one is still read back, because a key
        # the module cannot use is silently replaced by the module's own default - a sweep interval
        # below the floor is raised to it, and a switch that is not 0|1 leaves the feature where it
        # was. Only a value outside its range is rewritten, so a deliberate Enable=0 survives.
        conf_defaults "$rw" runeword_value_ok mod-runewords.conf "${RUNEWORD_CONF_DEFAULTS[@]}"
        wc_log "mod-runewords.conf: Enable=$(wc_get_conf "$rw" Runewords.Enable) SweepIntervalMs=$(wc_get_conf "$rw" Runewords.SweepIntervalMs) ApplyWhenDead=$(wc_get_conf "$rw" Runewords.ApplyWhenDead) Announce=$(wc_get_conf "$rw" Runewords.Announce)"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-runewords.conf.dist - the artifact was built without the module, runewords are unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-creature-affixes.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-creature-affixes.conf" ]; then
        ca="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-creature-affixes)"
        conf_defaults "$ca" creature_affixes_value_ok mod-creature-affixes.conf "${CREATURE_AFFIXES_CONF_DEFAULTS[@]}"
        wc_log "mod-creature-affixes.conf: Enable=$(wc_get_conf "$ca" CreatureAffixes.Enable) Prefix=$(wc_get_conf "$ca" CreatureAffixes.PrefixChance)% Affix=$(wc_get_conf "$ca" CreatureAffixes.AffixChance)% Size=$(wc_get_conf "$ca" CreatureAffixes.SizeChance)%"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-creature-affixes.conf.dist - the artifact was built without the module, creature affixes are unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-faction-invasion.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-faction-invasion.conf" ]; then
        fvi="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-faction-invasion)"
        # The shipped .dist already holds these values; each is read back because a key the module
        # cannot use is silently replaced by its own fallback. Only an out-of-range value is
        # rewritten, so a deliberate ChancePercent=0 (random starts off) survives a repair.
        conf_defaults "$fvi" faction_invasion_value_ok mod-faction-invasion.conf "${FACTION_INVASION_CONF_DEFAULTS[@]}"
        wc_log "mod-faction-invasion.conf: Enable=$(wc_get_conf "$fvi" FactionInvasion.Enable) Chance=$(wc_get_conf "$fvi" FactionInvasion.ChancePercent)% Duration=$(wc_get_conf "$fvi" FactionInvasion.DurationMinutes)m Cooldown=$(wc_get_conf "$fvi" FactionInvasion.CooldownMinutes)m"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-faction-invasion.conf.dist - the artifact was built without the module, faction invasions are unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-dungeon-maps.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-dungeon-maps.conf" ]; then
        dm="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-dungeon-maps)"
        conf_defaults "$dm" dungeon_maps_value_ok mod-dungeon-maps.conf "${DUNGEON_MAPS_CONF_DEFAULTS[@]}"
        wc_log "mod-dungeon-maps.conf: Enable=$(wc_get_conf "$dm" DungeonMaps.Enable) ReturnItem=$(wc_get_conf "$dm" DungeonMaps.ReturnItemEntry) Scaling=$(wc_get_conf "$dm" DungeonMaps.ScalingEnable) Loot=$(wc_get_conf "$dm" DungeonMaps.LootScalingEnable) Satchel=$(wc_get_conf "$dm" DungeonMaps.BossSatchelEnable) Modifiers=$(wc_get_conf "$dm" DungeonMaps.MapModifiersEnable)"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-dungeon-maps.conf.dist - the artifact was built without the module, dungeon maps are unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-hunter-killer.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-hunter-killer.conf" ]; then
        hk="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-hunter-killer)"
        conf_defaults "$hk" hunter_killer_value_ok mod-hunter-killer.conf "${HUNTER_KILLER_CONF_DEFAULTS[@]}"
        wc_log "mod-hunter-killer.conf: Enable=$(wc_get_conf "$hk" HunterKiller.Enable) Chance=$(wc_get_conf "$hk" HunterKiller.ChancePercent)% MaxHunters=$(wc_get_conf "$hk" HunterKiller.MaxHunters) AccountPool=$(wc_get_conf "$hk" HunterKiller.AccountPoolSize)"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-hunter-killer.conf.dist - the artifact was built without the module, hunter killer is unavailable"
    fi
    if [ -f "$WC_CONF_DIR/modules/mod-mercenaries.conf.dist" ] || [ -f "$WC_CONF_DIR/modules/mod-mercenaries.conf" ]; then
        pw="$(wc_conf_pair "$WC_CONF_DIR" modules/mod-mercenaries)"
        # The shipped .dist already holds these values; each is read back because a key the module
        # cannot use is silently replaced by its own default. Only a value outside its range is
        # rewritten, so a deliberate Mercenary.Enable=0 (picker off) survives a repair. A key that no
        # longer exists is dropped: the obelisk gameobject is gone, and a leftover entry would
        # look like it still selected something.
        sed -i -E '/^[[:space:]]*Mercenary\.ObeliskEntry[[:space:]]*=/d' "$pw"
        # Same for the spellbook restriction: the blacklist and variant blocks and their two scalars
        # are no longer read by the module, so a conf written before the removal would keep a page of
        # blocks that do nothing. Only the live file is edited - the .dist is the shipped one.
        sed -i -E '/^[[:space:]]*Mercenary\.(Blacklist|Variant)\.[0-9]+\.[0-9]+[[:space:]]*=/d; /^[[:space:]]*Mercenary\.VariantWithhold(Min|Max)[[:space:]]*=/d' "$pw"
        conf_defaults "$pw" mercenary_value_ok mod-mercenaries.conf "${MERCENARY_CONF_DEFAULTS[@]}"
        mercenary_append_missing_conf "$pw" "$WC_CONF_DIR/modules/mod-mercenaries.conf.dist"
        # The module was mod-pawn before it was mod-mercenaries and its conf file is renamed with it.
        # The core loads every modules/*.conf, so a leftover mod-pawn.conf keeps being read while
        # nothing looks at its Pawn.* keys; it goes now that the new file is written. run_checks
        # reports and fixes the same thing for an install that never reaches this function.
        rm -f "$WC_CONF_DIR/modules/mod-pawn.conf" "$WC_CONF_DIR/modules/mod-pawn.conf.dist"
        wc_log "mod-mercenaries.conf: Enable=$(wc_get_conf "$pw" Mercenary.Enable) MaxMercenaries=$(wc_get_conf "$pw" Mercenary.MaxMercenaries) LevelWindow=$(wc_get_conf "$pw" Mercenary.LevelWindow) Featured=$(wc_get_conf "$pw" Mercenary.FeaturedMin)-$(wc_get_conf "$pw" Mercenary.FeaturedMax) Refresh=$(wc_get_conf "$pw" Mercenary.PoolRefreshMinMinutes)-$(wc_get_conf "$pw" Mercenary.PoolRefreshMaxMinutes)min Fee=$(wc_get_conf "$pw" Mercenary.HireFeePercent)%+$(wc_get_conf "$pw" Mercenary.HireFeeHeldPercent)% Gear=$(wc_get_conf "$pw" Mercenary.GearFloorPercent)-$(wc_get_conf "$pw" Mercenary.GearCapPercent)%"
    else
        wc_warn "no $WC_CONF_DIR/modules/mod-mercenaries.conf.dist - the artifact was built without the module, the innkeeper picker is unavailable"
    fi
    wc_log "worldserver.conf: DataDir=$(wc_get_conf "$ws" DataDir) BindIP=$(wc_get_conf "$ws" BindIP)"
}
