"""The navigation cases of geas lsp: go to definition, hover, and find
references on every kind of name, held in both position encodings over a
line that is not ASCII, across an import, through buffers that are open
and never saved, on builtin words, whitespace, and comments, and on
buffers that do not check. Hovers over every name of a few sources are
held to the goldens in compiler/tests/lsp. Usage: navigate.py GEAS ROOT,
BLESS=1 rewrites the hover goldens. Prints one FAIL line per failed check
and a count line last.
"""

import json
import os
import sys

from lspclient import Client, file_uri, position_of
from navtokens import name_tokens

GEAS, ROOT = sys.argv[1], sys.argv[2]
HERE = os.path.dirname(os.path.abspath(__file__))
NAV = os.path.join(HERE, "nav")
SHOP = os.path.join(NAV, "shop.geas")
PARTS = os.path.join(NAV, "parts.geas")
LANES = os.path.join(NAV, "lane", "lanes.geas")
WAITS = os.path.join(NAV, "lane", "waits.geas")
BLESS = os.environ.get("BLESS") == "1"
HOVER_GOLDENS = [SHOP, PARTS, LANES, os.path.join(ROOT, "skeleton/saga.geas"),
                 os.path.join(ROOT, "skeleton/order_course_v2.geas")]

# A use: its file, a needle holding it, which occurrence of the needle, and
# the name inside it; then where the definition lands, or None for null
DEFINITIONS = [
    ("record in a type", SHOP, "List<Line>", 0, "Line", (SHOP, "record Line", 0)),
    ("record field in a literal", SHOP, 'number: "4111"', 0, "number",
     (PARTS, "number: String", 0)),
    ("record field read", SHOP, "line.qty", 0, "qty", (SHOP, "qty: Int", 0)),
    ("record field across files", SHOP, "card.number", 0, "number",
     (PARTS, "number: String", 0)),
    ("record across files", SHOP, "card: Card", 0, "Card", (PARTS, "record Card", 0)),
    ("variant", SHOP, "Err(Declined(label))", 0, "Declined",
     (PARTS, "Declined(reason", 0)),
    ("variant in a retry", SHOP, "on Timeout", 0, "Timeout", (PARTS, "or Timeout", 0)),
    ("sum", SHOP, "Result<Int, PayError>", 0, "PayError", (PARTS, "PayError is", 0)),
    ("contract", SHOP, "Shop.sign", 0, "Shop", (SHOP, "contract Shop", 0)),
    ("vow by its sign label", SHOP, 'sign(currency: "USD")', 0, "currency",
     (SHOP, "vow currency", 0)),
    ("vow read", SHOP, '+ currency', 0, "currency", (SHOP, "vow currency", 0)),
    ("vow in a for", SHOP, "in lines", 0, "lines", (SHOP, "vow lines", 0)),
    ("subcontract in an after term", SHOP, "after Payment", 0, "Payment",
     (SHOP, "subcontract Payment", 0)),
    ("subcontract atom", SHOP, "fulfill: Payment", 0, "Payment",
     (SHOP, "subcontract Payment", 0)),
    ("pledge atom", SHOP, "&& total", 0, "total", (SHOP, "pledge total", 0)),
    ("pledge on an instance", SHOP, "shop.charge(", 0, "charge", (SHOP, "pledge charge", 0)),
    ("signal on an instance", SHOP, "shop.settled", 0, "settled", (SHOP, "signal settled", 0)),
    ("remedy target", SHOP, "for charge", 0, "charge", (SHOP, "pledge charge", 0)),
    ("remedy name", SHOP, "remedy refund", 0, "refund", (SHOP, "remedy refund", 0)),
    ("clause call", SHOP, "within_limit(sum", 0, "within_limit",
     (SHOP, "clause within_limit", 0)),
    ("local", SHOP, "sum + line", 0, "sum", (SHOP, "mut sum", 0)),
    ("local assigned", SHOP, "sum = sum", 0, "sum", (SHOP, "mut sum", 0)),
    ("parameter", SHOP, "= extra", 0, "extra", (SHOP, "total(extra", 0)),
    ("clause parameter", SHOP, "return value", 0, "value", (SHOP, "within_limit(value", 0)),
    ("loop variable", SHOP, "line.qty", 0, "line", (SHOP, "for line", 0)),
    ("pattern binding", SHOP, "-> number", 0, "number", (SHOP, "Some(number)", 0)),
    ("local after a non ASCII string", SHOP, "+ currency", 0, "currency",
     (SHOP, "vow currency", 0)),
    ("local of another body", SHOP, "Ok(paid)", 0, "paid", (SHOP, "let paid", 0)),
    ("instance local", SHOP, "shop.status", 0, "shop", (SHOP, "let shop", 0)),
    ("declared attribute key", SHOP, "[region: 3]", 0, "region",
     (PARTS, "attribute region", 0)),
    ("declaration itself", SHOP, "pledge ship", 0, "ship", (SHOP, "pledge ship", 0)),
    ("builtin callee", SHOP, "len(lines)", 0, "len", None),
    ("builtin type", SHOP, "List<Line>", 0, "List", None),
    ("builtin scalar", SHOP, "qty: Int", 0, "Int", None),
    ("builtin method", SHOP, "shop.status", 0, "status", None),
    ("builtin attribute key", SHOP, "version: 1", 0, "version", None),
    ("comment", SHOP, "// Where the shop sells", 0, "shop", None),
    ("string", SHOP, '"EUR"', 0, "EUR", None),
]

failures = []
passed = 0


def expect(name, ok, detail=""):
    global passed
    if ok:
        passed += 1
    else:
        failures.append(f"FAIL {name}: {detail}")


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def spot(text, needle, nth, name):
    """The string index of name inside the nth needle of text."""
    at = -1
    for _ in range(nth + 1):
        at = text.index(needle, at + 1)
    return at + needle.index(name)


def span(text, index, length, encoding):
    start = position_of(text, index, encoding)
    end = position_of(text, index + length, encoding)
    return {"start": {"line": start[0], "character": start[1]},
            "end": {"line": end[0], "character": end[1]}}


def target_location(target, name, encoding):
    path, needle, nth = target
    text = read(path)
    if needle.startswith("import "):
        return {"uri": file_uri(path), "range": span(text, 0, 0, encoding)}
    return {"uri": file_uri(path), "range": span(text, spot(text, needle, nth, name), len(name),
                                                 encoding)}


def case_definitions(encoding):
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    shop = client.open(SHOP)
    client.barrier()
    texts = {SHOP: read(SHOP), PARTS: read(PARTS)}
    for label, path, needle, nth, name, target in DEFINITIONS:
        text = texts[path]
        index = spot(text, needle, nth, name) + len(name) // 2
        got = client.definition(file_uri(path), position_of(text, index, encoding))
        want = None if target is None else target_location(target, name, encoding)
        expect(f"{encoding} definition {label}", got == want, f"{got} against {want}")
    importing = position_of(texts[SHOP], texts[SHOP].index("parts") + 1, encoding)
    got = client.definition(shop, importing)
    want = {"uri": file_uri(PARTS), "range": span(texts[PARTS], 0, 0, encoding)}
    expect(f"{encoding} definition import path", got == want, f"{got} against {want}")
    blank = (texts[SHOP].split("\n").index("") , 0)
    expect(f"{encoding} definition blank line", client.definition(shop, blank) is None)
    expect(f"{encoding} hover blank line", client.hover(shop, blank) is None)
    expect(f"{encoding} exit", client.stop() == 0, "exit after shutdown was not 0")


def case_hover_range(encoding):
    """A hover's range is the token under the cursor, counted in the encoding."""
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    uri = client.open(SHOP)
    text = read(SHOP)
    index = spot(text, "+ currency", 0, "currency")
    reply = client.hover(uri, position_of(text, index + 3, encoding))
    expect(f"{encoding} hover range", reply and reply["range"] == span(text, index, 8, encoding),
           str(reply))
    value = reply["contents"]["value"] if reply else ""
    expect(f"{encoding} hover vow", value.startswith("```geas\nvow currency: String\n```")
           and "Where the shop sells" in value, value)
    client.stop()


def hover_golden(client, path):
    text = read(path)
    uri = client.open(path, text)
    client.barrier()
    found = {}
    for index, name in name_tokens(GEAS, ROOT, path, text):
        line, character = position_of(text, index, "utf-16")
        reply = client.hover(uri, (line, character))
        key = f"{line + 1}:{character + 1} {name}"
        if reply is not None and reply.get("range") != span(text, index, len(name), "utf-16"):
            expect("hover range " + key, False, str(reply))
        found[key] = None if reply is None else reply["contents"]["value"]
    client.close_document(uri)
    client.barrier()
    return json.dumps(found, indent=2, ensure_ascii=False) + "\n"


def case_hover_goldens():
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    for path in HOVER_GOLDENS:
        got = hover_golden(client, path)
        golden = os.path.join(HERE, os.path.basename(path)[:-5] + ".hover.json")
        if BLESS:
            with open(golden, "w", encoding="utf-8") as handle:
                handle.write(got)
        want = read(golden) if os.path.exists(golden) else ""
        expect("hover golden " + os.path.basename(path), got == want,
               "differs from " + os.path.basename(golden))
    client.stop()


def locations(reply):
    return sorted((item["uri"], item["range"]["start"]["line"], item["range"]["start"]["character"])
                  for item in reply or [])


def case_references():
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    parts = client.open(PARTS)
    shop_text, parts_text = read(SHOP), read(PARTS)
    card = position_of(parts_text, spot(parts_text, "record Card", 0, "Card"), "utf-16")
    alone = client.references(parts, card)
    expect("references one file", len(alone) == 1, str(alone))
    client.open(SHOP)
    client.barrier()
    every = client.references(parts, card)
    uses = shop_text.count("Card")
    expect("references across files", len(every) == uses + 1, f"{len(every)} against {uses + 1}")
    without = client.references(parts, card, declaration=False)
    expect("references without the declaration", len(without) == uses, str(len(without)))
    shop = file_uri(SHOP)
    total = position_of(shop_text, spot(shop_text, "mut sum", 0, "sum"), "utf-16")
    sums = client.references(shop, total)
    expect("references of a local", len(sums) == shop_text.count("sum") - 0, str(locations(sums)))
    builtin = position_of(shop_text, spot(shop_text, "len(lines)", 0, "len"), "utf-16")
    expect("references of a builtin", client.references(shop, builtin) == [])
    from_use = position_of(shop_text, spot(shop_text, "&& total", 0, "total"), "utf-16")
    expect("references from a use", locations(client.references(shop, from_use)) ==
           locations(client.references(shop, position_of(
               shop_text, spot(shop_text, "pledge total", 0, "total"), "utf-16"))))
    client.stop()


def case_overlay():
    """Unsaved buffers stand in for their files, a new field and a new local
    among them."""
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    parts_text = read(PARTS).replace("    expiry: String\n",
                                     "    expiry: String\n    holder: String\n")
    shop_text = read(SHOP).replace("let state = shop.status()",
                                   "let state = shop.status()\n        let fresh = state")
    shop_text = shop_text.replace("let printed = match", "let owner = card.holder\n"
                                  "        let printed = match")
    client.open(PARTS, parts_text)
    shop = client.open(SHOP, shop_text)
    client.barrier()
    got = client.definition(shop, position_of(shop_text, spot(shop_text, "card.holder", 0,
                                                                "holder"), "utf-16"))
    want = {"uri": file_uri(PARTS), "range": span(parts_text, spot(parts_text, "holder", 0,
                                                                    "holder"), 6, "utf-16")}
    expect("overlay field", got == want, f"{got} against {want}")
    got = client.definition(shop, position_of(shop_text, spot(shop_text, "= state", 0, "state"),
                                              "utf-16"))
    want = {"uri": shop, "range": span(shop_text, spot(shop_text, "let state", 0, "state"), 5,
                                       "utf-16")}
    expect("overlay local", got == want, f"{got} against {want}")
    client.stop()


# A use inside the lanes of a together: a needle holding it, the name, and
# the needle holding the declaration it lands on
LANE_DEFINITIONS = [
    ("lane let read in its lane", "confirm(held)", "held", "let held"),
    ("lane let read in a bound lane", "base + order", "base", "let base"),
    ("lane let in a mut lane", "audit(seen)", "seen", "let seen"),
    ("binding before the together read in a lane", "reserve(order)", "order", "let order"),
    ("binding before the together read in a bound lane", "base + order", "order", "let order"),
    ("binding before the together read by a call", "notify(order)", "order", "let order"),
    ("bound lane used after the together", "count + total", "total", "let total"),
    ("mut lane assigned after the together", "count = count", "count", "let mut count"),
    ("mut lane read after the together", "count + total", "count", "let mut count"),
]


# A use inside the lanes of a together that wait, the same three columns
WAIT_DEFINITIONS = [
    ("await binding read in its lane", "confirm(grant", "grant", "let grant"),
    ("select arm name read in its arm", "held + extra", "extra", "as extra"),
    ("lane let read in a select arm", "held + extra", "held", "let held"),
    ("binding before the together read after an await", "grant + order", "order", "let order"),
    ("bound lane that selects used after the together", "notify(outcome)", "outcome",
     "let outcome"),
]


def case_wait_definitions(encoding):
    """Definitions across lanes that wait: an await's binding and a select
    arm's name stay local to their lane, and the lane's value lands on its
    let after the together."""
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    uri = client.open(WAITS)
    client.barrier()
    text = read(WAITS)
    for label, needle, name, target in WAIT_DEFINITIONS:
        index = spot(text, needle, 0, name) + len(name) // 2
        got = client.definition(uri, position_of(text, index, encoding))
        want = {"uri": uri, "range": span(text, spot(text, target, 0, name), len(name), encoding)}
        expect(f"{encoding} definition {label}", got == want, f"{got} against {want}")
    client.close_document(uri)
    client.barrier()
    for label, old, new, name in [
            ("await binding after the together", "notify(outcome)?\n    }",
             "notify(grant)?\n    }", "grant"),
            ("select arm name outside its arm", "timeout 30s -> held",
             "timeout 30s -> extra", "extra")]:
        changed = text.replace(old, new, 1)
        changed_uri = client.open(WAITS, changed)
        client.barrier()
        index = spot(changed, new, 0, name) + len(name) // 2
        got = client.definition(changed_uri, position_of(changed, index, encoding))
        expect(f"{encoding} wait local unseen {label}", got is None, str(got))
        client.close_document(changed_uri)
        client.barrier()
    expect(f"{encoding} waits exit", client.stop() == 0, "exit after shutdown was not 0")


def case_lane_definitions(encoding):
    """Definitions across the lanes of a together: a lane's lets stay in
    its lane, a bound lane's name lands on its let, and what the course
    bound before the together reads inside every lane."""
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    uri = client.open(LANES)
    client.barrier()
    text = read(LANES)
    for label, needle, name, target in LANE_DEFINITIONS:
        index = spot(text, needle, 0, name) + len(name) // 2
        got = client.definition(uri, position_of(text, index, encoding))
        want = {"uri": uri, "range": span(text, spot(text, target, 0, name), len(name), encoding)}
        expect(f"{encoding} definition {label}", got == want, f"{got} against {want}")
    expect(f"{encoding} lanes exit", client.stop() == 0, "exit after shutdown was not 0")


def case_lane_scopes():
    """A lane's let is invisible outside its lane and to the lanes beside
    it, so a read there lands nowhere."""
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    for label, old, new, name in [
            ("after the together", "count = count + total", "count = count + held", "held"),
            ("in a lane beside", "let seen = 1", "let seen = base", "base")]:
        text = read(LANES).replace(old, new, 1)
        uri = client.open(LANES, text)
        client.barrier()
        index = spot(text, new, 0, name) + len(name) // 2
        got = client.definition(uri, position_of(text, index, "utf-16"))
        expect(f"lane let unseen {label}", got is None, str(got))
        client.close_document(uri)
        client.barrier()
    client.stop()


def case_lane_references():
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    uri = client.open(LANES)
    client.barrier()
    text = read(LANES)

    def places(needle, name, declaration=True):
        position = position_of(text, spot(text, needle, 0, name), "utf-16")
        return locations(client.references(uri, position, declaration))

    def where(*pairs):
        return sorted((uri, *position_of(text, spot(text, needle, 0, name), "utf-16"))
                      for needle, name in pairs)

    total = where(("let total", "total"), ("count + total", "total"))
    expect("references of a bound lane", places("let total", "total") == total,
           f"{places('let total', 'total')} against {total}")
    expect("references of a bound lane from a use", places("count + total", "total") == total)
    expect("references of a bound lane without the declaration",
           places("let total", "total", False) == total[1:])
    count = where(("let mut count", "count"), ("count = count", "count"),
                  ("= count + total", "count"))
    expect("references of a mut bound lane", places("let mut count", "count") == count,
           f"{places('let mut count', 'count')} against {count}")
    held = where(("let held", "held"), ("confirm(held)", "held"))
    expect("references of a lane let", places("let held", "held") == held,
           str(places("let held", "held")))
    order = where(("let order", "order"), ("reserve(order)", "order"), ("quote(order)", "order"),
                  ("base + order", "order"), ("notify(order)", "order"))
    expect("references of a binding read in the lanes", places("let order", "order") == order,
           f"{places('let order', 'order')} against {order}")
    client.stop()


def case_lane_hover():
    """The hover of a bound lane is its let with the type of the block's
    final value, and the word branch answers its builtin entry."""
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    uri = client.open(LANES)
    client.barrier()
    text = read(LANES)
    for label, needle, name, signature in [
            ("bound lane", "let total", "total", "let total: Int"),
            ("bound lane use", "count + total", "total", "let total: Int"),
            ("mut bound lane", "let mut count", "count", "let mut count: Int"),
            ("lane let", "let base", "base", "let base: Int")]:
        index = spot(text, needle, 0, name)
        reply = client.hover(uri, position_of(text, index + 1, "utf-16"))
        value = reply["contents"]["value"] if reply else ""
        expect(f"hover {label}", value.startswith(f"```geas\n{signature}\n```"), value)
    for label, needle in [("plain branch", "branch {"), ("bound branch", "= branch {")]:
        index = spot(text, needle, 0, "branch")
        reply = client.hover(uri, position_of(text, index + 2, "utf-16"))
        value = reply["contents"]["value"] if reply else ""
        expect(f"hover the word branch of a {label}", "branch { ... }" in value, value)
        expect(f"hover the word branch range of a {label}", reply is not None and
               reply["range"] == span(text, index, 6, "utf-16"), str(reply))
    client.stop()


BROKEN = [
    ("a type fault", 'let label = "é😀 " + currency', 'let label: Int = "é😀 " + currency', True),
    ("a resolver fault", "    vow lines: List<Line>", "    vow lines: Int\n    vow lines: List<Line>",
     False),
    ("a parse fault", "return match checked {", "match checked {\n            true -> return 1\n"
     "        }\n        return match checked {", False),
]


def case_broken():
    """A buffer that does not check still answers whatever its parse and
    its resolution reach, and never stops the server."""
    for label, old, new, isTyped in BROKEN:
        client = Client(GEAS, None, cwd=ROOT)
        client.initialize()
        text = read(SHOP).replace(old, new)
        uri = client.open(SHOP, text)
        client.barrier()
        got = client.definition(uri, position_of(text, spot(text, "sum + line", 0, "sum"), "utf-16"))
        expect(f"broken {label} local", got is not None and got["range"] == span(
            text, spot(text, "mut sum", 0, "sum"), 3, "utf-16"), str(got))
        got = client.definition(uri, position_of(text, spot(text, "line.qty", 0, "qty"), "utf-16"))
        expect(f"broken {label} member", (got is not None) == isTyped, str(got))
        answered = 0
        for index, name in name_tokens(GEAS, ROOT, SHOP, read(SHOP))[:400]:
            position = position_of(text, min(index, len(text)), "utf-16")
            for reply in (client.definition(uri, position), client.hover(uri, position)):
                answered += 1 if reply is None or "error" not in reply else 0
        expect(f"broken {label} answers", answered > 0, "no request was answered")
        expect(f"broken {label} exit", client.stop() == 0, "the server did not exit cleanly")


def case_edges():
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    uri = client.open(SHOP)
    expect("past the end", client.definition(uri, (9999, 9999)) is None)
    expect("negative", client.hover(uri, (-3, -7)) == client.hover(uri, (0, 0)))
    reply = client.call("textDocument/definition", {"textDocument": {"uri": uri}})
    expect("no position", reply.get("error", {}).get("code") == -32602, str(reply))
    reply = client.definition("file:///nowhere/at/all.geas", (0, 0))
    expect("unreadable document", reply.get("error", {}).get("code") == -32602, str(reply))
    untitled = client.open(None, "contract X {\n}\n", uri="untitled:one")
    expect("no file", client.definition(untitled, (0, 10)) is None)
    caps = client.call("initialize", {"capabilities": {}})
    expect("initialize twice", caps.get("error", {}).get("code") == -32600)
    client.stop()


def case_capabilities():
    client = Client(GEAS, None, cwd=ROOT)
    caps = client.initialize()["result"]["capabilities"]
    expect("capabilities", caps["definitionProvider"] and caps["hoverProvider"] and
           caps["referencesProvider"] and caps["textDocumentSync"]["change"] == 2, str(caps))
    client.stop()


def main():
    cases = [case_capabilities, lambda: case_definitions("utf-16"),
             lambda: case_definitions("utf-8"), lambda: case_hover_range("utf-16"),
             lambda: case_hover_range("utf-8"), case_hover_goldens, case_references,
             lambda: case_lane_definitions("utf-16"), lambda: case_lane_definitions("utf-8"),
             lambda: case_wait_definitions("utf-16"), lambda: case_wait_definitions("utf-8"),
             case_lane_scopes, case_lane_references, case_lane_hover, case_overlay, case_broken, case_edges]
    for case in cases:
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
