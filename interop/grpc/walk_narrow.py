"""walk_narrow.py: the narrow spelling through the generic server.
interop/grpc/contracts/narrow.geas is emitted with geas emit-proto --narrow,
so a Byte rides uint32 and a Char rides a string, and the server reads which
field is which off the marker the emitter trails it with. Every body hands
back what it was given, so each answer here crossed the bridge twice: a Byte
and a Char as a parameter, a record field, a sum arm, a list, an Option, a
map key and a map value, a tuple item, both arms of a Result, a vow, and a
signal parameter. The refusals are the bridge's own checks: a Byte past
255, a Char that is empty or more than one scalar value, and a map key sent
twice are each INVALID_ARGUMENT before anything runs.
"""

import grpc

from clientkit import Session

INVALID = grpc.StatusCode.INVALID_ARGUMENT

# One scalar value outside the basic plane, two UTF-16 units and four UTF-8
# bytes, and still one Char
CLEF = "\U0001D11E"

# Two scalar values that draw as one letter, an e and a combining acute
ACCENTED_E = "é"


def _stubs():
    import narrow_pb2 as pb
    import narrow_pb2_grpc as pb_grpc
    return pb, pb_grpc


def _ok(out):
    """The Ok arm's value, None when the answer is the Err arm."""
    return out.ok if out.WhichOneof("result") == "ok" else None


def _entries(m):
    return [(e.key, e.value) for e in m.entries]


def _scalars(stub, pb, tally, iid):
    for b in (0, 7, 255):
        out = stub.EchoByte(pb.EchoByteRequest(instance_id=iid, b=b))
        tally.check(_ok(out) == b, f"the Byte {b} crosses both ways")
    for c in ("a", "é", "λ", CLEF):
        out = stub.EchoChar(pb.EchoCharRequest(instance_id=iid, c=c))
        tally.check(_ok(out) == c, f"the Char U+{ord(c):04X} crosses both ways")
    out = stub.Pick(pb.PickRequest(instance_id=iid, c="k", b=9, is_char=True))
    tally.check(out.WhichOneof("result") == "ok" and out.ok == "k",
                "a Char crosses out on the Ok arm")
    out = stub.Pick(pb.PickRequest(instance_id=iid, c="k", b=9, is_char=False))
    tally.check(out.WhichOneof("result") == "err" and out.err == 9,
                "a Byte crosses out on the Err arm")


def _scalar_refusals(stub, pb, tally, iid):
    tally.expect_code(lambda: stub.EchoByte(pb.EchoByteRequest(instance_id=iid, b=256)),
                      INVALID, "a Byte of 256")
    tally.expect_code(lambda: stub.EchoChar(pb.EchoCharRequest(instance_id=iid)),
                      INVALID, "a Char left empty")
    tally.expect_code(lambda: stub.EchoChar(pb.EchoCharRequest(instance_id=iid, c="ab")),
                      INVALID, "a Char of two scalar values")
    tally.expect_code(
        lambda: stub.EchoChar(pb.EchoCharRequest(instance_id=iid, c=ACCENTED_E)),
        INVALID, "a Char of a letter and its combining mark")
    tally.expect_code(
        lambda: stub.Pick(pb.PickRequest(instance_id=iid, c="k", b=300, is_char=True)),
        INVALID, "a Byte of 300 beside a good Char")


def _declared(stub, pb, tally, iid):
    glyph = pb.Glyph(code=200, letter="λ", accent="´")
    out = stub.EchoGlyph(pb.EchoGlyphRequest(instance_id=iid, g=glyph))
    tally.check(_ok(out) == glyph, "a record's Byte, Char, and Option<Char> cross")
    bare = pb.Glyph(code=0, letter=CLEF)
    out = stub.EchoGlyph(pb.EchoGlyphRequest(instance_id=iid, g=bare))
    tally.check(_ok(out) == bare and not out.ok.HasField("accent"),
                "a record's absent Option<Char> stays unset")
    mark = pb.Mark(accented=pb.MarkAccented(base="ñ", weight=255))
    out = stub.EchoMark(pb.EchoMarkRequest(instance_id=iid, m=mark))
    tally.check(_ok(out) == mark, "a sum arm's Char and Byte cross")
    tally.expect_code(
        lambda: stub.EchoGlyph(pb.EchoGlyphRequest(
            instance_id=iid, g=pb.Glyph(code=1, letter="xy"))),
        INVALID, "a record whose Char field holds two scalar values")
    tally.expect_code(
        lambda: stub.EchoMark(pb.EchoMarkRequest(instance_id=iid, m=pb.Mark(
            accented=pb.MarkAccented(base="n", weight=256)))),
        INVALID, "a sum arm whose Byte field is 256")


def _lists_and_options(stub, pb, tally, iid):
    out = stub.EchoBytes(pb.EchoBytesRequest(instance_id=iid, bs=[0, 128, 255]))
    tally.check(list(_ok(out).values) == [0, 128, 255],
                "a List<Byte> crosses as a list, each element a Byte")
    out = stub.EchoBytes(pb.EchoBytesRequest(instance_id=iid, bs=[]))
    tally.check(list(_ok(out).values) == [], "an empty List<Byte> crosses")
    out = stub.EchoChars(pb.EchoCharsRequest(instance_id=iid, cs=["a", CLEF, "é"]))
    tally.check(list(_ok(out).values) == ["a", CLEF, "é"],
                "a List<Char> crosses, each element one scalar value")
    out = stub.EchoMaybe(pb.EchoMaybeRequest(instance_id=iid, c="m"))
    tally.check(out.HasField("value") and out.value == "m", "a Some of a Char crosses")
    out = stub.EchoMaybe(pb.EchoMaybeRequest(instance_id=iid))
    tally.check(not out.HasField("value"), "a None of a Char crosses unset")
    tally.expect_code(
        lambda: stub.EchoBytes(pb.EchoBytesRequest(instance_id=iid, bs=[1, 256])),
        INVALID, "a List<Byte> holding 256")
    tally.expect_code(
        lambda: stub.EchoChars(pb.EchoCharsRequest(instance_id=iid, cs=["a", ""])),
        INVALID, "a List<Char> holding an empty string")
    tally.expect_code(lambda: stub.EchoMaybe(pb.EchoMaybeRequest(instance_id=iid, c="mn")),
                      INVALID, "a Some of two scalar values")


def _counts(pb, pairs):
    return pb.CharIntMap(entries=[pb.CharIntMapEntry(key=k, value=v) for k, v in pairs])


def _table(pb, pairs):
    return pb.ByteCharMap(entries=[pb.ByteCharMapEntry(key=k, value=v) for k, v in pairs])


def _maps_and_tuples(stub, pb, tally, iid):
    pairs = [("b", 2), (CLEF, -1), ("a", 1)]
    out = stub.EchoCounts(pb.EchoCountsRequest(instance_id=iid, counts=_counts(pb, pairs)))
    tally.check(_entries(_ok(out)) == pairs, "a Map keyed by Char crosses in entry order")
    pairs = [(255, "z"), (0, "é")]
    out = stub.EchoTable(pb.EchoTableRequest(instance_id=iid, table=_table(pb, pairs)))
    tally.check(_entries(_ok(out)) == pairs,
                "a Map keyed by Byte with Char values crosses in entry order")
    pair = pb.CharIntTuple(item1="q", item2=-5)
    out = stub.EchoPair(pb.EchoPairRequest(instance_id=iid, pair=pair))
    tally.check(_ok(out) == pair, "a Tuple with a Char crosses")
    twice = _counts(pb, [("a", 1), ("a", 2)])
    tally.expect_code(
        lambda: stub.EchoCounts(pb.EchoCountsRequest(instance_id=iid, counts=twice)),
        INVALID, "a Char key sent twice")
    wide = _counts(pb, [("ab", 1)])
    tally.expect_code(
        lambda: stub.EchoCounts(pb.EchoCountsRequest(instance_id=iid, counts=wide)),
        INVALID, "a Char key of two scalar values")
    twice = _table(pb, [(4, "a"), (4, "b")])
    tally.expect_code(
        lambda: stub.EchoTable(pb.EchoTableRequest(instance_id=iid, table=twice)),
        INVALID, "a Byte key sent twice")
    past = _table(pb, [(256, "a")])
    tally.expect_code(
        lambda: stub.EchoTable(pb.EchoTableRequest(instance_id=iid, table=past)),
        INVALID, "a Byte key of 256")
    tally.expect_code(
        lambda: stub.EchoPair(pb.EchoPairRequest(
            instance_id=iid, pair=pb.CharIntTuple(item2=3))),
        INVALID, "a Tuple whose Char item is empty")


def _signal(stub, pb, tally, iid):
    tally.expect_code(
        lambda: stub.SignalStamped(pb.SignalStampedRequest(instance_id=iid, letter="st")),
        INVALID, "a signal whose Char holds two scalar values")
    stub.SignalStamped(pb.SignalStampedRequest(instance_id=iid, letter=CLEF))
    partial = stub.GetPartial(pb.PartialRequest(instance_id=iid))
    tally.check("stamped" in partial.fulfilled, "a signal's Char parameter lands")
    tally.check(partial.state == pb.FULFILLED and not partial.broken,
                "every pledge latched Ok, so no refusal ran a body")


def _vows(stub, pb, tally):
    with Session(stub, pb.SignRequest()) as session:
        signed = session.signed
        tally.check((signed.initial, signed.level) == ("g", 7),
                    "the declared Char and Byte defaults ride the signature")
    with Session(stub, pb.SignRequest(initial=CLEF, level=255)) as session:
        signed = session.signed
        tally.check((signed.initial, signed.level) == (CLEF, 255),
                    "a Char and a Byte vow override land")
        out = stub.Vows(pb.VowsRequest(instance_id=session.instance_id))
        tally.check((_ok(out).item1, _ok(out).item2) == (CLEF, 255),
                    "the contract reads the vows the client signed with")
    tally.expect_code(lambda: Session(stub, pb.SignRequest(initial="gh")),
                      INVALID, "a Char vow of two scalar values")
    tally.expect_code(lambda: Session(stub, pb.SignRequest(initial="")),
                      INVALID, "a Char vow set empty")
    tally.expect_code(lambda: Session(stub, pb.SignRequest(level=256)),
                      INVALID, "a Byte vow of 256")


def walk(channel, tally):
    pb, pb_grpc = _stubs()
    stub = pb_grpc.NarrowStub(channel)
    _vows(stub, pb, tally)
    with Session(stub, pb.SignRequest()) as session:
        iid = session.instance_id
        _scalar_refusals(stub, pb, tally, iid)
        _scalars(stub, pb, tally, iid)
        _declared(stub, pb, tally, iid)
        _lists_and_options(stub, pb, tally, iid)
        _maps_and_tuples(stub, pb, tally, iid)
        out = stub.Vows(pb.VowsRequest(instance_id=iid))
        tally.check((_ok(out).item1, _ok(out).item2) == ("g", 7),
                    "the contract reads its declared defaults")
        _signal(stub, pb, tally, iid)
        print(f"[edge_client] narrow {iid}, Byte and Char crossed in every position")
