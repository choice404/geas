"""Every tracked source geas check accepts, opened in geas lsp, asked for
the signature help right after the paren of every call and right after
every comma of its own, the ones inside a nested bracket, a type argument
list, or a string left out. Each position is asked twice: in the whole
source, and with the buffer cut right there, the way it reads while the
call is being typed, the whole source being the last clean text the server
knows. Each answer must come before the deadline, name the callee in its
label, and put the active parameter at the count of the call's own commas
before the position. Counts how many positions got an answer in each.
JOBS servers run side by side. Usage: sigsweep.py GEAS ROOT JOBS. Prints
one FAIL line per wrong answer and the count line "positions answered
cut_answered sources failures" last.
"""

import os
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from lspclient import Client, position_of
from shards import run_sharded

GEAS, ROOT, JOBS = sys.argv[1], sys.argv[2], int(sys.argv[3])
DEADLINE = 5.0
TOKEN = re.compile(r"^\s*(\d+)\.\.(\d+)\s+nl_before=\w+\s+(\w+)")
DECLARING = {"Kw(Pledge)", "Kw(Clause)", "Kw(Signal)", "Kw(For)", "Kw(Either)", "Kw(Or)"}
COMPOSITES = {"List", "Map", "Tuple", "Option", "Result"}
OPENERS = {"LParen", "LBracket", "LBrace"}
CLOSERS = {"RParen", "RBracket", "RBrace"}


def checks(path):
    return subprocess.run([GEAS, "check", path], capture_output=True, cwd=ROOT).returncode == 0


def tokens_of(path):
    """(lo, hi, kind, text) for every token geas lex prints."""
    run = subprocess.run([GEAS, "lex", path], capture_output=True, cwd=ROOT)
    data = open(os.path.join(ROOT, path), "rb").read()
    found = []
    for line in run.stdout.decode().splitlines():
        if match := TOKEN.match(line):
            lo, hi = int(match.group(1)), int(match.group(2))
            kind = line.split()[2]
            found.append((lo, hi, kind, data[lo:hi].decode()))
    return found


def callee_of(tokens, paren):
    """The name a call's paren follows, None for a grouping paren or a
    declaration's parameter list."""
    if paren < 2:
        return None
    lo, hi, kind, text = tokens[paren - 1]
    before = tokens[paren - 2][2]
    if kind == "Gt":
        depth, k = 0, paren - 1
        while k > 0:
            depth += {"Gt": 1, "Lt": -1}.get(tokens[k][2], 0)
            if depth == 0:
                break
            k -= 1
        name = tokens[k - 1][3]
        return name + "<" if name in COMPOSITES else None
    is_name = kind.startswith("Ident") or (kind.startswith("Kw(") and before == "Dot")
    if not is_name or before in DECLARING:
        return None
    return text + "("


def positions_of(tokens, paren):
    """Each byte offset to ask at and the active parameter there: right
    after the paren, then right after each comma of the call's own."""
    found, depth, angle, commas = [(tokens[paren][1], 0)], 0, 0, 0
    for k in range(paren + 1, len(tokens)):
        kind = tokens[k][2]
        if kind == "Lt" and tokens[k - 1][3] in COMPOSITES:
            angle += 1
        elif kind == "Gt" and angle:
            angle -= 1
        elif kind in OPENERS:
            depth += 1
        elif kind in CLOSERS:
            if depth == 0:
                break
            depth -= 1
        elif kind == "Comma" and depth == 0 and angle == 0:
            commas += 1
            found.append((tokens[k][1], commas))
    return found


def judge(client, uri, place, name, active, where, lines):
    """1 when the server answered at place, any fault filed in lines."""
    began = time.monotonic()
    reply = client.at("textDocument/signatureHelp", uri, place)
    if time.monotonic() - began > DEADLINE:
        lines.append(f"FAIL {where}: {name} took past the deadline")
    if reply is None:
        return 0
    if "error" in reply:
        lines.append(f"FAIL {where}: {name} answered an error {reply['error']}")
        return 0
    label = reply["signatures"][0]["label"]
    if name not in label or reply["activeParameter"] != active:
        lines.append(f"FAIL {where}: {name} wanted parameter {active}, got "
                     f"{reply['activeParameter']} of {label}"[:300])
    return 1


def calls_of(tokens):
    """(name, offset, active) for every position of every call."""
    for paren, token in enumerate(tokens):
        name = callee_of(tokens, paren) if token[2] == "LParen" else None
        for offset, active in positions_of(tokens, paren) if name else []:
            yield name, offset, active


def sweep(paths):
    lines, total, answered, cut = [], 0, 0, 0
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    for path in paths:
        full = os.path.join(ROOT, path)
        text = open(full, encoding="utf-8").read()
        data = text.encode()
        calls = list(calls_of(tokens_of(path)))
        uri = client.open(full, text)
        client.barrier()
        for name, offset, active in calls:
            index = len(data[:offset].decode())
            place = position_of(text, index, "utf-16")
            where = f"{path}:{place[0] + 1}:{place[1] + 1}"
            total += 1
            answered += judge(client, uri, place, name, active, where, lines)
        for version, (name, offset, active) in enumerate(calls, start=2):
            index = len(data[:offset].decode())
            place = position_of(text, index, "utf-16")
            client.change(uri, text[:index], version)
            cut += judge(client, uri, place, name, active, f"{path}:{place[0] + 1} cut", lines)
        client.close_document(uri)
        client.barrier()
    if client.stop() != 0:
        lines.append("FAIL sigsweep: a server did not exit cleanly")
    return lines, total, answered, cut


def main():
    tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "*.geas"], capture_output=True,
                             text=True).stdout.split()
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        sources = [path for path, ok in zip(tracked, pool.map(checks, tracked)) if ok]
    results = run_sharded(sweep, sources, ROOT, JOBS)
    failures = [line for lines, _, _, _ in results for line in lines]
    for line in failures:
        print(line)
    total = sum(r[1] for r in results)
    answered = sum(r[2] for r in results)
    cut = sum(r[3] for r in results)
    print(f"{total} {answered} {cut} {len(sources)} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
