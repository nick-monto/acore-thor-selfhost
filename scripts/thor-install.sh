#!/usr/bin/env bash
#
# thor-install.sh - install, repair, inspect and remove the AzerothCore + mod-playerbots
#                   server for an AYN Thor (Snapdragon 8 Gen 2, Android/Termux, aarch64).
#
# Run it inside Termux as a normal user:
#
#     bash thor-install.sh                 # install (see below)
#     bash thor-install.sh --check         # report what install would do; change nothing
#     bash thor-install.sh --status        # inspect an existing install (exit 1 if broken)
#     bash thor-install.sh --repair        # fix what it can, then re-check
#     bash thor-install.sh --uninstall     # stop, optionally dump the database, remove
#
# Everything is encapsulated: the rootfs is a plain directory, and every file this script
# creates outside it is listed in a manifest, so removal is exact rather than "grep and hope".
#
#   <TERMUX_PREFIX>/var/lib/proot-distro/...   the Unix side (--purge-rootfs). proot-distro keeps that
#                                              filesystem either in containers/ubuntu/rootfs or, on
#                                              older installations, in installed-rootfs/ubuntu, so the
#                                              script probes for it - see THOR_ROOTFS_DIR below
#     /opt/acore           server: bin etc data src logs db run .thor-state   <- --root
#     /opt/thor            this script's copy
#   $HOME/.thor-wow        host state + manifest + database dumps
#   $HOME/start-wow-server.sh, stop-wow-server.sh
#
# MySQL's data directory lives in <root>/db and its socket in <root>/run, so a removal does
# not leave a database behind in /var/lib/mysql.
#
# Description of every step: ../docs/RUNBOOK.md.  Pinned versions: ../pins.toml.
#
# Flags:
#   --check                 report what would happen; change nothing
#   --status                inspect the install and exit non-zero if it needs repair
#   --repair                check every component and fix what is broken
#   --uninstall             remove the install (dumps the database with --keep-db)
#   --purge-rootfs          with --uninstall: also remove the whole Ubuntu rootfs
#   --keep-db               with --uninstall: dump the databases before removing
#   --from-source           build the server in the rootfs instead of downloading the artifact
#   --force                 re-download / overwrite existing server files
#   --bots N                random bots to enable (default 50)
#   --db-user NAME          MySQL user                (default acore)
#   --db-pass PASS          MySQL password            (default: generated)
#   --account NAME          GM account                (default admin)
#   --account-pass PASS     GM password               (default: password)
#   --lan-ip IP             bind to the LAN and point the realm at IP (default: loopback only)
#   --root DIR              install root in the rootfs (default /opt/acore)
#   --release-url URL       prebuilt linux/arm64 tarball
#   --github-token TOKEN    token for a private repository (or set THOR_GH_TOKEN); also used
#                           to fetch the server artifact and the script itself when private
#   --data-zip URL|PATH|none  client data (dbc/maps/vmaps/mmaps)
#   --client-data [DIR]     the client's Data directory, where the custom-item Item.dbc patch archive
#                           is written (default: the installer asks for the client folder when it starts;
#                           "none" skips that half, and the answer is remembered). With no value it
#                           asks again - the same numbered list - and records the answer.
#   --boot-timeout SECS     first-boot wait for "World initialized" (default 1800)
#   THOR_ROOTFS_DIR DIR     the rootfs directory, if proot-distro stores it somewhere this script
#                           does not probe - a wrong rootfs puts the script's copy where the guest
#                           cannot see it
#   -h, --help              this text
#
# Note: the install root is $ROOT, not $PREFIX, because Termux already uses $PREFIX.
#
set -euo pipefail

SCRIPT_VERSION="3"
CORE_REPO="https://github.com/mod-playerbots/azerothcore-wotlk"
CORE_COMMIT="8a4e76eac8c4ccebf547113afe7b51d6c3e91641"
PB_REPO="https://github.com/mod-playerbots/mod-playerbots"
PB_COMMIT="d750b4b3a50effdf22bedc8032f0e8e5f7cb8091"
# mod-creature-gear, mod-hardcore, mod-survivor, mod-mercenaries, mod-runewords,
# mod-creature-affixes, mod-faction-invasion, mod-dungeon-maps and mod-hunter-killer live in
# *this* repository
# (modules/), not in repositories of their own, so
# --from-source has to fetch this one's tarball as well when the script is installed from a copy of
# the repo. --github-token (THOR_GH_TOKEN) is what makes that work while private.
SELF_REPO="nick-monto/acore-thor-selfhost"
# A branch is a moving pointer: the python files this script runs, and the tarball it extracts the
# modules and the SQL from, are whatever that branch holds at that moment. A commit is content
# addressed, so SELF_REF is resolved to one on the first fetch and recorded in the state; a --repair
# then fetches from the recorded commit. Setting SELF_REF yourself asks for that ref, so it is
# resolved again.
SELF_REF_GIVEN=0
[ -n "${SELF_REF:-}" ] && SELF_REF_GIVEN=1
SELF_REF="${SELF_REF:-main}"
SELF_REF_SHA="${SELF_REF_SHA:-}"   # recorded in state.env; the commit this install is pinned to
FETCH_REF=""                        # set by resolve_self_ref: what every download below uses
RELEASE_URL="${THOR_RELEASE_URL:-https://github.com/nick-monto/acore-thor-selfhost/releases/latest/download/acore-server-arm64.tar.zst}"
GH_TOKEN_OPT="${THOR_GH_TOKEN:-}"
DATA_URL="https://github.com/wowgaming/client-data/releases/download/v20.0/data.zip"
DATA_SHA256="a3d4df635ae6c2c8f08052c32a79e0f806955150ad36b014a823dd08a32a4610"
ROOT_DEFAULT="/opt/acore"
ROOTFS_NAME="ubuntu"
TERMUX_PREFIX="${TERMUX_PREFIX:-/data/data/com.termux/files/usr}"
POLICY_RC_D="${POLICY_RC_D:-/usr/sbin/policy-rc.d}"     # overridable for tests
HOST_STATE="${THOR_HOST_STATE:-$HOME/.thor-wow}"        # overridable for tests
# Shared storage, where a 3.3.5a client can live: Termux's own $EXTERNAL_STORAGE and its two usual
# aliases (the same place on nearly every device, so they are deduplicated before scanning).
read -r -a STORAGE_ROOTS <<< "${THOR_STORAGE_ROOTS:-${EXTERNAL_STORAGE:-/storage/emulated/0} /storage/emulated/0 /sdcard}"
DB_PROBE_TIMEOUT="${DB_PROBE_TIMEOUT:-30}"              # seconds a write probe may take (tests shorten it)

ROOT="$ROOT_DEFAULT"
BOTS=50
# Horde share of the randombot accounts, as last set through the start script's --horde-ratio (or the
# installer's own value). Empty on installs that never used it, so nothing is compared or rewritten.
HORDE_RATIO=""
# Solo default: only a handful of the random bots stay in the real player's zone; the rest keep the
# normal world-wide distribution, so the total population is unchanged without crowding the player.
# The zone group also churns: bots visit for 15-40 minutes, then leave for 4-10 and come back.
NEAR_BOTS=20
NEAR_MIN_DISTANCE=100.0
NEAR_VISIT_MIN=900
NEAR_VISIT_MAX=2400
NEAR_AWAY_MIN=240
NEAR_AWAY_MAX=600
DB_USER="acore"
DB_PASS=""
ACCOUNT="admin"
ACCOUNT_PASS=""
LAN_IP=""
DATA_SRC="$DATA_URL"
CLIENT_DATA=""
CLIENT_PICK=0          # bare --client-data: ask again instead of reusing the pointer
BOOT_TIMEOUT=1800
MODE="host"            # host | inside
ACTION="install"       # install | repair | uninstall | status
CHECK=0
FROM_SOURCE=0
FORCE=0
KEEP_DB=0
PURGE_ROOTFS=0

BIN_DIR=""
CONF_DIR=""
DATA_DIR=""
SRC_DIR=""
ARTIFACT_SHA=""
PROBLEMS=0
FIXES=0
FIRST_BOOT_OK=1

ORIGINAL_ARGS=("$@")
SCRIPT_PATH="$(readlink -f "${BASH_SOURCE[0]:-$0}")"

# ---------------------------------------------------------------- output helpers

log()  { printf '%s\n' "$*"; }
step() { printf '\n=== %s\n' "$*"; }
warn() { printf 'warning: %s\n' "$*" >&2; }
die()  { printf 'error: %s\n' "$*" >&2; exit 1; }
have() { command -v "$1" >/dev/null 2>&1; }
note() { if [ "$CHECK" = 1 ]; then printf '  would: %s\n' "$*"; else "$@"; fi; }
ok()   { printf 'ok    %s\n' "$*"; }
bad()  { printf 'FAIL  %s\n' "$*"; PROBLEMS=$((PROBLEMS + 1)); }

usage() { awk 'NR > 2 { if ($0 !~ /^#/) exit; sub(/^# ?/, ""); print }' "$SCRIPT_PATH"; }

# ---------------------------------------------------------------- conf-writing library

# scripts/write-confs.sh holds every conf key this realm writes, and it is what the Docker entrypoint
# uses too, so the two cannot drift apart. It sits beside this script in the repository. A release
# installer is a single-file copy and does not carry it; that copy is not a fallback, so nothing here
# re-implements the confs. --check returns before any conf is written and --status reports what it
# can without the library (one warning), but an install needs it: fetching the release tarball
# instead of the repository does not give you the newer confs.
CONF_LIB="$(dirname "$(readlink -f "${BASH_SOURCE[0]:-$0}")")/write-confs.sh"
CONF_LIB_LOADED=0
CONF_LIB_WARNED=0

load_conf_lib() {   # load_conf_lib [soft] - source it; soft=1 warns and returns 1 instead of dying
    if [ "$CONF_LIB_LOADED" = 1 ]; then return 0; fi
    if [ -f "$CONF_LIB" ]; then
        # shellcheck source=write-confs.sh
        . "$CONF_LIB" || die "could not source $CONF_LIB"
        CONF_LIB_LOADED=1
        return 0
    fi
    if [ "${1:-0}" = 1 ]; then
        if [ "$CONF_LIB_WARNED" = 0 ]; then
            CONF_LIB_WARNED=1
            warn "no $CONF_LIB - the confs this install writes live there and cannot be checked or rewritten without it"
        fi
        return 1
    fi
    die "missing $CONF_LIB: this copy of the installer is incomplete. Fetch the repository copy (scripts/thor-install.sh together with scripts/write-confs.sh) and run that - the release archive is not enough."
}

# ---------------------------------------------------------------- args

parse_args() {
    while [ $# -gt 0 ]; do
        case "$1" in
            --check)        CHECK=1 ;;
            --status)       ACTION="status" ;;
            --repair)       ACTION="repair" ;;
            --uninstall)    ACTION="uninstall" ;;
            --install)      ACTION="install" ;;
            --purge-rootfs) PURGE_ROOTFS=1 ;;
            --keep-db)      KEEP_DB=1 ;;
            --from-source)  FROM_SOURCE=1 ;;
            --force)        FORCE=1 ;;
            --inside)       MODE="inside" ;;
            --bots)         BOTS="${2:?--bots needs a value}"; shift ;;
            --db-user)      DB_USER="${2:?}"; shift ;;
            --db-pass)      DB_PASS="${2:?}"; shift ;;
            --account)      ACCOUNT="${2:?}"; shift ;;
            --account-pass) ACCOUNT_PASS="${2:?}"; shift ;;
            --lan-ip)       LAN_IP="${2:?}"; shift ;;
            --root)         ROOT="${2:?}"; shift ;;
            --release-url)  RELEASE_URL="${2:?}"; shift ;;
            --github-token) GH_TOKEN_OPT="${2:?}"; shift ;;
            --data-zip)     DATA_SRC="${2:?}"; shift ;;
            --client-data)  case "${2:-}" in
                                ''|--*) CLIENT_PICK=1 ;;
                                *)      CLIENT_DATA="$2"; shift ;;
                            esac ;;
            --boot-timeout) BOOT_TIMEOUT="${2:?}"; shift ;;
            -h|--help)      usage; exit 0 ;;
            *)              die "unknown argument: $1 (try --help)" ;;
        esac
        shift
    done
    case "$BOTS" in ''|*[!0-9]*) die "--bots must be a number" ;; esac
    case "$BOOT_TIMEOUT" in ''|*[!0-9]*) die "--boot-timeout must be a number" ;; esac
    case "$ROOT" in /*) ;; *) die "--root must be an absolute path" ;; esac
    case "$ROOT" in /|/opt|/usr|/home|/etc|/var) die "--root must be a private directory, not $ROOT" ;; esac
    valid_ref "$SELF_REF" || die "SELF_REF must be a git ref - letters, digits, dot, dash and slash, with no empty, '.' or '..' component (got '$SELF_REF')"
    refresh_paths
}

# ---------------------------------------------------------------- generic helpers

random_password() {
    # head closes this pipe after 16 bytes, so tr dies of SIGPIPE with 141 - and under pipefail that
    # 141 is the substitution's status, which fails the assignment and, with set -e, ends the script
    # with no output whatsoever. "The install exits at Databases and user" was this: generating the
    # passwords is the first thing create_schema does after printing its header.
    ( set +o pipefail; LC_ALL=C tr -dc 'A-Za-z0-9' < /dev/urandom | head -c 16 )
}

# The credentials the install uses when none were given. Called from main() rather than from
# create_schema(), because a resumed install skips that step and first_boot still needs the GM
# password to create the account. The database user gets a generated password (it is only ever
# read by the servers); the GM account defaults to password so the client login is predictable.
default_credentials() {
    if [ -z "$DB_PASS" ]; then DB_PASS="$(random_password)"; fi
    if [ -z "$ACCOUNT_PASS" ]; then ACCOUNT_PASS="password"; fi
}

sha256_file() { sha256sum "$1" | awk '{print $1}'; }

is_commit() {   # is_commit TEXT - true when TEXT is a full git commit id
    printf '%s' "$1" | grep -Eq '^[0-9a-f]{40}$'
}

short_commit() { printf '%s' "$1" | cut -c1-12; }

# A name git would accept as a branch or tag, or a full commit id. Every fetch below interpolates
# SELF_REF into a URL and curl removes dot segments from a path, so `../..` in the ref does not climb
# out of the repository at fetch time - it resolves to *another* repository on the same host, whose
# tarball, entrypoint.sh and sql are then fetched, extracted and run. The ref is therefore checked
# as the URL path component it becomes: no empty, `.` or `..` component, no leading dash, no `.lock`
# suffix, and only the characters git allows there.
valid_ref() {
    local ref="$1" part
    [ -n "$ref" ] || return 1
    is_commit "$ref" && return 0
    case "$ref" in
        -* | */ | /* | *//* | *..* | *.lock | *.) return 1 ;;
    esac
    case "$ref" in
        *[!A-Za-z0-9._/-]*) return 1 ;;
    esac
    local IFS=/
    for part in $ref; do
        case "$part" in '' | . | ..) return 1 ;; esac
    done
    return 0
}

# The hosts a GitHub token may be sent to. Anything else - --release-url, THOR_RELEASE_URL, a
# mirror - gets the request without it: the token exists for the private repository, and a URL the
# operator names is not the repository.
GH_TOKEN_HOSTS="github.com api.github.com raw.githubusercontent.com codeload.github.com objects.githubusercontent.com"

url_host() {   # url_host URL - the host of an http(s) URL, lowercased, without userinfo or port
    local url="$1"
    case "$url" in *://*) ;; *) return 0 ;; esac
    url="${url#*://}"
    url="${url%%/*}"
    url="${url##*@}"
    url="${url%%:*}"
    printf '%s' "$url" | tr 'A-Z' 'a-z'
}

resolve_self_ref() {   # resolve_self_ref - pin SELF_REF to a commit, once, and fetch from that commit
    [ -n "$FETCH_REF" ] && return 0
    FETCH_REF="$SELF_REF"
    is_commit "$SELF_REF" && return 0
    if [ "$SELF_REF_GIVEN" = 0 ] && is_commit "$SELF_REF_SHA"; then
        FETCH_REF="$SELF_REF_SHA"
        log "fetching from the commit this install is pinned to ($(short_commit "$SELF_REF_SHA"))"
        # The pin is why a --repair after a push keeps running the old files. Say what moves it here,
        # where the confusion happens, and not only in the runbook.
        log "  a newer $SELF_REF does not apply by itself: set SELF_REF=$SELF_REF to resolve and record it"
        return 0
    fi
    if [ "$CHECK" = 1 ]; then
        note "would resolve $SELF_REF to a commit and fetch from that commit"
        return 0
    fi
    local api sha
    api="https://api.github.com/repos/$SELF_REPO/commits/$SELF_REF"
    sha=""
    if have curl; then
        # grep -o, not sed with .*"sha": the JSON is one line and .* is greedy, so sed returns the
        # last 40-hex after "sha" - a tree or parent id - instead of the commit's own. The first
        # match wins: the commit object starts with {"sha":"<the commit>".
        sha="$(curl_gh -fsSL -H 'Accept: application/vnd.github+json' -H 'User-Agent: acore-thor-installer' \
            "$api" 2>/dev/null \
            | grep -oE '"sha"[[:space:]]*:[[:space:]]*"[0-9a-f]{40}"' | head -1 | grep -oE '[0-9a-f]{40}')"
    fi
    if is_commit "$sha"; then
        SELF_REF_SHA="$sha"
        FETCH_REF="$sha"
        log "$SELF_REF pinned to commit $(short_commit "$sha")"
        # Persisted here as well as at the end of the install: the first fetch can run after that
        # save, and an unrecorded pin is a pin the next --repair does not use.
        state_save
        return 0
    fi
    warn "$SELF_REF is not a commit and could not be resolved, so the files fetched below are whatever that ref holds when they are fetched"
    warn "  set SELF_REF to a 40-character commit to pin them"
    return 0
}

refresh_self_ref() {   # refresh_self_ref - drop a recorded pin and resolve SELF_REF again
    # A recorded pin is content-addressed, not immortal: a file that a newer artifact ships (for
    # example scripts/lib/dbc_mpq.py, which came after the tool that imports it) does not exist
    # at the commit an older install pinned. The pin is then stale rather than the network, and the
    # newest fetchable set is what this realm should be running.
    FETCH_REF=""
    SELF_REF_SHA=""
    resolve_self_ref
}

GH_TOKEN_REFUSED=""   # what a token was withheld from, said once per host

curl_gh() {   # curl_gh ARGS... - adds the token when one is set, i.e. for a private repository
    local arg host untrusted=""
    if [ -z "$GH_TOKEN_OPT" ]; then
        curl "$@"
        return 0
    fi
    for arg in "$@"; do
        case "$arg" in
            https://*) ;;
            # Over plain http the bearer would be readable on the way; nothing here needs it.
            http://*) untrusted="$arg"; break ;;
            *) continue ;;
        esac
        host="$(url_host "$arg")"
        case " $GH_TOKEN_HOSTS " in
            *" $host "*) ;;
            *) untrusted="$host"; break ;;
        esac
    done
    if [ -n "$untrusted" ]; then
        case " $GH_TOKEN_REFUSED " in
            *" $untrusted "*) ;;
            *) GH_TOKEN_REFUSED="$GH_TOKEN_REFUSED $untrusted"
               warn "not sending the GitHub token to $untrusted: it is only sent to $GH_TOKEN_HOSTS over https" ;;
        esac
        curl -H "Accept: application/octet-stream" "$@"
        return 0
    fi
    # --oauth2-bearer, not -H: curl treats that form as a credential and drops it when a redirect
    # leaves the host, which the release asset URL does (github.com -> objects.githubusercontent.com).
    curl --oauth2-bearer "$GH_TOKEN_OPT" -H "Accept: application/octet-stream" "$@"
}

human_size() { du -sh "$1" 2>/dev/null | awk '{print $1}' || true; }

baked_conf_dir() { grep -aoE '/[A-Za-z0-9_./-]+/etc' "$1" 2>/dev/null | head -1 || true; }

missing_libs() {   # missing_libs BINARY - runtime libraries the binary cannot find
    have ldd || return 0
    ldd "$1" 2>/dev/null | awk '/not found/ {print $1}' | sort -u
}

# Values an earlier installer wrote for a near-player key, so a repair can replace a stale default
# without touching a hand-set one. Only keys whose default has actually changed need an entry.
stale_near_value() {   # stale_near_value KEY - space separated old defaults
    case "$1" in
        RandomBotNearPlayersLevelRange)  echo "5" ;;
        RandomBotNearPlayersMaxPerPlayer) echo "10" ;;
        *) echo "" ;;
    esac
}

set_conf() {   # set_conf FILE KEY VALUE - replace the first live "KEY = ..." line, else append
    local file="$1" key="$2" value="$3" tmp
    [ -f "$file" ] || { warn "no such config file: $file"; return 1; }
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

conf_get() {   # conf_get FILE KEY - print the live value (last uncommented definition)
    awk -v want="$2" '
        $0 !~ /^[[:space:]]*#/ && $0 ~ /=/ {
            key = $0; sub(/[[:space:]]*=.*/, "", key)
            gsub(/^[[:space:]]+|[[:space:]]+$/, "", key)
            if (key == want) { val = $0; sub(/^[^=]*=[[:space:]]*/, "", val); found = val }
        }
        END { if (found != "") print found }
    ' "$1"
}

conf_get_unquoted() { conf_get "$1" "$2" | tr -d '"'; }

# ---------------------------------------------------------------- state and manifest

INSIDE_SCRIPT_COPY="/opt/thor/thor-install.sh"

# proot-distro has kept the guest filesystem in more than one place. The newer layout is
# containers/<name>/rootfs with a manifest beside it; older installations put it straight in
# installed-rootfs/<name>, and a device that has been through the change can carry both, the old one
# left behind. Guessing is not harmless: a wrong rootfs is still a directory, so the install runs to
# the point where the guest's own bash reports "No such file or directory" for the script's copy.
# So probe for a directory that looks like a filesystem, and let THOR_ROOTFS_DIR settle it if a
# future proot-distro moves things again.
rootfs_candidates() {
    printf '%s\n' \
        "${THOR_ROOTFS_DIR:-}" \
        "$TERMUX_PREFIX/var/lib/proot-distro/containers/$ROOTFS_NAME/rootfs" \
        "$TERMUX_PREFIX/var/lib/proot-distro/installed-rootfs/$ROOTFS_NAME/rootfs" \
        "$TERMUX_PREFIX/var/lib/proot-distro/installed-rootfs/$ROOTFS_NAME"
}

resolve_rootfs() {
    local candidate
    while read -r candidate; do
        [ -n "$candidate" ] || continue
        if [ -d "$candidate" ]; then ROOTFS="$candidate"; return 0; fi
    done < <(rootfs_candidates)
    # Not installed yet: follow the layout this proot-distro uses, so that the directory is found
    # again after "proot-distro install".
    if [ -n "${THOR_ROOTFS_DIR:-}" ]; then
        ROOTFS="$THOR_ROOTFS_DIR"
    elif [ -d "$TERMUX_PREFIX/var/lib/proot-distro/containers" ]; then
        ROOTFS="$TERMUX_PREFIX/var/lib/proot-distro/containers/$ROOTFS_NAME/rootfs"
    else
        ROOTFS="$TERMUX_PREFIX/var/lib/proot-distro/installed-rootfs/$ROOTFS_NAME"
    fi
}

# Paths derived from ROOT. refresh_paths() is called again whenever --root or the state file
# changes ROOT, so --root DIR really moves the database, the socket and the state with it.
refresh_paths() {
    resolve_rootfs
    DB_DIR="$ROOT/db"
    RUN_DIR="$ROOT/run"
    SOCKET="$RUN_DIR/mysqld.sock"
    STATE_DIR="$ROOT/.thor-state"
}
refresh_paths

state_root() {   # where this stage keeps its state and manifest
    if [ "$MODE" = "host" ]; then printf '%s' "$HOST_STATE"; else printf '%s' "$STATE_DIR"; fi
}

state_file() { printf '%s/state.env' "$(state_root)"; }

state_save() {
    local file; file="$(state_file)"
    if [ "$CHECK" = 1 ]; then note "record install state in $file"; return 0; fi
    mkdir -p "$(dirname "$file")"
    umask 077
    cat > "$file" <<EOF
# Written by thor-install.sh $SCRIPT_VERSION on $(date -u +%Y-%m-%dT%H:%M:%SZ)
# Sourced by --status, --repair and --uninstall; edit only if you know what you are doing.
ROOT="$ROOT"
ROOTFS="$ROOTFS"
BIN_DIR="$BIN_DIR"
CONF_DIR="$CONF_DIR"
DATA_DIR="$DATA_DIR"
SRC_DIR="$SRC_DIR"
DB_USER="$DB_USER"
DB_PASS="$DB_PASS"
ACCOUNT="$ACCOUNT"
ACCOUNT_PASS="$ACCOUNT_PASS"
BOTS="$BOTS"
HORDE_RATIO="$HORDE_RATIO"
LAN_IP="$LAN_IP"
DATA_SRC="$DATA_SRC"
GH_TOKEN_OPT="$GH_TOKEN_OPT"
ARTIFACT_SHA="$ARTIFACT_SHA"
SCRIPT_VERSION="$SCRIPT_VERSION"
SELF_REF="$SELF_REF"
SELF_REF_SHA="$SELF_REF_SHA"
EOF
    umask 022
    chmod 600 "$file"
}

state_load() {
    local file; file="$(state_file)"
    if [ ! -f "$file" ]; then
        if [ "$ACTION" = "install" ]; then return 0; fi
        warn "no state at $file - nothing installed here?"
        return 1
    fi
    # shellcheck disable=SC1090  # generated by state_save above
    . "$file"
    refresh_paths
    return 0
}

state_apply_cli() {   # CLI flags win over the state file
    local saved=("${ORIGINAL_ARGS[@]:-}")
    [ "${#saved[@]}" -eq 0 ] && return 0
    parse_args "${saved[@]}" 2>/dev/null || true
}

manifest_add() {   # paths outside $ROOT created by this script
    if [ "$CHECK" = 1 ]; then note "record $1 in the manifest"; return 0; fi
    mkdir -p "$(state_root)"
    printf '%s\n' "$1" >> "$(state_root)/manifest.txt"
}

manifest_paths() {
    local file; file="$(state_root)/manifest.txt"
    [ -f "$file" ] && sort -u "$file"
}

safe_remove() {   # never remove something that is not clearly ours
    local path="$1" base="${2:-}"
    case "$path" in /*) ;; *) warn "refusing to remove relative path: $path"; return 1 ;; esac
    case "$path" in /|/opt|/usr|/etc|/var|/home|/data|"$TERMUX_PREFIX") warn "refusing to remove $path"; return 1 ;; esac
    if [ -n "$base" ]; then
        case "$path" in "$base"/*) ;; *) warn "refusing to remove $path (outside $base)"; return 1 ;; esac
    fi
    rm -rf "$path"
}

manifest_remove_all() {
    local p removed=0
    while IFS= read -r p; do
        [ -n "$p" ] || continue
        if safe_remove "$p"; then log "removed $p"; removed=$((removed + 1)); fi
    done < <(manifest_paths)
    if [ "$removed" = 0 ]; then log "nothing outside the install root was recorded"; fi
}

proot_login() {   # proot_login ARGS... - never fatal: the caller decides what a failure means
    if [ "$CHECK" = 1 ]; then note proot-distro login "$@"; return 0; fi
    if ! have proot-distro; then warn "proot-distro is not installed; skipping: proot-distro login $*"; return 1; fi
    proot-distro login "$@"
}

guest_has_path() {   # guest_has_path PATH - does the guest that "login" starts actually see PATH?
    if [ "$CHECK" = 1 ]; then note "test -f $1 inside the rootfs"; return 0; fi
    have proot-distro || return 0        # without it there is no guest to ask; the caller already warned
    proot-distro login "$ROOTFS_NAME" -- test -f "$1"
}

die_path_invisible() {   # die_path_invisible PATH - the rootfs on disk is not the one being booted
    die "$1 is not visible inside the '$ROOTFS_NAME' rootfs, so the filesystem proot-distro boots is
       not $ROOTFS. See what is there:
         ls -d $TERMUX_PREFIX/var/lib/proot-distro/*/*/
       then name the right directory:
         THOR_ROOTFS_DIR=<directory> bash $SCRIPT_PATH"
}

proot_remove_rootfs() {   # proot_remove_rootfs NAME
    if [ "$CHECK" = 1 ]; then note proot-distro remove "$1"; return 0; fi
    if ! have proot-distro; then warn "proot-distro is not installed; skipping: proot-distro remove $1"; return 1; fi
    proot-distro remove "$1"
}

# ---------------------------------------------------------------- mysql helpers (inside)

mysql_admin() { mysql --protocol=socket --socket="$SOCKET" -uroot "$@"; }

db_ping() { mysqladmin --protocol=socket --socket="$SOCKET" ping >/dev/null 2>&1; }

db_process_running() { pgrep -x mysqld >/dev/null 2>&1; }

# mysqladmin shutdown returns as soon as the server accepts the request; InnoDB keeps writing out
# for a while after that, and the datadir stays locked until the process is gone. Waiting on ping
# alone therefore returns too early, and a start that follows races the shutdown for the datadir.
db_wait_down() {   # db_wait_down SECONDS
    local timeout="${1:-60}" i
    for i in $(seq 1 "$timeout"); do
        db_process_running || return 0
        sleep 1
    done
    return 1
}

# "ping" only proves the server accepts connections. The first statement that writes goes through
# InnoDB's I/O path instead, and under proot that path has no real io_setup/io_submit, so the write
# never returns: the server still answers ping, every later step hangs behind it, and nothing is
# printed. A bounded write probe turns that into a message.
db_writable() {
    # The client is spelled out rather than called through mysql_admin(): timeout is an external
    # binary, so it execs its argument and cannot run a shell function.
    timeout "$DB_PROBE_TIMEOUT" mysql --protocol=socket --socket="$SOCKET" -uroot -e \
        "CREATE DATABASE IF NOT EXISTS _thor_probe; DROP DATABASE _thor_probe;" >/dev/null 2>&1
}

db_start() {
    mkdir -p "$RUN_DIR" "$DB_DIR" "$ROOT/logs"
    chown mysql:mysql "$DB_DIR" "$RUN_DIR"
    chown -R mysql:mysql "$DB_DIR"
    # --innodb-use-native-aio=0 throughout: proot does not implement libaio's io_setup/io_submit, so
    # with native AIO on, InnoDB's first write never completes. The server comes up, answers ping, and
    # then hangs the statement that touches a table.
    if [ ! -d "$DB_DIR/mysql" ]; then
        log "initialising the database directory $DB_DIR (first run)"
        mysqld --initialize-insecure --user=mysql --datadir="$DB_DIR" \
               --innodb-use-native-aio=0 \
               --log-error="$ROOT/logs/mysql.err" >/dev/null 2>&1 \
            || die "mysqld --initialize-insecure failed; see $ROOT/logs/mysql.err"
    fi
    if db_ping; then
        log "mysqld already running"
    else
        # Two InnoDB instances over one datadir is what a repair run straight after
        # stop-wow-server.sh walks into, because the stop returns before the server has exited.
        if db_process_running; then
            log "a mysqld is still running; waiting for it to finish shutting down"
            if ! db_wait_down 120; then
                die "a mysqld is running but not answering on $SOCKET; stop it and re-run:
       mysqladmin --protocol=socket --socket=$SOCKET -uroot shutdown    # or: pkill -9 mysqld
       Otherwise read $ROOT/logs/mysql.err and docs/RUNBOOK.md Part 10."
            fi
        fi
        log "starting mysqld (datadir $DB_DIR, socket $SOCKET)"
        mysqld --user=mysql --datadir="$DB_DIR" --socket="$SOCKET" \
               --bind-address=127.0.0.1 --port=3306 --skip-name-resolve \
               --innodb-use-native-aio=0 \
               --pid-file="$RUN_DIR/mysqld.pid" --log-error="$ROOT/logs/mysql.err" --daemonize \
            || die "mysqld did not start; see $ROOT/logs/mysql.err"
        local i
        for i in $(seq 1 60); do
            db_ping && break
            if [ "$i" = 60 ]; then die "mysqld did not answer on $SOCKET; see $ROOT/logs/mysql.err"; fi
            sleep 1
        done
    fi
    # A server left over from an earlier run is reused, so check that it can actually write before the
    # install builds on it - otherwise every later step hangs behind the same wedged server.
    db_writable || die "mysqld answers on $SOCKET but a write did not finish in ${DB_PROBE_TIMEOUT}s.
       If an earlier run wedged it, stop it and re-run:
         mysqladmin --protocol=socket --socket=$SOCKET -uroot shutdown    # or: pkill -9 mysqld
       Otherwise read $ROOT/logs/mysql.err and docs/RUNBOOK.md Part 10."
}

db_stop() {
    if db_ping; then
        mysqladmin --protocol=socket --socket="$SOCKET" shutdown 2>/dev/null || true
    fi
    db_wait_down 60 || warn "mysqld is still running after 60s; see $ROOT/logs/mysql.err"
}

db_query() { mysql_admin -N -B -e "$1" 2>/dev/null; }

db_schema_exists() { [ "$(db_query "SELECT COUNT(*) FROM information_schema.SCHEMATA WHERE SCHEMA_NAME='$1'")" = "1" ]; }

db_table_count() {
    db_query "SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA='$1'"
}

# ---------------------------------------------------------------- server console

process_gone() {   # process_gone PID - true once it has exited; a zombie counts as gone
    [ -d "/proc/$1" ] || return 0
    [ "$(awk '{print $3}' "/proc/$1/stat" 2>/dev/null)" = Z ]
}

recent_logs() {   # the 3 most recently modified log files, newest first
    # Same trap as random_password: head closes the pipe early, and pipefail would report sort's 141
    # as a failure of the check that is only trying to show log tails.
    ( set +o pipefail
      find "$ROOT/logs" -type f \( -name '*.log' -o -name '*.out' \) -printf '%T@ %p\n' 2>/dev/null \
          | sort -rn | head -3 | cut -d' ' -f2- )
}

world_console() {   # world_console TIMEOUT "console command" ...
    local timeout="$1"
    shift
    local fifo="$ROOT/.console.fifo" wslog="$ROOT/logs/worldserver.out" aslog="$ROOT/logs/authserver.out"
    # The conf this installer writes turns the world console off (Console.Enable = 0), and
    # Main.cpp:402-408 starts the CLI thread - the only thing that reads stdin - only when that key
    # is 1. Without it the commands written to the fifo below are never read, `server shutdown 1`
    # never arrives, and the first boot "finishes" only when its timeout runs out. So the console is
    # turned on in a COPY of the live conf, used for this one run: -c overrides the app conf and
    # nothing else, and the live conf keeps its 0, which is what keeps a later start from spinning
    # on EOF. docs/WINDOWS-HOST.md and docker/entrypoint.sh do the same thing the same way.
    local console_conf="$ROOT/.console.conf"
    cp "$CONF_DIR/worldserver.conf" "$console_conf"
    set_conf "$console_conf" Console.Enable 1
    rm -f "$fifo"
    mkfifo "$fifo"
    : > "$wslog"
    : > "$aslog"
    "$BIN_DIR/authserver" -c "$CONF_DIR/authserver.conf" > "$aslog" 2>&1 &
    local as_pid=$!
    # AC_DISABLE_INTERACTIVE: the core asks on stdin before creating a database it cannot find
    # (DBUpdater.cpp:228-232), and this stdin is the fifo below, so the question would swallow
    # the first console command and block until the timeout.
    AC_DISABLE_INTERACTIVE=1 "$BIN_DIR/worldserver" -c "$console_conf" < "$fifo" > "$wslog" 2>&1 &
    local ws_pid=$!
    exec 9<> "$fifo"         # read-write, so this cannot block when the server failed to start
                             # (opening for write alone waits for a reader that a dead process never opens)

    local -a logs=("$wslog" "$aslog")
    mapfile -t -O 2 logs < <(recent_logs)
    log "authserver pid $as_pid, worldserver pid $ws_pid: waiting up to ${timeout}s for the world"
    local waited=0 why=""
    while [ "$waited" -lt "$timeout" ]; do
        if grep -qE 'World initialized|ready\.\.\.' "${logs[@]}" 2>/dev/null; then break; fi
        # Waiting on a process that has already died is how a first boot that failed during the SQL
        # import used to burn the whole timeout looking like an import still in progress.
        if process_gone "$ws_pid"; then why="worldserver exited before the world came up"; break; fi
        sleep 1; waited=$((waited + 1))
    done
    if [ -z "$why" ] && ! grep -qE 'World initialized|ready\.\.\.' "${logs[@]}" 2>/dev/null; then
        why="worldserver did not report 'World initialized' within ${timeout}s"
    fi
    if [ -n "$why" ]; then
        warn "$why - last lines of $wslog:"
        tail -n 40 "$wslog" >&2 || true
        if [ -s "$aslog" ]; then warn "last lines of $aslog:"; tail -n 20 "$aslog" >&2 || true; fi
        exec 9>&-
        kill "$ws_pid" "$as_pid" 2>/dev/null || true
        rm -f "$fifo" "$console_conf"
        return 1
    fi
    log "world is up"
    local cmd
    for cmd in "$@"; do
        printf '%s\n' "$cmd" >&9
        sleep 3
    done
    printf 'server shutdown 1\n' >&9
    exec 9>&-
    local i
    for i in $(seq 1 60); do
        if ! kill -0 "$ws_pid" 2>/dev/null; then break; fi
        sleep 1
    done
    kill "$ws_pid" "$as_pid" 2>/dev/null || true
    wait "$ws_pid" 2>/dev/null || true
    wait "$as_pid" 2>/dev/null || true
    rm -f "$fifo" "$console_conf"
    return 0
}

realm_pin() {   # point realm 1 at the LAN address
    if mysql_admin acore_auth -e "UPDATE realmlist SET address='$LAN_IP', localAddress='$LAN_IP' WHERE id=1;" 2>/dev/null; then
        log "realm 1 pinned to $LAN_IP:8085"
    else
        warn "could not pin realm 1 (is the auth database populated?)"
    fi
}

# ---------------------------------------------------------------- host stage

write_host_wrappers() {
    if [ "$CHECK" = 1 ]; then
        note "write $HOME/start-wow-server.sh and $HOME/stop-wow-server.sh"
        return 0
    fi
    umask 077
    cat > "$HOME/start-wow-server.sh" <<WRAP
#!/data/data/com.termux/files/usr/bin/bash
# Start the realm. --bots N sets the random bot count and --horde-ratio PCT the randombot faction
# split before the world reads them; both are written to the configs first.
set -uo pipefail
STATE="$HOST_STATE/state.env"
# state.env writes values as KEY="value"; strip the quotes, or the path itself contains them.
state() { [ -f "\$STATE" ] || return 0; sed -n "s/^\$1=//p" "\$STATE" | tail -1 | sed -E 's/^"(.*)"\$/\1/'; }
root="\$(state ROOT)"; [ -n "\$root" ] || root="$ROOT"
conf_dir="\$(state CONF_DIR)"; [ -n "\$conf_dir" ] || conf_dir="$ROOT/etc"
usage="usage: start-wow-server.sh [--bots N] [--horde-ratio PCT]"
record() {   # record KEY VALUE - keep the installer's state file in step with the config
    [ -f "\$STATE" ] || return 0
    if grep -q "^\$1=" "\$STATE"; then
        sed -i -E "s|^\$1=.*|\$1=\$2|" "\$STATE"
    else
        printf '%s=%s\\n' "\$1" "\$2" >> "\$STATE"
    fi
}
while [ "\$#" -gt 0 ]; do
    case "\$1" in
        --bots)
            [ "\$#" -ge 2 ] || { echo "\$usage" >&2; exit 2; }
            n="\$2"
            proot-distro login $ROOTFS_NAME -- "\$root/set-bots.sh" "\$conf_dir/modules/playerbots.conf" "\$n" "\$root/.thor-state/state.env" || exit \$?
            record BOTS "\$n"
            shift 2 ;;
        --horde-ratio)
            [ "\$#" -ge 2 ] || { echo "\$usage" >&2; exit 2; }
            r="\$2"
            proot-distro login $ROOTFS_NAME -- "\$root/set-ratio.sh" "\$conf_dir/modules/playerbots.conf" "\$r" "\$root/.thor-state/state.env" || exit \$?
            record HORDE_RATIO "\$r"
            shift 2 ;;
        -h|--help)
            echo "\$usage"
            exit 0 ;;
        *)
            echo "\$usage" >&2
            exit 2 ;;
    esac
done
# The wake lock is what keeps Android from freezing the server; it comes from the Termux:API app.
command -v termux-wake-lock >/dev/null && termux-wake-lock
exec proot-distro login $ROOTFS_NAME -- "\$root/run.sh"
WRAP
    cat > "$HOME/stop-wow-server.sh" <<WRAP
#!/data/data/com.termux/files/usr/bin/bash
proot-distro login $ROOTFS_NAME -- $ROOT/stop.sh
command -v termux-wake-unlock >/dev/null && termux-wake-unlock
WRAP
    chmod +x "$HOME/start-wow-server.sh" "$HOME/stop-wow-server.sh"
    umask 022
    # Older installs got a third script that only forwarded start/stop and changed bots. The start
    # script now owns --bots, so remove that generated copy rather than leave a second control path.
    if [ -f "$HOME/wow-server.sh" ] && grep -q '^# Control for the self-hosted realm' "$HOME/wow-server.sh"; then
        rm -f "$HOME/wow-server.sh"
        log "removed obsolete $HOME/wow-server.sh"
    fi
    log "wrote $HOME/start-wow-server.sh and $HOME/stop-wow-server.sh"
}

host_preflight() {
    [ "$(uname -m)" = "aarch64" ] || die "this script targets aarch64 (got $(uname -m)); run it on the Thor"
    have pkg || die "this does not look like Termux (no 'pkg' command)"
    case "$(uname -o 2>/dev/null)" in
        Android) : ;;
        *) warn "uname -o did not say Android; continuing anyway" ;;
    esac
}

# The Termux mirrors rate-limit. The default one is fronted by Cloudflare, which answers a burst
# with HTTP 429 and apt renders that as a bare "Failed to fetch"; one retry after a pause rides it
# out. A mirror that stays down is the device owner's to change - rewriting someone's sources.list
# behind their back would be worse than stopping - so the failure names the command that fixes it.
PKG_TRIES=${THOR_PKG_TRIES:-4}

pkg_try() {
    local what=$1; shift
    local attempt=1 delay=5 out
    while :; do
        # Captured rather than streamed: the retry needs to see the failure, and apt's progress
        # bars are not worth a second copy of the output on a phone. The tail is shown per attempt.
        if out=$("$@" 2>&1); then
            return 0
        fi
        if [ "$attempt" -ge "$PKG_TRIES" ]; then
            printf '%s\n' "$out" >&2
            return 1
        fi
        warn "$what failed (attempt $attempt/$PKG_TRIES); retrying in ${delay}s"
        printf '%s\n' "$out" | tail -n 3 | sed 's/^/  /' >&2
        sleep "$delay"
        attempt=$((attempt + 1))
        delay=$((delay * 3))
    done
}

pkg_mirror_hint() {
    cat >&2 <<'HINT'
  The Termux mirror refused this device - HTTP 429 (rate limit) or no route at all. Pick another
  mirror and run the installer again; it resumes where it stopped:

      termux-change-repo        # choose any mirror other than the default Cloudflare one

  Or point apt at a mirror directly:

      sed -i 's|packages-cf.termux.dev|grimler.se/termux|' "$PREFIX/etc/apt/sources.list"
      pkg update
HINT
}

# The four host packages the install needs. termux-api is probed by the command the wrappers
# actually call, because the package name is not the name on PATH.
host_packages() {
    local pkgs=(proot-distro termux-api curl zstd) missing=() p cmd
    for p in "${pkgs[@]}"; do
        case "$p" in
            termux-api) cmd=termux-wake-lock ;;
            *)          cmd=$p ;;
        esac
        have "$cmd" || missing+=("$p")
    done
    if [ "${#missing[@]}" -eq 0 ]; then
        log "already installed: ${pkgs[*]}"
        return 0
    fi
    log "missing: ${missing[*]}"
    if [ "$CHECK" = 1 ]; then
        printf '  would: %s\n' "pkg update" "pkg install -y ${missing[*]}"
        return 0
    fi
    log "contacting the Termux mirror (this can take a minute)"
    # The index only has to be fresh enough for the install below. When the refresh fails the cached
    # one usually still answers, so a failed update is a warning and a failed install is not.
    pkg_try "pkg update" pkg update || warn "pkg update failed; installing against the cached index"
    if ! pkg_try "pkg install" pkg install -y "${missing[@]}"; then
        pkg_mirror_hint
        die "could not install ${missing[*]} from the Termux mirror"
    fi
    ok "installed ${missing[*]}"
}

# ---------------------------------------------------------------- custom items in Item.dbc
#
# Loot bags, runes and dungeon-map items are custom item entries, and a 3.3.5a client draws an
# inventory item from its own Item.dbc: with no record there the item shows the red question mark
# once it is in the player's bags, even though the loot window draws it from the packet. Two halves
# close that:
#
#   * the server's data/dbc/Item.dbc gets the custom item records, so sItemStore agrees with item_template and
#     the DBC attribute checks run instead of the debug line "does not exist in item.dbc!";
#   * the client gets the same file inside a patch archive - the half that fixes the icon.
#
# scripts/item-dbc/patch_item_dbc.py writes both. It is fetched from this repository at SELF_REF
# because this script is downloaded on its own, and it is run from Termux rather than from inside the
# rootfs: the guest has no python, and the client's Data directory is only visible out here.

ITEM_DBC_TOOLS_REL=".thor-state/scripts"   # under $ROOT: item-dbc/, loot-bags/, lib/, runewords/, sql/ and modules/

item_dbc_python() {   # the interpreter that runs the tools, or nothing
    if have python3; then printf 'python3\n'; elif have python; then printf 'python\n'; fi
}

item_dbc_verify_supported() {   # the fetched tools may be older than this script (a release installer)
    [ -f "$1" ] && "$2" "$1" --help 2>/dev/null | grep -q -- '--verify'
}

client_data_file() { printf '%s/client-data\n' "$HOST_STATE"; }

client_data_dir() {   # --client-data, or the folder chosen when the installer asked
    local saved
    # Not in state.env: the inside stage rewrites that file and never sees this path, so it would be
    # blanked on every --repair. This file is the host stage's alone.
    if [ -z "$CLIENT_DATA" ] && [ -f "$(client_data_file)" ]; then
        saved="$(head -1 "$(client_data_file)")"
        [ -n "$saved" ] && CLIENT_DATA="$saved"
    fi
    if [ -n "$CLIENT_DATA" ]; then
        [ "$CLIENT_DATA" = none ] && return 1
        printf '%s\n' "$CLIENT_DATA"
        return 0
    fi
    return 1
}

# ---------------------------------------------------------------- choosing the client
#
# Android's folder picker cannot be opened from Termux in a way that hands a folder back: an activity
# delivers its result to the app that started it, and nothing in Termux can receive one (Termux:API's
# termux-storage-get copies a chosen file out and has no folder picker at all). So the installer lists
# the clients it can see under shared storage and asks in the terminal. That works with the stock
# Termux, and it reads /dev/tty rather than stdin, because the usual `curl | bash` makes stdin the
# script itself - a plain `read` would eat the rest of the install.

ask() {   # ask PROMPT -> REPLY, from the terminal
    printf '%s' "$1"
    REPLY=""
    # The redirect fails before read runs when there is no controlling terminal, so the group carries
    # the stderr redirect, not the read.
    { read -r REPLY </dev/tty; } 2>/dev/null || true
}

client_candidates() {   # one line per folder within 4 levels that holds Data/common.MPQ
    local root dir seen="" found=0 depth next dirs d
    for root in "${STORAGE_ROOTS[@]}"; do
        [ -d "$root" ] || continue
        # $EXTERNAL_STORAGE, /storage/emulated/0 and /sdcard are usually one directory: scan it once.
        root="$(cd "$root" && pwd -P)" || continue
        case " $seen " in *" $root "*) continue ;; esac
        seen="$seen $root"
        # stdout carries the candidates and nothing else (mapfile captures it), so the scan line
        # goes to stderr where it still explains an empty list and names a stale copy.
        printf 'scanning %s, four folders deep\n' "$root" >&2
        # A client sits at the root, one, two, three or four folders down:
        # /sdcard/WrathSkate/client, /sdcard/WoW/WrathSkate/client. Each level is listed only after
        # its parent was accepted, so the walk prunes rather than globbing every depth at once.
        # Hidden directories are skipped by the glob, and a folder is only listed when its Data holds
        # a common.MPQ, so a half-copied client or an unrelated folder never appears.
        next=("$root/")
        for ((depth = 0; depth <= 4; depth++)); do
            [ "${#next[@]}" -gt 0 ] || break
            dirs=("${next[@]}")
            next=()
            for dir in "${dirs[@]}"; do
                # Android/data is the biggest tree on the device, and scoped storage hides it from
                # Termux anyway: it costs hundreds of failed reads and can never hold a client.
                case "$dir" in */Android/|*/Android/*) continue ;; esac
                [ -d "${dir}Data" ] && ls "${dir}Data" 2>/dev/null | grep -qix 'common\.mpq' &&
                    { printf '%s\n' "${dir%/}"; found=1; }
                for d in "${dir}"*/; do [ -d "$d" ] && next+=("$d"); done
            done
        done
    done
    [ "$found" = 1 ]
}

set_client_data() {   # set_client_data DIR - store DIR/Data as the client pointer, or say why not
    local dir="${1%/}"
    # Either the client folder or its Data directory is accepted.
    if [ "${dir##*/}" = Data ] && [ -d "$dir" ]; then dir="$(dirname "$dir")"; fi
    if [ ! -d "$dir/Data" ] || ! ls "$dir/Data" 2>/dev/null | grep -qix 'common\.mpq'; then
        warn "$dir holds no Data/common.MPQ, so it is not a 3.3.5a client; the client pointer was not changed"
        return 1
    fi
    CLIENT_DATA="$dir/Data"
    mkdir -p "$HOST_STATE"
    printf '%s\n' "$CLIENT_DATA" > "$(client_data_file)"
    ok "client: $CLIENT_DATA"
}

pick_client_data() {   # the numbered list of the clients Termux can see, then an answer
    if ! { : </dev/tty; } 2>/dev/null; then
        log "no terminal to ask in, so no client folder was chosen (pass --client-data DIR)"
        return 0
    fi
    local found=() i answer chosen root readable=0 remembered
    step "The 3.3.5a client"
    mapfile -t found < <(client_candidates)
    if [ "${#found[@]}" -eq 0 ]; then
        log "no folder under shared storage holds a Data/common.MPQ"
        # Termux cannot list /sdcard until its storage permission is granted, and an empty list is
        # what that looks like; say it here, at the prompt that came up empty.
        for root in "${STORAGE_ROOTS[@]}"; do
            ls "$root" >/dev/null 2>&1 && readable=1
        done
        [ "$readable" = 1 ] || warn "shared storage is not readable: run termux-setup-storage, then ask again"
    else
        for i in "${!found[@]}"; do printf '  %d) %s\n' "$((i + 1))" "${found[$i]}"; done
    fi
    ask "Which folder holds the client? Number, path, or Enter to skip: "
    answer="$REPLY"
    chosen="$answer"
    case "$chosen" in
        "") if remembered="$(client_data_dir)"; then
                log "kept: $remembered (pass --client-data DIR to change it)"
            else
                log "skipped: the client half of the Item.dbc patch is left alone (pass --client-data DIR to do it later)"
            fi
            return 0 ;;
        *[!0-9]*) : ;;
        *)
            if [ "$chosen" -ge 1 ] && [ "$chosen" -le "${#found[@]}" ]; then
                chosen="${found[$((chosen - 1))]}"
            else
                chosen=""
            fi ;;
    esac
    if [ -z "$chosen" ]; then
        warn "no such number; the client half is left alone (pass --client-data DIR next time)"
        return 0
    fi
    # Either the client folder or its Data directory is accepted. A folder that is not a client is a
    # warning, not a failure: the client half is left alone and the install carries on.
    set_client_data "$chosen" || :
}

choose_client_data() {   # --client-data, the remembered choice, or the picker
    [ "$CHECK" = 1 ] && return 0
    # --client-data DIR is a request to move the pointer, not just to patch one client once: record
    # it, so the next --repair uses it instead of the folder it remembered before. Bare
    # --client-data asks again, which is the same picker the first install used.
    if [ -n "$CLIENT_DATA" ]; then
        [ "$CLIENT_DATA" = none ] && return 0
        set_client_data "$CLIENT_DATA" || CLIENT_DATA=none
        return 0
    fi
    if [ "$CLIENT_PICK" = 1 ]; then
        pick_client_data
        return 0
    fi
    local remembered=""
    if [ -f "$(client_data_file)" ]; then
        remembered="$(head -1 "$(client_data_file)")"
        # "none" is an explicit --client-data none, and a path that is still there needs no question.
        # A path that has gone (the client was moved or deleted) is asked about again, not written into.
        if [ "$remembered" = none ] || [ -d "$remembered" ]; then
            CLIENT_DATA="$remembered"
            return 0
        fi
    fi
    pick_client_data
}

fetch_item_dbc_tools() {   # fetch_item_dbc_tools DIR - refresh the python files the DBC patches need
    local base="$1" rel dest rc pass stale
    resolve_self_ref
    # The list is the tool plus what it loads by path: the bag generator patch_item_dbc imports for
    # the bag records, scripts/lib's DBC container, the committed rune SQL the same tool reads for
    # the runes' records, and the dungeon-map item SQL it reads for the map records. The rune
    # generator rides the list too, because regenerating that SQL is a host-side step and the
    # pinned checkout it needs is not on the device. A missing lib or SQL breaks the patch, so they
    # are fetched here rather than only by the item-dbc stage.
    local files="scripts/item-dbc/patch_item_dbc.py scripts/loot-bags/gen_loot_bags.py scripts/lib/dbc_mpq.py scripts/runewords/gen_runewords.py sql/custom/db_world/runewords_10_items.sql modules/mod-dungeon-maps/data/sql/world/base/dungeon_maps_30_items.sql"
    if [ "$CHECK" = 1 ]; then
        note "fetch $files from $SELF_REPO@$SELF_REF into $base"
        return 0
    fi
    if ! have curl; then
        warn "curl is missing, so the DBC tools cannot be fetched"
        [ -f "$base/item-dbc/patch_item_dbc.py" ] && [ -f "$base/loot-bags/gen_loot_bags.py" ]
        return
    fi
    # Raw files rather than the repository tarball: small enough to fetch on every run, which is
    # the point. Keeping a copy just because one exists is how a fixed tool never reaches a device
    # that was installed before the fix - a --repair then rewrote the same broken archive.
    #
    # Two passes at most. A recorded pin is content-addressed, not immortal: scripts/lib/dbc_mpq.py
    # shipped after the tool that imports it, so a realm installed before the lib existed
    # pins a commit that cannot serve it - a 404, which used to be reported as a network problem. The
    # pin is dropped and the ref resolved again, then the whole list is fetched from the new commit,
    # because the files fetched before the failure came from the stale one too.
    for pass in 1 2; do
        stale=""
        for rel in $files; do
            dest="$base/${rel#scripts/}"
            mkdir -p "$(dirname "$dest")"
            rc=0
            curl_gh -fsSL --retry 3 -o "$dest.tmp" "https://raw.githubusercontent.com/$SELF_REPO/$FETCH_REF/$rel" || rc=$?
            if [ "$rc" != 0 ]; then
                rm -f "$dest.tmp"
                # 22 is HTTP 4xx/5xx from -f; a connection failure is 6/7/28 and keeps the warn path.
                if [ "$rc" = 22 ] && [ "$pass" = 1 ] && [ "$SELF_REF_GIVEN" = 0 ] &&
                    is_commit "$SELF_REF_SHA" && [ "$FETCH_REF" = "$SELF_REF_SHA" ]; then
                    stale="$rel"
                    break
                fi
                warn "cannot fetch $rel from $SELF_REPO@$SELF_REF (private? pass --github-token TOKEN or set THOR_GH_TOKEN)"
                # Offline or a wrong ref: an older copy still beats not running the step at all.
                [ -f "$dest" ] || return 1
                continue
            fi
            mv "$dest.tmp" "$dest"
        done
        [ -z "$stale" ] && break
        warn "$stale is not in commit $(short_commit "$SELF_REF_SHA") - the pin predates it, resolving $SELF_REF again"
        refresh_self_ref
    done
    [ -f "$base/item-dbc/patch_item_dbc.py" ] && [ -f "$base/loot-bags/gen_loot_bags.py" ] &&
        [ -f "$base/lib/dbc_mpq.py" ] && [ -f "$base/runewords/gen_runewords.py" ] &&
        [ -f "$base/sql/custom/db_world/runewords_10_items.sql" ] &&
        [ -f "$base/modules/mod-dungeon-maps/data/sql/world/base/dungeon_maps_30_items.sql" ]
}

apply_item_dbc_patch() {   # the server's Item.dbc, then the client's, if a client can be found
    local base="$ROOTFS$ROOT/$ITEM_DBC_TOOLS_REL"
    local tools="$base/item-dbc/patch_item_dbc.py"
    local dbc="$ROOTFS$ROOT/data/dbc/Item.dbc"
    local out="$ROOTFS$ROOT/.thor-state/item-dbc" py data rc=0
    step "Custom items in Item.dbc"
    if [ ! -f "$dbc" ]; then
        if [ "$CHECK" = 1 ]; then
            note "add the custom item records to $ROOT/data/dbc/Item.dbc once the client data is installed"
        else
            warn "no $ROOT/data/dbc/Item.dbc yet, so the custom item records were not added (install the client data first)"
        fi
        return 0
    fi
    py="$(item_dbc_python)"
    if [ -z "$py" ]; then
        if [ "$CHECK" = 1 ]; then
            note "pkg install python, then add the custom item records to $ROOT/data/dbc/Item.dbc"
        else
            warn "python is missing, so the Item.dbc patch is skipped: pkg install python, then re-run --repair"
        fi
        return 0
    fi
    if [ "$CHECK" = 1 ]; then
        fetch_item_dbc_tools "$base"
        note "$py $tools --dbc $dbc --server-dbc ${dbc%/*}"
        if data="$(client_data_dir)"; then note "$py $tools --client-data $data"; fi
        return 0
    fi
    if ! fetch_item_dbc_tools "$base"; then
        warn "the Item.dbc tools are missing, so custom items keep the red question mark"
        return 0
    fi

    if [ -n "$CLIENT_DATA" ]; then
        mkdir -p "$HOST_STATE"
        printf '%s\n' "$CLIENT_DATA" > "$(client_data_file)"
    fi
    local args=(--dbc "$dbc" --server-dbc "${dbc%/*}" --out "$out")
    if data="$(client_data_dir)"; then
        args+=(--client-data "$data")
    else
        data=""
    fi
    "$py" "$tools" "${args[@]}" || rc=$?
    if [ "$rc" != 0 ]; then
        warn "the Item.dbc patch failed (exit $rc); custom items keep the red question mark until it runs"
        return 0
    fi
    ok "server Item.dbc: the custom item records are in $ROOT/data/dbc/Item.dbc"

    if [ -z "$data" ]; then
        warn "no client folder was chosen, so the client half was not written: pass --client-data DIR, or re-run --repair to be asked"
        warn "  (or copy $ROOT/.thor-state/item-dbc/item-dbc.MPQ into the client's Data as patch-9.MPQ)"
        return 0
    fi
    # The archive is written under the highest free patch name, so it loads after every archive
    # already in Data; --verify reads the directory back in that same order and says which archive
    # the client will actually use, which is the only thing that decides whether the icon appears.
    if ! item_dbc_verify_supported "$tools" "$py"; then
        warn "the Item.dbc tools at $SELF_REF are older than this script and cannot verify the archive; restart the client and check a bag"
        return 0
    fi
    if "$py" "$tools" --verify --client-data "$data" >/dev/null 2>&1; then
        ok "client Item.dbc: $data reads the patched file"
    else
        bad "client Item.dbc: $data does not read the patched file (run the patch by hand to see why)"
    fi
    return 0
}

item_dbc_status() {   # the status line: is the server's copy patched, and will the client read it
    local base="$ROOTFS$ROOT/$ITEM_DBC_TOOLS_REL" tools="$ROOTFS$ROOT/$ITEM_DBC_TOOLS_REL/item-dbc/patch_item_dbc.py"
    local dbc="$ROOTFS$ROOT/data/dbc/Item.dbc" staged="$ROOTFS$ROOT/.thor-state/item-dbc/Item.dbc"
    local py data
    if [ ! -f "$dbc" ]; then
        bad "Item.dbc: no $ROOT/data/dbc/Item.dbc (the client data is not installed)"
        return 0
    fi
    if [ -f "$staged" ] && cmp -s "$dbc" "$staged"; then
        ok "Item.dbc: the server's copy carries the custom item records"
    else
        bad "Item.dbc: the server's copy has no custom item records (--repair adds them)"
    fi
    py="$(item_dbc_python)"
    if [ -z "$py" ] || [ ! -f "$tools" ]; then
        warn "Item.dbc: the client half is not checked (needs python and the tools; --repair fetches both)"
        return 0
    fi
    if ! data="$(client_data_dir)"; then
        warn "Item.dbc: no client Data directory found; pass --client-data DIR to check the client half"
        return 0
    fi
    if ! item_dbc_verify_supported "$tools" "$py"; then
        warn "Item.dbc: the client half is not checked (the tools are older than this script)"
        return 0
    fi
    if "$py" "$tools" --verify --client-data "$data" >/dev/null 2>&1; then
        ok "Item.dbc: the client at $data reads the patched file"
    else
        warn "Item.dbc: the client at $data does not read the patched file (--repair writes it)"
    fi
    return 0
}

host_install() {
    step "Termux preflight"
    host_preflight
    local free_kb
    free_kb=$(df -Pk "$HOME" | awk 'NR == 2 {print $4}')
    log "free space in \$HOME: $((free_kb / 1048576)) GB (server + database + SQL ~6 GB)"
    if [ "$free_kb" -lt 6000000 ]; then
        warn "less than 6 GB free in \$HOME"
    fi

    step "Termux packages"
    host_packages

    choose_client_data

    step "Rootfs"
    if [ -d "$ROOTFS" ]; then
        log "already installed: $ROOTFS"
    else
        note proot-distro install "$ROOTFS_NAME"
        if [ "$CHECK" != 1 ]; then
            # "proot-distro install" decides which layout to create, so look again rather than
            # trusting the guess made before it ran.
            resolve_rootfs
            log "rootfs: $ROOTFS"
        fi
    fi

    step "Running the install inside the rootfs"
    local inner="/opt/thor/thor-install.sh"
    local args=(--inside --root "$ROOT" --bots "$BOTS" --db-user "$DB_USER"
                --account "$ACCOUNT" --boot-timeout "$BOOT_TIMEOUT"
                --release-url "$RELEASE_URL" --data-zip "$DATA_SRC")
    if [ -n "$DB_PASS" ]; then args+=(--db-pass "$DB_PASS"); fi
    if [ -n "$ACCOUNT_PASS" ]; then args+=(--account-pass "$ACCOUNT_PASS"); fi
    if [ -n "$LAN_IP" ]; then args+=(--lan-ip "$LAN_IP"); fi
    if [ "$FROM_SOURCE" = 1 ]; then args+=(--from-source); fi
    if [ "$FORCE" = 1 ]; then args+=(--force); fi
    if [ "$CHECK" = 1 ]; then args+=(--check); fi

    # This stage runs for an hour or more: apt, the client-data download, and a first boot that waits
    # up to --boot-timeout. Android freezes a backgrounded Termux, which stops the script and mysqld
    # alike and looks exactly like the install giving up, so take the wake lock before it starts. The
    # command comes from the Termux:API app, so warn instead of failing the install when it is absent.
    if have termux-wake-lock; then
        note termux-wake-lock
    else
        warn "termux-wake-lock is not available (it comes from the Termux:API app); keep Termux in the foreground while this runs"
    fi

    note mkdir -p "$(dirname "$ROOTFS$inner")"
    note cp "$SCRIPT_PATH" "$ROOTFS$inner"
    # The inside stage writes the confs out of scripts/write-confs.sh, so that copy travels with the
    # script: a release tarball that holds only thor-install.sh cannot configure the realm.
    if [ "$CHECK" != 1 ]; then load_conf_lib; fi
    note cp "$CONF_LIB" "$(dirname "$ROOTFS$inner")/write-confs.sh"
    if [ "$CHECK" != 1 ]; then
        [ -f "$ROOTFS$inner" ] || die "could not put the script into the rootfs: $ROOTFS$inner"
        [ -f "$ROOTFS$(dirname "$inner")/write-confs.sh" ] || die "could not put $CONF_LIB into the rootfs: $ROOTFS$(dirname "$inner")/write-confs.sh"
        # The guest sees the copy only if this is the filesystem proot-distro boots. Asking from
        # inside costs one proot start and turns a bare "No such file or directory" from the guest's
        # bash into a statement of what is actually wrong.
        guest_has_path "$inner" || die_path_invisible "$inner"
    fi
    note proot-distro login "$ROOTFS_NAME" -- bash "$inner" "${args[@]}"

    step "Host side"
    note mkdir -p "$HOST_STATE"
    manifest_add "$HOME/start-wow-server.sh"
    manifest_add "$HOME/stop-wow-server.sh"
    manifest_add "$ROOTFS$inner"
    manifest_add "$ROOTFS$(dirname "$inner")/write-confs.sh"
    write_host_wrappers

    state_save
    apply_item_dbc_patch
    step "Host side finished"
    log "start with: ~/start-wow-server.sh   |   inspect with: bash thor-install.sh --status"
}

host_status() {
    step "Termux side"
    state_load || true
    state_apply_cli
    if [ -f "$(state_file)" ]; then ok "state file: $(state_file)"; else bad "no state file at $(state_file) (installed elsewhere? pass the same flags)"; fi
    if [ -d "$ROOTFS" ]; then
        ok "rootfs: $ROOTFS ($(human_size "$ROOTFS"))"
    else
        bad "rootfs missing: $ROOTFS"
    fi
    if [ -d "$ROOTFS$ROOT" ]; then
        ok "install root: $ROOT ($(human_size "$ROOTFS$ROOT"))"
    else
        bad "install root missing: $ROOT (inside the rootfs)"
    fi
    local w
    for w in "$HOME/start-wow-server.sh" "$HOME/stop-wow-server.sh"; do
        if [ -x "$w" ]; then ok "wrapper: $w"; else bad "wrapper missing: $w"; fi
    done
    log "free space in \$HOME: $(( $(df -Pk "$HOME" | awk 'NR == 2 {print $4}') / 1048576 )) GB"
    item_dbc_status
    if [ -d "$ROOTFS" ] && [ -f "$ROOTFS$INSIDE_SCRIPT_COPY" ]; then
        step "Inside the rootfs"
        if ! proot_login "$ROOTFS_NAME" -- bash "$INSIDE_SCRIPT_COPY" --inside --root "$ROOT" --status; then
            PROBLEMS=$((PROBLEMS + 1))
        fi
    else
        warn "cannot inspect the inside (no script copy at $ROOTFS$INSIDE_SCRIPT_COPY); if the rootfs on disk is not the one this distro boots, name it with THOR_ROOTFS_DIR (see --help)"
    fi
    summary_status
}

host_repair() {
    step "Termux side"
    host_preflight
    state_load || true
    state_apply_cli
    [ -d "$ROOTFS" ] || die "rootfs missing: $ROOTFS (install first)"
    choose_client_data
    # This copy is the one thing the host stage owns. Refresh it even when it exists: --repair may be
    # run from a newer script, and the inside stage is where missing helpers are detected and written.
    if [ ! -f "$ROOTFS$INSIDE_SCRIPT_COPY" ]; then
        warn "the script's copy is missing; writing it again"
    fi
    mkdir -p "$(dirname "$ROOTFS$INSIDE_SCRIPT_COPY")"
    cp "$SCRIPT_PATH" "$ROOTFS$INSIDE_SCRIPT_COPY"
    manifest_add "$ROOTFS$INSIDE_SCRIPT_COPY"
    # The conf-writing library travels with the script; without it the inside stage cannot write or
    # check a single conf.
    load_conf_lib
    cp "$CONF_LIB" "$(dirname "$ROOTFS$INSIDE_SCRIPT_COPY")/write-confs.sh"
    manifest_add "$(dirname "$ROOTFS$INSIDE_SCRIPT_COPY")/write-confs.sh"
    guest_has_path "$INSIDE_SCRIPT_COPY" || die_path_invisible "$INSIDE_SCRIPT_COPY"
    local w
    for w in "$HOME/start-wow-server.sh" "$HOME/stop-wow-server.sh"; do
        if [ -x "$w" ]; then ok "wrapper: $w"; else warn "recreating $w"; manifest_add "$w"; fi
    done
    write_host_wrappers
    step "Inside the rootfs"
    # The inside stage exits 0 when everything passes, 1 when the checks still have problems (which
    # is also what die() uses), and anything else when it could not start at all - so the code is
    # reported instead of guessing which of the two happened.
    local rc=0
    proot_login "$ROOTFS_NAME" -- bash "$INSIDE_SCRIPT_COPY" --inside --root "$ROOT" --repair || rc=$?
    if [ "$rc" = 0 ]; then
        ok "the inside repair finished"
    else
        warn "the inside repair exited $rc: the report above says why (it could not start, or problems remain)"
    fi
    apply_item_dbc_patch
    log "re-run --status to see the result"
}

host_uninstall() {
    step "Termux side"
    state_load || true
    state_apply_cli
    local purge="$PURGE_ROOTFS" keep="$KEEP_DB"
    local dump
    dump="$HOST_STATE/db-dump-$(date -u +%Y%m%dT%H%M%SZ).sql"

    step "Stop the server"
    if [ -f "$ROOTFS$ROOT/stop.sh" ]; then
        proot_login "$ROOTFS_NAME" -- "$ROOT/stop.sh" || warn "could not run the stop script (already stopped?)"
    else
        log "no stop script at $ROOT/stop.sh (nothing to stop)"
    fi

    step "Inside cleanup"
    if [ -f "$ROOTFS$INSIDE_SCRIPT_COPY" ]; then
        if [ "$keep" = 1 ]; then
            proot_login "$ROOTFS_NAME" -- bash "$INSIDE_SCRIPT_COPY" --inside --root "$ROOT" --uninstall --keep-db || warn "the inside cleanup did not run"
        else
            proot_login "$ROOTFS_NAME" -- bash "$INSIDE_SCRIPT_COPY" --inside --root "$ROOT" --uninstall || warn "the inside cleanup did not run"
        fi
        if [ "$keep" = 1 ] && [ -f "$ROOTFS$ROOT/.thor-state/db-dump.sql" ]; then
            note mkdir -p "$HOST_STATE"
            note mv "$ROOTFS$ROOT/.thor-state/db-dump.sql" "$dump"
            log "database dump kept at $dump (restore: see --help notes in the file header)"
        fi
    else
        log "no script copy inside the rootfs; skipping the inside cleanup"
    fi

    step "Removing the install root"
    if [ "$CHECK" = 1 ]; then
        note rm -rf "$ROOTFS$ROOT"
    elif [ -d "$ROOTFS$ROOT" ]; then
        safe_remove "$ROOTFS$ROOT" "$ROOTFS" && log "removed $ROOTFS$ROOT"
    else
        log "$ROOTFS$ROOT is already gone"
    fi

    step "Removing the files recorded in the host manifest"
    manifest_remove_all
    if [ -d "$ROOTFS/opt/thor" ]; then
        if [ "$CHECK" = 1 ]; then note rm -rf "$ROOTFS/opt/thor"; else safe_remove "$ROOTFS/opt/thor" "$ROOTFS" && log "removed $ROOTFS/opt/thor"; fi
    fi
    note rm -f "$HOST_STATE/manifest.txt"

    if [ "$purge" = 1 ]; then
        step "Removing the whole rootfs"
        proot_remove_rootfs "$ROOTFS_NAME" || warn "could not remove the rootfs; do it by hand: proot-distro remove $ROOTFS_NAME"
    else
        log "the Ubuntu rootfs is still there ($ROOTFS); it holds the apt packages"
        log "remove it completely with: bash thor-install.sh --uninstall --purge-rootfs"
    fi

    step "Done"
    log "state and any dump kept in $HOST_STATE"
    log "if you dumped the database, restore it with:"
    log "  proot-distro login $ROOTFS_NAME -- bash $INSIDE_SCRIPT_COPY --inside --install   # then"
    log "  proot-distro login $ROOTFS_NAME -- mysql --protocol=socket --socket=$SOCKET -uroot < <dump>"
}

# ---------------------------------------------------------------- inside stage: install

stage_inside() {
    step "Rootfs preflight"
    [ "$(id -u)" = "0" ] || die "run the inside stage as root (proot-distro login gives root)"
    [ "$(uname -m)" = "aarch64" ] || die "aarch64 expected, got $(uname -m)"
    have apt-get || die "no apt-get: is this the Ubuntu rootfs?"
    # shellcheck disable=SC1091  # /etc/os-release is dynamic and always present on Ubuntu
    log "os: $(. /etc/os-release 2>/dev/null && printf '%s %s' "$PRETTY_NAME" "$VERSION_CODENAME")"
    if [ "$CHECK" = 1 ]; then log "check mode: nothing will be changed"; fi
    log "install root: $ROOT"

    install_deps
    fetch_server
    refresh_custom_sql
    layout_check
    install_missing_libs || warn "some libraries could not be resolved; --status lists them"   # never aborts an install
    ensure_client_data
    db_start
    create_schema
    write_configs
    first_boot
    write_helpers
    state_save
    summary
}

install_deps() {
    step "Ubuntu packages"
    if [ ! -e "$POLICY_RC_D" ]; then
        note sh -c "printf '#!/bin/sh\nexit 101\n' > $POLICY_RC_D; chmod +x $POLICY_RC_D"
        manifest_add "$POLICY_RC_D"
    fi
    export DEBIAN_FRONTEND=noninteractive
    note apt-get update
    # Only the never-renamed packages are hardcoded; the libraries the prebuilt binaries
    # actually need are resolved from ldd afterwards (install_missing_libs), because Ubuntu
    # renamed several of them in 24.04 (libssl3 -> libssl3t64, libreadline8 -> libreadline8t64).
    note apt-get install -y --no-install-recommends ca-certificates curl unzip zstd \
        mysql-client mysql-server
    if [ "$FROM_SOURCE" = 1 ]; then
        # Same package set as upstream CI (.github/workflows/core-build-playerbots.yml:51-55);
        # libbz2-dev is required by deps/bzip2/CMakeLists.txt:15 on every configure.
        note apt-get install -y --no-install-recommends \
            git cmake ninja-build make gcc g++ clang lld patch \
            libboost-all-dev libssl-dev libbz2-dev libreadline-dev \
            libncurses-dev zlib1g-dev libmysqlclient-dev
    fi
}

fetch_server() {
    if [ -x "$ROOT/bin/worldserver" ] && [ "$FORCE" = 0 ] && [ "$FROM_SOURCE" = 0 ]; then
        step "Server files"
        log "already installed in $ROOT ($(human_size "$ROOT"))"
        return 0
    fi

    if [ "$FROM_SOURCE" = 1 ]; then
        step "Building from source (hours - the prebuilt artifact exists to avoid this)"
        if [ "$CHECK" = 1 ]; then
            log "would clone $CORE_REPO@$CORE_COMMIT + $PB_REPO@$PB_COMMIT into $ROOT/src-build and install into $ROOT"
            log "would fetch $SELF_REPO@$SELF_REF as a tarball for modules/mod-creature-gear, modules/mod-hardcore, modules/mod-survivor, modules/mod-mercenaries, modules/mod-runewords, modules/mod-creature-affixes, modules/mod-faction-invasion, modules/mod-dungeon-maps, modules/mod-hunter-killer, sql/custom/db_world, patches/playerbots-player-centric.patch and patches/invasion-stat-scale.patch"
            return 0
        fi
        local src="$ROOT/src-build"
        mkdir -p "$src/modules"
        fetch_git "$CORE_REPO" "$CORE_COMMIT" "$src"
        fetch_git "$PB_REPO" "$PB_COMMIT" "$src/modules/mod-playerbots"
        fetch_self_module "$src/modules" "$src/data/sql"
        apply_playerbots_patch "$src/modules/mod-playerbots" \
            "$src/.thor-patches/playerbots-player-centric.patch"
        apply_core_patch "$src" "$src/.thor-patches/invasion-stat-scale.patch"
        # -Wno-psabi: GCC >= 10.1 notes every function that passes or returns a class with a
        # zero-sized subobject (a homogeneous aggregate such as std::pair<float, float>), because
        # the C++17 ABI for those changed to match C++14 and objects from older C++17 builds
        # cannot be mixed with these. Nothing here is mixed - one compiler, one project - so the
        # notes are noise, and this is the same flag the workflow passes.
        cmake -S "$src" -B "$src/build" -G Ninja \
            -DCMAKE_INSTALL_PREFIX="$ROOT" -DCONF_DIR="$ROOT/etc" \
            -DCMAKE_BUILD_TYPE=RelWithDebInfo -DAPPS_BUILD=all -DTOOLS_BUILD=all \
            -DSCRIPTS=static -DMODULES=static -DBoost_USE_STATIC_LIBS=ON \
            -DCMAKE_CXX_FLAGS=-Wno-psabi
        cmake --build "$src/build" --parallel "$(nproc)"
        cmake --install "$src/build"
        SRC_DIR="$src"
        return 0
    fi

    step "Prebuilt linux/arm64 server"
    if [ "$CHECK" = 1 ]; then
        local code
        code=$(curl_gh -sIL -o /dev/null -w '%{http_code}' "$RELEASE_URL" 2>/dev/null || echo "000")
        log "release URL: $RELEASE_URL -> HTTP $code"
        if [ "$code" != "200" ]; then
            if [ -n "$GH_TOKEN_OPT" ]; then
                log "  not available yet: run .github/workflows/server-aarch64.yml from the Actions tab"
            else
                log "  not available yet, or the repository is private: run the workflow once, and if the"
                log "  repository is private pass --github-token TOKEN (or set THOR_GH_TOKEN)"
            fi
        fi
        return 0
    fi
    local tarball=/tmp/acore-server-arm64.tar.zst
    curl_gh -fL --retry 3 -o "$tarball" "$RELEASE_URL" \
        || die "download failed: $RELEASE_URL (run the server-aarch64 workflow once to publish a release; if the repository is private, pass --github-token; or re-run with --from-source)"
    local want="" got
    if curl_gh -fsL -o "$tarball.sha256" "$RELEASE_URL.sha256" 2>/dev/null && [ -s "$tarball.sha256" ]; then
        want=$(awk '{print $1}' "$tarball.sha256")
    elif [ -n "${ARTIFACT_SHA:-}" ]; then
        # No published hash. The hash this install recorded is the stronger pin anyway: it travels
        # with the install, not with whatever the release tag points at today.
        want="$ARTIFACT_SHA"
        log "no .sha256 beside the tarball; verifying against the hash recorded at install time"
    else
        rm -f "$tarball" "$tarball.sha256"
        die "no .sha256 beside $RELEASE_URL and no recorded artifact hash: refusing to unpack an unverified artifact (pass --release-url to a release that publishes one, or use --from-source)"
    fi
    got=$(sha256_file "$tarball")
    [ "$want" = "$got" ] || die "checksum mismatch: expected $want, got $got"
    ARTIFACT_SHA="$got"
    log "checksum ok: $got"
    mkdir -p "$ROOT"
    tar --zstd -xf "$tarball" -C "$ROOT"
    rm -f "$tarball" "$tarball.sha256"
    log "unpacked into $ROOT ($(human_size "$ROOT"))"
}

fetch_git() {   # fetch_git REPO COMMIT DEST
    local repo="$1" commit="$2" dest="$3"
    if [ -d "$dest/.git" ]; then
        log "source already present: $dest"
    else
        git clone --quiet "$repo" "$dest"
    fi
    git -C "$dest" fetch --quiet --depth 1 origin "$commit" \
        || die "cannot fetch $commit from $repo (is the commit still published?)"
    git -C "$dest" checkout --quiet --detach FETCH_HEAD
    log "source at $dest: $(git -C "$dest" rev-parse --short HEAD)"
}

apply_playerbots_patch() {   # apply_playerbots_patch MODULE-DIR PATCH-FILE
    local dest="$1" patch_file="$2"
    have patch || die "patch is needed to apply the player-centric bot distribution"
    [ -f "$patch_file" ] || die "missing player-centric bot patch: $patch_file"
    patch -p1 --batch -d "$dest" < "$patch_file" >/dev/null \
        || die "cannot apply $patch_file to $dest (upstream pin changed?)"
    log "applied player-centric bot distribution patch"
}

apply_core_patch() {   # apply_core_patch CORE-DIR PATCH-FILE
    local dest="$1" patch_file="$2"
    have patch || die "patch is needed to apply the invasion stat-scale patch"
    [ -f "$patch_file" ] || die "missing invasion stat-scale patch: $patch_file"
    patch -p1 --batch -d "$dest" < "$patch_file" >/dev/null \
        || die "cannot apply $patch_file to $dest (core pin changed?)"
    log "applied invasion stat-scale patch"
}

fetch_self_module() {   # fetch_self_module DEST-PARENT SQL-PARENT - this repo's module and custom SQL
    local parent="$1" sql_parent="${2:-}"
    have curl || die "curl is needed to fetch the module source (apt-get install curl)"
    resolve_self_ref
    mkdir -p "$parent"
    if [ -n "$GH_TOKEN_OPT" ]; then
        log "fetching $SELF_REPO@$SELF_REF as a tarball (private repository: using the token)"
    else
        log "fetching $SELF_REPO@$SELF_REF as a tarball"
    fi
    # No git here: the module and the custom SQL are two directories inside a repository that
    # carries the installer, the workflow and the design docs too, and a tarball fetch needs no
    # history and no checkout.
    local tarball
    tarball="$(mktemp)"
    curl_gh -fL --retry 3 -o "$tarball" "https://codeload.github.com/$SELF_REPO/tar.gz/$FETCH_REF" \
        || die "cannot download https://codeload.github.com/$SELF_REPO/tar.gz/$FETCH_REF (private? pass --github-token TOKEN or set THOR_GH_TOKEN)"
    # --strip-components=2 removes "<repo>-<ref>/modules/" so each tree lands as
    # $parent/<module-name>.
    tar -xzf "$tarball" --wildcards --strip-components=2 -C "$parent" \
        '*/modules/mod-creature-gear*' '*/modules/mod-hardcore*' \
        '*/modules/mod-survivor*' '*/modules/mod-mercenaries*' '*/modules/mod-runewords*' \
        '*/modules/mod-creature-affixes*' '*/modules/mod-faction-invasion*' \
        '*/modules/mod-dungeon-maps*' '*/modules/mod-hunter-killer*' \
        || { rm -f "$tarball"; die "cannot extract modules/mod-creature-gear, modules/mod-hardcore, modules/mod-survivor, modules/mod-mercenaries, modules/mod-runewords, modules/mod-creature-affixes, modules/mod-faction-invasion, modules/mod-dungeon-maps and modules/mod-hunter-killer out of $SELF_REPO@$SELF_REF"; }
    if [ -n "$sql_parent" ]; then
        # Same strip: "<repo>-<ref>/sql/custom/db_world/..." becomes
        # "<sql_parent>/custom/db_world/...", which is the CUSTOM include the base
        # database already registers.
        mkdir -p "$sql_parent"
        tar -xzf "$tarball" --wildcards --strip-components=2 -C "$sql_parent" '*/sql/custom*' \
            || { rm -f "$tarball"; die "cannot extract sql/custom/db_world out of $SELF_REPO@$SELF_REF"; }
        local n
        n=$(find "$sql_parent/custom/db_world" -maxdepth 1 -name '*.sql' 2>/dev/null | wc -l || true)
        [ -d "$sql_parent/custom/db_world" ] && [ "$n" -gt 0 ] \
            || { rm -f "$tarball"; die "$SELF_REPO@$SELF_REF carries no sql/custom/db_world/*.sql (wrong SELF_REF?)"; }
    fi
    # Keep the source patches outside modules/: the core's build scans modules/* as modules.
    # --strip-components=2 turns "<repo>-<ref>/patches/<name>" into "<patch_parent>/<name>".
    local patch_parent
    patch_parent="$(dirname "$parent")/.thor-patches"
    mkdir -p "$patch_parent"
    tar -xzf "$tarball" --wildcards --strip-components=2 -C "$patch_parent" '*/patches/*' \
        || { rm -f "$tarball"; die "cannot extract patches/ out of $SELF_REPO@$SELF_REF"; }
    [ -f "$patch_parent/playerbots-player-centric.patch" ] \
        || { rm -f "$tarball"; die "$SELF_REPO@$SELF_REF carries no patches/playerbots-player-centric.patch"; }
    [ -f "$patch_parent/invasion-stat-scale.patch" ] \
        || { rm -f "$tarball"; die "$SELF_REPO@$SELF_REF carries no patches/invasion-stat-scale.patch"; }
    rm -f "$tarball"
    [ -d "$parent/mod-creature-gear" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-creature-gear (wrong SELF_REF?)"
    [ -d "$parent/mod-hardcore" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-hardcore (wrong SELF_REF?)"
    [ -d "$parent/mod-survivor" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-survivor (wrong SELF_REF?)"
    [ -d "$parent/mod-mercenaries" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-mercenaries (wrong SELF_REF?)"
    [ -d "$parent/mod-runewords" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-runewords (wrong SELF_REF?)"
    [ -d "$parent/mod-creature-affixes" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-creature-affixes (wrong SELF_REF?)"
    [ -d "$parent/mod-faction-invasion" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-faction-invasion (wrong SELF_REF?)"
    [ -d "$parent/mod-dungeon-maps" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-dungeon-maps (wrong SELF_REF?)"
    [ -d "$parent/mod-hunter-killer" ] \
        || die "$SELF_REPO@$SELF_REF carries no modules/mod-hunter-killer (wrong SELF_REF?)"
    log "source at $parent/mod-creature-gear, $parent/mod-hardcore, $parent/mod-survivor, $parent/mod-mercenaries, $parent/mod-runewords, $parent/mod-creature-affixes, $parent/mod-faction-invasion, $parent/mod-dungeon-maps and $parent/mod-hunter-killer"
    [ -n "$sql_parent" ] && log "custom sql at $sql_parent/custom/db_world"
    return 0
}

refresh_custom_sql() {   # fetch only sql/custom from this repo into $SRC_DIR/data/sql
    # The prebuilt artifact carries sql/custom as a build-time snapshot, and fetch_server returns
    # early when the server is already installed, so a re-run would keep an old copy of the custom
    # SQL forever. Refresh it on every install and re-run: it is a few small files, and the DB
    # updater only ever reads them from $SRC_DIR/data/sql/custom.
    local sql_parent="${SRC_DIR:-$ROOT/src}/data/sql" url
    if [ "$FROM_SOURCE" = 1 ]; then
        # fetch_self_module already extracted sql/custom beside the source; a second fetch would
        # just download the same tarball again.
        return 0
    fi
    resolve_self_ref
    url="https://codeload.github.com/$SELF_REPO/tar.gz/$FETCH_REF"
    if [ "$CHECK" = 1 ]; then
        log "would fetch $SELF_REPO@$FETCH_REF sql/custom into $sql_parent"
        return 0
    fi
    if [ ! -d "$sql_parent" ]; then
        warn "no $sql_parent yet; skipping the custom sql refresh"
        return 0
    fi
    if ! have curl; then
        warn "curl is missing; keeping the custom sql already in $sql_parent"
        return 0
    fi
    local tarball
    tarball="$(mktemp)"
    if ! curl_gh -fL --retry 3 -o "$tarball" "$url"; then
        rm -f "$tarball"
        warn "cannot download $url; keeping the custom sql already in $sql_parent (private? pass --github-token TOKEN or set THOR_GH_TOKEN)"
        return 0
    fi
    # Same strip as fetch_self_module: "<repo>-<ref>/sql/custom/db_world/..." becomes
    # "$sql_parent/custom/db_world/...", the CUSTOM include the base database registers.
    if ! tar -xzf "$tarball" --wildcards --strip-components=2 -C "$sql_parent" '*/sql/custom*'; then
        rm -f "$tarball"
        warn "cannot extract sql/custom out of $SELF_REPO@$SELF_REF; keeping the custom sql already in $sql_parent"
        return 0
    fi
    rm -f "$tarball"
    local n=0
    if [ -d "$sql_parent/custom/db_world" ]; then
        n=$(find "$sql_parent/custom/db_world" -maxdepth 1 -name '*.sql' 2>/dev/null | wc -l || true)
    fi
    log "custom sql refreshed: ${n:-0} file(s) in $sql_parent/custom/db_world"
    return 0
}

choose_conf_dir() {   # choose_conf_dir - use the directory the binary actually reads
    # Extracting an artifact over an older source-build tree leaves both env/dist/etc and etc.
    # The binary's compile-time _CONF_DIR decides which one its modules read; prefer that path
    # when it lives inside this install, instead of blindly taking env/dist/etc.
    local baked
    baked=$(baked_conf_dir "$BIN_DIR/worldserver" 2>/dev/null || true)
    case "$baked" in
        "$ROOT"/*)
            if [ -d "$baked" ]; then CONF_DIR="$baked"; return; fi
            ;;
    esac
    if [ -d "$ROOT/etc" ]; then
        CONF_DIR="$ROOT/etc"
    else
        CONF_DIR="$ROOT/env/dist/etc"
    fi
}

layout_check() {
    step "Layout"
    if [ "$CHECK" = 1 ]; then
        log "would look for worldserver under $ROOT/{bin,env/dist/bin} and check its libraries"
        return 0
    fi
    local candidate
    BIN_DIR=""
    for candidate in "$ROOT/bin" "$ROOT/env/dist/bin"; do
        if [ -x "$candidate/worldserver" ]; then BIN_DIR="$candidate"; break; fi
    done
    [ -n "$BIN_DIR" ] || die "worldserver not found under $ROOT (expected bin/ or env/dist/bin/)"
    choose_conf_dir
    DATA_DIR="$ROOT/data"
    [ -n "$SRC_DIR" ] || SRC_DIR="$ROOT/src"
    log "binaries    : $BIN_DIR"
    log "configs     : $CONF_DIR"
    log "client data : $DATA_DIR"
    log "sql sources : $SRC_DIR"
    log "database    : $DB_DIR (socket $SOCKET)"

    local bin lib
    for bin in worldserver authserver; do
        lib=$(missing_libs "$BIN_DIR/$bin")
        if [ -n "$lib" ]; then
            warn "$bin is missing libraries: $(printf '%s' "$lib" | tr '\n' ' ')"
            warn "  install them, then re-run --status"
        fi
    done
    ensure_conf_dir_link
}

ensure_conf_dir_link() {   # module configs are read from the compile-time _CONF_DIR
    local baked
    baked=$(baked_conf_dir "$BIN_DIR/worldserver")
    [ -n "$baked" ] || return 0
    [ "$baked" = "$CONF_DIR" ] && return 0
    if [ -e "$baked" ]; then
        warn "the binary reads module configs from $baked, which exists but is not $CONF_DIR"
        return 0
    fi
    log "linking $baked -> $CONF_DIR (module configs come from the build-time path)"
    mkdir -p "$(dirname "$baked")"
    ln -s "$CONF_DIR" "$baked"
    manifest_add "$baked"
}

ensure_client_data() {
    step "Client data (dbc/maps/vmaps/mmaps)"
    if [ "$CHECK" = 1 ]; then
        log "would reuse $DATA_DIR, or fetch $DATA_SRC if dbc/ and maps/ are absent"
        return 0
    fi
    if [ -d "$DATA_DIR/dbc" ] && [ -d "$DATA_DIR/maps" ]; then
        log "already present: $DATA_DIR ($(human_size "$DATA_DIR"))"
        return 0
    fi
    case "$DATA_SRC" in
        none)
            warn "no client data requested; worldserver needs DataDir pointing at a directory with dbc/ and maps/"
            return 0
            ;;
        http*|ftp*)
            log "downloading $DATA_SRC"
            curl -fL --retry 3 -o /tmp/data.zip "$DATA_SRC" || die "client data download failed"
            local got
            got=$(sha256_file /tmp/data.zip)
            [ "$got" = "$DATA_SHA256" ] || die "client data checksum mismatch: expected $DATA_SHA256, got $got"
            log "checksum ok"
            ;;
        *)
            [ -f "$DATA_SRC" ] || die "no such file: $DATA_SRC"
            cp "$DATA_SRC" /tmp/data.zip
            ;;
    esac
    mkdir -p "$DATA_DIR"
    unzip -q -o /tmp/data.zip -d "$DATA_DIR"
    rm -f /tmp/data.zip
    if [ ! -d "$DATA_DIR/dbc" ] || [ ! -d "$DATA_DIR/maps" ]; then
        die "unzipped client data has no dbc/ and maps/ at the top level"
    fi
    log "installed: $(human_size "$DATA_DIR")"
}

create_schema() {
    step "Databases and user"
    # DB_PASS and ACCOUNT_PASS were settled by default_credentials() in main().
    if [ "$CHECK" = 1 ]; then
        log "would create acore_auth, acore_world, acore_characters and the MySQL user '$DB_USER'"
        log "(acore_playerbots is created by the module, which also applies its base SQL)"
        return 0
    fi
    if ! mysql_admin <<SQL
CREATE DATABASE IF NOT EXISTS acore_auth;
CREATE DATABASE IF NOT EXISTS acore_world;
CREATE DATABASE IF NOT EXISTS acore_characters;
# acore_playerbots is NOT created here: the module creates it and applies its base SQL, and a
# database that exists but is empty skips that base set. The grant below is what it needs.
CREATE USER IF NOT EXISTS '$DB_USER'@'127.0.0.1' IDENTIFIED BY '$DB_PASS';
ALTER USER '$DB_USER'@'127.0.0.1' IDENTIFIED BY '$DB_PASS';
GRANT ALL PRIVILEGES ON acore_auth.*       TO '$DB_USER'@'127.0.0.1';
GRANT ALL PRIVILEGES ON acore_world.*      TO '$DB_USER'@'127.0.0.1';
GRANT ALL PRIVILEGES ON acore_characters.* TO '$DB_USER'@'127.0.0.1';
GRANT ALL PRIVILEGES ON acore_playerbots.* TO '$DB_USER'@'127.0.0.1';
FLUSH PRIVILEGES;
SQL
    then
        tail -5 "$ROOT/logs/mysql.err" >&2 || true
        die "mysql rejected the schema setup above; the tail of $ROOT/logs/mysql.err follows it"
    fi
    # This query is the step's last command, so a failure here used to end the install with no output
    # at all - db_query sends the client's error to /dev/null. Say what happened instead.
    local schemas
    if ! schemas="$(db_query "SELECT SCHEMA_NAME FROM information_schema.SCHEMATA WHERE SCHEMA_NAME LIKE 'acore%'")"; then
        db_ping || warn "mysqld is not answering on $SOCKET any more"
        tail -5 "$ROOT/logs/mysql.err" >&2 || true
        die "the databases were created but the check query failed; the log tail is above (docs/RUNBOOK.md Part 10)"
    fi
    log "databases: $(printf '%s' "$schemas" | tr '\n' ' ')"
}

write_configs() {
    step "Configuration"
    if [ "$CHECK" = 1 ]; then
        log "would write $CONF_DIR/{authserver,worldserver}.conf, $CONF_DIR/modules/{playerbots,mod-creature-gear,mod_hardcore,mod-survivor,mod-runewords,mod-creature-affixes,mod-faction-invasion,mod-dungeon-maps,mod-hunter-killer,mod-mercenaries}.conf and $ROOT/logs"
        return 0
    fi
    [ -n "$BIN_DIR" ] || layout_check
    load_conf_lib
    local bind_ip="$LAN_IP"
    if [ -z "$bind_ip" ]; then bind_ip="127.0.0.1"; fi
    mkdir -p "$ROOT/logs"

    # The keys, the values and every repair live in scripts/write-confs.sh, beside the Docker
    # entrypoint that has to produce the same confs; this only maps the installer's variables onto
    # the library's inputs.
    WC_CONF_DIR="$CONF_DIR"
    WC_ROOT="$ROOT"
    WC_SRC_DIR="$SRC_DIR"
    WC_DATA_DIR="$DATA_DIR"
    WC_MYSQL_EXEC="$(command -v mysql)"
    WC_DB_USER="$DB_USER"
    WC_DB_PASS="$DB_PASS"
    WC_BOTS="$BOTS"
    WC_BIND_IP="$bind_ip"
    WC_NEAR_BOTS="$NEAR_BOTS"
    WC_NEAR_MIN_DISTANCE="$NEAR_MIN_DISTANCE"
    WC_NEAR_VISIT_MIN="$NEAR_VISIT_MIN"
    WC_NEAR_VISIT_MAX="$NEAR_VISIT_MAX"
    WC_NEAR_AWAY_MIN="$NEAR_AWAY_MIN"
    WC_NEAR_AWAY_MAX="$NEAR_AWAY_MAX"
    wc_write_all || die "the configs could not be written (the reason is above)"
}

first_boot() {
    step "First boot (populates the databases, then creates the GM account)"
    if [ "$CHECK" = 1 ]; then
        log "would run authserver + worldserver with stdin on a fifo, wait up to ${BOOT_TIMEOUT}s for 'World initialized',"
        log "then send: account create $ACCOUNT *** / account set gmlevel $ACCOUNT 3 -1 / server shutdown 1"
        return 0
    fi
    if ! world_console "$BOOT_TIMEOUT" \
            "account create $ACCOUNT $ACCOUNT_PASS" \
            "account set gmlevel $ACCOUNT 3 -1"; then
        FIRST_BOOT_OK=0
        warn "the first boot did not finish; watch $ROOT/logs/worldserver.out or start the server and try again"
        return 0
    fi
    if grep -qE 'Account created' "$ROOT/logs/worldserver.out"; then
        log "account '$ACCOUNT' created"
    else
        warn "could not confirm account creation; check the account table"
    fi
    [ -n "$LAN_IP" ] && realm_pin
    log "first boot finished"
}

write_helpers() {
    step "Start/stop scripts"
    if [ "$CHECK" = 1 ]; then
        log "would write $ROOT/{run.sh,stop.sh,start-db.sh,stop-db.sh,credentials.txt}"
        return 0
    fi
    umask 077
    cat > "$ROOT/credentials.txt" <<EOF
Created by thor-install.sh $SCRIPT_VERSION on $(date -u +%Y-%m-%dT%H:%M:%SZ)

database user : $DB_USER
database pass : $DB_PASS
gm account    : $ACCOUNT
gm password   : $ACCOUNT_PASS

MySQL root has no password over the unix socket $SOCKET (rootfs-local only).
Everything this install owns lives in $ROOT; see $STATE_DIR/manifest.txt for the rest.
EOF
    # umask only decides the mode of a file this run creates; a re-run truncates an older one and
    # keeps whatever mode it had.
    chmod 600 "$ROOT/credentials.txt"
    umask 022

    cat > "$ROOT/start-db.sh" <<EOF
#!/usr/bin/env bash
set -euo pipefail
mkdir -p "$RUN_DIR" "$DB_DIR" "$ROOT/logs"
chown mysql:mysql "$DB_DIR" "$RUN_DIR"
    if ! mysqladmin --protocol=socket --socket="$SOCKET" ping >/dev/null 2>&1; then
    # A server that is still shutting down holds the datadir; starting a second one over it fails
    # to lock, or leaves both flushing the same pages.
    if pgrep -x mysqld >/dev/null 2>&1; then
        for _ in \$(seq 1 120); do
            pgrep -x mysqld >/dev/null 2>&1 || break
            sleep 1
        done
        if pgrep -x mysqld >/dev/null 2>&1; then
            echo "a mysqld is running but not answering on $SOCKET; stop it and re-run (docs/RUNBOOK.md Part 10)" >&2
            exit 1
        fi
    fi
    # --innodb-use-native-aio=0: proot has no libaio, and with native AIO on InnoDB's first write
    # hangs while the server still answers ping (see docs/RUNBOOK.md Part 10).
    mysqld --user=mysql --datadir="$DB_DIR" --socket="$SOCKET" \\
           --bind-address=127.0.0.1 --port=3306 --skip-name-resolve \\
           --innodb-use-native-aio=0 \\
           --pid-file="$RUN_DIR/mysqld.pid" --log-error="$ROOT/logs/mysql.err" --daemonize
fi
for _ in \$(seq 1 60); do
    mysqladmin --protocol=socket --socket="$SOCKET" ping >/dev/null 2>&1 && exit 0
    sleep 1
done
echo "mysqld did not come up; see $ROOT/logs/mysql.err" >&2
exit 1
EOF

    cat > "$ROOT/stop-db.sh" <<EOF
#!/usr/bin/env bash
mysqladmin --protocol=socket --socket="$SOCKET" shutdown 2>/dev/null || true
# mysqladmin returns as soon as the shutdown is accepted, while InnoDB is still writing out and the
# datadir is still locked: a start that follows immediately would race the shutdown for it.
for _ in \$(seq 1 60); do
    pgrep -x mysqld >/dev/null 2>&1 || exit 0
    sleep 1
done
echo "mysqld is still running after 60s; see $ROOT/logs/mysql.err" >&2
EOF

    cat > "$ROOT/run.sh" <<EOF
#!/usr/bin/env bash
# Authserver + worldserver, with the world restarting if it dies. Ctrl-C stops everything.
set -uo pipefail
cd "$ROOT" || exit 1
"$ROOT/start-db.sh" || exit 1
"$BIN_DIR/authserver" -c "$CONF_DIR/authserver.conf" > logs/authserver.out 2>&1 &
AS_PID=\$!
WS_PID=""
cleanup() {
    echo "stopping..."
    trap - INT TERM
    [ -n "\$WS_PID" ] && kill \$WS_PID 2>/dev/null
    kill \$AS_PID 2>/dev/null
    wait 2>/dev/null
    "$ROOT/stop-db.sh"
    exit 0
}
trap cleanup INT TERM
while true; do
    # stdin is held open on purpose: a backgrounded job gets /dev/null, and the console then reads
    # EOF in a loop and reprints its "AC>" prompt forever. The pipeline's last element is the
    # server, so $! and wait still refer to it.
    tail -f /dev/null | "$BIN_DIR/worldserver" -c "$CONF_DIR/worldserver.conf" &
    WS_PID=\$!
    wait \$WS_PID
    echo "worldserver exited with \$?; restarting in 10s (Ctrl-C to stop)"
    sleep 10
done
EOF

    cat > "$ROOT/stop.sh" <<EOF
#!/usr/bin/env bash
cd "$ROOT" || exit 1
# run.sh restarts the world when it dies, so the loop has to go first: its INT/TERM trap stops both
# servers and then the database. Killing the binaries on their own just makes the loop bring them
# straight back, which is what "stop" used to do.
if pgrep -f "$ROOT/run.sh" >/dev/null 2>&1; then
    pkill -f "$ROOT/run.sh" 2>/dev/null || true
    for i in \$(seq 1 20); do
        pgrep -f "$ROOT/run.sh" >/dev/null 2>&1 || break
        sleep 1
    done
fi
pkill -f "$BIN_DIR/worldserver" 2>/dev/null || true
pkill -f "$BIN_DIR/authserver" 2>/dev/null || true
sleep 2
"$ROOT/stop-db.sh"
EOF
    cat > "$ROOT/set-bots.sh" <<EOF
#!/usr/bin/env bash
# set-bots.sh CONF [N] [STATE] - read or set the random bot count in a playerbots.conf.
# Min and Max move together: the start script offers one number, and a narrower window would only
# change how the population drifts after startup. STATE is the installer's state file, updated so
# --status and --repair agree with the config; the world reads the config at its next start.
set -euo pipefail
conf="\${1:?usage: set-bots.sh CONF [N] [STATE]}"
n="\${2:-}"
state="\${3:-}"
[ -f "\$conf" ] || { echo "no \$conf: the artifact was built without the module" >&2; exit 1; }
read_key() { grep -E "^[[:space:]]*Playerbots\.\$1[[:space:]]*=" "\$conf" | tail -1 | sed -E 's/^[^=]*=[[:space:]]*//; s/[[:space:]]*#.*\$//'; }
if [ -z "\$n" ]; then
    echo "min=\$(read_key MinRandomBots) max=\$(read_key MaxRandomBots)"
    exit 0
fi
case "\$n" in *[!0-9]*) echo "refusing '\$n': the bot count is a number" >&2; exit 2 ;; esac
[ "\$n" -le 2000 ] || { echo "refusing \$n: the range is 0-2000" >&2; exit 2; }
for key in MinRandomBots MaxRandomBots; do
    if grep -qE "^[[:space:]]*#?[[:space:]]*Playerbots\.\$key[[:space:]]*=" "\$conf"; then
        sed -i -E "s|^[[:space:]]*#?[[:space:]]*(Playerbots\.\$key)[[:space:]]*=.*|\1 = \$n|" "\$conf"
    else
        printf 'Playerbots.%s = %s\n' "\$key" "\$n" >> "\$conf"
    fi
done
if [ -n "\$state" ] && [ -f "\$state" ]; then
    if grep -q '^BOTS=' "\$state"; then
        sed -i -E "s|^BOTS=.*|BOTS=\$n|" "\$state"
    else
        printf 'BOTS=%s\n' "\$n" >> "\$state"
    fi
fi
echo "min=\$(read_key MinRandomBots) max=\$(read_key MaxRandomBots)"
EOF
    cat > "$ROOT/set-ratio.sh" <<EOF
#!/usr/bin/env bash
# set-ratio.sh CONF [HORDE_PCT] [STATE] - read or set the randombot faction split.
# The two keys are one decision, so only the Horde side is given and Alliance is the remainder: the
# pair can never be left summing to something other than 100. STATE is the installer's state file,
# updated so --status and --repair agree with the config; the world reads it at its next start.
set -euo pipefail
conf="\${1:?usage: set-ratio.sh CONF [HORDE_PCT] [STATE]}"
pct="\${2:-}"
state="\${3:-}"
[ -f "\$conf" ] || { echo "no \$conf: the artifact was built without the module" >&2; exit 1; }
read_key() { grep -E "^[[:space:]]*Playerbots\\.\$1[[:space:]]*=" "\$conf" | tail -1 | sed -E 's/^[^=]*=[[:space:]]*//; s/[[:space:]]*#.*\$//'; }
if [ -z "\$pct" ]; then
    echo "alliance=\$(read_key RandomBotAllianceRatio) horde=\$(read_key RandomBotHordeRatio)"
    exit 0
fi
case "\$pct" in *[!0-9]*) echo "refusing '\$pct': the ratio is a percentage" >&2; exit 2 ;; esac
[ "\${#pct}" -le 3 ] || { echo "refusing \$pct: the ratio is 0-100" >&2; exit 2; }
pct=\$((10#\$pct))
[ "\$pct" -le 100 ] || { echo "refusing \$pct: the ratio is 0-100" >&2; exit 2; }
alliance=\$((100 - pct))
for pair in "RandomBotHordeRatio=\$pct" "RandomBotAllianceRatio=\$alliance"; do
    key="\${pair%%=*}"; val="\${pair#*=}"
    if grep -qE "^[[:space:]]*#?[[:space:]]*Playerbots\\.\$key[[:space:]]*=" "\$conf"; then
        sed -i -E "s|^[[:space:]]*#?[[:space:]]*(Playerbots\\.\$key)[[:space:]]*=.*|\\1 = \$val|" "\$conf"
    else
        printf 'Playerbots.%s = %s\\n' "\$key" "\$val" >> "\$conf"
    fi
done
if [ -n "\$state" ] && [ -f "\$state" ]; then
    if grep -q '^HORDE_RATIO=' "\$state"; then
        sed -i -E "s|^HORDE_RATIO=.*|HORDE_RATIO=\$pct|" "\$state"
    else
        printf 'HORDE_RATIO=%s\\n' "\$pct" >> "\$state"
    fi
fi
echo "alliance=\$(read_key RandomBotAllianceRatio) horde=\$(read_key RandomBotHordeRatio)"
EOF
    chmod +x "$ROOT/run.sh" "$ROOT/stop.sh" "$ROOT/start-db.sh" "$ROOT/stop-db.sh" "$ROOT/set-bots.sh" "$ROOT/set-ratio.sh"
    log "wrote $ROOT/run.sh, $ROOT/stop.sh, $ROOT/set-bots.sh, $ROOT/set-ratio.sh (and the two database helpers)"
}

summary() {
    step "Summary"
    if [ "$CHECK" = 1 ]; then
        log "check mode finished; nothing was changed"
        return 0
    fi
    if [ "$FIRST_BOOT_OK" = 0 ]; then
        warn "the first boot did not finish; run $ROOT/run.sh and watch $ROOT/logs/worldserver.out"
    fi
    cat <<EOF
server      : $ROOT   (binaries $BIN_DIR, configs $CONF_DIR)
database    : $DB_DIR, socket $SOCKET
bots        : $BOTS (Playerbots.MinRandomBots / MaxRandomBots)
gm account  : $ACCOUNT / $ACCOUNT_PASS  (also in $ROOT/credentials.txt)
bind        : ${LAN_IP:-127.0.0.1}   (loopback unless --lan-ip was given)

Manage it
  inspect : bash thor-install.sh --status      (exit 1 when something needs repair)
  repair  : bash thor-install.sh --repair
  remove  : bash thor-install.sh --uninstall [--keep-db] [--purge-rootfs]
  start   : ~/start-wow-server.sh [--bots N]   (stop: ~/stop-wow-server.sh)

Next steps
  1. prove it with a PC 3.3.5a client before touching the launcher: re-run with
     --lan-ip <thor-lan-ip>, set "set realmlist <thor-lan-ip>" in the client's
     Data/<locale>/realmlist.wtf, log in, then re-run without --lan-ip.
  2. launcher client half: docs/LAUNCHER-HOSTING-DESIGN.md section 3.
EOF
}

summary_status() {   # the last line of a check run: exit 1 when anything needs repair
    if [ "$PROBLEMS" -gt 0 ]; then
        printf '\nFAIL  %d problem(s) found\n' "$PROBLEMS"
        exit 1
    fi
    if [ "$FIXES" -gt 0 ]; then
        printf '\nok    all checks pass (%d fix(es) applied)\n' "$FIXES"
    else
        printf '\nok    all checks pass\n'
    fi
}

# ---------------------------------------------------------------- inside stage: checks

inside_status() {
    state_load || true
    state_apply_cli
    echo
    run_checks 0
    summary_status
}

inside_repair() {
    state_load || true
    state_apply_cli
    echo
    run_checks 1
    local repaired="$FIXES"
    PROBLEMS=0
    echo
    log "re-checking after $repaired fix(es)"
    run_checks 0
    state_save
    summary_status
}

check_needs_root() { [ "$(id -u)" = "0" ]; }

run_checks() {   # run_checks FIX(0|1)
    local fix="${1:-0}"
    step "Components"
    # --repair loads the old state file first; state written before the config-dir fix still points
    # at env/dist/etc. Recover the layout from disk and ask the binary which _CONF_DIR it reads.
    layout_dirs

    # 1. binaries
    local bin missing_any=0
    for bin in worldserver authserver; do
        if [ -x "$BIN_DIR/$bin" ]; then ok "binary: $BIN_DIR/$bin"; else bad "binary missing: $BIN_DIR/$bin"; missing_any=1; fi
    done
    if [ "$missing_any" = 1 ]; then
        if [ "$fix" = 1 ]; then
            warn "re-downloading the server (--force)"
            FIXES=$((FIXES + 1))
            FORCE=1
            fetch_server || true
            layout_dirs
        fi
    else
        local bin2 lib
        for bin2 in worldserver authserver; do
            lib=$(missing_libs "$BIN_DIR/$bin2")
            if [ -n "$lib" ]; then
                bad "$bin2 needs libraries: $(printf '%s' "$lib" | tr '\n' ' ')"
                if [ "$fix" = 1 ]; then
                    FIXES=$((FIXES + 1))
                    install_missing_libs || true
                fi
            else
                ok "$bin2 loads its libraries"
            fi
        done
    fi

    # 2. configs
    local ws="$CONF_DIR/worldserver.conf" as="$CONF_DIR/authserver.conf" pb="$CONF_DIR/modules/playerbots.conf"
    local cg="$CONF_DIR/modules/mod-creature-gear.conf" hc="$CONF_DIR/modules/mod_hardcore.conf"
    local sv="$CONF_DIR/modules/mod-survivor.conf"
    local rw="$CONF_DIR/modules/mod-runewords.conf"
    local ca="$CONF_DIR/modules/mod-creature-affixes.conf"
    local fvi="$CONF_DIR/modules/mod-faction-invasion.conf"
    local dm="$CONF_DIR/modules/mod-dungeon-maps.conf"
    local hk="$CONF_DIR/modules/mod-hunter-killer.conf"
    local pw="$CONF_DIR/modules/mod-mercenaries.conf"
    if [ -f "$ws" ] && [ -f "$as" ] && [ -f "$pb" ] && [ -f "$cg" ] && [ -f "$hc" ] && [ -f "$sv" ] && [ -f "$rw" ] && [ -f "$ca" ] && [ -f "$fvi" ] && [ -f "$dm" ] && [ -f "$hk" ] && [ -f "$pw" ]; then
        ok "configs present: worldserver.conf, authserver.conf, modules/playerbots.conf, modules/mod-creature-gear.conf, modules/mod_hardcore.conf, modules/mod-survivor.conf, modules/mod-runewords.conf, modules/mod-creature-affixes.conf, modules/mod-faction-invasion.conf, modules/mod-dungeon-maps.conf, modules/mod-hunter-killer.conf, modules/mod-mercenaries.conf"
    else
        bad "configs incomplete (worldserver.conf/authserver.conf/modules/playerbots.conf/modules/mod-creature-gear.conf/modules/mod_hardcore.conf/modules/mod-survivor.conf/modules/mod-runewords.conf/modules/mod-creature-affixes.conf/modules/mod-faction-invasion.conf/modules/mod-dungeon-maps.conf/modules/mod-hunter-killer.conf/modules/mod-mercenaries.conf)"
        if [ "$fix" = 1 ]; then FIXES=$((FIXES + 1)); warn "rewriting the configs"; write_configs || true; fi
    fi
    local key problems=0
    for key in DataDir LogsDir SourceDirectory MySQLExecutable BindIP; do
        if [ -z "$(conf_get_unquoted "$ws" "$key" 2>/dev/null)" ]; then bad "worldserver.conf: $key is empty"; problems=1; fi
    done
    if [ "$problems" = 0 ] && [ -f "$ws" ]; then ok "worldserver.conf: DataDir/SourceDirectory/BindIP set"; fi
    if [ "$fix" = 1 ] && [ "$problems" = 1 ]; then write_configs || true; fi
    if [ -f "$ws" ]; then
        # Travel settings the installer writes. An older config, or one edited by hand, can hold the
        # blizzlike 0/0/32.0, which costs the player travel time on every flight. TaxiFlightSpeed is
        # validated by the core as 0.01 < v <= 50 (WorldConfig.cpp), and 32.0 is the stock value, so
        # only something above it can be the installer's setting.
        local ifp afp tfs travel_wrong=0
        ifp="$(conf_get "$ws" InstantFlightPaths)"
        if [ "$ifp" = 2 ]; then
            ok "worldserver.conf: InstantFlightPaths=$ifp"
        else
            bad "worldserver.conf: InstantFlightPaths is '$ifp', expected 2"
            travel_wrong=1
        fi
        afp="$(conf_get "$ws" AllFlightPaths)"
        if [ "$afp" = 1 ]; then
            ok "worldserver.conf: AllFlightPaths=$afp"
        else
            bad "worldserver.conf: AllFlightPaths is '$afp', expected 1"
            travel_wrong=1
        fi
        tfs="$(conf_get "$ws" TaxiFlightSpeed)"
        if awk -v v="$tfs" 'BEGIN { exit !(v ~ /^[0-9]+(\.[0-9]+)?$/ && v + 0 > 32 && v + 0 <= 50) }'; then
            ok "worldserver.conf: TaxiFlightSpeed=$tfs"
        else
            bad "worldserver.conf: TaxiFlightSpeed is '$tfs', expected a number in (32, 50]"
            travel_wrong=1
        fi
        if [ "$travel_wrong" = 1 ] && [ "$fix" = 1 ]; then
            FIXES=$((FIXES + 1))
            set_conf "$ws" InstantFlightPaths 2
            set_conf "$ws" AllFlightPaths     1
            set_conf "$ws" TaxiFlightSpeed    50.0
            ok "worldserver.conf travel keys set to InstantFlightPaths=2 AllFlightPaths=1 TaxiFlightSpeed=50.0"
        fi
    fi
    if [ -f "$pb" ] && [ -n "$HORDE_RATIO" ]; then
        # The conf always holds a decimal, and a state file written before set-ratio.sh normalised its
        # input can hold 010 or 08, so the comparison and the write both use the number. Comparing
        # the raw text rewrote the pair on every run and could never clear the failure: the fix
        # stored 10 and the very next check asked whether 10 equalled "010".
        local horde=''
        case "$HORDE_RATIO" in
        [0-9] | [0-9][0-9] | [0-9][0-9][0-9]) horde=$((10#${HORDE_RATIO})) ;;
        esac
        if [ -z "$horde" ] || [ "$horde" -gt 100 ]; then
            bad "state HORDE_RATIO is not a percentage 0-100: $HORDE_RATIO"
        elif [ "$(conf_get "$pb" Playerbots.RandomBotHordeRatio)" != "$horde" ]; then
            bad "playerbots.conf horde ratio is $(conf_get "$pb" Playerbots.RandomBotHordeRatio), state says $horde"
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                set_conf "$pb" Playerbots.RandomBotHordeRatio "$horde"
                set_conf "$pb" Playerbots.RandomBotAllianceRatio "$((100 - horde))"
                ok "faction split set to $((100 - horde))/$horde (alliance/horde)"
            fi
        else
            # A conf that matches state is still worth reporting - and the pair is only right when
            # Alliance is the remainder, which set-ratio.sh guarantees and a hand edit need not.
            local alliance
            alliance="$(conf_get "$pb" Playerbots.RandomBotAllianceRatio)"
            if [ "$alliance" != "$((100 - horde))" ]; then
                bad "playerbots.conf faction split is $alliance/$horde (alliance/horde), which does not sum to 100"
                if [ "$fix" = 1 ]; then
                    FIXES=$((FIXES + 1))
                    set_conf "$pb" Playerbots.RandomBotAllianceRatio "$((100 - horde))"
                    ok "alliance side reset to $((100 - horde))"
                fi
            else
                ok "playerbots.conf faction split = $alliance/$horde (alliance/horde)"
            fi
        fi
    elif [ -f "$pb" ]; then
        ok "playerbots.conf faction split = $(conf_get "$pb" Playerbots.RandomBotAllianceRatio)/$(conf_get "$pb" Playerbots.RandomBotHordeRatio) (alliance/horde)"
    fi
    if [ -f "$pb" ] && [ "$(conf_get "$pb" Playerbots.MaxRandomBots)" != "$BOTS" ]; then
        bad "playerbots.conf bots is $(conf_get "$pb" Playerbots.MaxRandomBots), state says $BOTS"
        if [ "$fix" = 1 ]; then FIXES=$((FIXES + 1)); set_conf "$pb" Playerbots.MinRandomBots "$BOTS"; set_conf "$pb" Playerbots.MaxRandomBots "$BOTS"; ok "bots set to $BOTS"; fi
    else
        ok "playerbots.conf bots = ${BOTS}"
    fi
    if [ -f "$hc" ]; then
        local hc_policy
        hc_policy="$(conf_get "$hc" Hardcore.DeathPolicy)"
        case "$hc_policy" in
            ghost|archive|delete) ok "mod_hardcore.conf: DeathPolicy=$hc_policy" ;;
            *)
                bad "mod_hardcore.conf: DeathPolicy is '$hc_policy' (expected ghost, archive or delete)"
                if [ "$fix" = 1 ]; then FIXES=$((FIXES + 1)); set_conf "$hc" Hardcore.DeathPolicy ghost; ok "DeathPolicy set to ghost"; fi
                ;;
        esac
    fi
    if [ -f "$sv" ] && load_conf_lib 1; then
        # Every key the module reads, with the range it accepts. A missing key is filled with the
        # module's own fallback at load and a bad one is ignored the same way, so a config that
        # still starts the server can be wrong here without saying so. The two are reported apart:
        # an absent key means the live conf is older than the artifact, a bad one means it says
        # something the module will not take.
        local sv_default sv_key sv_val sv_bad="" sv_absent=""
        for sv_default in "${SURVIVOR_CONF_DEFAULTS[@]}"; do
            sv_key="${sv_default%%=*}"
            sv_val="$(conf_get "$sv" "$sv_key")"
            if [ -z "$sv_val" ]; then sv_absent="$sv_absent $sv_key"
            elif ! survivor_value_ok "$sv_key" "$sv_val"; then sv_bad="$sv_bad $sv_key=$sv_val"; fi
        done
        if [ -z "$sv_bad" ] && [ -z "$sv_absent" ]; then
            ok "mod-survivor.conf: Enable=$(conf_get "$sv" Survivor.Enable) MinLevelToFlag=$(conf_get "$sv" Survivor.MinLevelToFlag) DropEquipped=$(conf_get "$sv" Survivor.DropEquipped) DropBags=$(conf_get "$sv" Survivor.DropBags) ApplyToBots=$(conf_get "$sv" Survivor.ApplyToBots)"
        else
            if [ -n "$sv_bad" ]; then bad "mod-survivor.conf: unusable value(s):$sv_bad"; fi
            if [ -n "$sv_absent" ]; then bad "mod-survivor.conf: key(s) the live file predates:$sv_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$sv" survivor_value_ok mod-survivor.conf "${SURVIVOR_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$rw" ] && load_conf_lib 1; then
        # Same contract as the survivor block above: one key per line the module reads, with the
        # range it accepts. A sweep interval under the module's 200 ms floor is raised, not refused,
        # so an out-of-range value here is a conf that says something the module will not take.
        local rw_default rw_key rw_val rw_bad="" rw_absent=""
        for rw_default in "${RUNEWORD_CONF_DEFAULTS[@]}"; do
            rw_key="${rw_default%%=*}"
            rw_val="$(conf_get "$rw" "$rw_key")"
            if [ -z "$rw_val" ]; then rw_absent="$rw_absent $rw_key"
            elif ! runeword_value_ok "$rw_key" "$rw_val"; then rw_bad="$rw_bad $rw_key=$rw_val"; fi
        done
        if [ -z "$rw_bad" ] && [ -z "$rw_absent" ]; then
            ok "mod-runewords.conf: Enable=$(conf_get "$rw" Runewords.Enable) SweepIntervalMs=$(conf_get "$rw" Runewords.SweepIntervalMs) ApplyWhenDead=$(conf_get "$rw" Runewords.ApplyWhenDead) Announce=$(conf_get "$rw" Runewords.Announce)"
        else
            if [ -n "$rw_bad" ]; then bad "mod-runewords.conf: unusable value(s):$rw_bad"; fi
            if [ -n "$rw_absent" ]; then bad "mod-runewords.conf: key(s) the live file predates:$rw_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$rw" runeword_value_ok mod-runewords.conf "${RUNEWORD_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$ca" ] && load_conf_lib 1; then
        local ca_default ca_key ca_val ca_bad="" ca_absent=""
        for ca_default in "${CREATURE_AFFIXES_CONF_DEFAULTS[@]}"; do
            ca_key="${ca_default%%=*}"
            ca_val="$(conf_get "$ca" "$ca_key")"
            if [ -z "$ca_val" ]; then ca_absent="$ca_absent $ca_key"
            elif ! creature_affixes_value_ok "$ca_key" "$ca_val"; then ca_bad="$ca_bad $ca_key=$ca_val"; fi
        done
        if [ -z "$ca_bad" ] && [ -z "$ca_absent" ]; then
            ok "mod-creature-affixes.conf: Enable=$(conf_get "$ca" CreatureAffixes.Enable) Prefix=$(conf_get "$ca" CreatureAffixes.PrefixChance)% Affix=$(conf_get "$ca" CreatureAffixes.AffixChance)% Size=$(conf_get "$ca" CreatureAffixes.SizeChance)%"
        else
            if [ -n "$ca_bad" ]; then bad "mod-creature-affixes.conf: unusable value(s):$ca_bad"; fi
            if [ -n "$ca_absent" ]; then bad "mod-creature-affixes.conf: key(s) the live file predates:$ca_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$ca" creature_affixes_value_ok mod-creature-affixes.conf "${CREATURE_AFFIXES_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$fvi" ] && load_conf_lib 1; then
        local fvi_default fvi_key fvi_val fvi_bad="" fvi_absent=""
        for fvi_default in "${FACTION_INVASION_CONF_DEFAULTS[@]}"; do
            fvi_key="${fvi_default%%=*}"
            fvi_val="$(conf_get "$fvi" "$fvi_key")"
            if [ -z "$fvi_val" ]; then fvi_absent="$fvi_absent $fvi_key"
            elif ! faction_invasion_value_ok "$fvi_key" "$fvi_val"; then fvi_bad="$fvi_bad $fvi_key=$fvi_val"; fi
        done
        if [ -z "$fvi_bad" ] && [ -z "$fvi_absent" ]; then
            ok "mod-faction-invasion.conf: Enable=$(conf_get "$fvi" FactionInvasion.Enable) Chance=$(conf_get "$fvi" FactionInvasion.ChancePercent)% Duration=$(conf_get "$fvi" FactionInvasion.DurationMinutes)m Cooldown=$(conf_get "$fvi" FactionInvasion.CooldownMinutes)m"
        else
            if [ -n "$fvi_bad" ]; then bad "mod-faction-invasion.conf: unusable value(s):$fvi_bad"; fi
            if [ -n "$fvi_absent" ]; then bad "mod-faction-invasion.conf: key(s) the live file predates:$fvi_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$fvi" faction_invasion_value_ok mod-faction-invasion.conf "${FACTION_INVASION_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$dm" ] && load_conf_lib 1; then
        local dm_default dm_key dm_val dm_bad="" dm_absent=""
        for dm_default in "${DUNGEON_MAPS_CONF_DEFAULTS[@]}"; do
            dm_key="${dm_default%%=*}"
            dm_val="$(conf_get "$dm" "$dm_key")"
            if [ -z "$dm_val" ]; then dm_absent="$dm_absent $dm_key"
            elif ! dungeon_maps_value_ok "$dm_key" "$dm_val"; then dm_bad="$dm_bad $dm_key=$dm_val"; fi
        done
        if [ -z "$dm_bad" ] && [ -z "$dm_absent" ]; then
            ok "mod-dungeon-maps.conf: Enable=$(conf_get "$dm" DungeonMaps.Enable) ReturnItem=$(conf_get "$dm" DungeonMaps.ReturnItemEntry) Scaling=$(conf_get "$dm" DungeonMaps.ScalingEnable) Loot=$(conf_get "$dm" DungeonMaps.LootScalingEnable) Satchel=$(conf_get "$dm" DungeonMaps.BossSatchelEnable) Modifiers=$(conf_get "$dm" DungeonMaps.MapModifiersEnable)"
        else
            if [ -n "$dm_bad" ]; then bad "mod-dungeon-maps.conf: unusable value(s):$dm_bad"; fi
            if [ -n "$dm_absent" ]; then bad "mod-dungeon-maps.conf: key(s) the live file predates:$dm_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$dm" dungeon_maps_value_ok mod-dungeon-maps.conf "${DUNGEON_MAPS_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$hk" ] && load_conf_lib 1; then
        local hk_default hk_key hk_val hk_bad="" hk_absent=""
        for hk_default in "${HUNTER_KILLER_CONF_DEFAULTS[@]}"; do
            hk_key="${hk_default%%=*}"
            hk_val="$(conf_get "$hk" "$hk_key")"
            if [ -z "$hk_val" ]; then hk_absent="$hk_absent $hk_key"
            elif ! hunter_killer_value_ok "$hk_key" "$hk_val"; then hk_bad="$hk_bad $hk_key=$hk_val"; fi
        done
        if [ -z "$hk_bad" ] && [ -z "$hk_absent" ]; then
            ok "mod-hunter-killer.conf: Enable=$(conf_get "$hk" HunterKiller.Enable) Chance=$(conf_get "$hk" HunterKiller.ChancePercent)% MaxHunters=$(conf_get "$hk" HunterKiller.MaxHunters) AccountPool=$(conf_get "$hk" HunterKiller.AccountPoolSize)"
        else
            if [ -n "$hk_bad" ]; then bad "mod-hunter-killer.conf: unusable value(s):$hk_bad"; fi
            if [ -n "$hk_absent" ]; then bad "mod-hunter-killer.conf: key(s) the live file predates:$hk_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$hk" hunter_killer_value_ok mod-hunter-killer.conf "${HUNTER_KILLER_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$CONF_DIR/modules/mod-mercenaries.conf" ] &&
       { [ -f "$CONF_DIR/modules/mod-pawn.conf" ] || [ -f "$CONF_DIR/modules/mod-pawn.conf.dist" ]; }; then
        # The module was mod-pawn before it was mod-mercenaries. The core loads every modules/*.conf,
        # so the old file keeps being read while nothing looks at its Pawn.* keys. Only once the new
        # conf exists: an install without the module keeps whatever it had.
        bad "mod-mercenaries.conf: the stale mod-pawn.conf from the module's old name is still here"
        if [ "$fix" = 1 ]; then
            rm -f "$CONF_DIR/modules/mod-pawn.conf" "$CONF_DIR/modules/mod-pawn.conf.dist"
            FIXES=$((FIXES + 1))
            ok "mod-mercenaries.conf: removed the stale mod-pawn.conf"
        fi
    fi
    if [ -f "$pw" ] && load_conf_lib 1; then
        local pw_default pw_key pw_val pw_bad="" pw_absent=""
        for pw_default in "${MERCENARY_CONF_DEFAULTS[@]}"; do
            pw_key="${pw_default%%=*}"
            pw_val="$(conf_get "$pw" "$pw_key")"
            if [ -z "$pw_val" ]; then pw_absent="$pw_absent $pw_key"
            elif ! mercenary_value_ok "$pw_key" "$pw_val"; then pw_bad="$pw_bad $pw_key=$pw_val"; fi
        done
        # Outside the `$pw_bad` branch on purpose: a conf whose scalars are all fine is exactly the
        # one an older install has, and it still has no temperament block to append.
        if [ "$fix" = 1 ]; then
            mercenary_append_missing_conf "$pw" "$CONF_DIR/modules/mod-mercenaries.conf.dist"
        fi
        if [ -z "$pw_bad" ] && [ -z "$pw_absent" ]; then
            ok "mod-mercenaries.conf: Enable=$(conf_get "$pw" Mercenary.Enable) MaxMercenaries=$(conf_get "$pw" Mercenary.MaxMercenaries) LevelWindow=$(conf_get "$pw" Mercenary.LevelWindow) Featured=$(conf_get "$pw" Mercenary.FeaturedMin)-$(conf_get "$pw" Mercenary.FeaturedMax) Refresh=$(conf_get "$pw" Mercenary.PoolRefreshMinMinutes)-$(conf_get "$pw" Mercenary.PoolRefreshMaxMinutes)min"
        else
            if [ -n "$pw_bad" ]; then bad "mod-mercenaries.conf: unusable value(s):$pw_bad"; fi
            if [ -n "$pw_absent" ]; then bad "mod-mercenaries.conf: key(s) the live file predates:$pw_absent (the artifact ships them; --repair appends the shipped defaults)"; fi
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                conf_defaults "$pw" mercenary_value_ok mod-mercenaries.conf "${MERCENARY_CONF_DEFAULTS[@]}"
            fi
        fi
    fi
    if [ -f "$pb" ]; then
        if grep -qE '^[[:space:]]*Playerbots\.RandomBotNearPlayers[[:space:]]*=' "$pb"; then
            ok "playerbots.conf: near-player distribution = $(conf_get "$pb" Playerbots.RandomBotNearPlayers)"
            # Every key the mode reads, with the value the installer writes. A config from an older
            # install can be missing the newer ones, which the binary then fills with its own
            # defaults - so name them rather than silently accepting the difference.
            local near_pair near_key near_val near_missing=0
            for near_pair in \
                "RandomBotNearPlayersLevelRange=3" \
                "RandomBotNearPlayersFollowInterval=120" \
                "RandomBotNearPlayersMinDistance=$NEAR_MIN_DISTANCE" \
                "RandomBotNearPlayersSameFaction=1" \
                "RandomBotNearPlayersMaxPerPlayer=$NEAR_BOTS" \
                "RandomBotNearPlayersZoneTraffic=1" \
                "RandomBotNearPlayersZoneVisitMinTime=$NEAR_VISIT_MIN" \
                "RandomBotNearPlayersZoneVisitMaxTime=$NEAR_VISIT_MAX" \
                "RandomBotNearPlayersZoneAwayMinTime=$NEAR_AWAY_MIN" \
                "RandomBotNearPlayersZoneAwayMaxTime=$NEAR_AWAY_MAX"
            do
                near_key="${near_pair%%=*}"
                near_val="${near_pair#*=}"
                if grep -qE "^[[:space:]]*Playerbots\\.${near_key}[[:space:]]*=" "$pb"; then
                    # Present is not the same as right: a default that changes here has to reach a
                    # device that already carries the key, or the new default never applies. Only a
                    # superseded installer default is replaced - a value that was never written by
                    # the installer is somebody's tuning (SameFaction 0, a different level window),
                    # and reverting it would be the repair fighting the user.
                    local near_now near_stale
                    near_now="$(conf_get "$pb" "Playerbots.$near_key")"
                    [ "$near_now" = "$near_val" ] && continue
                    near_stale="$(stale_near_value "$near_key")"
                    case " $near_stale " in
                        *" $near_now "*)
                            bad "playerbots.conf: $near_key is the old default $near_now, the installer now writes $near_val"
                            if [ "$fix" = 1 ]; then
                                FIXES=$((FIXES + 1))
                                set_conf "$pb" "Playerbots.$near_key" "$near_val"
                                ok "$near_key set to $near_val"
                            fi
                            ;;
                        *)
                            log "playerbots.conf: $near_key is $near_now (set by hand; the installer default is $near_val)"
                            ;;
                    esac
                    continue
                fi

                near_missing=1
                bad "playerbots.conf: $near_key missing (old artifact or config)"
                if [ "$fix" = 1 ]; then
                    FIXES=$((FIXES + 1))
                    set_conf "$pb" "Playerbots.$near_key" "$near_val"
                    ok "$near_key set to $near_val"
                fi
            done
            if [ "$near_missing" = 0 ]; then
                ok "playerbots.conf: zone bots max=$(conf_get "$pb" Playerbots.RandomBotNearPlayersMaxPerPlayer) min-distance=$(conf_get "$pb" Playerbots.RandomBotNearPlayersMinDistance) traffic=$(conf_get "$pb" Playerbots.RandomBotNearPlayersZoneTraffic) visit=$(conf_get "$pb" Playerbots.RandomBotNearPlayersZoneVisitMinTime)-$(conf_get "$pb" Playerbots.RandomBotNearPlayersZoneVisitMaxTime)s away=$(conf_get "$pb" Playerbots.RandomBotNearPlayersZoneAwayMinTime)-$(conf_get "$pb" Playerbots.RandomBotNearPlayersZoneAwayMaxTime)s"
            fi
            if grep -qE '^[[:space:]]*Playerbots\.RandomBotNearPlayers(Radius|InnerCount|OuterRadius|ZoneCount)[[:space:]]*=' "$pb"; then
                warn "playerbots.conf: twin-ring keys are still in the config; the current build ignores them"
                if [ "$fix" = 1 ]; then
                    FIXES=$((FIXES + 1))
                    sed -i -E '/^[[:space:]]*Playerbots\.RandomBotNearPlayers(Radius|InnerCount|OuterRadius|ZoneCount)[[:space:]]*=/d' "$pb"
                    ok "twin-ring keys removed"
                fi
            fi
        else
            bad "playerbots.conf: RandomBotNearPlayers missing (artifact built without the player-centric patch?)"
            if [ "$fix" = 1 ]; then
                FIXES=$((FIXES + 1))
                set_conf "$pb" Playerbots.RandomBotNearPlayers 1
                set_conf "$pb" Playerbots.RandomBotNearPlayersLevelRange 3
                set_conf "$pb" Playerbots.RandomBotNearPlayersFollowInterval 120
                set_conf "$pb" Playerbots.RandomBotNearPlayersMinDistance "$NEAR_MIN_DISTANCE"
                set_conf "$pb" Playerbots.RandomBotNearPlayersSameFaction 1
                set_conf "$pb" Playerbots.RandomBotNearPlayersMaxPerPlayer "$NEAR_BOTS"
                set_conf "$pb" Playerbots.RandomBotNearPlayersZoneTraffic 1
                set_conf "$pb" Playerbots.RandomBotNearPlayersZoneVisitMinTime "$NEAR_VISIT_MIN"
                set_conf "$pb" Playerbots.RandomBotNearPlayersZoneVisitMaxTime "$NEAR_VISIT_MAX"
                set_conf "$pb" Playerbots.RandomBotNearPlayersZoneAwayMinTime "$NEAR_AWAY_MIN"
                set_conf "$pb" Playerbots.RandomBotNearPlayersZoneAwayMaxTime "$NEAR_AWAY_MAX"
                ok "near-player distribution keys added"
            fi
        fi
    fi
    ensure_conf_dir_link

    # 3. helper scripts
    local helper missing_helper=0
    for helper in run.sh stop.sh start-db.sh stop-db.sh set-bots.sh set-ratio.sh; do
        if [ -x "$ROOT/$helper" ]; then
            ok "helper: $helper"
        else
            bad "helper missing or not executable: $ROOT/$helper"
            missing_helper=1
        fi
    done
    if [ "$missing_helper" = 1 ] && [ "$fix" = 1 ]; then
        FIXES=$((FIXES + 1))
        warn "rewriting the generated helper scripts"
        write_helpers || true
    fi

    # 4. client data and SQL sources
    local d
    for d in dbc maps vmaps mmaps; do
        if [ -d "$DATA_DIR/$d" ]; then ok "client data: $d"; else
            bad "client data missing: $DATA_DIR/$d"
            if [ "$fix" = 1 ]; then FIXES=$((FIXES + 1)); ensure_client_data || true; fi
        fi
    done
    for d in "$SRC_DIR/data/sql" "$SRC_DIR/modules/mod-playerbots/data/sql" "$SRC_DIR/modules/mod-creature-gear/data/sql" "$SRC_DIR/modules/mod-survivor/data/sql" "$SRC_DIR/modules/mod-creature-affixes/data/sql" "$SRC_DIR/modules/mod-faction-invasion/data/sql" "$SRC_DIR/modules/mod-dungeon-maps/data/sql" "$SRC_DIR/modules/mod-hunter-killer/data/sql"; do
        if [ -d "$d" ]; then ok "sql sources: $d"; else
            bad "sql sources missing: $d (the DB updater cannot run)"
            if [ "$fix" = 1 ]; then warn "re-run the install to restore them: bash thor-install.sh --force"; fi
        fi
    done
    local sql_name sql_label sql_file
    # Only the families that ship. The graveyard patch was generated, reviewed and reverted
    # (docs/GRAVEYARDS-DESIGN.md), so probing for it would report a permanent failure.
    for sql_name in loot_bags runewords travel_portals wotlkskate; do
        case "$sql_name" in
            loot_bags)      sql_label="loot-bag patch" ;;
            runewords)      sql_label="runeword patch" ;;
            travel_portals) sql_label="travel-portal patch" ;;
            wotlkskate)     sql_label="Skate fall-protection patch" ;;
        esac
        sql_file="$(find "$SRC_DIR/data/sql/custom/db_world" -maxdepth 1 -name "${sql_name}_*.sql" -print -quit 2>/dev/null || true)"
        if [ -n "$sql_file" ]; then
            ok "sql sources: $sql_label ($(basename "$sql_file"))"
        else
            bad "$sql_label missing: $SRC_DIR/data/sql/custom/db_world/${sql_name}_*.sql"
            if [ "$fix" = 1 ]; then warn "re-run the install to restore it: bash thor-install.sh --force"; fi
        fi
    done

    # 5. database
    if ! have mysql; then
        bad "mysql client not found (is this the rootfs?)"
    else
        if db_ping; then
            ok "mysqld answering on $SOCKET"
        else
            bad "mysqld is not answering on $SOCKET"
            if [ "$fix" = 1 ]; then
                if check_needs_root; then FIXES=$((FIXES + 1)); db_start || true; else warn "starting mysqld needs root"; fi
            fi
        fi
        if db_ping; then
            local s
            for s in acore_auth acore_world acore_characters; do
                if db_schema_exists "$s"; then ok "schema: $s"; else
                    bad "schema missing: $s"
                    if [ "$fix" = 1 ] && check_needs_root; then FIXES=$((FIXES + 1)); create_schema || true; fi
                fi
            done
            local world_tables
            world_tables=$(db_table_count acore_world)
            if [ "${world_tables:-0}" -gt 0 ]; then
                ok "acore_world has $world_tables tables"
            else
                bad "acore_world is empty: the first boot never populated it"
                if [ "$fix" = 1 ]; then
                    FIXES=$((FIXES + 1))
                    warn "running the first boot again to populate the databases"
                    first_boot || true
                fi
            fi
            if [ -n "$ACCOUNT" ]; then
                if [ "$(db_query "SELECT COUNT(*) FROM acore_auth.account WHERE username='$ACCOUNT'")" = "1" ]; then
                    ok "account: $ACCOUNT"
                else
                    bad "account missing: $ACCOUNT"
                    if [ "$fix" = 1 ] && [ "${world_tables:-0}" -gt 0 ]; then
                        FIXES=$((FIXES + 1))
                        if world_console 300 "account create $ACCOUNT $ACCOUNT_PASS" "account set gmlevel $ACCOUNT 3 -1"; then
                            ok "account $ACCOUNT created"
                        else
                            bad "could not create $ACCOUNT"
                        fi
                    fi
                fi
            fi
        fi
    fi

    # 6. processes
    local pattern
    for pattern in worldserver authserver; do
        if pgrep -f "$BIN_DIR/$pattern" >/dev/null 2>&1; then ok "$pattern is running"; else log "--    $pattern is not running"; fi
    done
}

layout_dirs() {   # recover BIN_DIR/CONF_DIR/DATA_DIR/SRC_DIR from what exists on disk
    local candidate
    BIN_DIR=""
    for candidate in "$ROOT/bin" "$ROOT/env/dist/bin"; do
        if [ -d "$candidate" ]; then BIN_DIR="$candidate"; break; fi
    done
    choose_conf_dir
    DATA_DIR="$ROOT/data"
    [ -n "$SRC_DIR" ] || SRC_DIR="$ROOT/src"
}

# The prebuilt server is linked against ubuntu-24.04-arm (see .github/workflows/server-aarch64.yml),
# so a library it needs has to come from that release when the rootfs is a newer one. MySQL is the
# case that bites: 24.04 ships 8.0 with soname libmysqlclient.so.21, 25.04 moved to 8.4, and ICU went
# from .so.74 to .so.76 - same library, different soname, so apt in the newer release cannot satisfy
# a binary built against the older one no matter which package it installs.
REFERENCE_RELEASE="noble"
REFERENCE_VERSION="24.04"
# Over TLS, and that is the whole of the guarantee: the pool .deb is installed with apt-get, but
# a package installed by path is not signature-checked, so this is transport trust only. Keep it
# https, and override with THOR_PORTS_MIRROR only for a mirror you trust as much.
PORTS_MIRROR="${THOR_PORTS_MIRROR:-https://ports.ubuntu.com/ubuntu-ports}"

reference_deb_for_soname() {   # pool path of the deb in $REFERENCE_RELEASE that carries the soname
    case "$1" in
        libmysqlclient.so.21)
            echo "pool/main/m/mysql-8.0/libmysqlclient21_8.0.36-2ubuntu3_arm64.deb" ;;
        libicuuc.so.74|libicui18n.so.74|libicudata.so.74)
            echo "pool/main/i/icu/libicu74_74.2-1ubuntu3.1_arm64.deb" ;;
        *)  echo "" ;;
    esac
}

soname_resolves() {   # soname_resolves SONAME - can the loader find it *now*?
    local soname="$1" dir
    if have ldconfig && ldconfig -p 2>/dev/null | grep -q "[[:space:]]$soname[[:space:]]"; then
        return 0
    fi
    # No ldconfig, or its cache is stale: look where the loader looks.
    for dir in /lib /usr/lib /lib/aarch64-linux-gnu /usr/lib/aarch64-linux-gnu; do
        [ -e "$dir/$soname" ] && return 0
    done
    return 1
}

refresh_ld_cache() {   # dpkg's triggers do this, but they are easily skipped inside proot
    have ldconfig && ldconfig >/dev/null 2>&1 || true
}

install_reference_deb() {   # install_reference_deb SONAME - take that library from $REFERENCE_RELEASE
    local soname="$1" path deb out
    path=$(reference_deb_for_soname "$soname")
    [ -n "$path" ] || return 1
    [ "$(uname -m)" = "aarch64" ] || return 1    # the pool paths above are arm64
    have curl || return 1
    have apt-get || return 1
    deb="/tmp/${path##*/}"
    if [ "$CHECK" = 1 ]; then
        note "curl -fsSL $PORTS_MIRROR/$path -o $deb && apt-get install -y ./$deb   # for $soname"
        return 0
    fi
    log "taking ${path##*/} from Ubuntu $REFERENCE_VERSION, which is what the server was built against"
    rm -f "$deb"
    if ! curl -fsSL --retry 3 -o "$deb" "$PORTS_MIRROR/$path" || [ ! -s "$deb" ]; then
        warn "could not download $PORTS_MIRROR/$path"
        return 1
    fi
    # apt, not dpkg: the deb declares dependencies that a later release may only carry under
    # another name, and only apt fetches them. Its output is kept rather than discarded, because
    # swallowing it is what turns a fixable dependency into a bare "cannot open shared object
    # file" with nothing after it.
    if ! out=$(cd /tmp && apt-get install -y "./${path##*/}" 2>&1); then
        warn "installing ${path##*/} failed:"
        while IFS= read -r line; do warn "  $line"; done <<< "$(printf '%s\n' "$out" | tail -5)"
        rm -f "$deb"
        return 1
    fi
    rm -f "$deb"
    refresh_ld_cache
    return 0
}

packages_for_soname() {   # candidate packages for a soname, best first
    case "$1" in
        libssl.so.*|libcrypto.so.*) echo "libssl3t64 libssl3" ;;
        libreadline.so.*)           echo "libreadline8t64 libreadline8" ;;
        libbz2.so.*)                echo "libbz2-1.0" ;;
        liblzma.so.*)               echo "liblzma5" ;;
        libzstd.so.*)               echo "libzstd1" ;;
        libicuuc.so.*|libicui18n.so.*|libicudata.so.*) echo "libicu74" ;;
        libz.so.*)                  echo "zlib1g" ;;
        libncurses.so.*)            echo "libncurses6" ;;
        libncursesw.so.*)           echo "libncursesw6" ;;
        libtinfo.so.*)              echo "libtinfo6" ;;
        libcrypt.so.*)              echo "libcrypt1" ;;
        libboost_*.so.*)            echo "libboost-all-dev" ;;
        libmysqlclient.so.*)        echo "libmysqlclient21 libmysqlclient-dev mysql-client-core-8.0" ;;
        libstdc++.so.*)             echo "libstdc++6" ;;
        libgcc_s.so.*)              echo "libgcc-s1" ;;
        *)                          echo "" ;;
    esac
}

install_for_soname() {   # first candidate apt accepts *and* which leaves the soname loadable
    local soname="$1" candidate
    for candidate in $(packages_for_soname "$soname"); do
        if [ "$CHECK" = 1 ]; then
            note "apt-get install -y --no-install-recommends $candidate   # for $soname"
            return 0
        fi
        apt-get install -y --no-install-recommends "$candidate" >/dev/null 2>&1 || continue
        refresh_ld_cache
        # apt succeeding is not the answer to the question. On a release that renamed the library
        # the package installs a *different* soname, the binary keeps failing to load, and the
        # install has to keep looking rather than report success.
        if soname_resolves "$soname"; then
            log "installed $candidate for $soname"
            return 0
        fi
        log "$candidate does not provide $soname on this release"
    done
    if install_reference_deb "$soname" && soname_resolves "$soname"; then
        ok "$soname: installed from Ubuntu $REFERENCE_VERSION"
        return 0
    fi
    return 1
}

install_missing_libs() {   # what the binaries cannot load, resolved from ldd not from guesswork
    local bin libs soname unresolved=""
    for bin in worldserver authserver; do
        libs=$(missing_libs "$BIN_DIR/$bin")
        [ -n "$libs" ] || continue
        for soname in $libs; do
            if install_for_soname "$soname"; then
                ok "$bin: package installed for $soname"
            else
                unresolved="$unresolved $soname"
            fi
        done
    done
    if [ -n "$unresolved" ]; then
        warn "no known package for:$unresolved - install them by hand, then re-run --status"
        return 1
    fi
    return 0
}

# ---------------------------------------------------------------- inside stage: uninstall

inside_uninstall() {
    state_load || true
    state_apply_cli
    if [ -z "$BIN_DIR" ]; then layout_dirs; fi

    step "Stopping the server"
    if have pkill; then
        if pkill -f "$BIN_DIR/worldserver" 2>/dev/null; then log "stopped worldserver"; else log "worldserver was not running"; fi
        if pkill -f "$BIN_DIR/authserver" 2>/dev/null; then log "stopped authserver"; else log "authserver was not running"; fi
    fi

    if [ "$KEEP_DB" = 1 ]; then
        step "Dumping the databases"
        if [ "$CHECK" = 1 ]; then
            note "mysqldump the acore_* schemas to $STATE_DIR/db-dump.sql"
        elif have mysqldump; then
            mkdir -p "$STATE_DIR"
            umask 077
            local s schemas=""
            for s in acore_auth acore_world acore_characters acore_playerbots; do
                if db_schema_exists "$s"; then schemas="$schemas $s"; fi
            done
            if [ -n "$schemas" ]; then
                # shellcheck disable=SC2086  # $schemas is a deliberate word list
                if mysqldump --protocol=socket --socket="$SOCKET" -uroot --single-transaction --routines --events \
                        --databases $schemas > "$STATE_DIR/db-dump.sql"; then
                    log "dumped$schemas to $STATE_DIR/db-dump.sql ($(human_size "$STATE_DIR/db-dump.sql"))"
                else
                    warn "mysqldump failed; is the database running?"
                fi
            else
                warn "no acore_* schema found; nothing to dump"
            fi
            umask 022
        else
            warn "mysqldump not available; skipping the dump"
        fi
    fi

    step "Removing files recorded in the manifest"
    if [ "$CHECK" = 1 ]; then
        note "remove the paths in $STATE_DIR/manifest.txt"
    else
        manifest_remove_all
    fi

    step "Stopping the database"
    if [ "$KEEP_DB" = 1 ]; then
        log "keeping $DB_DIR - the host moves the dump out and the install root is removed next"
    fi
    if [ "$CHECK" = 0 ] && db_ping; then db_stop; log "stopped mysqld"; fi

    if [ "$KEEP_DB" = 1 ]; then
        log "database directory $DB_DIR will be removed with the install root; the dump is what survives"
    fi
    log "inside cleanup done; the host stage removes $ROOT and the script copy"
}

# ---------------------------------------------------------------- entry point

main() {
    parse_args "$@"
    default_credentials
    case "$ACTION" in
        install)
            if [ "$MODE" = "host" ]; then host_install; else stage_inside; fi
            ;;
        repair)
            if [ "$MODE" = "host" ]; then host_repair; else inside_repair; fi
            ;;
        uninstall)
            if [ "$MODE" = "host" ]; then host_uninstall; else inside_uninstall; fi
            ;;
        status)
            if [ "$MODE" = "host" ]; then host_status; else inside_status; fi
            ;;
        *) die "unknown action: $ACTION" ;;
    esac
}

if [ "${BASH_SOURCE[0]}" = "$0" ]; then
    main "$@"
fi
