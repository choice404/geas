"""demo_cart.py: composite vows from Python. skeleton/cart.geas declares a
Cart and a Checkout that sign on a Basket, a record holding a list of line
records, an optional coupon, and a map of tags, beside a sum, a tuple, and a
list of strings. Python hands each of them to sign as its own data: a Record
for the basket, a list of Records for its lines, Some for the coupon, a dict
for the tags, a Variant for the tier, a tuple for the window, a list of str
for the skus, and an empty list or dict through Typed, since an empty one
carries no element to read its tag off.

The walk signs a Cart and reads every vow back as decoded Python data,
drives the pledges that read the basket and build changed copies of it,
proves a basket a field short and a tags dict keyed twice over its Typed
spelling refuse the sign with GEAS_ERR_TYPE, parks the Cart and resumes it
in a fresh Runtime with its vows intact, and runs the engine driven
Checkout through a park in the middle of its wait into another Runtime,
whose confirm body sees the basket the course built.

Exit status 0 means every check below held.
"""

import os
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

from geas import (GEAS_COURSE_FINISHED, GEAS_COURSE_WAITING,  # noqa: E402
                  GEAS_ERR_TYPE, GEAS_FULFILLED, GEAS_TY_LIST, GEAS_TY_MAP,
                  GEAS_TY_STRING, NONE, Err, GeasError, Ok, Record, Runtime,
                  Some, Typed, Variant)

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "target" / "geas-out"
WAIT_S = 5.0

_failures = 0


def check(cond, what):
    global _failures
    if not cond:
        print(f"[demo_cart] FAIL: {what}", file=sys.stderr)
        _failures = 1


class Host:
    """The bodies Checkout calls, keeping what each one saw."""

    def __init__(self):
        self.priced = None
        self.confirmed = None
        self._lock = threading.Lock()

    def price(self, inst, args):
        with self._lock:
            self.priced = args[0]
        return Ok(Record("gift", 1))

    def confirm(self, inst, args):
        with self._lock:
            self.confirmed = args[0]
        return Ok(Record("R-1", len(args[0][1])))


def runtime(host):
    rt = Runtime(OUT / "libgeasrt.so")
    rt.load(OUT / "libcart.geas.so")
    rt.bind("Checkout.price", host.price)
    rt.bind("Checkout.confirm", host.confirm)
    return rt


def basket(owner="ada", tags=None):
    return Record(owner, [Record("tea", 2), Record("jam", 3)], Some("SAVE"),
                  {"tea": 1} if tags is None else tags)


PARKED = ["ada", [["tea", 2], ["jam", 3]], Some("SAVE"), {"tea": 1}]


def sign_cart(rt):
    return rt.sign("Cart", vows={"basket": basket(), "tier": Variant(1, 4),
                                 "window": (1, 99), "skus": ["tea", "jam"]})


def walk_cart(rt):
    cart = sign_cart(rt)
    print(f"[demo_cart] signed on {cart.vow('basket')}")
    check(cart.vow("basket") == PARKED, "the basket reads back as Python data")
    check(cart.vow("tier") == (1, [4]), "the tier reads back as its tag and fields")
    check(cart.vow("window") == (1, 99), "the window reads back as a tuple")
    check(cart.vow("skus") == ["tea", "jam"], "the skus read back as a list")
    check(cart.fulfill_sync("count") == Ok(9), "count reads the lines and the tier")
    check(cart.fulfill_sync("describe", "tea") == Ok("tea/SAVE/tea"), "describe reads deep")
    added = cart.fulfill_sync("add", "tea", 3)
    check(added == Ok(["ada", [["tea", 5], ["jam", 3]], Some("SAVE"), {"tea": 3}]),
          f"add answers a changed copy, got {added}")
    check(cart.fulfill_sync("add", "tea", 0) == Err((1, ["qty"])), "add refuses a zero qty")
    check(cart.vow("basket") == PARKED, "the vow is untouched by the copies")
    return cart


def expect_refused(rt, vows, what):
    try:
        rt.sign("Cart", vows=vows)
    except GeasError as e:
        check(e.status == GEAS_ERR_TYPE, f"{what}: status {e.status}")
        return
    check(False, f"{what}: the sign went through")


def walk_refused(rt):
    empty = Typed(GEAS_TY_LIST, [], GEAS_TY_STRING)
    cart = rt.sign("Cart", vows={"skus": empty})
    check(cart.vow("skus") == [], "an empty sku list signs through Typed")
    check(cart.vow("basket") == ["guest", [["tea", 2]], NONE, {}], "the default basket")
    cart.break_()
    short = Record("ada", [Record("tea", 2)], NONE)
    expect_refused(rt, {"basket": short, "skus": empty}, "a basket a field short")
    twice = Typed(GEAS_TY_MAP, [("a", 1), ("a", 2)], GEAS_TY_STRING)
    expect_refused(rt, {"basket": basket(tags=twice), "skus": empty}, "a tag keyed twice")
    expect_refused(rt, {"basket": [1, 2], "skus": empty}, "a list where the basket goes")


def walk_park(dsn):
    host = Host()
    rt = runtime(host)
    cart = walk_cart(rt)
    cart.park(dsn, "py-cart")
    cart.release()
    rt.shutdown()
    rt = runtime(host)
    back = rt.claim(dsn, "py-cart")
    check(back.vow("basket") == PARKED, "the basket came back in a fresh runtime")
    check(back.vow("window") == (1, 99), "the window came back")
    check("add" in back.partial().fulfilled, "add kept its latch")
    back.break_()
    walk_refused(rt)
    rt.shutdown()


def settle(c, want):
    deadline = time.monotonic() + WAIT_S
    info = c.course_wait(int(WAIT_S * 1000))
    while time.monotonic() < deadline and info.state != want:
        time.sleep(0.001)
        info = c.course_wait(int(WAIT_S * 1000))
    return info


def walk_checkout(dsn):
    host = Host()
    rt = runtime(host)
    no_tags = Typed(GEAS_TY_MAP, [], GEAS_TY_STRING)
    signed = Record("ada", [Record("tea", 2)], NONE, no_tags)
    c = rt.sign("Checkout", vows={"basket": signed})
    check(settle(c, GEAS_COURSE_WAITING).state == GEAS_COURSE_WAITING, "checkout waits")
    check(host.priced == ["ada", [["tea", 2]], NONE, {}], f"price saw {host.priced}")
    c.park(dsn, "py-checkout")
    c.release()
    rt.shutdown()
    rt = runtime(host)
    back = rt.claim(dsn, "py-checkout")
    back.signal("approved", "bo")
    check(settle(back, GEAS_COURSE_FINISHED).state == GEAS_COURSE_FINISHED, "checkout ends")
    want = ["ada", [["tea", 2], ["gift", 1]], Some("WELCOME"), {"bo": 2}]
    print(f"[demo_cart] confirm saw {host.confirmed}")
    check(host.confirmed == want, "confirm saw the basket the course built")
    check(back.state() == GEAS_FULFILLED, "the checkout is fulfilled")
    back.break_()
    rt.shutdown()


def main():
    fd, dsn = tempfile.mkstemp(prefix="geas_demo_cart_", suffix=".db")
    os.close(fd)
    try:
        walk_park(dsn)
        walk_checkout(dsn)
    finally:
        os.unlink(dsn)
    if _failures:
        return 1
    print("[demo_cart] ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
