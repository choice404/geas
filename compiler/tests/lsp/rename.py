"""The rename cases of geas lsp and the workspace it reads. Every kind of
name is renamed in a copy of the navigation sources under a temporary
workspace root, from its declaration or from a use, the edit applied to
the files, the files that import the declaring one and were never opened
among them, every source checked clean by geas check, and the name renamed
back, which must leave every file byte for byte as it was. The refusals:
builtin words, new names that are keywords or no identifiers, clashes in
scope, a library declaration, an import path, and the names an amends
block reads from a recorded shape. The workspace: no root, a root past its
file limit and its size limit, a file added under the root, which stays
unseen until a watched file change or an edit drops the table, and the
directories the scan steps over. The renames of each encoding and the
workspace run in processes side by side, each in a workspace of its own,
and LSP_CHECKER names the geas whose check holds the edits, GEAS when
unset. Usage: rename.py GEAS ROOT WORK. Prints one FAIL line per failed
check and a count line last.
"""

import os
import shutil
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor

from lspclient import Client, file_uri, index_of, position_of

GEAS, ROOT, WORK = sys.argv[1], sys.argv[2], sys.argv[3]
HERE = os.path.dirname(os.path.abspath(__file__))
SPACE = os.path.join(WORK, "space")
USER = "import parts\n\n// A wallet holds one card\nrecord Wallet {\n    card: Card\n    note: String\n}\n"
EXTRA = "import parts\n\nrecord Spare {\n    card: Card\n}\n"

# The check that holds every edit, the server's own binary unless
# LSP_CHECKER names another build of the same front end
CHECKER = os.environ.get("LSP_CHECKER") or GEAS
failures = []
passed = 0
verdicts = {}
# The renames of each encoding run in this many processes side by side
SHARDS = 6


def expect(name, ok, detail=""):
    global passed
    if ok:
        passed += 1
    else:
        failures.append(f"FAIL {name}: {detail}"[:400])


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)


def lay_out():
    """The workspace: the navigation sources, the lanes of a together, a
    file importing parts, the two course versions with the recorded shape, and the program steps."""
    shutil.rmtree(SPACE, ignore_errors=True)
    for name in ("shop.geas", "parts.geas"):
        write(os.path.join(SPACE, name), read(os.path.join(HERE, "nav", name)))
    write(os.path.join(SPACE, "lanes.geas"), read(os.path.join(HERE, "nav", "lane", "lanes.geas")))
    write(os.path.join(SPACE, "user.geas"), USER)
    for name in ("order_course_v2.geas", "steps.geas", "ledger.geas",
                 "shapes/OrderCourse.v1.shape"):
        write(os.path.join(SPACE, name), read(os.path.join(ROOT, "skeleton", name)))
    write(os.path.join(SPACE, "target", "built.geas"), EXTRA)
    write(os.path.join(SPACE, ".hidden", "kept.geas"), EXTRA)


def space(name):
    return os.path.join(SPACE, name)


def checks(path):
    """Whether geas check accepts a file, remembered by the text of every
    file in the workspace, which is all a check of one of them reads"""
    snapshot = tuple(sorted((f, read(space(f))) for f in os.listdir(SPACE) if f.endswith(".geas")))
    key = (path, snapshot)
    if key not in verdicts:
        run = subprocess.run([CHECKER, "check", path], capture_output=True, cwd=ROOT)
        verdicts[key] = run.returncode == 0
    return verdicts[key]


def start(encoding="utf-16", root=True, options=None):
    client = Client(GEAS, [encoding], cwd=ROOT)
    params = {"processId": None, "rootUri": file_uri(SPACE) if root else None,
              "capabilities": {"general": {"positionEncodings": [encoding]}}}
    if options:
        params["initializationOptions"] = options
    client.call("initialize", params)
    client.notify("initialized")
    client.encoding = encoding
    return client


def position(path, needle, name, encoding):
    text = read(path)
    if needle not in text:
        raise LookupError(f"{needle!r} is not in {path}")
    index = text.index(needle) + needle.index(name)
    return position_of(text, index, encoding)


def request(client, method, path, needle, name, **extra):
    line, character = position(path, needle, name, client.encoding)
    params = dict(extra, textDocument={"uri": file_uri(path)},
                  position={"line": line, "character": character})
    return client.call(method, params)


def apply(client, changes, opened):
    """Applies a WorkspaceEdit to the files and to the buffers holding them."""
    for uri, edits in changes.items():
        path = uri[len("file://"):]
        text = read(path)
        spans = []
        for edit in edits:
            start, end = edit["range"]["start"], edit["range"]["end"]
            lo = index_of(text, start["line"], start["character"], client.encoding)
            hi = index_of(text, end["line"], end["character"], client.encoding)
            spans.append((lo, hi, edit["newText"]))
        for lo, hi, new in sorted(spans, reverse=True):
            text = text[:lo] + new + text[hi:]
        write(path, text)
        if path in opened:
            opened[path] += 1
            client.change(uri, text, opened[path])
        else:
            client.notify("workspace/didChangeWatchedFiles", {"changes": [{"uri": uri, "type": 2}]})
    client.barrier()


def round_trip(name, client, opened, path, needle, old, new, files):
    """Renames old to new, checks every source, renames back, and holds
    every file to what it was."""
    before = {f: read(space(f)) for f in os.listdir(SPACE) if f.endswith(".geas")}
    clean = [f for f in before if checks(space(f))]
    prepared = request(client, "textDocument/prepareRename", path, needle, old)
    expect(f"{name} prepare", prepared.get("result", {}).get("placeholder") == old, str(prepared))
    reply = request(client, "textDocument/rename", path, needle, old, newName=new)
    if "error" in reply:
        expect(f"{name} rename", False, str(reply["error"]))
        return
    changes = reply["result"]["changes"]
    touched = sorted(os.path.basename(uri) for uri in changes)
    expect(f"{name} files", touched == sorted(files), f"{touched} against {sorted(files)}")
    apply(client, changes, opened)
    for f in clean:
        expect(f"{name} {f} checks", checks(space(f)), f"{f} faults after the rename")
    back = request(client, "textDocument/rename", path, needle.replace(old, new, 1), new,
                   newName=old)
    if "error" in back:
        expect(f"{name} rename back", False, str(back["error"]))
        return
    apply(client, back["result"]["changes"], opened)
    for f, text in before.items():
        expect(f"{name} {f} restored", read(space(f)) == text, f"{f} differs")


# A rename: its name, the file the request sits in, a needle holding the
# name, the old name, the new name, the files the edit touches
RENAMES = [
    ("record across files", "parts.geas", "record Card", "Card", "Plastic",
     ["parts.geas", "shop.geas", "user.geas"]),
    ("field from a read", "shop.geas", "card.number", "number", "digits",
     ["parts.geas", "shop.geas"]),
    ("vow", "shop.geas", "vow currency", "currency", "money", ["shop.geas"]),
    ("pledge from an atom", "shop.geas", "&& total", "total", "summed", ["shop.geas"]),
    ("pledge from an instance", "shop.geas", "shop.charge(", "charge", "bill", ["shop.geas"]),
    ("subcontract from a term", "shop.geas", "after Payment", "Payment", "Paying",
     ["shop.geas"]),
    ("signal", "shop.geas", "signal settled", "settled", "cleared", ["shop.geas"]),
    ("clause", "shop.geas", "within_limit(sum", "within_limit", "under_cap", ["shop.geas"]),
    ("local", "shop.geas", "sum + line", "sum", "acc", ["shop.geas"]),
    ("parameter", "shop.geas", "= extra", "extra", "bonus", ["shop.geas"]),
    ("loop variable", "shop.geas", "line.qty", "line", "row", ["shop.geas"]),
    ("pattern binding", "shop.geas", "-> number", "number", "digits", ["shop.geas"]),
    ("local on a non ascii line", "shop.geas", "let label", "label", "tag", ["shop.geas"]),
    ("variant", "parts.geas", "Declined(reason", "Declined", "Refused",
     ["parts.geas", "shop.geas"]),
    ("attribute", "parts.geas", "attribute region", "region", "zone",
     ["parts.geas", "shop.geas"]),
    ("record in the importer", "user.geas", "record Wallet", "Wallet", "Purse", ["user.geas"]),
    ("lane let", "lanes.geas", "confirm(held)", "held", "kept", ["lanes.geas"]),
    ("lane let from its declaration", "lanes.geas", "let base", "base", "quoted",
     ["lanes.geas"]),
    ("binding read in the lanes", "lanes.geas", "reserve(order)", "order", "ticket",
     ["lanes.geas"]),
    ("bound lane", "lanes.geas", "let total", "total", "sum", ["lanes.geas"]),
    ("bound lane from a use", "lanes.geas", "count + total", "total", "grand", ["lanes.geas"]),
    ("mut bound lane", "lanes.geas", "count + total", "count", "tally", ["lanes.geas"]),
    ("column", "ledger.geas", "balance: Float", "balance", "funds", ["ledger.geas"]),
]

# A refusal: its name, the file, the needle, the name, the new name, and a
# word the message holds
REFUSALS = [
    ("builtin word", "shop.geas", "len(lines)", "len", "size", "brings"),
    ("keyword new name", "shop.geas", "vow currency", "currency", "match", "keyword"),
    ("number new name", "shop.geas", "vow currency", "currency", "9lives", "identifier"),
    ("dashed new name", "shop.geas", "vow currency", "currency", "a-b", "identifier"),
    ("builtin new name", "shop.geas", "vow currency", "currency", "Some", "brings"),
    ("member clash", "shop.geas", "vow currency", "currency", "lines", "same scope"),
    ("global clash", "shop.geas", "record Line", "Line", "Card", "same scope"),
    ("shadowed by a local", "shop.geas", "within_limit(sum", "within_limit", "sum", "would"),
    ("library declaration", "steps.geas", "Command {", "Command", "Order", "library"),
    ("import path", "shop.geas", "import parts", "parts", "pieces", "file"),
    ("retired old name", "order_course_v2.geas", "        retire chase", "chase", "nudge",
     "recorded shape"),
    ("renamed old name", "order_course_v2.geas", "rename ship", "ship", "send",
     "recorded shape"),
    ("recorded vow", "order_course_v2.geas", "vow sku", "sku", "item", "amends block"),
]


def case_renames(encoding, shard, shards):
    """Every shards-th rename from shard on, and with shard 0 the refusals."""
    lay_out()
    client = start(encoding)
    opened = {}
    for name in ("shop.geas", "parts.geas", "ledger.geas", "order_course_v2.geas", "steps.geas",
                 "lanes.geas"):
        client.open(space(name))
        opened[space(name)] = 1
    client.barrier()
    for name, where, needle, old, new, files in RENAMES[shard::shards]:
        try:
            round_trip(f"{encoding} {name}", client, opened, space(where), needle, old, new, files)
        except LookupError as fault:
            expect(f"{encoding} {name}", False, str(fault))
    for name, where, needle, old, new, word in REFUSALS if shard == 0 else []:
        reply = request(client, "textDocument/rename", space(where), needle, old, newName=new)
        error = reply.get("error", {})
        expect(f"{encoding} refuses {name}", error.get("code") == -32602 and
               word in error.get("message", ""), str(reply))
    blank = client.call("textDocument/prepareRename", {
        "textDocument": {"uri": file_uri(space("shop.geas"))},
        "position": {"line": 1, "character": 0}})
    expect(f"{encoding} prepare on a blank line", blank.get("error", {}).get("code") == -32602,
           str(blank))
    expect(f"{encoding} renames exit", client.stop() == 0)


def referencing(client, path=None):
    """The files references to Card in parts reaches."""
    reply = request(client, "textDocument/references", path or space("parts.geas"),
                    "record Card", "Card", context={"includeDeclaration": True})
    return sorted({os.path.relpath(item["uri"][len("file://"):], SPACE)
                   for item in reply["result"]})


def case_workspace():
    lay_out()
    client = start(root=False)
    client.open(space("parts.geas"))
    expect("no root reads open files", referencing(client) == ["parts.geas"],
           str(referencing(client)))
    client.stop()
    client = start()
    client.open(space("parts.geas"))
    seen = referencing(client)
    expect("root reads importers", seen == ["parts.geas", "shop.geas", "user.geas"], str(seen))
    write(space("extra.geas"), EXTRA)
    expect("table kept until a change", referencing(client) == seen, str(referencing(client)))
    client.notify("workspace/didChangeWatchedFiles", {"changes": [
        {"uri": file_uri(space("extra.geas")), "type": 1}]})
    after = referencing(client)
    expect("watched change drops the table", "extra.geas" in after, str(after))
    os.remove(space("extra.geas"))
    client.notify("textDocument/didSave", {"textDocument": {"uri": file_uri(space("parts.geas"))}})
    expect("save drops the table", "extra.geas" not in referencing(client),
           str(referencing(client)))
    client.stop()
    client = start(options={"workspaceMaxFiles": 2})
    client.open(space("parts.geas"))
    limited = referencing(client)
    client.stop()
    expect("file limit stops the scan", len(limited) < 3, str(limited))
    expect("file limit logged", b"stopped at 2 files" in client.stderr, client.stderr[-300:])
    client = start(options={"workspaceMaxFiles": 7})
    client.open(space("parts.geas"))
    referencing(client)
    client.stop()
    expect("hidden and target directories stay unread", b"stopped at" not in client.stderr,
           client.stderr[-300:])
    client = start(options={"workspaceMaxFileBytes": 200})
    client.open(space("parts.geas"))
    referencing(client)
    client.stop()
    expect("size limit logged", b"stepped over" in client.stderr, client.stderr[-300:])


def run_case(case):
    """One case in its own process and its own workspace."""
    global SPACE
    encoding, shard = case
    SPACE = os.path.join(WORK, f"space.{encoding}.{shard}")
    if encoding is None:
        case_workspace()
    else:
        case_renames(encoding, shard, SHARDS)
    shutil.rmtree(SPACE, ignore_errors=True)
    return passed, failures


def main():
    cases = [(encoding, shard) for encoding in ("utf-16", "utf-8") for shard in range(SHARDS)]
    cases.append((None, 0))
    with ProcessPoolExecutor(max_workers=len(cases)) as pool:
        results = list(pool.map(run_case, cases))
    lines = [line for _, found in results for line in found]
    for line in lines:
        print(line)
    print(f"{sum(count for count, _ in results)} {len(lines)}")
    return 1 if lines else 0


if __name__ == "__main__":
    sys.exit(main())
