"""The store backend table, its row layouts, and the value helpers a
backend entry reads its arguments and writes its answers with, from
docs/abi.md, Store backends."""

import ctypes as C
from typing import NamedTuple

from ._abi import (
    GEAS_ERR_OOM,
    GEAS_ERR_STORE,
    GEAS_ERR_TYPE,
    GEAS_TY_BOOL,
    GEAS_TY_BYTE,
    GEAS_TY_CHAR,
    GEAS_TY_FLOAT,
    GEAS_TY_INT,
    GEAS_TY_LIST,
    GEAS_TY_RECORD,
    GEAS_TY_STRING,
    GEAS_TY_UINT,
    GeasString,
    GeasValue,
)
from .errors import GeasError
from .values import decode

# The seven scalars a flat row holds, the whole vocabulary of a column
SCALAR_TAGS = (GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_FLOAT, GEAS_TY_BOOL,
               GEAS_TY_BYTE, GEAS_TY_CHAR, GEAS_TY_STRING)

UINT64_MASK = (1 << 64) - 1

# The park row's blob columns, in the order the row declares them
PARK_BLOBS = ("key", "contract", "vows", "latches", "errs", "subtxn", "flow")
PARK_NUMBERS = ("version", "shape_hash", "state", "signed_at", "gen")

GeasStoreAllocFn = C.CFUNCTYPE(C.c_void_p, C.c_void_p, C.c_uint64)


class GeasStoreAlloc(C.Structure):
    """The hook every blob and row a backend hands back allocates through."""

    _fields_ = [("bytes", GeasStoreAllocFn), ("ctx", C.c_void_p)]


class GeasStoreParkRow(C.Structure):
    """One park row as a backend stores it, every blob opaque bytes."""

    _fields_ = [
        ("key", GeasString),
        ("contract", GeasString),
        ("version", C.c_int64),
        ("shape_hash", C.c_uint64),
        ("state", C.c_int64),
        ("signed_at", C.c_int64),
        ("vows", GeasString),
        ("latches", GeasString),
        ("errs", GeasString),
        ("subtxn", GeasString),
        ("flow", GeasString),
        ("gen", C.c_int64),
    ]


class GeasSchemaCol(C.Structure):
    """One column of a schema: its name and its scalar tag."""

    _fields_ = [("name", C.c_char_p), ("ty", C.c_uint32)]


class GeasSchemaDesc(C.Structure):
    """One schema: the table, its column count, its columns in order."""

    _fields_ = [("table", C.c_char_p), ("ncols", C.c_uint32),
                ("cols", C.POINTER(GeasSchemaCol))]


_v, _i = C.c_void_p, C.c_int
_VP = C.POINTER(GeasValue)
_ROW = C.POINTER(GeasStoreParkRow)
_ALLOC = C.POINTER(GeasStoreAlloc)
_SCHEMA = C.POINTER(GeasSchemaDesc)
_FLAG = C.POINTER(C.c_int)

# The entries of the table in declaration order, each with its C signature
ENTRY_TYPES = (
    ("open", C.CFUNCTYPE(_i, _v, C.c_char_p, C.POINTER(_v))),
    ("close", C.CFUNCTYPE(None, _v)),
    ("park_put", C.CFUNCTYPE(_i, _v, _ROW)),
    ("park_get", C.CFUNCTYPE(_i, _v, C.POINTER(GeasString), _ALLOC, _ROW, _FLAG)),
    ("park_take", C.CFUNCTYPE(_i, _v, _ROW, _FLAG)),
    ("begin", C.CFUNCTYPE(_i, _v)),
    ("commit", C.CFUNCTYPE(_i, _v)),
    ("rollback", C.CFUNCTYPE(_i, _v)),
    ("reconcile", C.CFUNCTYPE(_i, _v, _SCHEMA)),
    ("row_find", C.CFUNCTYPE(_i, _v, _SCHEMA, _VP, _ALLOC, _VP, _FLAG)),
    ("row_insert", C.CFUNCTYPE(_i, _v, _SCHEMA, _VP)),
    ("row_update", C.CFUNCTYPE(_i, _v, _SCHEMA, _VP, _VP)),
    ("row_delete", C.CFUNCTYPE(_i, _v, _SCHEMA, _VP)),
    ("exec", C.CFUNCTYPE(_i, _v, C.c_char_p)),
    ("exec_params", C.CFUNCTYPE(_i, _v, C.c_char_p, _VP, C.c_size_t,
                                C.POINTER(C.c_uint64))),
    ("query", C.CFUNCTYPE(_i, _v, C.c_char_p, _VP, C.c_size_t,
                          C.POINTER(C.c_uint32), C.c_size_t, _ALLOC, _VP)),
    ("error", C.CFUNCTYPE(_v, _v)),
    ("native", C.CFUNCTYPE(_v, _v)),
)


class GeasStoreBackend(C.Structure):
    """The backend table. size leads it and counts the bytes filled in."""

    _fields_ = [("size", C.c_uint32)] + list(ENTRY_TYPES)


# The layouts docs/abi.md promises for LP64, the first version of the table
# ending at native
assert C.sizeof(GeasStoreAlloc) == 16
assert C.sizeof(GeasStoreParkRow) == 152
assert C.sizeof(GeasSchemaDesc) == 24
assert C.sizeof(GeasStoreBackend) == 152
assert GeasStoreBackend.native.offset + C.sizeof(C.c_void_p) == 152


class ParkRow(NamedTuple):
    """One park row as a Python backend sees it. Every blob is bytes the
    backend stores and hands back unchanged, version, state, signed_at, and
    gen are signed 64 bit numbers, and shape_hash is the unsigned pattern.
    Two rows are equal when every column is, the generation among them."""

    key: bytes
    contract: bytes
    version: int
    shape_hash: int
    state: int
    signed_at: int
    vows: bytes
    latches: bytes
    errs: bytes
    subtxn: bytes
    flow: bytes
    gen: int


class StoreSchema(NamedTuple):
    """One schema as a Python backend sees it: the table's name and its
    columns in declaration order as (name, type tag) pairs, the first the
    primary key."""

    table: str
    columns: tuple


def blob_bytes(blob):
    """The bytes a GeasString points at, copied into Python"""
    if not blob.ptr or blob.len == 0:
        return b""
    return C.string_at(blob.ptr, blob.len)


def park_row_py(row):
    """Copies a C park row into a ParkRow"""
    blobs = {name: blob_bytes(getattr(row, name)) for name in PARK_BLOBS}
    numbers = {name: getattr(row, name) for name in PARK_NUMBERS}
    return ParkRow(**blobs, **numbers)


def schema_py(desc):
    """Copies a C schema into a StoreSchema"""
    columns = tuple((desc.cols[k].name.decode(), desc.cols[k].ty)
                    for k in range(desc.ncols))
    return StoreSchema(desc.table.decode(), columns)


def scalar_py(value):
    """Decodes one scalar a row or a parameter carries, anything else being
    the GEAS_ERR_TYPE the seam swears for a non scalar"""
    if value.ty not in SCALAR_TAGS:
        raise GeasError(GEAS_ERR_TYPE, f"a store value of type tag {value.ty}")
    return decode(value)


def scalars_py(values, count):
    return [scalar_py(values[k]) for k in range(count)]


def alloc_bytes(alloc, size):
    """size bytes from the caller's alloc, a refusal being GEAS_ERR_OOM"""
    pointer = alloc.bytes(alloc.ctx, size)
    if not pointer:
        raise GeasError(GEAS_ERR_OOM, "the store alloc")
    return pointer


def blob_out(alloc, target, data):
    """Copies data into alloc owned bytes behind target"""
    data = data.encode("utf-8") if isinstance(data, str) else bytes(data)
    target.ptr = None
    target.len = len(data)
    if not data:
        return
    target.ptr = alloc_bytes(alloc, len(data))
    C.memmove(target.ptr, data, len(data))


def park_row_out(alloc, key, row, out):
    """Writes a ParkRow into the caller's row, its blobs alloc owned and
    its key the bytes the caller asked with"""
    for name in PARK_NUMBERS:
        setattr(out, name, getattr(row, name))
    out.shape_hash = row.shape_hash & UINT64_MASK
    out.key = key
    for name in PARK_BLOBS[1:]:
        blob_out(alloc, getattr(out, name), getattr(row, name))


def scalar_out(alloc, target, ty, py):
    """Writes one Python value into target as the scalar ty names. A missing
    cell reads as the type's zero, a UInt keeps its bit pattern, and a Char
    comes as a one character string or its scalar value."""
    C.memset(C.byref(target), 0, C.sizeof(target))
    target.ty = ty
    if ty == GEAS_TY_STRING:
        blob_out(alloc, target.as_.s, py if py is not None else b"")
    elif ty == GEAS_TY_FLOAT:
        target.as_.f = float(py or 0.0)
    elif ty == GEAS_TY_INT:
        target.as_.i = int(py or 0)
    elif ty == GEAS_TY_UINT:
        target.as_.u = int(py or 0) & UINT64_MASK
    elif ty in (GEAS_TY_BOOL, GEAS_TY_BYTE):
        target.as_.b = int(py or 0)
    elif ty == GEAS_TY_CHAR:
        target.as_.ch = ord(py) if isinstance(py, str) else int(py or 0)
    else:
        raise GeasError(GEAS_ERR_TYPE, f"a store column of type tag {ty}")


def record_out(alloc, target, types, cells):
    """Writes one row as a GEAS_TY_RECORD of alloc owned fields"""
    cells = list(cells)
    if len(cells) != len(types):
        raise GeasError(GEAS_ERR_STORE,
                        f"a row of {len(cells)} cells for {len(types)} columns")
    C.memset(C.byref(target), 0, C.sizeof(target))
    target.ty = GEAS_TY_RECORD
    if not types:
        return
    fields = slots_out(alloc, target, len(types))
    for k, ty in enumerate(types):
        scalar_out(alloc, fields[k], ty, cells[k])


def slots_out(alloc, target, count):
    """Hangs a zeroed array of count alloc owned values off target"""
    size = count * C.sizeof(GeasValue)
    raw = alloc_bytes(alloc, size)
    C.memset(raw, 0, size)
    target.as_.list.data = raw
    target.as_.list.len = count
    target.as_.list.cap = count
    return C.cast(raw, C.POINTER(GeasValue))


def rows_out(alloc, target, types, rows):
    """Writes a result set as one GEAS_TY_LIST of records"""
    rows = list(rows)
    C.memset(C.byref(target), 0, C.sizeof(target))
    target.ty = GEAS_TY_LIST
    target.as_.list.elem_ty = GEAS_TY_RECORD
    if not rows:
        return
    backbone = slots_out(alloc, target, len(rows))
    for k, row in enumerate(rows):
        record_out(alloc, backbone[k], types, row)
