"""gelaunch launcher provider for Amethyst Mod Manager.

gelaunch writes ready-made entries to $XDG_DATA_HOME/gelaunch/amethyst.json whenever its library
changes; this module only reads that file (read-only, no Qt, as the launcher provider API asks).
"""

import json
import os


def _library_path():
    base = os.environ.get("XDG_DATA_HOME") or os.path.join(os.path.expanduser("~"), ".local", "share")
    return os.path.join(base, "gelaunch", "amethyst.json")


def _entries():
    path = _library_path()
    try:
        with open(path, encoding="utf-8") as library:
            entries = json.load(library)
        revision = str(os.stat(path).st_mtime_ns)
    except (OSError, ValueError):
        return []  # gelaunch has nothing installed yet
    if not isinstance(entries, list):
        return []
    return [dict(entry, revision=revision) for entry in entries if isinstance(entry, dict) and entry.get("id")]


def list_entries(context):
    return _entries()


def get_entry(context, entry_id):
    for entry in _entries():
        if entry["id"] == entry_id:
            return entry
    raise KeyError(f"gelaunch has no program with id {entry_id}")
