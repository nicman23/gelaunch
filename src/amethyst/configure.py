"""Configure a game in Amethyst Mod Manager through its headless JSON-RPC API (docs/headless.md).

Usage: configure.py <amethyst command> <game id> <game path> <prefix path> <launcher entry id>
Runs `<amethyst> headless --stdio`, then: system.handshake, games.configure.start (first-time setup,
never replaces an existing configuration), games.launcher.get and games.launcher.set.start with the
gelaunch launcher provider. Logs every request and response to stdout.
"""

import json
import subprocess
import sys
import time

amethyst, game, game_path, prefix_path, entry_id = sys.argv[1:6]
PROVIDER = "gelaunch/library"
FINAL = {"succeeded", "failed", "cancelled", "interrupted"}


def log(message):
    print("gelaunch: amethyst: headless: " + message, flush=True)


log(f"starting {amethyst} headless --stdio")
service = subprocess.Popen([amethyst, "headless", "--stdio"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
last_id = 0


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
        line = service.stdout.readline()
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


_, error = call("system.handshake", protocol_version=1, client={"name": "gelaunch", "version": "0.1.0"})
if error:
    finish(1)

started, error = call("games.configure.start", game=game, game_path=game_path, prefix_path=prefix_path)
if error:
    log("configure refused (an existing configuration is kept); still linking the gelaunch launcher")
elif wait(started).get("state") != "succeeded":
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
