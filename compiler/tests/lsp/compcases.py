"""The completion cases of geas lsp: every place a cursor can sit, the
member reads of every kind of base, buffers cut short mid statement or
inside an open paren, lines that are not ASCII in both encodings, and
strings and comments, which offer nothing. Each case is a source, an edit
that leaves the cursor somewhere in it, and the words that must and must
not be offered; the whole label set of every case is held to
completion.json beside this file. Usage: compcases.py GEAS ROOT, BLESS=1
rewrites the golden. Prints one FAIL line per failed check and a count
line last.
"""

import json
import os
import sys

from lspclient import Client, file_uri, position_of

GEAS, ROOT = sys.argv[1], sys.argv[2]
HERE = os.path.dirname(os.path.abspath(__file__))
GOLDEN = os.path.join(HERE, "completion.json")
BLESS = os.environ.get("BLESS") == "1"
SHOP = os.path.join(HERE, "nav", "shop.geas")
PARTS = os.path.join(HERE, "nav", "parts.geas")
LANES = os.path.join(HERE, "nav", "lane", "lanes.geas")
WAITS = os.path.join(HERE, "nav", "lane", "waits.geas")
SKELETON = os.path.join(ROOT, "skeleton")
COURSE = os.path.join(SKELETON, "order_course.geas")
AMENDED = os.path.join(SKELETON, "order_course_v2.geas")
LEDGER = os.path.join(SKELETON, "ledger.geas")
STEPS = os.path.join(SKELETON, "steps.geas")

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


def at(needle, nth=0):
    """An edit leaving the text whole, the cursor at the '|' of needle."""
    def edit(text):
        plain = needle.replace("|", "")
        index = -1
        for _ in range(nth + 1):
            index = text.index(plain, index + 1)
        return text, index + needle.index("|")
    return edit


def cut(needle, nth=0, then=""):
    """An edit cutting the text at the '|' of needle, then typing then."""
    def edit(text):
        whole, index = at(needle, nth)(text)
        return whole[:index] + then, index + len(then)
    return edit


def typed(needle, inserted):
    """An edit typing inserted at the '|' of needle, the rest kept."""
    def edit(text):
        whole, index = at(needle)(text)
        return whole[:index] + inserted + whole[index:], index + len(inserted)
    return edit


def swapped(old, new, then):
    """An edit replacing old with new before applying then."""
    def edit(text):
        return then(text.replace(old, new))
    return edit


TYPES = {"Int", "String", "List", "Card", "Line", "PayError", "Shop"}
SCOPE = {"extra", "sum", "currency", "lines", "within_limit", "len", "Some", "Declined"}

# A case: its name, the source, the edit, the words that must be offered,
# and the words that must not
CASES = [
    ("record field", SHOP, cut("line.|qty"), {"qty", "sku"}, {"sum", "let"}),
    ("instance member", SHOP, cut("shop.|charge("),
     {"charge", "settled", "currency", "lines", "total", "status", "partial", "park", "break"},
     {"within_limit", "refund", "Payment", "sum"}),
    ("partial result fields", SHOP, typed("        |return Ok(paid)", "let p = shop.partial()."),
     {"state", "fulfilled", "pending", "broken"}, {"charge"}),
    ("contract name", SHOP, typed("        |return Ok(paid)", "Shop."), {"sign", "resume"},
     {"charge"}),
    ("sum name", SHOP, typed("        |return Ok(paid)", "PayError."),
     {"Declined", "Timeout"}, {"Card"}),
    ("module name", SHOP, typed("        |return Ok(paid)", "parts."),
     {"Card", "PayError", "Declined", "Timeout", "region"}, {"Shop", "Line"}),
    ("prior", AMENDED, cut("vow cents = prior.|amount"), {"amount", "sku", "card"}, {"cents"}),
    ("store operations", LEDGER, cut("return match Store.|find"),
     {"find", "query", "insert", "update", "delete", "count", "sum"}, {"run"}),
    ("process operations", STEPS, cut("return Process.|run(command)"), {"run"}, {"find"}),
    ("member in an open paren", SHOP, cut("Option<String>(|card.number", then="card."),
     {"number", "expiry"}, {"sum"}),
    ("member through a call chain", SHOP, typed("        |return Ok(paid)", "shop.partial().state."),
     set(), {"state", "charge"}),
    ("scope in a statement cut short", SHOP, cut("let count = len(|lines)"),
     {"extra", "sum", "label", "currency", "lines", "within_limit", "len"}, {"line", "let"}),
    ("scope mid file", SHOP, at("sum + |line.qty"), SCOPE | {"line"}, {"paid", "shop", "let"}),
    ("statement start", SHOP, at("        |let count"),
     SCOPE | {"let", "return", "if", "match", "while", "for"}, {"vow", "pledge"}),
    ("non ascii line utf-8", SHOP, at('"é😀 " + |currency'), SCOPE, {"let"}),
    ("non ascii member utf-8", SHOP,
     swapped('"4111"', '"é😀"', cut('number: "é😀", expiry: "12/30" }, 5)?\n        |shop',
                                    then="shop.")), {"charge", "status"}, {"sum"}),
    ("in a string", SHOP, at('"E|UR"'), set(), {"currency"}),
    ("in an open string", SHOP, cut('vow currency: String = "E|UR"'), set(), {"currency"}),
    ("in a line comment", SHOP, at("// Where the |shop sells"), set(), {"currency"}),
    ("in a block comment", PARTS, at("declined by the |bank"), set(), {"Card"}),
    ("top level", SHOP, at("|contract Buyer"), {"contract", "record", "import", "provisional"},
     {"vow", "sum"}),
    ("contract body", SHOP, at("    |clause within_limit"),
     {"vow", "pledge", "clause", "subcontract", "requirements", "signal", "remedy", "course",
      "amends", "schema"}, {"let", "sum", "Int"}),
    ("subcontract body", SHOP, at("        |signal settled"), {"pledge", "signal"}, {"vow"}),
    ("requirements", SHOP, at("fulfill: |Payment"),
     {"Payment", "total", "ship", "fulfill", "partial", "break"},
     {"charge", "settled", "currency", "within_limit"}),
    ("after term", SHOP, at("after |Payment"), {"Payment", "total", "charge"}, {"let"}),
    ("retry variants", SHOP, at("on |Timeout"), {"Timeout", "Declined"}, {"let"}),
    ("remedy target", SHOP, at("remedy refund for |charge"), {"charge", "ship"}, {"let"}),
    ("parameter type", SHOP, at("ship(card: |Card)"), TYPES, {"sum", "let", "currency", "len"}),
    ("let type", SHOP, at("let mut sum: |Int"), TYPES, {"sum", "let", "extra"}),
    ("type argument", SHOP, at("List<|Line> = "), TYPES, {"currency", "vow"}),
    ("return type", SHOP, at("total(extra: Int) -> |Result"), TYPES, {"extra", "vow"}),
    ("field type", PARTS, at("number: |String"), {"String", "Int", "Card"}, {"number"}),
    ("pledge type", SHOP, typed("        |return Ok(paid)", "let f: pledge("), {"Int", "Card"},
     {"paid"}),
    ("attribute key", SHOP, at("[|region: 3]"), {"region", "version", "term", "abi", "symbol"},
     {"Int", "sum"}),
    ("attribute type", PARTS, at("attribute region: |Int"),
     {"Int", "Float", "Bool", "String", "Duration"}, {"List", "Card"}),
    ("attribute target", PARTS, at("on |pledge"), {"pledge", "contract", "signal"}, set()),
    ("match arm binding", SHOP, at("Some(number) -> |number"), {"number", "card"}, {"line"}),
    ("record literal field", SHOP, at('Card { |number: "4111"'), {"number", "expiry"}, {"vow"}),
    ("sign label", SHOP, at('Shop.sign(|currency'), {"currency", "lines"}, {"vow"}),
    ("store column", LEDGER, at("Store.sum(Accounts, balance, |owner == owner)"),
     {"owner", "balance", "asc", "desc", "limit"}, set()),
    ("course", COURSE, at("        |together {"),
     {"await", "select", "sleep", "together", "now", "authorize", "capture", "ship",
      "delivered"}, {"vow"}),
    ("together statement start", LANES, at("            |notify(order)"),
     {"branch", "let", "order", "notify", "reserve", "total"}, {"held", "base", "seen"}),
    ("together start before a lane", LANES, at("            |branch {"),
     {"branch", "let", "order", "confirm"}, {"held", "base"}),
    ("lane body statement start", LANES, at("                |let held"),
     {"let", "order", "reserve", "confirm"}, {"branch", "held", "base", "seen"}),
    ("bound lane body statement start", LANES, at("                |let base"),
     {"let", "order", "quote"}, {"branch", "held", "seen"}),
    ("lane scope after a lane let", LANES, at("                |base + order"),
     {"base", "order", "let"}, {"branch", "held", "seen"}),
    ("course statement start after the together", LANES, at("        |count = count"),
     {"let", "order", "total", "count", "now"}, {"branch", "held", "base", "seen"}),
    ("course statement start before the together", LANES, at("        |together {"),
     {"let", "together", "order"}, {"branch", "total", "count"}),
    ("lane body statement start beside an await", WAITS, at("                |confirm(grant"),
     {"await", "select", "sleep", "let", "grant", "order"}, {"branch", "held", "extra"}),
    ("lane await operand", WAITS, at("let grant = |await approved"),
     {"await", "select", "order"}, {"branch", "held"}),
    ("lane select arm", WAITS, at("                    |await cancelled"),
     {"await", "timeout"}, set()),
    ("lane select arm body", WAITS, at("as extra -> |held + extra"),
     {"held", "extra", "order"}, {"grant"}),
    ("select arm", COURSE, at("            |await delivered as parcel"),
     {"await", "timeout"}, set()),
    ("import line", SHOP, at("import |parts"), {"parts", "shop"}, {"Card"}),
    ("import package", SHOP,
     swapped("import parts\n", "import parts\nimport std.\n", at("import std.|")),
     {"math", "strings", "collections", "errors", "store", "process"}, {"parts"}),
]


def labels_of(reply):
    return sorted(item["label"] for item in reply["result"]["items"])


def held_items(name, reply):
    """Every item carries a kind, a detail, and markdown documentation."""
    for item in reply["result"]["items"]:
        doc = item.get("documentation", {})
        ok = isinstance(item.get("kind"), int) and isinstance(item.get("detail"), str) and \
            doc.get("kind") == "markdown" and doc.get("value")
        if not ok:
            expect(f"{name} item shape", False, str(item))
            return
    expect(f"{name} item shape", True)


def run_cases(encoding, golden, blessed):
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    version = 1
    for name, path, edit, must, never in CASES:
        original = read(path)
        text, index = edit(original)
        uri = client.open(path, original, version=version)
        client.barrier()
        version += 1
        client.change(uri, text, version)
        client.barrier()
        line, character = position_of(text, index, encoding)
        reply = client.call("textDocument/completion", {
            "textDocument": {"uri": uri}, "position": {"line": line, "character": character}})
        client.close_document(uri)
        client.barrier()
        if "error" in reply:
            expect(f"{encoding} {name}", False, str(reply["error"]))
            continue
        labels = labels_of(reply)
        held_items(f"{encoding} {name}", reply)
        expect(f"{encoding} {name} offers", must <= set(labels), str(sorted(must - set(labels))))
        expect(f"{encoding} {name} leaves out", not (never & set(labels)),
               str(sorted(never & set(labels))))
        blessed[name] = labels
        if not BLESS:
            expect(f"{encoding} {name} golden", golden.get(name) == labels,
                   f"{labels} against {golden.get(name)}")
    expect(f"{encoding} exit", client.stop() == 0)


def case_edits():
    """The sum and module items replace the qualified spelling typed."""
    client = Client(GEAS, ["utf-16"], cwd=ROOT)
    client.initialize()
    original = read(SHOP)
    text, index = typed("        |return Ok(paid)", "PayError.Dec")(original)
    uri = client.open(SHOP, text)
    client.barrier()
    line, character = position_of(text, index, "utf-16")
    reply = client.call("textDocument/completion", {
        "textDocument": {"uri": uri}, "position": {"line": line, "character": character}})
    items = {item["label"]: item for item in reply["result"]["items"]}
    edit = items.get("Declined", {}).get("textEdit")
    start = position_of(text, index - len("PayError.Dec"), "utf-16")
    want = {"range": {"start": {"line": start[0], "character": start[1]},
                      "end": {"line": line, "character": character}}, "newText": "Declined"}
    expect("sum item replaces the qualified name", edit == want, f"{edit} against {want}")
    expect("sum item filters by the qualified name",
           items.get("Declined", {}).get("filterText") == "PayError.Declined")
    capabilities = client.call("initialize", {"capabilities": {}})
    expect("second initialize", capabilities["error"]["code"] == -32600)
    expect("edits exit", client.stop() == 0)


def case_capabilities():
    client = Client(GEAS, None, cwd=ROOT)
    caps = client.initialize()["result"]["capabilities"]
    provider = caps.get("completionProvider", {})
    expect("completion capability", provider.get("triggerCharacters") == ["."], str(caps))
    expect("rename capability", caps.get("renameProvider") == {"prepareProvider": True}, str(caps))
    expect("capabilities exit", client.stop() == 0)


def main():
    golden = {} if BLESS or not os.path.exists(GOLDEN) else json.load(open(GOLDEN))
    blessed = {}
    case_capabilities()
    for encoding in ("utf-8", "utf-16"):
        run_cases(encoding, golden, blessed)
    case_edits()
    if BLESS:
        with open(GOLDEN, "w", encoding="utf-8") as handle:
            json.dump(blessed, handle, indent=1, ensure_ascii=False, sort_keys=True)
            handle.write("\n")
    for line in failures:
        print(line)
    print(f"{passed} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
