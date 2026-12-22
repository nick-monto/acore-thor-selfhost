#!/usr/bin/env python3
"""Build the dungeon-map catalog from LFGDungeons.dbc and the pinned world dumps.

The catalog is committed so ``gen_dungeon_maps.py --check`` can verify the SQL
without requiring client DBC files in CI.  Run this tool on a host that has the
3.3.5a DBC extraction and a checkout of the pinned core:

    python3 scripts/dungeon-maps/build_catalog.py \
        --dbc-dir /path/to/dbc \
        --core ../azerothcore-wotlk

The output is ``scripts/dungeon-maps/dungeon_maps_catalog.json``.

Slices are keyed by a wing layout (normal LFG entry name), shared by the normal
and heroic LFG entries for that layout.  A layout with 1-3 credited bosses is
atomic; a layout with 4+ bosses is split into slices of roughly three bosses
(two to four each).  Named dungeons use curated progression groups below.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
DEFAULT_OUT = HERE / "dungeon_maps_catalog.json"

LFG_TYPE_DUNGEON = 1
LFG_TYPE_HEROIC = 5
LFG_FLAG_SEASONAL = 0x4

# Curated progression groups for the named dungeons.  Names are matched against
# DungeonEncounter.dbc's encounter names for the LFG wing.
#   (slice display name, [encounter names], optional encounter names)
CURATED_SLICES: dict[str, list[tuple[str, list[str], list[str]]]] = {
    "deadmines": [
        ("Approach", ["Rhahk'zor", "Sneed", "Gilnid"], []),
        ("Depths", ["Mr. Smite", "Captain Greenskin", "Edwin VanCleef"], ["Cookie"]),
    ],
    "blackrock_depths_upper_city": [
        (
            "Detention/Ring A",
            ["Lord Roccor", "Houndmaster Grebmar", "Ring of Law", "Pyromancer Loregrain"],
            [],
        ),
        (
            "Detention/Ring B",
            ["Lord Incendius", "Warder Stilgiss", "Fineous Darkvire", "Bael'Gar"],
            [],
        ),
        ("Halls A", ["General Angerforge", "Golem Lord Argelmach", "Hurley Blackbreath"], []),
        ("Halls B", ["Phalanx", "Ribbly Screwspigot", "Plugger Spazzring"], []),
        (
            "Upper City",
            ["Ambassador Flamelash", "The Seven", "Magmus", "Emperor Dagran Thaurissan"],
            [],
        ),
    ],
    "lower_blackrock_spire": [
        ("Lower A", ["Highlord Omokk", "Shadow Hunter Vosh'gajin", "War Master Voone"], []),
        ("Lower B", ["Mother Smolderweb", "Urok Doomhowl", "Quartermaster Zigris"], []),
        ("Upper", ["Gizrul the Slavener", "Halycon", "Overlord Wyrmthalak"], []),
    ],
    "uldaman": [
        ("Excavation", ["Revelosh", "The Lost Dwarves", "Ironaya"], []),
        ("Inner Sanctum", ["Ancient Stone Keeper", "Galgann Firehammer"], []),
        ("Titan Chamber", ["Grimlok", "Archaedas"], []),
    ],
    "scholomance": [
        ("Lower A", ["Kirtonos the Herald", "Jandice Barov", "Rattlegore"], []),
        ("Lower B", ["Marduk Blackpool", "Vectus", "Ras Frostwhisper"], []),
        ("Upper A", ["Instructor Malicia", "Doctor Theolen Krastinov", "Lorekeeper Polkelt"], []),
        (
            "Upper B",
            ["The Ravenian", "Lord Alexei Barov", "Lady Illucia Barov", "Darkmaster Gandling"],
            [],
        ),
    ],
}

CURATED_UNLOCK_LEVELS: dict[str, list[int]] = {
    "deadmines": [15, 18],
    "blackrock_depths_upper_city": [51, 53, 55, 57, 59],
    "lower_blackrock_spire": [55, 57, 59],
    "uldaman": [35, 38, 41],
    "scholomance": [55, 57, 59, 60],
}

# Scripted event dungeons whose encounter sequence cannot be entered mid-way
# without the instance script's event state; keep them atomic even at 4 bosses.
CURATED_ATOMIC_LAYOUTS: set[str] = {
    "the_culling_of_stratholme",
    "halls_of_stone",
    "the_oculus",
}

# Curated interior starts where the first encounter is dynamically spawned and
# has no static `creature` row.
CURATED_STARTS: dict[str, list[float]] = {}


def slug(text: str) -> str:
    value = re.sub(r"[^a-z0-9]+", "_", text.lower()).strip("_")
    return value or "dungeon"


def read_dbc(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    magic, records, fields, record_size, string_size = struct.unpack_from("<4sIIII", data, 0)
    if magic != b"WDBC":
        raise SystemExit(f"{path}: not a WDBC file")
    strings_start = 20 + records * record_size
    strings = data[strings_start : strings_start + string_size]
    return records, record_size, data[20 : 20 + records * record_size] + strings


def dbc_string(blob: bytes, strings_start: int, offset: int) -> str:
    if offset == 0:
        return ""
    end = blob.find(b"\0", strings_start + offset)
    if end < 0:
        end = len(blob)
    return blob[strings_start + offset : end].decode("utf-8", errors="replace")


def parse_lfg_dbc(path: Path) -> list[dict]:
    records, record_size, blob = read_dbc(path)
    strings_start = records * record_size
    entries = []
    for index in range(records):
        record = blob[index * record_size : (index + 1) * record_size]
        lfg_id = struct.unpack_from("<I", record, 0)[0]
        name = dbc_string(blob, strings_start, struct.unpack_from("<I", record, 4)[0])
        min_level, max_level, target, target_min, target_max, map_id, difficulty, flags, type_id = (
            struct.unpack_from("<9I", record, 72)
        )
        expansion = struct.unpack_from("<I", record, 116)[0]
        group_id = struct.unpack_from("<I", record, 124)[0]
        entries.append(
            {
                "id": lfg_id,
                "name": name,
                "min_level": min_level,
                "max_level": max_level,
                "target_level": target,
                "target_min": target_min,
                "target_max": target_max,
                "map_id": map_id,
                "difficulty": difficulty,
                "flags": flags,
                "type_id": type_id,
                "expansion": expansion,
                "group_id": group_id,
            }
        )
    return entries


def parse_encounter_dbc(path: Path) -> dict[int, dict]:
    records, record_size, blob = read_dbc(path)
    strings_start = records * record_size
    entries = {}
    for index in range(records):
        record = blob[index * record_size : (index + 1) * record_size]
        encounter_id, map_id, difficulty, _order, encounter_index = struct.unpack_from("<5I", record, 0)
        name = dbc_string(blob, strings_start, struct.unpack_from("<I", record, 20)[0])
        entries[encounter_id] = {
            "id": encounter_id,
            "map_id": map_id,
            "difficulty": difficulty,
            "encounter_index": encounter_index,
            "name": name,
        }
    return entries


def parse_sql_table(path: Path, table: str) -> tuple[list[str], list[list[str]]]:
    text = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(rf"CREATE TABLE `{re.escape(table)}` \((.*?)\n\) ENGINE", text, re.S)
    if not match:
        raise SystemExit(f"{path}: no CREATE TABLE for {table}")
    columns = [
        m.group(1)
        for line in match.group(1).splitlines()
        if (m := re.match(r"\s*`(\w+)`", line))
    ]
    width = len(columns)
    rows: list[list[str]] = []
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith("("):
            continue
        if line.endswith(",") or line.endswith(";"):
            line = line[:-1]
        fields = next(csv.reader([line[1:-1]], quotechar="'", escapechar="\\", doublequote=False))
        if len(fields) != width:
            raise SystemExit(f"{path}: row has {len(fields)} fields, expected {width}: {line[:100]}")
        rows.append(fields)
    return columns, rows


def col(columns: list[str], name: str) -> int:
    try:
        return columns.index(name)
    except ValueError:
        raise SystemExit(f"column `{name}` missing") from None


def load_instance_encounters(core: Path) -> dict[int, dict]:
    columns, rows = parse_sql_table(core / "data/sql/base/db_world/instance_encounters.sql", "instance_encounters")
    i_entry = col(columns, "entry")
    i_type = col(columns, "creditType")
    i_credit = col(columns, "creditEntry")
    i_last = col(columns, "lastEncounterDungeon")
    i_comment = col(columns, "comment")
    result = {}
    for row in rows:
        entry = int(row[i_entry])
        result[entry] = {
            "credit_type": int(row[i_type]),
            "credit_entry": int(row[i_credit]),
            "last_dungeon": int(row[i_last]),
            "comment": row[i_comment],
        }
    return result


def load_lfg_templates(core: Path) -> dict[int, dict]:
    columns, rows = parse_sql_table(core / "data/sql/base/db_world/lfg_dungeon_template.sql", "lfg_dungeon_template")
    i_id = col(columns, "dungeonId")
    i_x = col(columns, "position_x")
    i_y = col(columns, "position_y")
    i_z = col(columns, "position_z")
    i_o = col(columns, "orientation")
    result = {}
    for row in rows:
        result[int(row[i_id])] = {
            "x": float(row[i_x]),
            "y": float(row[i_y]),
            "z": float(row[i_z]),
            "o": float(row[i_o]),
        }
    return result


def load_areatriggers(core: Path) -> dict[int, list[dict]]:
    columns, rows = parse_sql_table(core / "data/sql/base/db_world/areatrigger_teleport.sql", "areatrigger_teleport")
    i_id = col(columns, "ID")
    i_name = col(columns, "Name")
    i_map = col(columns, "target_map")
    i_x = col(columns, "target_position_x")
    i_y = col(columns, "target_position_y")
    i_z = col(columns, "target_position_z")
    i_o = col(columns, "target_orientation")
    result: dict[int, list[dict]] = defaultdict(list)
    for row in rows:
        map_id = int(row[i_map])
        if map_id <= 0:
            continue
        result[map_id].append(
            {
                "id": int(row[i_id]),
                "name": row[i_name],
                "x": float(row[i_x]),
                "y": float(row[i_y]),
                "z": float(row[i_z]),
                "o": float(row[i_o]),
            }
        )
    return result


def load_creature_templates(core: Path) -> dict[int, dict]:
    columns, rows = parse_sql_table(
        core / "data/sql/base/db_world/creature_template.sql", "creature_template"
    )
    i_entry = col(columns, "entry")
    i_name = col(columns, "name")
    i_rank = col(columns, "rank")
    i_flags = col(columns, "flags_extra")
    result = {}
    for row in rows:
        result[int(row[i_entry])] = {
            "name": row[i_name],
            "rank": int(row[i_rank]),
            "flags_extra": int(row[i_flags]),
        }
    return result


def load_spawns(core: Path, templates: dict[int, dict]) -> tuple[dict[int, list[dict]], dict[int, list[dict]]]:
    columns, rows = parse_sql_table(core / "data/sql/base/db_world/creature.sql", "creature")
    i_id1 = col(columns, "id1")
    i_id2 = col(columns, "id2")
    i_id3 = col(columns, "id3")
    i_map = col(columns, "map")
    i_x = col(columns, "position_x")
    i_y = col(columns, "position_y")
    i_z = col(columns, "position_z")
    i_o = col(columns, "orientation")
    by_entry: dict[int, list[dict]] = defaultdict(list)
    by_map: dict[int, list[dict]] = defaultdict(list)
    for row in rows:
        map_id = int(row[i_map])
        if map_id <= 0:
            continue
        spawn = {
            "x": float(row[i_x]),
            "y": float(row[i_y]),
            "z": float(row[i_z]),
            "o": float(row[i_o]),
        }
        entries = [int(row[i_id1]), int(row[i_id2]), int(row[i_id3])]
        for entry in entries:
            if entry <= 0:
                continue
            by_entry[entry].append({"map_id": map_id, **spawn})
            template = templates.get(entry, {})
            by_map[map_id].append(
                {
                    "entry": entry,
                    "rank": template.get("rank", 0),
                    "name": template.get("name", ""),
                    **spawn,
                }
            )
    return by_entry, by_map


def find_spawn(spawns_by_entry: dict[int, list[dict]], entry: int, map_id: int) -> dict | None:
    for spawn in spawns_by_entry.get(entry, []):
        if spawn["map_id"] == map_id:
            return spawn
    return None


def tokens(text: str) -> set[str]:
    stop = {"the", "of", "a", "an", "entrance", "exit", "instance", "start", "end", "inside", "outside"}
    return {word for word in re.findall(r"[a-z0-9']+", text.lower()) if word not in stop}


def pick_entrance(
    layout_name: str,
    map_id: int,
    lfg_id: int,
    lfg_templates: dict[int, dict],
    areatriggers: dict[int, list[dict]],
) -> tuple[list[float], str]:
    if lfg_id in lfg_templates:
        entry = lfg_templates[lfg_id]
        return [entry["x"], entry["y"], entry["z"], entry["o"]], "lfg_dungeon_template"
    wanted = tokens(layout_name)
    candidates = areatriggers.get(map_id, [])
    best = None
    best_score = -1
    for candidate in candidates:
        score = len(wanted & tokens(candidate["name"]))
        if score > best_score:
            best = candidate
            best_score = score
    if best and best_score > 0:
        return [best["x"], best["y"], best["z"], best["o"]], f"areatrigger:{best['id']}"
    if best:
        return [best["x"], best["y"], best["z"], best["o"]], f"areatrigger:{best['id']}"
    return [], "missing"


def resolve_spell_credit_boss(
    encounter: dict,
    map_id: int,
    templates: dict[int, dict],
    spawns_by_entry: dict[int, list[dict]],
) -> int:
    name = encounter["name"].strip().lower()
    candidates = []
    for entry, template in templates.items():
        template_name = template["name"].strip().lower()
        if template_name == name or template_name.startswith(name) or name.startswith(template_name):
            if find_spawn(spawns_by_entry, entry, map_id):
                candidates.append(entry)
    if not candidates:
        return 0
    candidates.sort(key=lambda entry: (templates[entry]["rank"] != 1, entry))
    return candidates[0]


def balanced_chunks(items: list, target: int = 3, minimum: int = 2) -> list[list]:
    if len(items) <= target:
        return [items]
    count = math.ceil(len(items) / target)
    while count > 1 and len(items) // count < minimum:
        count -= 1
    base, extra = divmod(len(items), count)
    chunks = []
    start = 0
    for index in range(count):
        size = base + (1 if index < extra else 0)
        chunks.append(items[start : start + size])
        start += size
    return chunks


def nearest_safe_point(
    first_boss: dict,
    previous_point: list[float],
    map_id: int,
    spawns_by_map: dict[int, list[dict]],
    templates: dict[int, dict],
) -> list[float]:
    bx, by, bz = first_boss["x"], first_boss["y"], first_boss["z"]
    px, py = previous_point[0], previous_point[1]
    dx, dy = px - bx, py - by
    length = math.hypot(dx, dy)
    if length < 0.1:
        dx, dy, length = 0.0, 1.0, 1.0
    ux, uy = dx / length, dy / length

    best = None
    best_score = None
    for spawn in spawns_by_map.get(map_id, []):
        if spawn["entry"] == first_boss.get("boss_entry"):
            continue
        if templates.get(spawn["entry"], {}).get("rank", 0) >= 3:
            continue
        sx, sy = spawn["x"], spawn["y"]
        dist = math.hypot(sx - bx, sy - by)
        if dist < 8.0 or dist > 35.0:
            continue
        # Prefer a spawn between the previous point and the boss, roughly 12-25 yd from the boss.
        projection = (sx - bx) * ux + (sy - by) * uy
        lateral = abs((sx - bx) * -uy + (sy - by) * ux)
        if projection < 2.0 or lateral > 12.0:
            continue
        score = abs(dist - 18.0) + lateral * 0.5
        if best_score is None or score < best_score:
            best = spawn
            best_score = score
    if best:
        return [best["x"], best["y"], best["z"], 0.0]

    # Fallback: step back from the first boss toward the previous point.
    offset = min(14.0, max(4.0, length * 0.25))
    sx = bx + ux * offset
    sy = by + uy * offset
    return [sx, sy, bz, 0.0]


def build(dbc_dir: Path, core: Path) -> dict:
    lfg_all = parse_lfg_dbc(dbc_dir / "LFGDungeons.dbc")
    encounter_dbc = parse_encounter_dbc(dbc_dir / "DungeonEncounter.dbc")
    credits = load_instance_encounters(core)
    lfg_templates = load_lfg_templates(core)
    areatriggers = load_areatriggers(core)
    templates = load_creature_templates(core)
    spawns_by_entry, spawns_by_map = load_spawns(core, templates)

    lfg_entries = [
        entry
        for entry in lfg_all
        if entry["type_id"] in (LFG_TYPE_DUNGEON, LFG_TYPE_HEROIC)
        and not (entry["flags"] & LFG_FLAG_SEASONAL)
        and entry["map_id"] > 0
        and entry["name"]
    ]

    # Build a unique layout key per normal LFG entry name.  Normal and heroic
    # entries with the same name share a layout.
    slug_map: dict[tuple[str, int], str] = {}
    used_layouts: dict[str, int] = {}
    for entry in lfg_entries:
        if entry["type_id"] != LFG_TYPE_DUNGEON:
            continue
        base = slug(entry["name"])
        key = base
        if key in used_layouts and used_layouts[key] != entry["map_id"]:
            key = f"{base}_{entry['map_id']}"
        slug_map[(entry["name"], entry["map_id"])] = key
        used_layouts[key] = entry["map_id"]

    # Assign encounters to LFG entries by map/difficulty and the
    # lastEncounterDungeon markers from instance_encounters.
    encounters_by_map: dict[tuple[int, int], list[dict]] = defaultdict(list)
    for encounter_id, dbc in encounter_dbc.items():
        credit = credits.get(encounter_id)
        if not credit:
            continue
        if dbc["map_id"] <= 0 or dbc["difficulty"] not in (0, 1):
            continue
        encounter = {
            **dbc,
            "credit_type": credit["credit_type"],
            "credit_entry": credit["credit_entry"],
            "last_dungeon": credit["last_dungeon"],
            "comment": credit["comment"],
        }
        encounters_by_map[(dbc["map_id"], dbc["difficulty"])].append(encounter)

    for values in encounters_by_map.values():
        values.sort(key=lambda item: (item["encounter_index"], item["id"]))

    entries_by_layout: dict[str, list[dict]] = defaultdict(list)
    for entry in lfg_entries:
        layout_key = slug_map.get((entry["name"], entry["map_id"]))
        if layout_key is None:
            # Heroic entry with a name that does not exactly match a normal
            # entry: find the normal entry on the same map.
            for normal in lfg_entries:
                if (
                    normal["type_id"] == LFG_TYPE_DUNGEON
                    and normal["map_id"] == entry["map_id"]
                    and slug(normal["name"]) == slug(entry["name"])
                ):
                    layout_key = slug_map[(normal["name"], normal["map_id"])]
                    break
        if layout_key is None:
            layout_key = f"{slug(entry['name'])}_{entry['map_id']}"
            slug_map[(entry["name"], entry["map_id"])] = layout_key
        entry["layout_key"] = layout_key
        entry["heroic"] = entry["type_id"] == LFG_TYPE_HEROIC or entry["difficulty"] == 1
        entry["reference_level"] = entry["target_level"] or entry["max_level"] or entry["min_level"]
        entry["unlock_level"] = entry["min_level"]
        entries_by_layout[layout_key].append(entry)

    # Assign each LFG entry its own encounter list.
    for layout_key, entries in entries_by_layout.items():
        normal = next((entry for entry in entries if not entry["heroic"]), None)
        if normal is None:
            raise SystemExit(f"{layout_key}: no normal LFG entry")
        map_id = normal["map_id"]
        for entry in entries:
            difficulty = 1 if entry["heroic"] else 0
            candidates = encounters_by_map.get((map_id, difficulty), [])
            entries_for_key = [
                candidate
                for candidate in lfg_entries
                if candidate["map_id"] == map_id
                and candidate["difficulty"] == difficulty
                and candidate["type_id"] in (LFG_TYPE_DUNGEON, LFG_TYPE_HEROIC)
            ]
            entries_for_key.sort(key=lambda item: item["id"])
            # Find the last encounter marker for this entry and its neighbors.
            markers = {}
            for candidate in entries_for_key:
                marker = None
                for encounter in candidates:
                    if encounter["last_dungeon"] == candidate["id"]:
                        marker = encounter["encounter_index"]
                markers[candidate["id"]] = marker
            marker_values = sorted(
                (marker, candidate["id"])
                for candidate in entries_for_key
                if (marker := markers[candidate["id"]]) is not None
            )
            own_marker = markers[entry["id"]]
            if own_marker is None:
                if len(entries_for_key) == 1:
                    assigned = list(candidates)
                else:
                    # No marker: assign encounters not covered by another
                    # entry's marker, or the first range if none.
                    assigned = list(candidates)
            else:
                previous_marker = -1
                for marker, candidate_id in marker_values:
                    if marker >= own_marker:
                        break
                    previous_marker = marker
                assigned = [
                    encounter
                    for encounter in candidates
                    if previous_marker < encounter["encounter_index"] <= own_marker
                ]
            entry["encounters"] = assigned

    # Resolve boss entries and spawn coordinates for each encounter.
    for layout_key, entries in entries_by_layout.items():
        for entry in entries:
            for encounter in entry["encounters"]:
                if encounter["credit_type"] == 0:
                    boss_entry = encounter["credit_entry"]
                else:
                    boss_entry = resolve_spell_credit_boss(
                        encounter, entry["map_id"], templates, spawns_by_entry
                    )
                encounter["boss_entry"] = boss_entry
                spawn = find_spawn(spawns_by_entry, boss_entry, entry["map_id"]) if boss_entry else None
                encounter["spawn"] = spawn
                if not encounter["name"]:
                    encounter["name"] = encounter["comment"]

    # Build layouts and slices.
    layouts = []
    for layout_key, entries in sorted(entries_by_layout.items()):
        normal = next(entry for entry in entries if not entry["heroic"])
        heroic = next((entry for entry in entries if entry["heroic"]), None)
        map_id = normal["map_id"]
        base_encounters = list(normal["encounters"])
        heroic_by_name = {
            encounter["name"].strip().lower(): encounter
            for encounter in (heroic["encounters"] if heroic else [])
        }
        heroic_by_entry = {
            encounter.get("boss_entry", 0): encounter
            for encounter in (heroic["encounters"] if heroic else [])
            if encounter.get("boss_entry")
        }
        if not base_encounters:
            raise SystemExit(f"{layout_key}: no normal encounters")

        curated = None if layout_key in CURATED_ATOMIC_LAYOUTS else CURATED_SLICES.get(layout_key)
        optional_names: set[str] = set()
        if layout_key in CURATED_ATOMIC_LAYOUTS:
            slices_spec = [(normal["name"], base_encounters)]
        elif curated:
            by_name = {encounter["name"].strip().lower(): encounter for encounter in base_encounters}
            slices_spec = []
            for slice_name, boss_names, optional in curated:
                optional_names.update(name.strip().lower() for name in optional)
                selected = []
                for boss_name in boss_names:
                    key = boss_name.strip().lower()
                    if key not in by_name:
                        raise SystemExit(
                            f"{layout_key}: curated boss '{boss_name}' not in {sorted(by_name)}"
                        )
                    selected.append(by_name[key])
                slices_spec.append((slice_name, selected))
            covered = {encounter["id"] for _, selected in slices_spec for encounter in selected}
            excluded = {encounter["id"] for encounter in base_encounters if encounter["name"].strip().lower() in optional_names}
            missing = {encounter["id"] for encounter in base_encounters} - covered - excluded
            if missing:
                names = sorted(
                    encounter["name"]
                    for encounter in base_encounters
                    if encounter["id"] in missing
                )
                raise SystemExit(f"{layout_key}: curated slices omit {names}")
        else:
            chunks = balanced_chunks(base_encounters)
            if len(chunks) == 1:
                slices_spec = [(normal["name"], chunks[0])]
            else:
                slices_spec = [
                    (f"Part {index + 1}", chunk) for index, chunk in enumerate(chunks)
                ]

        unlock_levels = CURATED_UNLOCK_LEVELS.get(layout_key)
        if not unlock_levels:
            base_level = normal["min_level"]
            count = len(slices_spec)
            if count == 1:
                unlock_levels = [base_level]
            elif count == 2:
                unlock_levels = [base_level, min(80, base_level + 3)]
            else:
                unlock_levels = [min(80, base_level + 2 * index) for index in range(count)]
        if len(unlock_levels) != len(slices_spec):
            raise SystemExit(
                f"{layout_key}: {len(unlock_levels)} unlock levels for {len(slices_spec)} slices"
            )

        entrance, entrance_source = pick_entrance(
            normal["name"], map_id, normal["id"], lfg_templates, areatriggers
        )

        slices = []
        previous_point = entrance
        for index, ((slice_name, encounters), unlock_level) in enumerate(
            zip(slices_spec, unlock_levels)
        ):
            curated_start = CURATED_STARTS.get(f"{layout_key}_s{index + 1}")
            if curated_start:
                start = list(curated_start)
                start_source = "curated"
            elif index == 0 and entrance:
                start = list(entrance)
                start_source = entrance_source
            else:
                first_with_spawn = next(
                    (encounter for encounter in encounters if encounter.get("spawn")),
                    None,
                )
                if first_with_spawn and previous_point:
                    start = nearest_safe_point(
                        {
                            "x": first_with_spawn["spawn"]["x"],
                            "y": first_with_spawn["spawn"]["y"],
                            "z": first_with_spawn["spawn"]["z"],
                            "boss_entry": first_with_spawn.get("boss_entry"),
                        },
                        previous_point,
                        map_id,
                        spawns_by_map,
                        templates,
                    )
                    start_source = f"near:{first_with_spawn['name']}"
                elif previous_point:
                    start = list(previous_point)
                    start_source = "previous_slice"
                else:
                    raise SystemExit(f"{layout_key}: no start coordinate for slice {slice_name}")
            # Face the first boss if we generated a point near it.
            if index > 0:
                first_with_spawn = next(
                    (encounter for encounter in encounters if encounter.get("spawn")),
                    None,
                )
                if first_with_spawn:
                    spawn = first_with_spawn["spawn"]
                    start[3] = math.atan2(spawn["y"] - start[1], spawn["x"] - start[0])
            last_with_spawn = next(
                (encounter for encounter in reversed(encounters) if encounter.get("spawn")),
                None,
            )
            if last_with_spawn:
                previous_point = [
                    last_with_spawn["spawn"]["x"],
                    last_with_spawn["spawn"]["y"],
                    last_with_spawn["spawn"]["z"],
                    last_with_spawn["spawn"]["o"],
                ]
            slice_key = f"{layout_key}_s{index + 1}"
            display = normal["name"] if len(slices_spec) == 1 else f"{normal['name']} - {slice_name}"
            slices.append(
                {
                    "slice_key": slice_key,
                    "name": slice_name,
                    "display_name": display,
                    "unlock_level": unlock_level,
                    "start": start,
                    "start_source": start_source,
                    "bosses": [
                        {
                            "encounter_id": encounter["id"],
                            "heroic_encounter_id": (
                                (heroic_by_name.get(encounter["name"].strip().lower())
                                 or heroic_by_entry.get(encounter.get("boss_entry", 0))
                                 or {}).get("id", 0)
                            ),
                            "boss_entry": encounter.get("boss_entry", 0),
                            "boss_name": encounter["name"],
                            "boss_order": order,
                        }
                        for order, encounter in enumerate(encounters, start=1)
                    ],
                }
            )

        layouts.append(
            {
                "layout_key": layout_key,
                "name": normal["name"],
                "map_id": map_id,
                "normal_lfg_id": normal["id"],
                "heroic_lfg_id": heroic["id"] if heroic else 0,
                "slices": slices,
                "heroic_optional": [
                    {
                        "encounter_id": encounter["id"],
                        "boss_name": encounter["name"],
                        "boss_entry": encounter.get("boss_entry", 0),
                    }
                    for encounter in (heroic["encounters"] if heroic else [])
                    if encounter["name"].strip().lower()
                    not in {item["name"].strip().lower() for item in base_encounters}
                ],
            }
        )

    # Dungeon entries and final names.
    dungeons = []
    for entry in sorted(lfg_entries, key=lambda item: (item["layout_key"], item["id"])):
        base_key = slug(entry["name"])
        dungeon_key = f"{base_key}_heroic" if entry["heroic"] else base_key
        if any(item["dungeon_key"] == dungeon_key for item in dungeons):
            dungeon_key = f"{dungeon_key}_{entry['id']}"
        display_name = entry["name"] + (" (Heroic)" if entry["heroic"] else "")
        dungeons.append(
            {
                "dungeon_key": dungeon_key,
                "lfg_dungeon_id": entry["id"],
                "layout_key": entry["layout_key"],
                "name": display_name,
                "base_name": entry["name"],
                "map_id": entry["map_id"],
                "difficulty": 1 if entry["heroic"] else 0,
                "unlock_level": entry["unlock_level"],
                "reference_level": entry["reference_level"],
                "enabled": 1,
            }
        )

    # Sanity checks.
    if len(dungeons) != len(lfg_entries):
        raise SystemExit("dungeon count mismatch")
    layout_by_key = {layout["layout_key"]: layout for layout in layouts}
    for dungeon in dungeons:
        if dungeon["layout_key"] not in layout_by_key:
            raise SystemExit(f"{dungeon['dungeon_key']}: missing layout {dungeon['layout_key']}")
    for layout in layouts:
        if not layout["slices"]:
            raise SystemExit(f"{layout['layout_key']}: no slices")
        for slice_def in layout["slices"]:
            bosses = slice_def["bosses"]
            if layout["heroic_lfg_id"]:
                for boss in bosses:
                    if not boss.get("heroic_encounter_id"):
                        raise SystemExit(
                            f"{layout['layout_key']}/{slice_def['slice_key']}: "
                            f"boss '{boss['boss_name']}' has no heroic encounter mapping"
                        )
            if len(bosses) < 2:
                # A single-boss wing is atomic; a single-boss slice inside a
                # multi-slice layout would violate the rule.
                if len(layout["slices"]) > 1:
                    raise SystemExit(
                        f"{layout['layout_key']}/{slice_def['slice_key']}: only {len(bosses)} boss"
                    )
            if len(slice_def["start"]) != 4:
                raise SystemExit(
                    f"{layout['layout_key']}/{slice_def['slice_key']}: missing start coordinate"
                )

    return {
        "schema": 1,
        "source": "LFGDungeons.dbc + DungeonEncounter.dbc + pinned world dumps",
        "dungeons": dungeons,
        "layouts": layouts,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--dbc-dir", type=Path, required=True, help="Directory containing LFGDungeons.dbc and DungeonEncounter.dbc")
    parser.add_argument("--core", type=Path, required=True, help="Pinned AzerothCore checkout")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT, help="Output catalog JSON")
    args = parser.parse_args()

    catalog = build(args.dbc_dir.resolve(), args.core.resolve())
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(catalog, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(
        f"wrote {len(catalog['dungeons'])} dungeon entries, "
        f"{len(catalog['layouts'])} layouts, "
        f"{sum(len(layout['slices']) for layout in catalog['layouts'])} slices to {args.out}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
