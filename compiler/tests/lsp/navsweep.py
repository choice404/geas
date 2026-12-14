"""Every tracked source geas check accepts, opened in geas lsp one at a
time, asked for the definition and the hover of every name token in it.
Each answer must come before the deadline, a definition must be null or a
location inside the file it names, and a hover null or markdown over the
token asked about. Counts how many names land somewhere, a declaration or
a builtin word, and prints the names left over most often. JOBS servers
run side by side. Usage: navsweep.py GEAS ROOT JOBS. Prints one FAIL line
per wrong answer and the count line "names resolved sources failures" last.
"""

import collections
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from urllib.parse import unquote

from lspclient import Client, position_of
from navtokens import name_tokens
from shards import run_sharded

GEAS, ROOT, JOBS = sys.argv[1], sys.argv[2], int(sys.argv[3])
DEADLINE = 5.0
SHOWN = 15


def checks(path):
    run = subprocess.run([GEAS, "check", path], capture_output=True, cwd=ROOT)
    return run.returncode == 0


def lines_of(uri, cache):
    """The lines of the file a URI names, each as its UTF-16 length."""
    if uri not in cache:
        path = unquote(uri[len("file://"):])
        with open(path, encoding="utf-8") as handle:
            cache[uri] = [position_of(line, len(line), "utf-16")[1]
                          for line in handle.read().split("\n")]
    return cache[uri]


def inside(where, lines):
    start, end = where["start"], where["end"]
    for point in (start, end):
        if not 0 <= point["line"] < len(lines) or not 0 <= point["character"] <= lines[
                point["line"]]:
            return False
    return (start["line"], start["character"]) <= (end["line"], end["character"])


def judge(path, name, reply, kind, token, cache):
    """The fault in one answer, None when it is a sound one."""
    if reply is None:
        return None
    if "error" in reply:
        return f"{kind} answered an error {reply['error']}"
    if kind == "definition":
        if not reply.get("uri", "").startswith("file://"):
            return f"definition names no file {reply}"
        return None if inside(reply["range"], lines_of(reply["uri"], cache)) else \
            f"definition range outside its file {reply}"
    value = reply.get("contents", {}).get("value", "")
    if not value.startswith("```geas\n") or reply.get("range") != token:
        return f"hover {reply}"
    return None


def sweep(paths):
    lines, total, resolved, left = [], 0, 0, collections.Counter()
    cache = {}
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    for path in paths:
        full = os.path.join(ROOT, path)
        text = open(full, encoding="utf-8").read()
        uri = client.open(full, text)
        client.barrier()
        for index, name in name_tokens(GEAS, ROOT, full, text):
            start = position_of(text, index, "utf-16")
            end = position_of(text, index + len(name), "utf-16")
            token = {"start": {"line": start[0], "character": start[1]},
                     "end": {"line": end[0], "character": end[1]}}
            began = time.monotonic()
            answers = {"definition": client.definition(uri, start), "hover": client.hover(uri, start)}
            if time.monotonic() - began > DEADLINE:
                lines.append(f"FAIL {path}:{start[0] + 1}: {name} took past the deadline")
            for kind, reply in answers.items():
                fault = judge(path, name, reply, kind, token, cache)
                if fault:
                    lines.append(f"FAIL {path}:{start[0] + 1}: {name}: {fault}"[:300])
            total += 1
            found = answers["definition"] is not None or answers["hover"] is not None
            resolved += 1 if found else 0
            if not found:
                left[(name, f"{path}:{start[0] + 1}")] += 1
        client.close_document(uri)
        client.barrier()
    if client.stop() != 0:
        lines.append("FAIL navsweep: a server did not exit cleanly")
    return lines, total, resolved, left


def main():
    tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "*.geas"], capture_output=True,
                             text=True).stdout.split()
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        sources = [path for path, ok in zip(tracked, pool.map(checks, tracked)) if ok]
    results = run_sharded(sweep, sources, ROOT, JOBS)
    failures = [line for lines, _, _, _ in results for line in lines]
    total = sum(r[1] for r in results)
    resolved = sum(r[2] for r in results)
    left, where = collections.Counter(), {}
    for (name, place), count in sorted(sum((r[3] for r in results), collections.Counter()).items()):
        left[name] += count
        where.setdefault(name, place)
    for line in failures:
        print(line)
    print("left over most:", ", ".join(f"{name} {count} ({where[name]})" for name, count in left.most_common(SHOWN)))
    print(f"{total} {resolved} {len(sources)} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
