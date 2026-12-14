"""The framing and hostile input cases of geas lsp, each on a fresh server
under a deadline: a frame with no length or a malformed one, a length past
the limit, input that ends inside a frame or a header, JSON nested past the
limit, strings that are not UTF-8 or hold a lone surrogate, and a seeded
run of mutated messages. Every case must end with the server answering or
exiting on its own, never crashing or hanging. Usage: robust.py GEAS.
Prints one FAIL line per failed check and a count line last.
"""

import json
import random
import sys

from lspclient import Client, frame

GEAS = sys.argv[1]
MUTATIONS = 400

failures = []
passed = 0


def expect(name, ok, detail=""):
    global passed
    if ok:
        passed += 1
    else:
        failures.append(f"FAIL {name}: {detail}")


def code_of(reply):
    return reply.get("error", {}).get("code")


def answered(name, raw, code, ident=None):
    """Sends raw bytes and holds the reply to code, then the server to life."""
    client = Client(GEAS)
    client.initialize()
    client.write(raw)
    reply = client.response(ident)
    expect(name, code_of(reply) == code, str(reply)[:200])
    expect(name + " alive", client.stop() == 0, "no clean exit after the fault")


def ended(name, raw, close=True):
    """Sends raw bytes and holds the server to exiting 1 on its own."""
    client = Client(GEAS)
    client.initialize()
    client.write(raw)
    status = client.wait() if close else client.proc.wait(timeout=20)
    expect(name, status == 1, f"exit status {status}")


def case_frames():
    answered("no length", b"Foo: bar\r\n\r\n", -32700)
    answered("bad length", b"Content-Length: abc\r\n\r\n", -32700)
    answered("negative length", b"Content-Length: -4\r\n\r\n", -32700)
    answered("bad JSON", frame(b'{"id": 1, "method": }'), -32700)
    answered("number range", frame(b'{"jsonrpc":"2.0","id":1e999,"method":"x"}'), -32700)
    answered("not UTF-8", frame(b'{"jsonrpc":"2.0","id":1,"method":"\xff"}'), -32700)
    answered("lone surrogate", frame(b'{"jsonrpc":"2.0","id":1,"method":"\\ud800"}'), -32700)
    answered("surrogate pair", frame(b'{"jsonrpc":"2.0","id":1,"method":"\\ud83d\\ude00"}'), -32601, 1)
    answered("deep JSON", frame(b"[" * 100000 + b"]" * 100000), -32700)
    deep = b'{"a":' * 100 + b"1" + b"}" * 100
    answered("nested JSON", frame(b'{"jsonrpc":"2.0","id":1,"method":"x","params":' + deep + b"}"),
             -32601, 1)
    ended("huge length", b"Content-Length: 1000000000000\r\n\r\n{}")
    ended("truncated body", b"Content-Length: 100\r\n\r\n{")
    ended("truncated header", b"Content-Length: 1")
    ended("long header", b"X" * 20000, close=False)
    empty = Client(GEAS)
    expect("empty input", empty.wait() == 1, "exit status was not 1")


def case_huge_answered():
    client = Client(GEAS)
    client.initialize()
    client.write(b"Content-Length: 1000000000000\r\n\r\n")
    reply = client.response(None)
    expect("huge length answered", code_of(reply) == -32700, str(reply)[:200])
    expect("huge length exit", client.wait() == 1, "exit status was not 1")


def mutated(rng, template):
    data = bytearray(template)
    for _ in range(rng.randint(1, 6)):
        spot = rng.randrange(len(data))
        choice = rng.random()
        if choice < 0.4:
            data[spot] = rng.randrange(256)
        elif choice < 0.7:
            del data[spot]
        else:
            data.insert(spot, rng.choice(b'{}[]",:\\0123456789eE-.tfnu'))
    return bytes(data)


def case_mutations():
    rng = random.Random(7)
    text = 'contract M {\n    pledge go() -> Option<Int> {\n        return None\n    }\n}\n'
    templates = [json.dumps(message).encode() for message in [
        {"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {
            "uri": "file:///nowhere/m.geas", "languageId": "geas", "version": 1, "text": text}}},
        {"jsonrpc": "2.0", "id": 5, "method": "textDocument/documentSymbol",
         "params": {"textDocument": {"uri": "file:///nowhere/m.geas"}}},
        {"jsonrpc": "2.0", "id": 6, "method": "textDocument/formatting",
         "params": {"textDocument": {"uri": "file:///nowhere/m.geas"}, "options": {}}},
        {"jsonrpc": "2.0", "id": 7, "method": "textDocument/completion",
         "params": {"textDocument": {"uri": "file:///nowhere/m.geas"},
                    "position": {"line": 2, "character": 15}}},
        {"jsonrpc": "2.0", "id": 8, "method": "textDocument/rename",
         "params": {"textDocument": {"uri": "file:///nowhere/m.geas"},
                    "position": {"line": 1, "character": 12}, "newName": "run"}},
        {"jsonrpc": "2.0", "id": 9, "method": "textDocument/prepareRename",
         "params": {"textDocument": {"uri": "file:///nowhere/m.geas"},
                    "position": {"line": 1, "character": 12}}},
    ]]
    client = Client(GEAS)
    client.initialize()
    for _ in range(MUTATIONS):
        body = mutated(rng, rng.choice(templates))
        if b"exit" in body or b"shutdown" in body:
            continue
        client.write(frame(body))
    client.barrier()
    expect("mutations", client.stop() == 0, "the server did not survive the mutated messages")


def main():
    for case in [case_frames, case_huge_answered, case_mutations]:
        try:
            case()
        except Exception as error:
            failures.append(f"FAIL {case.__name__}: {error!r}")
    for line in failures:
        print(line)
    print(f"{passed} {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
