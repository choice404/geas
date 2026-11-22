"""walk_cart.py: composite vows over the bridge. skeleton/cart.geas signs
on a Basket record holding a list of lines, an optional coupon, and a map
of tags, beside a sum, a tuple, and a list of strings, and the emitted
SignRequest carries each of them as the message the pledge surface spells
its type with: the Basket message, the Tier oneof, the tuple and list
wrappers. An unset message field takes the declared default.

The walk signs a Cart on the defaults and reads the default basket off the
signature, signs one on a basket of its own and reads it back whole, drives
the pledges that read and copy it, proves a basket whose tags carry a key
twice is INVALID_ARGUMENT before anything signs, and runs Checkout: its
course prices the basket, waits on approved, and finishes once the signal
lands. With --park, a Checkout waiting on approved parks when its stream
closes and Resume stands it back up with its basket intact.
"""

import grpc

from clientkit import Session, wait_gone, wait_until

WAIT_S = 10.0


def _stubs():
    import cart_pb2 as pb
    import cart_pb2_grpc as pb_grpc
    return pb, pb_grpc


def _basket(pb, owner, coupon=None, tags=()):
    lines = [pb.Line(sku="tea", qty=2), pb.Line(sku="jam", qty=3)]
    b = pb.Basket(owner=owner, lines=lines)
    if coupon is not None:
        b.coupon = coupon
    for key, value in tags:
        b.tags.entries.add(key=key, value=value)
    return b


def _lines(basket):
    return [(line.sku, line.qty) for line in basket.lines]


def _tags(basket):
    return [(e.key, e.value) for e in basket.tags.entries]


def defaults(stub, pb, tally):
    request = pb.CartSignRequest(skus=pb.StringList(values=["tea"]))
    with Session(stub, request) as session:
        signed = session.signed
        b = signed.basket
        tally.check(b.owner == "guest" and _lines(b) == [("tea", 2)] and
                    not b.HasField("coupon") and _tags(b) == [],
                    "the signature carries the default basket")
        tally.check(signed.window.item1 == 1 and signed.window.item2 == 99,
                    "the signature carries the default window")
        tally.check(signed.tier.WhichOneof("arm") == "plain",
                    "the signature carries the default tier")
        tally.check(list(signed.skus.values) == ["tea"], "the skus landed")


def own_basket(stub, pb, tally):
    request = pb.CartSignRequest(basket=_basket(pb, "ada", "SAVE", [("tea", 1)]),
                                 tier=pb.Tier(member=pb.TierMember(points=4)),
                                 skus=pb.StringList(values=["tea", "jam"]))
    with Session(stub, request) as session:
        iid = session.instance_id
        b = session.signed.basket
        tally.check(b.owner == "ada" and _lines(b) == [("tea", 2), ("jam", 3)] and
                    b.coupon == "SAVE" and _tags(b) == [("tea", 1)],
                    "the signature carries the basket the client sent")
        count = stub.Count(pb.CartCountRequest(instance_id=iid))
        tally.check(count.ok == 9, "count reads the lines and the tier")
        said = stub.Describe(pb.CartDescribeRequest(instance_id=iid, tag="tea"))
        tally.check(said.ok == "tea/SAVE/tea", "describe reads the basket deep")
        added = stub.Add(pb.CartAddRequest(instance_id=iid, sku="tea", qty=3))
        tally.check(_lines(added.ok) == [("tea", 5), ("jam", 3)] and
                    _tags(added.ok) == [("tea", 3)],
                    "add answers a changed copy of the basket")
        print(f"[bridge_client] cart {iid} signed on a client basket")


def refused(stub, pb, tally):
    twice = _basket(pb, "ada", None, [("a", 1), ("a", 2)])
    request = pb.CartSignRequest(basket=twice, skus=pb.StringList(values=["tea"]))
    tally.expect_code(lambda: Session(stub, request), grpc.StatusCode.INVALID_ARGUMENT,
                      "a basket whose tags carry a key twice")


def _course(stub, pb, iid):
    return stub.GetCourse(pb.CourseRequest(instance_id=iid))


def _until(stub, pb, iid, state):
    return wait_until(lambda: _course(stub, pb, iid), lambda c: c.state == state, WAIT_S)


def _approve_and_finish(stub, pb, tally, iid, how):
    stub.SignalApproved(pb.CheckoutSignalApprovedRequest(instance_id=iid, by="bo"))
    course = _until(stub, pb, iid, pb.COURSE_FINISHED)
    tally.check(course.state == pb.COURSE_FINISHED and course.status == 0,
                f"the {how} checkout ran to its end")
    p = wait_until(lambda: stub.GetPartial(pb.PartialRequest(instance_id=iid)),
                   lambda r: r.state == pb.FULFILLED, WAIT_S)
    tally.check(p.state == pb.FULFILLED, f"the {how} checkout is fulfilled")


def checkout(stub, pb, tally):
    request = pb.CheckoutSignRequest(basket=_basket(pb, "bo"))
    with Session(stub, request) as session:
        iid = session.instance_id
        tally.check(list(session.signed.skus.values) == [], "the default empty skus")
        course = _until(stub, pb, iid, pb.COURSE_WAITING)
        tally.check(course.state == pb.COURSE_WAITING, "the checkout waits on approved")
        _approve_and_finish(stub, pb, tally, iid, "signed")


def checkout_parked(stub, pb, tally):
    request = pb.CheckoutSignRequest(basket=_basket(pb, "cy"))
    with Session(stub, request) as session:
        iid = session.instance_id
        token = session.signed.park_token
        _until(stub, pb, iid, pb.COURSE_WAITING)
    tally.check(wait_gone(stub, pb.PartialRequest, iid, WAIT_S) is not None,
                "closing the checkout's stream parked it")
    with Session(stub, pb.CheckoutResumeRequest(park_token=token), stub.Resume) as session:
        iid = session.instance_id
        b = session.signed.basket
        tally.check(b.owner == "cy" and _lines(b) == [("tea", 2), ("jam", 3)],
                    "the resumed signature carries the parked basket")
        _approve_and_finish(stub, pb, tally, iid, "resumed")
        print(f"[bridge_client] checkout {iid} resumed with its basket and finished")


def walk(channel, tally, is_park):
    pb, pb_grpc = _stubs()
    cart = pb_grpc.CartStub(channel)
    defaults(cart, pb, tally)
    own_basket(cart, pb, tally)
    refused(cart, pb, tally)
    stub = pb_grpc.CheckoutStub(channel)
    checkout(stub, pb, tally)
    if is_park:
        checkout_parked(stub, pb, tally)
