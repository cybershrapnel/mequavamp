#!/usr/bin/env python
"""MEQUAVAMP agent CLI - send a command to a running player, print the result.

MEQUAVAMP exposes a file-based JSON command protocol for AI agents:
  * drop a command file at  %APPDATA%\\Mequavamp\\agent\\incoming\\<id>.json
  * the player polls that folder every 400 ms, runs the command on its UI
    thread, writes the result to  agent\\outgoing\\<id>.json  and archives the
    command to  agent\\processed\\<id>.json

This helper writes a uniquely-named command, waits for the matching result and
prints it, so you can drive the player from a shell or a script.

Usage:
  python agent_cli.py status
  python agent_cli.py list
  python agent_cli.py list tags=true
  python agent_cli.py play 0
  python agent_cli.py stop
  python agent_cli.py sort title
  python agent_cli.py dupes
  python agent_cli.py vol 50
  python agent_cli.py seek 12.5
  python agent_cli.py shuffle on=true
  python agent_cli.py repeat mode=all
  python agent_cli.py fixtag 0 title="New Title" artist="Someone"
  python agent_cli.py remove 3
  python agent_cli.py add "C:\\Music\\song.mp3"
  python agent_cli.py '{"cmd":"build","filter":{"artist_contains":"ado"}}'
  python agent_cli.py batch commands.json      # send a JSON array of commands

Shorthand rules: the first token is the command name. A bare token after it
maps to the command's natural parameter (sort -> by, seek -> seconds,
volume/vol -> level, play/remove/fixtag -> index). Any `key=value` token is
passed through as that JSON key (numbers/true/false are coerced). For anything
more complex, pass a full JSON object as a single argument.
"""
import sys
import os
import json
import time
import re

AGENT = os.path.join(os.environ.get("APPDATA", os.path.expanduser("~")),
                     "Mequavamp", "agent")
INCOMING = os.path.join(AGENT, "incoming")
OUTGOING = os.path.join(AGENT, "outgoing")

INDEX_CMDS = {"play", "remove", "rm", "del", "delete", "fixtag", "tag", "settags"}


def coerce(v):
    if re.fullmatch(r"-?\d+", v):
        return int(v)
    if re.fullmatch(r"-?\d+\.\d+", v):
        return float(v)
    if v.lower() == "true":
        return True
    if v.lower() == "false":
        return False
    return v


def shorthand(tokens):
    cmd = tokens[0].lower()
    obj = {"cmd": cmd}
    rest = tokens[1:]
    for i, tok in enumerate(rest):
        if "=" in tok and not tok.startswith("-"):
            k, v = tok.split("=", 1)
            obj[k] = coerce(v)
        elif i == 0:
            if cmd == "sort":
                obj["by"] = tok
            elif cmd == "seek":
                obj["seconds"] = coerce(tok)
            elif cmd in ("volume", "vol"):
                obj["level"] = coerce(tok)
            elif cmd in INDEX_CMDS:
                obj["index"] = coerce(tok)
            else:
                obj["arg"] = tok
    return obj


def unique_id():
    return "cli_%d_%d" % (int(time.time() * 1000), os.getpid() % 100000)


def send(text, timeout=15.0):
    os.makedirs(INCOMING, exist_ok=True)
    os.makedirs(OUTGOING, exist_ok=True)
    cid = unique_id()
    cmd_path = os.path.join(INCOMING, cid + ".json")
    out_path = os.path.join(OUTGOING, cid + ".json")
    json.loads(text)  # validate before sending
    with open(cmd_path, "w", encoding="utf-8") as f:
        f.write(text)
    t0 = time.time()
    while time.time() - t0 < timeout:
        if os.path.exists(out_path):
            time.sleep(0.12)  # let the player finish writing
            try:
                with open(out_path, encoding="utf-8") as f:
                    return f.read()
            except (IOError, OSError):
                pass
        time.sleep(0.1)
    try:  # don't leave a stale command for a later launch to pick up
        os.remove(cmd_path)
    except OSError:
        pass
    return None


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip())
        return 2
    if argv[1] == "batch":
        if len(argv) < 3:
            print("batch requires a file path containing a JSON array")
            return 2
        with open(argv[2], encoding="utf-8") as f:
            payload = f.read()
    else:
        joined = " ".join(argv[1:]).strip()
        if joined.startswith("{") or joined.startswith("["):
            payload = joined
        else:
            payload = json.dumps(shorthand(joined.split()))
    result = send(payload)
    if result is None:
        print("TIMEOUT: no result after 15s. Is mequavamp running?")
        print("Agent folder: " + AGENT)
        return 1
    try:
        print(json.dumps(json.loads(result), indent=2))
    except ValueError:
        print(result)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
