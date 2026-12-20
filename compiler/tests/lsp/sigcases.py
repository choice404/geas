"""The signature help cases of geas lsp: an own pledge, a clause, a signal
delivered from Geas, a variant, a pledge of a signed instance, Contract.sign
over its vows, a pledge value, the builtin callees and the Store and
Process operations, generic constructors, and record literals; calls
nested in calls, commas inside strings, brackets, and type argument lists,
buffers cut short inside a call, lines that are not ASCII, each in both
encodings; and the places that answer null, a declaration's parameter
list, a grouping paren, a call already closed, and an unknown callee.
Usage: sigcases.py GEAS ROOT. Prints one FAIL line per failed check and a
count line last.
"""

import os
import sys
import tempfile

from lspclient import Client, position_of

GEAS, ROOT = sys.argv[1], sys.argv[2]
SKELETON = os.path.join(ROOT, "skeleton")
MARK = "@@"

failures = []
passed = 0

SOURCE = """\
record Card {
    number: String
    expiry: String
}

PayError is either Declined(reason: String) or Timeout

contract Shop {
    vow id: String
    vow limit: Int = 3

    // Charges a card for an amount
    pledge charge(card: Card, amount: Int) -> Result<Int, PayError> {
        let total = add(amount, limit)
        return Ok(total)
    }

    signal settled(reference: String, cents: Int)

    clause add(left: Int, right: Int) -> Int {
        return left + right
    }
}

contract Main {
    pledge run(args: List<String>) -> Result<Int, PayError> {
        let shop = Shop.sign(id: "é😀", limit: 2)
        let card = Card { number: "4111", expiry: "12/30" }
        let paid = shop.charge(card, len(args))?
        shop.settled("ref, one", paid)
        let pair = Tuple<Int, String>(1, "x")
        let names = List<String>("a", "b")
        let hold = (paid + 1) * 2
        return Ok(hold)
    }
}
"""

# A course whose together opens lanes, the calls inside them answering like
# any other call of the course
LANES = """\
contract Lanes {
    pledge reserve(sku: Int, window: Int) -> Result<Int, Int>
    pledge quote(n: Int) -> Option<Int>

    course {
        let order = 7
        together {
            branch {
                let held = reserve(order, 3)?
            }
            let total = branch {
                let base = quote(order)?
                base + order
            }
            reserve(order, 5)?
        }
    }
}
"""


def expect(name, ok, detail=""):
    global passed
    if ok:
        passed += 1
    else:
        failures.append(f"FAIL {name}: {detail}")


def ask(client, path, text, encoding):
    """The signature help at the mark of text, opened at path as the clean
    source first and then changed to text, the way an edit reaches it."""
    index = text.index(MARK)
    plain = text.replace(MARK, "", 1)
    uri = client.open(path, SOURCE if path.endswith("shop.geas") else plain)
    client.change(uri, plain, 2)
    reply = client.at("textDocument/signatureHelp", uri, position_of(plain, index, encoding))
    client.close_document(uri)
    return reply


def params_of(reply):
    """Each parameter label as the text it covers in the signature label."""
    signature = reply["signatures"][0]
    label = signature["label"]
    return [label[p["label"][0]:p["label"][1]] if isinstance(p["label"], list) else p["label"]
            for p in signature["parameters"]]


def marked(old, new, text=SOURCE):
    if old not in text:
        raise SystemExit(f"FAIL sigcases: the source has no {old!r}")
    return text.replace(old, new, 1)


# Each case: a name, the text with its mark, the label part wanted, the
# active parameter, and the parameters wanted, None to skip them
CASES = [
    ("own clause", marked("add(amount, limit)", f"add(amount, {MARK}limit)"),
     "clause add(", 1, ["left: Int", "right: Int"]),
    ("instance pledge", marked("shop.charge(card, len", f"shop.charge(card, {MARK}len"),
     "pledge charge(", 1, ["card: Card", "amount: Int"]),
    ("nested builtin", marked("len(args)", f"len({MARK}args)"), "len(", 0, ["value"]),
    ("signal from Geas", marked('settled("ref, one", paid)', f'settled("ref, one", {MARK}paid)'),
     "signal settled(", 1, ["reference: String", "cents: Int"]),
    ("inside a string", marked('settled("ref, one"', f'settled("ref,{MARK} one"'),
     "signal settled(", 0, None),
    ("sign by vows", marked("limit: 2)", f"{MARK}limit: 2)"), "Shop.sign(", 1,
     ["id: String", "limit: Int"]),
    ("record literal", marked('expiry: "12/30"', f'expiry: {MARK}"12/30"'), "record Card", 1,
     ["number: String", "expiry: String"]),
    ("literal past a comma", marked('"4111", expiry', f'"4111", {MARK}expiry'), "record Card",
     1, None),
    ("tuple", marked('(1, "x")', f'(1, {MARK}"x")'), "Tuple<Int, String>(", 1,
     ["Int", "String"]),
    ("list", marked('("a", "b")', f'("a", {MARK}"b")'), "List<String>(", 1, None),
    ("variant constructor", marked("return Ok(total)", f"return Ok(Declined({MARK}\"x\"))"),
     "Declined(", 0, ["reason: String"]),
    ("cut short", marked("add(amount, limit)", f"add(amount, {MARK}").split(MARK)[0] + MARK,
     "clause add(", 1, None),
    ("cut in a nested call", marked("shop.charge(card, len", f"shop.charge(card, len(args, {MARK}"
                                    ).split(MARK)[0] + MARK, "len(", 1, None),
    ("pledge in a branch", marked("reserve(order, 3)", f"reserve({MARK}order, 3)", LANES),
     "pledge reserve(", 0, ["sku: Int", "window: Int"]),
    ("pledge in a branch past a comma", marked("reserve(order, 3)", f"reserve(order, {MARK}3)",
                                               LANES), "pledge reserve(", 1, None),
    ("pledge in a bound branch", marked("quote(order)", f"quote({MARK}order)", LANES),
     "pledge quote(", 0, ["n: Int"]),
    ("pledge beside the branches", marked("reserve(order, 5)", f"reserve(order, {MARK}5)", LANES),
     "pledge reserve(", 1, None),
    ("outer after nested", marked("shop.charge(card, len(args))?",
                                  f"shop.charge(len(args), card, {MARK}"
                                  ).split(MARK)[0] + MARK, "pledge charge(", 2, None),
]

NULLS = [
    ("declaration parameters", marked("charge(card: Card", f"charge({MARK}card: Card")),
    ("grouping paren", marked("(paid + 1)", f"(paid + {MARK}1)")),
    ("closed call", marked("len(args))?", f"len(args)){MARK}?")),
    ("unknown callee", marked("let hold = (paid + 1) * 2", f"let hold = nothing(1, {MARK}2)")),
    ("top level", MARK + SOURCE),
]


def run_cases(encoding, path):
    client = Client(GEAS, [encoding], cwd=ROOT)
    client.initialize()
    for name, text, label, active, params in CASES:
        tag = f"{name} ({encoding})"
        reply = ask(client, path, text, encoding)
        if reply is None or "signatures" not in reply:
            expect(tag, False, f"no signature: {reply}")
            continue
        got = reply["signatures"][0]["label"]
        expect(tag + " label", label in got, got)
        expect(tag + " active", reply["activeParameter"] == active,
               f"{reply['activeParameter']} not {active} in {got}")
        if params is not None:
            expect(tag + " params", params_of(reply) == params, f"{params_of(reply)} in {got}")
    for name, text in NULLS:
        reply = ask(client, path, text, encoding)
        expect(f"{name} ({encoding})", reply is None, str(reply))
    expect(f"exit ({encoding})", client.stop() == 0)


def case_skeletons():
    """A course step, a Store operation, and a pledge value in the skeletons."""
    client = Client(GEAS, None, cwd=ROOT)
    client.initialize()
    wanted = [
        ("order_course.geas", "reserve(sku, window)?", "reserve(sku, @@window)?",
         "pledge reserve(", 1),
        ("ledger.geas", "Store.find(", "Store.find(@@", "Store.find(", 0),
        ("dispatch.geas", "value = step(value)?", "value = step(@@value)?", "step(Int)", 0),
        ("steps.geas", "Process.run(", "Process.run(@@", "Process.run(", 0),
    ]
    for stem, old, new, label, active in wanted:
        path = os.path.join(SKELETON, stem)
        with open(path, encoding="utf-8") as handle:
            text = marked(old, new, handle.read())
        reply = ask(client, path, text, "utf-16")
        ok = reply is not None and label in reply["signatures"][0]["label"] and \
            reply["activeParameter"] == active
        expect(f"skeleton {stem}", ok, str(reply)[:200])
    expect("skeleton exit", client.stop() == 0)


def case_capability():
    client = Client(GEAS, None, cwd=ROOT)
    caps = client.initialize()["result"]["capabilities"]
    provider = caps.get("signatureHelpProvider", {})
    expect("signature capability", provider.get("triggerCharacters") == ["(", ","], str(caps))
    expect("capability exit", client.stop() == 0)


def main():
    with tempfile.TemporaryDirectory() as root:
        path = os.path.join(root, "shop.geas")
        for encoding in ("utf-8", "utf-16"):
            run_cases(encoding, path)
    case_skeletons()
    case_capability()
    for line in failures:
        print(line)
    print(f"{passed} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
