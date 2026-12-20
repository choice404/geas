"""The protocol cases of geas lsp: the handshake, diagnostics held to geas
check fault for fault, imports read from open buffers and from disk,
positions in UTF-8 and UTF-16 over lines that are not ASCII, formatting
held to the fmt goldens, document symbols held to their goldens, and the
error codes. Usage: protocol.py GEAS ROOT WORK, BLESS=1 rewrites the symbol
goldens. Prints one FAIL line per failed check and a count line last.
"""

import json
import os
import subprocess
import sys

from faults import character, check_faults as faults_of
from lspclient import Client, file_uri, published

GEAS, ROOT, WORK = sys.argv[1], sys.argv[2], sys.argv[3]
HERE = os.path.dirname(os.path.abspath(__file__))
BLESS = os.environ.get("BLESS") == "1"
SYMBOL_GOLDENS = ["skeleton/saga.geas", "skeleton/order_course_v2.geas", "skeleton/ledger.geas"]

WIDE = ('contract Wide {\n    pledge go() -> Int {\n        let s = "\U0001F600é"; let t = 1\n'
        '        return "x"\n    }\n    pledge to() -> Int {\n'
        '        let x: String = "\U0001F600\U0001F600é" ; return nope\n    }\n}\n')
FAULTED = 'contract Faulted {\n    pledge go() -> Int {\n        return "x"\n    }\n}\n'
UTIL_BROKEN = "record Card {\n    number: Strin\n}\nrecord Bad {\n"
UTIL_TYPO = "record Card {\n    number: Strin\n}\n"
UTIL_FIXED = "record Card {\n    number: String\n}\n"
MAIN = ("import util\n\ncontract Shop {\n    pledge pay(card: Card) -> Option<Int> {\n"
        "        return Option<Int>(1)\n    }\n}\n")

failures = []
passed = 0


def expect(name, ok, detail=""):
    global passed
    if ok:
        passed += 1
    else:
        failures.append(f"FAIL {name}: {detail}")


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)
    return path


def check_faults(path):
    return faults_of(GEAS, ROOT, path)


def held_to_check(name, diagnostics, faults, text, encoding):
    """Holds a URI's diagnostics to geas check's faults for its file."""
    expect(name + " count", len(diagnostics) == len(faults),
           f"{len(diagnostics)} diagnostics, geas check printed {len(faults)}")
    for diagnostic, (_, line, column, message) in zip(diagnostics, faults):
        start = diagnostic["range"]["start"]
        if line is None:
            expect(name + " unlocated", diagnostic["message"] == message, diagnostic["message"])
            continue
        want = (line - 1, character(text, line, column, encoding), message)
        got = (start["line"], start["character"], diagnostic["message"])
        expect(name + " fault", got == want, f"{got} against {want}")


def case_handshake():
    client = Client(GEAS, ["utf-8", "utf-16"], cwd=ROOT)
    result = client.initialize()["result"]
    caps = result["capabilities"]
    expect("initialize serverInfo", result["serverInfo"] == {"name": "geas", "version": "1.19.0"},
           str(result.get("serverInfo")))
    expect("initialize encoding", caps["positionEncoding"] == "utf-8", caps["positionEncoding"])
    sync = caps["textDocumentSync"]
    expect("initialize sync", sync["change"] == 2 and sync["openClose"] and "save" in sync, sync)
    expect("initialize providers",
           caps["documentFormattingProvider"] and caps["documentSymbolProvider"], caps)
    expect("handshake exit", client.stop() == 0, "exit after shutdown was not 0")
    plain = Client(GEAS, None, cwd=ROOT)
    caps = plain.initialize()["result"]["capabilities"]
    expect("default encoding", caps["positionEncoding"] == "utf-16", caps["positionEncoding"])
    plain.stop()


def case_diagnostics(encoding):
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    clean = os.path.join(ROOT, "skeleton/hello.geas")
    uri = client.open(clean)
    found = published(client.barrier())
    expect(f"{encoding} clean", found.get(uri) == [], str(found.get(uri)))
    client.close_document(uri)
    for name, text in [("wide", WIDE), ("faulted", FAULTED)]:
        path = write(os.path.join(WORK, encoding, name + ".geas"), text)
        uri = client.open(path, text)
        found = published(client.barrier())
        faults = check_faults(path)
        held_to_check(f"{encoding} {name}", found.get(uri, []), faults, text, encoding)
        if name == "wide":
            moved = [f for f in faults if character(text, f[1], f[2], encoding) != f[2] - 1]
            expect(f"{encoding} wide moves", len(moved) == len(faults), "a fault sits before the wide text")
        client.change(uri, open(clean, encoding="utf-8").read(), 2)
        found = published(client.barrier())
        expect(f"{encoding} {name} change", found.get(uri) == [], str(found.get(uri)))
        client.change(uri, text, 3)
        client.close_document(uri)
        found = published(client.barrier())
        expect(f"{encoding} {name} close", found.get(uri) == [], str(found.get(uri)))
    expect(f"{encoding} exit", client.stop() == 0, "exit after shutdown was not 0")


def case_imports():
    base = os.path.join(WORK, "imports")
    main = write(os.path.join(base, "main.geas"), MAIN)
    util = write(os.path.join(base, "util.geas"), UTIL_BROKEN)
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    main_uri = client.open(main)
    found = published(client.barrier())
    util_uri = file_uri(util)
    expect("import own", found.get(main_uri) == [], str(found.get(main_uri)))
    faults = [f for f in check_faults(main) if f[0].endswith("util.geas")]
    expect("import faults exist", len(faults) == 1, str(faults))
    held_to_check("import disk", found.get(util_uri, []), faults, UTIL_BROKEN, "utf-16")
    client.open(util, UTIL_FIXED)
    found = published(client.barrier())
    expect("import overlay main", found.get(main_uri) == [], str(found.get(main_uri)))
    expect("import overlay util", found.get(util_uri) == [], str(found.get(util_uri)))
    client.change(util_uri, UTIL_TYPO, 2)
    found = published(client.barrier())
    write(util, UTIL_TYPO)
    held_to_check("import open util", found.get(util_uri, []), check_faults(util), UTIL_TYPO,
                  "utf-16")
    expect("import open main", found.get(main_uri) == [], str(found.get(main_uri)))
    client.close_document(util_uri)
    found = published(client.barrier())
    held_to_check("import closed util", found.get(util_uri, []),
                  [f for f in check_faults(main) if f[0].endswith("util.geas")], UTIL_TYPO, "utf-16")
    client.stop()


def case_formatting():
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    cases = os.path.join(ROOT, "compiler/tests/fmt")
    for name in sorted(os.listdir(cases)):
        if not name.endswith(".geas"):
            continue
        path = os.path.join(cases, name)
        text = open(path, encoding="utf-8").read()
        uri = client.open(path, text)
        edits = client.call("textDocument/formatting", {
            "textDocument": {"uri": uri}, "options": {"tabSize": 4, "insertSpaces": True}})["result"]
        golden = path[:-5] + ".fmt"
        if not os.path.exists(golden):
            expect("format " + name, edits == [], "an input that does not parse was edited")
        elif open(golden, encoding="utf-8").read() == text:
            expect("format " + name, edits == [], "a canonical input was edited")
        else:
            lines = text.split("\n")
            end = {"line": len(lines) - 1, "character": len(lines[-1].encode("utf-16-le")) // 2}
            ok = len(edits) == 1 and edits[0]["range"] == {"start": {"line": 0, "character": 0},
                                                            "end": end}
            golden_text = open(golden, encoding="utf-8").read()
            expect("format " + name, ok and edits[0]["newText"] == golden_text, str(edits)[:200])
        client.close_document(uri)
        client.barrier()
    client.stop()


def case_symbols():
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    for source in SYMBOL_GOLDENS:
        path = os.path.join(ROOT, source)
        uri = client.open(path)
        result = client.call("textDocument/documentSymbol", {"textDocument": {"uri": uri}})["result"]
        text = json.dumps(result, indent=2, ensure_ascii=False) + "\n"
        golden = os.path.join(HERE, os.path.basename(source)[:-5] + ".symbols.json")
        if BLESS:
            write(golden, text)
        want = open(golden, encoding="utf-8").read() if os.path.exists(golden) else ""
        expect("symbols " + source, text == want, "differs from " + os.path.basename(golden))
        client.close_document(uri)
    client.stop()


def code_of(reply):
    return reply.get("error", {}).get("code")


def case_errors():
    client = Client(GEAS, None, cwd=ROOT)
    before = client.call("textDocument/documentSymbol", {"textDocument": {"uri": "file:///x"}})
    expect("before initialize", code_of(before) == -32002, str(before))
    client.initialize()
    expect("initialize twice", code_of(client.call("initialize", {"capabilities": {}})) == -32600)
    expect("unknown method", code_of(client.call("geas/nothing")) == -32601)
    client.notify("geas/nothing")
    client.notify("$/cancelRequest", {"id": 1})
    expect("quiet notifications", client.barrier() == [], "a notification was answered")
    missing = client.call("textDocument/formatting", {"options": {}})
    expect("formatting no uri", code_of(missing) == -32602, str(missing))
    client.write(b'Content-Length: 8\r\n\r\n{"jsonrp')
    expect("bad JSON", code_of(client.response(None)) == -32700)
    client.write(b"Content-Length: 2\r\n\r\n[]")
    expect("not a message", code_of(client.response(None)) == -32600)
    expect("shutdown", client.call("shutdown").get("result", 0) is None)
    expect("after shutdown", code_of(client.call("textDocument/documentSymbol")) == -32600)
    client.notify("exit")
    expect("exit after shutdown", client.wait() == 0)
    early = Client(GEAS, None, cwd=ROOT)
    early.initialize()
    early.notify("exit")
    expect("exit without shutdown", early.wait() == 1)


def main():
    for case in [case_handshake, lambda: case_diagnostics("utf-16"),
                 lambda: case_diagnostics("utf-8"), case_imports, case_formatting, case_symbols,
                 case_errors]:
        try:
            case()
        except Exception as error:
            failures.append(f"FAIL {getattr(case, '__name__', 'case')}: {error!r}")
    for line in failures:
        print(line)
    print(f"{passed} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
