"""Every tracked source geas check accepts, opened in geas lsp and then cut
short the way a buffer reads while a name is typed into it. Warm, the
default, the cut text replaces the whole source the server just checked
clean, the way an edit reads; cold, each cut text is opened alone with no
clean text of it known, so a name declared after the cut is out of reach. At every member
read the buffer is cut right after the dot, and at every use of a name it
is cut right before the name; each time a completion at the cut must answer
in time and offer the name the source goes on with. Prints the share of
member reads and of names offered, and the names left out by the kind of
place they sit in. JOBS servers run side by side. Usage: compsweep.py GEAS
ROOT JOBS [cold]. Prints one FAIL line per wrong answer and the count line
"members offered names offered sources failures" last.
"""

import collections
import os
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from lspclient import Client, position_of
from shards import run_sharded

GEAS, ROOT, JOBS = sys.argv[1], sys.argv[2], int(sys.argv[3])
IS_COLD = sys.argv[4:] == ["cold"]
DEADLINE = 5.0
SHOWN = int(os.environ.get("SHOWN", "12"))
# The least shares the sweep holds the server to, members then names
FLOORS = (99.0, 97.0) if IS_COLD else (99.0, 99.0)
TOKEN = re.compile(r"^\s*(\d+)\.\.(\d+)\s+nl_before=(\w+)\s+(\w+)(?:\((.*)\))?")


def checks(path):
    return subprocess.run([GEAS, "check", path], capture_output=True, cwd=ROOT).returncode == 0


def tokens_of(path, text):
    """Every token of a source as (string index, end index, kind, spelling)."""
    run = subprocess.run([GEAS, "lex", path], capture_output=True, text=True, cwd=ROOT)
    data = text.encode()
    found = []
    for line in run.stdout.splitlines():
        match = TOKEN.match(line)
        if not match or match.group(4) == "Eof":
            continue
        lo, hi = int(match.group(1)), int(match.group(2))
        kind = match.group(4) + (match.group(5) or "" if match.group(4) == "Kw" else "")
        index = len(data[:lo].decode(errors="replace"))
        found.append((index, index + len(data[lo:hi].decode()), kind, data[lo:hi].decode()))
    return found


def is_name(kind):
    return kind == "Ident" or kind.startswith("Kw")


def member_sites(tokens, text):
    """The dots of member reads, with the name after each."""
    sites = []
    for k in range(1, len(tokens) - 1):
        lo, hi, kind, spelled = tokens[k]
        line = text[text.rfind("\n", 0, lo) + 1:lo]
        if kind != "Dot" or line.lstrip().startswith("import"):
            continue
        before, after = tokens[k - 1], tokens[k + 1]
        if (is_name(before[2]) or before[3] in ")]?") and is_name(after[2]):
            sites.append((hi, after[3], "member"))
    return sites


def labels_at(client, uri, text, version):
    if IS_COLD:
        client.close_document(uri)
        client.open(None, text, uri=uri, version=version)
    else:
        client.change(uri, text, version)
    client.barrier()
    line, character = position_of(text, len(text), "utf-16")
    began = time.monotonic()
    reply = client.call("textDocument/completion", {
        "textDocument": {"uri": uri}, "position": {"line": line, "character": character}})
    late = time.monotonic() - began > DEADLINE
    if "error" in reply:
        return None, late
    return {item["label"] for item in reply["result"]["items"]}, late


def use_sites(client, uri, tokens, text):
    """The names whose definition lands elsewhere or that hover as a
    builtin word, with what their hover calls the declaration."""
    sites = []
    for lo, hi, kind, spelled in tokens:
        if kind != "Ident":
            continue
        start = position_of(text, lo, "utf-16")
        where = client.definition(uri, start)
        hover = client.hover(uri, start)
        value = (hover or {}).get("contents", {}).get("value", "")
        sort = value.split("\n")[1].split(" ")[0] if value.count("\n") > 1 else "none"
        own = where and where.get("uri") == uri and where["range"]["start"] == {
            "line": start[0], "character": start[1]}
        if (where and not own) or (where is None and hover):
            sites.append((lo, spelled, sort))
    return sites


def sweep(paths):
    lines, counts, missed = [], collections.Counter(), collections.Counter()
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    version = 1
    for path in paths:
        full = os.path.join(ROOT, path)
        text = open(full, encoding="utf-8").read()
        tokens = tokens_of(full, text)
        uri = client.open(full, text)
        client.barrier()
        uses = use_sites(client, uri, tokens, text)
        for cut, name, sort in member_sites(tokens, text) + uses:
            version += 1
            labels, late = labels_at(client, uri, text[:cut], version)
            group = "members" if sort == "member" else "names"
            counts[group] += 1
            if late:
                lines.append(f"FAIL {path}: completion at {cut} took past the deadline")
            if labels is None:
                lines.append(f"FAIL {path}: completion at {cut} answered an error")
            elif name in labels:
                counts[group + " offered"] += 1
            else:
                before = text[max(text.rfind("\n", 0, cut) + 1, cut - 24):cut].strip()
                missed[(group, sort, before.split(" ")[-1][-12:] if before else "")] += 1
                missed[("where", path, name)] += 1
        version += 1
        client.change(uri, text, version)
        client.close_document(uri)
        client.barrier()
    if client.stop() != 0:
        lines.append("FAIL compsweep: a server did not exit cleanly")
    return lines, counts, missed


def rate(counts, group):
    return 100.0 * counts[group + " offered"] / counts[group] if counts[group] else 100.0


def main():
    tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "*.geas"], capture_output=True,
                             text=True).stdout.split()
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        sources = [path for path, ok in zip(tracked, pool.map(checks, tracked)) if ok]
    results = run_sharded(sweep, sources, ROOT, JOBS)
    failures = [line for lines, _, _ in results for line in lines]
    counts = sum((r[1] for r in results), collections.Counter())
    missed = sum((r[2] for r in results), collections.Counter())
    for line in failures:
        print(line)
    kinds = [(key, n) for key, n in missed.most_common() if key[0] != "where"]
    print("left out by place:", ", ".join(f"{g} {s} after '{b}' {n}" for (g, s, b), n in kinds[:SHOWN]))
    places = [(key, n) for key, n in missed.most_common() if key[0] == "where"]
    print("left out:", ", ".join(f"{name} ({path}) {n}" for (_, path, name), n in places[:SHOWN]))
    shares = (rate(counts, "members"), rate(counts, "names"))
    print(f"members {shares[0]:.1f}%, names {shares[1]:.1f}%")
    for share, floor, group in zip(shares, FLOORS, ("members", "names")):
        if share < floor:
            failures.append(f"FAIL compsweep: {group} offered {share:.1f}%, under {floor}%")
            print(failures[-1])
    print(f"{counts['members']} {counts['members offered']} {counts['names']} "
          f"{counts['names offered']} {len(sources)} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
