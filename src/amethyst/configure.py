"""Configure a game in Amethyst Mod Manager through its headless JSON-RPC API (docs/headless.md).

Usage: configure.py <amethyst command> <game id> <game path> <prefix path> <launcher entry id> <staging path>
Runs `<amethyst> headless --stdio`, then: system.handshake, games.configure.start (first-time setup,
never replaces an existing configuration), games.launcher.get and games.launcher.set.start with the
gelaunch launcher provider. A game Amethyst already has paths for is changed with
games.reconfigure.plan/start instead; a half-saved one that neither accepts (paths.json present but
unusable) is set aside as paths.json.gelaunch-backup and set up again. Logs every request and response.
"""

import json
import os
import queue
import subprocess
import sys
import threading
import time

amethyst, game, game_path, prefix_path, entry_id, staging_path = sys.argv[1:7]
PROVIDER = "gelaunch/library"
FINAL = {"succeeded", "failed", "cancelled", "interrupted"}
TIMEOUT = 60  # seconds to wait for any single answer


def log(message):
    print("gelaunch: amethyst: headless: " + message, flush=True)


log(f"starting {amethyst} headless --stdio")
service = subprocess.Popen([amethyst, "headless", "--stdio"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
last_id = 0
lines = queue.Queue()  # Amethyst's stdout, read by a thread so waiting for an answer can time out


def read_output():
    for line in service.stdout:
        lines.put(line)
    lines.put("")  # end of output


threading.Thread(target=read_output, daemon=True).start()


def call(method, quiet=False, **params):
    """One request; returns (result, error)."""
    global last_id
    last_id += 1
    request = {"jsonrpc": "2.0", "id": last_id, "method": method, "params": params}
    if not quiet:
        log("-> " + json.dumps(request))
    service.stdin.write(json.dumps(request) + "\n")
    service.stdin.flush()
    while True:
        try:
            line = lines.get(timeout=TIMEOUT)
        except queue.Empty:
            # An Amethyst without headless mode (before 2.6.0) may open its window and never answer.
            log(f"no answer to {method} within {TIMEOUT} s; headless mode needs Amethyst 2.6.0 or newer")
            service.kill()
            sys.exit(1)
        if not line:
            log(f"Amethyst exited (code {service.wait()}) before answering {method}")
            sys.exit(1)
        try:
            message = json.loads(line)
        except ValueError:
            continue
        if message.get("id") == last_id:
            break
    if not quiet or "error" in message:
        log("<- " + json.dumps(message)[:4000])
    return message.get("result"), message.get("error")


def wait(started):
    """Poll a job started by a *.start method until it finishes; returns its final snapshot."""
    job = (started or {}).get("job") or {}
    while job.get("state") not in FINAL:
        time.sleep(0.5)
        result, error = call("jobs.get", quiet=True, job_id=job.get("id"))
        if error:
            return {"state": "failed", "error": error}
        job = (result or {}).get("job", result) or {}
    log(f"job {job.get('kind')} {job.get('state')}: result={json.dumps(job.get('result'))[:2000]} error={json.dumps(job.get('error'))}")
    return job


def finish(code):
    try:
        service.stdin.close()
        service.wait(timeout=15)
    except Exception:
        service.kill()
    sys.exit(code)


_, error = call("system.handshake", protocol_version=1, client={"name": "gelaunch", "version": "1.0.0"})
if error:
    finish(1)

def error_name(error):
    return (error or {}).get("name") or ((error or {}).get("data") or {}).get("name")


# Staging (the mods Amethyst manages) inside the game's prefix folder: same filesystem as the game for
# hard links, and Amethyst's default would otherwise create ~/Games/Amethyst.
started, error = call("games.configure.start", game=game, game_path=game_path, prefix_path=prefix_path,
                      staging_path=staging_path)
job = {"state": "failed", "error": error} if error else wait(started)
if job.get("state") != "succeeded":
    if error_name(job.get("error")) != "game_already_configured":
        finish(1)
    # Already set up in Amethyst: point its existing configuration at gelaunch's paths instead, moving
    # the staging folder into the prefix too (Amethyst migrates the mod files; existing files win).
    targets = {"game": game, "profile": "default", "game_path": game_path, "prefix_path": prefix_path,
               "staging_path": staging_path}
    plan, error = call("games.reconfigure.plan", **targets)
    if error_name(error) == "game_not_configured":
        # Stuck half-way: a paths.json exists (so first-time setup refuses) but its game path or staging
        # folder is unusable (so reconfigure refuses). Set that file aside (kept as a backup) and set up again.
        name = (job.get("game") or {}).get("name") or game
        base = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
        paths_file = os.path.join(base, "AmethystModManager", "games", name, "paths.json")
        if not os.path.isfile(paths_file):
            log(f"{paths_file} not found; cannot repair the saved configuration")
            finish(1)
        try:
            with open(paths_file, encoding="utf-8") as saved:
                log(f"unusable saved configuration {paths_file}: {saved.read()[:2000]}")
        except OSError:
            pass
        os.replace(paths_file, paths_file + ".gelaunch-backup")
        log(f"moved it to {paths_file}.gelaunch-backup; running first-time setup again")
        started, error = call("games.configure.start", game=game, game_path=game_path, prefix_path=prefix_path,
                              staging_path=staging_path)
        if error or wait(started).get("state") != "succeeded":
            finish(1)
        plan = None
    elif error:
        finish(1)
    if plan is not None:
        revision = plan.get("revision") or (plan.get("plan") or {}).get("revision")
        started, error = call("games.reconfigure.start", revision=revision, confirm=True, migrate_staging=True, **targets)
        if error or wait(started).get("state") != "succeeded":
            finish(1)

launcher, error = call("games.launcher.get", game=game, profile="default")
if error:
    finish(1)
revision = (launcher or {}).get("revision") or ((launcher or {}).get("launcher") or {}).get("revision")
started, error = call("games.launcher.set.start", game=game, profile="default", source="plugin",
                      provider_id=PROVIDER, launcher_id=entry_id, revision=revision)
if error or wait(started).get("state") != "succeeded":
    finish(1)
log(f"done: {game} is configured in Amethyst with the gelaunch launcher entry {entry_id}")
finish(0)
