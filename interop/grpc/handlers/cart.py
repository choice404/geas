"""The host's bodies for skeleton/cart.geas. Cart's pledges are written in
Geas and read their composite vows themselves; Checkout's course calls price
and confirm, which a deployment supplies here.

  bridge_server.py --module target/geas-out/libcart.geas.so \\
      --handlers interop/grpc/handlers/cart.py
"""

from geas import Ok, Record


def price(inst, args):
    return Ok(Record("gift", 1))


def confirm(inst, args):
    basket = args[0]
    return Ok(Record("R-1", len(basket[1])))


HANDLERS = {
    "Checkout.price": price,
    "Checkout.confirm": confirm,
}
