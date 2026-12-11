"""Ranged document changes in geas lsp: a seeded run of edits, each a range
replaced or now and then the whole text, sent to the server and applied to
a copy here, in both position encodings, over text holding characters of
one to four bytes and characters past the Basic Multilingual Plane, with
positions that fall inside a character and past a line's end. Every so
often the two copies are held to each other through formatting: the
document is never canonical, so the server answers one edit over its
whole text, whose end is where its copy ends and whose new text is what
geas fmt makes of this copy. Usage: ranged.py GEAS ROOT. Prints one FAIL
line per failed check and a count line last.
"""

import os
import random
import subprocess
import sys

from lspclient import Client, index_of, position_of, width

GEAS, ROOT = sys.argv[1], sys.argv[2]
SEED = 1301
EDITS = 240
CHECK_EVERY = 40
OPEN = "/* "
CLOSE = " */"
ALPHABET = ["a", "b", " ", "\n", "é", "😀", "ß", "中", "x", "\U0001F680"]
DOC = ("contract  Edits {\n    " + OPEN + "start é😀 中 ascii\n    end" + CLOSE + "\n"
       "    pledge go() -> Int {\n        return 1\n    }\n}\n")

failures = []
passed = 0


def expect(name, ok, detail=""):
    global passed
    if ok:
        passed += 1
    else:
        failures.append(f"FAIL {name}: {detail}")


def region(text):
    """The comment body every random edit stays inside."""
    return text.index(OPEN) + len(OPEN), text.index(CLOSE)


def nudged(text, index, encoding, rng):
    """The position of index, now and then moved inside the character there."""
    line, character = position_of(text, index, encoding)
    if index < len(text) and text[index] != "\n" and rng.random() < 0.3:
        step = width(text[index], encoding)
        character += rng.randrange(step) if step > 1 else 0
    return {"line": line, "character": character}


def random_change(text, encoding, rng):
    """One change and the text it makes here."""
    lo, hi = region(text)
    if rng.random() < 0.04:
        body = "".join(rng.choice(ALPHABET) for _ in range(rng.randrange(1, 12)))
        whole = text[:lo] + body + text[hi:]
        return {"text": whole}, whole
    a, b = sorted(rng.randrange(lo, hi + 1) for _ in range(2))
    start, end = nudged(text, a, encoding, rng), nudged(text, b, encoding, rng)
    first = index_of(text, start["line"], start["character"], encoding)
    last = index_of(text, end["line"], end["character"], encoding)
    if first != a or last != b:
        expect("rounding", False, f"{start} {end} read as {first} {last}, not {a} {b}")
    insert = "".join(rng.choice(ALPHABET) for _ in range(rng.randrange(0, 5)))
    return {"range": {"start": start, "end": end}, "text": insert}, text[:a] + insert + text[b:]


def canonical(text):
    run = subprocess.run([GEAS, "fmt", "-"], input=text.encode(), capture_output=True, cwd=ROOT)
    return run.stdout.decode()


def held(client, uri, text, encoding, label):
    reply = client.call("textDocument/formatting", {"textDocument": {"uri": uri},
                                                    "options": {"tabSize": 4,
                                                                "insertSpaces": True}})
    edits = reply.get("result") or []
    line, character = position_of(text, len(text), encoding)
    end = {"line": line, "character": character}
    ok = len(edits) == 1 and edits[0]["range"]["end"] == end
    expect(f"{encoding} {label} end", ok, str(edits)[:200])
    want = canonical(text)
    expect(f"{encoding} {label} text", bool(edits) and edits[0]["newText"] == want,
           repr(edits[0]["newText"][:120] if edits else edits))


def run_edits(encoding):
    rng = random.Random(SEED)
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    path = os.path.join(ROOT, "target", "ranged-" + encoding + ".geas")
    uri = client.open(path, DOC)
    text = DOC
    version = 1
    for step in range(1, EDITS + 1):
        changes = []
        for _ in range(rng.randrange(1, 4)):
            change, text = random_change(text, encoding, rng)
            changes.append(change)
        version += 1
        client.change_ranges(uri, changes, version)
        if step % CHECK_EVERY == 0:
            client.barrier()
            held(client, uri, text, encoding, f"step {step}")
    client.stop()


def run_clamps(encoding):
    """Positions past a line's end and past the last line clamp onto the text."""
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    uri = client.open(os.path.join(ROOT, "target", "clamp.geas"), DOC)
    text = DOC
    edits = [((0, 9999), (0, 9999), " "), ((9999, 0), (9999, 5), "\n// tail é\n"),
             ((1, 9999), (1, 8), "")]
    for version, (start, end, insert) in enumerate(edits, start=2):
        lo = index_of(text, start[0], start[1], encoding)
        hi = index_of(text, end[0], end[1], encoding)
        lo, hi = min(lo, hi), max(lo, hi)
        text = text[:lo] + insert + text[hi:]
        client.change_ranges(uri, [{"range": {
            "start": {"line": start[0], "character": start[1]},
            "end": {"line": end[0], "character": end[1]}}, "text": insert}], version)
    client.barrier()
    held(client, uri, text, encoding, "clamps")
    expect(f"{encoding} clamps exit", client.stop() == 0)


def main():
    for case in [lambda: run_edits("utf-16"), lambda: run_edits("utf-8"),
                 lambda: run_clamps("utf-16"), lambda: run_clamps("utf-8")]:
        try:
            case()
        except Exception as error:
            failures.append(f"FAIL ranged: {error!r}")
    for line in failures:
        print(line)
    print(f"{passed} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
