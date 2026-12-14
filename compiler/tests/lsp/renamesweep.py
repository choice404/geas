"""A seeded sample of renames over every tracked source geas check accepts,
run in a mirror of the tracked sources and recorded shapes under a
temporary workspace root so the checkout is never written. A few
declarations a file are picked by the seed; each is renamed to a fresh
name, the edit applied to every file it names, opened or not, every file
it touched checked clean by geas check, and the name renamed back, which
must leave every file byte for byte as it was. A refusal is counted by its
reason and is no failure. The files are dealt into shards over JOBS worker
processes, each with its own mirror and its own server, and each file's
picks come from the seed and its path, so the sample is the same however
it is dealt. Usage: renamesweep.py GEAS ROOT WORK JOBS. Prints one
FAIL line per wrong answer, the refusals by reason, and the count line
"tried roundtrips refused sources failures" last.
"""

import collections
import os
import random
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

from lspclient import Client, file_uri, index_of, position_of
from navtokens import name_tokens
from shards import run_sharded

GEAS, ROOT, WORK, JOBS = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
SEED = 1401
PER_FILE = 2
MIRROR = os.path.join(WORK, "mirror")


def tracked(pattern):
    return subprocess.run(["git", "-C", ROOT, "ls-files", pattern], capture_output=True,
                          text=True).stdout.split()


def mirror():
    """Copies the tracked sources and shapes under MIRROR, afresh."""
    shutil.rmtree(MIRROR, ignore_errors=True)
    for path in tracked("*.geas") + tracked("*.shape"):
        target = os.path.join(MIRROR, path)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, path), target)


def checks(path):
    run = subprocess.run([GEAS, "check", path], capture_output=True, cwd=MIRROR)
    return run.returncode == 0


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def declarations(client, uri, path, text):
    """The name tokens whose definition is the token itself."""
    found = []
    for index, name in name_tokens(GEAS, MIRROR, path, text):
        start = position_of(text, index, "utf-16")
        where = client.definition(uri, start)
        if where and where.get("uri") == uri and where["range"]["start"] == {
                "line": start[0], "character": start[1]}:
            found.append((index, name))
    return found


def apply(client, changes, path, version):
    for uri, edits in changes.items():
        target = uri[len("file://"):]
        text = read(target)
        spans = []
        for edit in edits:
            start, end = edit["range"]["start"], edit["range"]["end"]
            spans.append((index_of(text, start["line"], start["character"], "utf-16"),
                          index_of(text, end["line"], end["character"], "utf-16"),
                          edit["newText"]))
        for lo, hi, new in sorted(spans, reverse=True):
            text = text[:lo] + new + text[hi:]
        with open(target, "w", encoding="utf-8") as handle:
            handle.write(text)
        if target == path:
            client.change(uri, text, version)
        else:
            client.notify("workspace/didChangeWatchedFiles", {"changes": [{"uri": uri,
                                                                           "type": 2}]})
    client.barrier()
    return sorted(uri[len("file://"):] for uri in changes)


def rename(client, uri, text, index, new):
    line, character = position_of(text, index, "utf-16")
    return client.call("textDocument/rename", {
        "textDocument": {"uri": uri}, "position": {"line": line, "character": character},
        "newName": new})


def restore(client, originals, path, version):
    for target, original in originals.items():
        with open(target, "w", encoding="utf-8") as handle:
            handle.write(original)
        if target == path:
            client.change(file_uri(path), original, version)
        else:
            client.notify("workspace/didChangeWatchedFiles", {"changes": [
                {"uri": file_uri(target), "type": 2}]})
    client.barrier()


REASONS = ["library", "recorded in the shape", "same scope", "would change", "would leave",
           "older version", "brings", "import names"]


def reason(message):
    return next((word for word in REASONS if word in message), message)


def trip(client, path, index, name, version, counts, refusals, lines):
    """One rename there and back, the counts and faults recorded."""
    uri = file_uri(path)
    text = read(path)
    new = name + "Rt"
    reply = rename(client, uri, text, index, new)
    counts["tried"] += 1
    if "error" in reply:
        refusals[reason(reply["error"]["message"])] += 1
        counts["refused"] += 1
        return version
    changes = reply["result"]["changes"]
    originals = {uri[len("file://"):]: read(uri[len("file://"):]) for uri in changes}
    clean = {target for target in originals if checks(target)}
    before = sum(1 for edit in changes.get(uri, [])
                 if index_of(text, edit["range"]["start"]["line"],
                             edit["range"]["start"]["character"], "utf-16") < index)
    touched = apply(client, changes, path, version + 1)
    index += before * (len(new) - len(name))
    for target in touched:
        if target in clean and not checks(target):
            lines.append(f"FAIL {os.path.relpath(path, MIRROR)}: {name} -> {new} faults {target}")
    back = rename(client, uri, read(path), index, name)
    message = back.get("error", {}).get("message", "")
    if "would leave" in message or "brings with it" in message:
        # The way back would bring a program's own fault back, a program
        # that faults on purpose, or names a builtin word the source
        # shadows on purpose; the files are put back by hand
        restore(client, originals, path, version + 2)
        refusals["way back refused"] += 1
        counts["refused"] += 1
        return version + 2
    if "error" in back:
        lines.append(f"FAIL {os.path.relpath(path, MIRROR)}: {new} back: {back['error']}")
        return version + 1
    apply(client, back["result"]["changes"], path, version + 2)
    for target, original in originals.items():
        if read(target) != original:
            lines.append(f"FAIL {os.path.relpath(path, MIRROR)}: {name} round trip left {target}")
            with open(target, "w", encoding="utf-8") as handle:
                handle.write(original)
    counts["roundtrips"] += 1
    return version + 2


def sweep(shard):
    """Renames the picks of every file of a shard and back, in this
    worker's own mirror through its own server."""
    global MIRROR
    MIRROR = os.path.join(WORK, f"mirror.{os.getpid()}")
    if not os.path.isdir(MIRROR):
        mirror()
    client = Client(GEAS, None, cwd=MIRROR)
    client.call("initialize", {"processId": None, "rootUri": file_uri(MIRROR), "capabilities": {}})
    client.notify("initialized")
    counts, refusals, lines = collections.Counter(), collections.Counter(), []
    version = 1
    for relative in shard:
        path = os.path.join(MIRROR, relative)
        text = read(path)
        client.open(path, text)
        client.barrier()
        found = declarations(client, file_uri(path), path, text)
        picker = random.Random(f"{SEED} {relative}")
        for index, name in picker.sample(found, min(PER_FILE, len(found))):
            version = trip(client, path, index, name, version, counts, refusals, lines)
        client.close_document(file_uri(path))
        client.barrier()
    if client.stop() != 0:
        lines.append("FAIL renamesweep: a server did not exit cleanly")
    return counts, refusals, lines


def main():
    mirror()
    candidates = tracked("*.geas")
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        verdicts = pool.map(lambda p: checks(os.path.join(MIRROR, p)), candidates)
        sources = [path for path, ok in zip(candidates, verdicts) if ok]
    results = run_sharded(sweep, sources, ROOT, JOBS)
    counts = sum((r[0] for r in results), collections.Counter())
    refusals = sum((r[1] for r in results), collections.Counter())
    lines = [line for r in results for line in r[2]]
    for line in lines:
        print(line)
    for stale in os.listdir(WORK):
        if stale.startswith("mirror"):
            shutil.rmtree(os.path.join(WORK, stale), ignore_errors=True)
    print("refused by reason:", ", ".join(f"{r} {n}" for r, n in refusals.most_common()))
    print(f"{counts['tried']} {counts['roundtrips']} {counts['refused']} {len(sources)} {len(lines)}")
    return 1 if lines else 0


if __name__ == "__main__":
    sys.exit(main())
