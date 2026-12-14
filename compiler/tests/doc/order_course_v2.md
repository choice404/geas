# order_course_v2.geas

The order saga, version 2. This is the same OrderCourse contract as
skeleton/order_course.geas, the next version of it, and a saga signed
under version 1 and parked somewhere in its course resumes as this one.
The two files declare one contract at two versions, so a runtime loads one
of them, never both.

Version 2 moves the saga along the way a real one moves. The warehouse
calls the step that hands the parcel over dispatch now, so ship is renamed
and every saga that already shipped keeps its latch and its tracking under
the new name. The customer is told the tracking code the moment the parcel
leaves, through notify, a step version 1 never had. The carrier chases its
own quiet parcels now, so chase is gone, and the course waits on delivered
alone, its three day window still the one deciding whether it lands. The
order is counted in cents, so the amount vow is gone and cents takes its
place with no default: a host signing version 2 names what it charges. A
parcel already out when the saga breaks is recalled through a remedy of its
own.

The amends 1 block is how a version 1 saga becomes a version 2 one, and
every difference between the two versions is covered by exactly one item:

vow cents       version 1 had no cents, and with no default the block
works it out from the amount version 1 was signed with
rename          ship's latch, its error, its tracking, and its eligibility
carry over to dispatch, so the recall remedy undoes a
parcel version 1 shipped
retire chase    the latch of a step version 2 no longer has is dropped
latch notify    a saga that shipped under version 1 never told the
customer anything, so notify starts pending and the
course gets to it
restart course  the course changed, so a resumed saga enters it at step
0 with a fresh frame; every step that already latched
runs again at least once and keeps the latch it had

The terms, the requirements, and the contract's week change freely and
need no item. The shape of version 1 the block is checked against lives in
skeleton/shapes, written by geas record from version 1's source.

Source: `skeleton/order_course_v2.geas`.

## Records

### `Card`

| Field | Type |
| --- | --- |
| `number` | `String` |

Line 39.

### `AuthId`

| Field | Type |
| --- | --- |
| `token` | `String` |

Line 43.

### `Receipt`

| Field | Type |
| --- | --- |
| `id` | `String` |
| `amount` | `Int` |

Line 47.

### `Reservation`

| Field | Type |
| --- | --- |
| `id` | `String` |
| `sku` | `String` |
| `hold` | `Duration` |

Line 52.

### `Tracking`

| Field | Type |
| --- | --- |
| `carrier` | `String` |
| `code` | `String` |

Line 58.

## Sums

### `PayError`

| Variant | Payload |
| --- | --- |
| `Declined` | `reason: String` |
| `Timeout` | |
| `Gateway` | `code: Int` |

Line 63.

### `StockError`

| Variant | Payload |
| --- | --- |
| `OutOfStock` | `sku: String` |
| `Unavailable` | |

Line 65.

### `ShipError`

| Variant | Payload |
| --- | --- |
| `NoCarrier` | |
| `Refused` | `reason: String` |

Line 67.

## Contract `OrderCourse`

| Fact | Value |
| --- | --- |
| Line | 69 |
| Version | 2 |
| Term | `7d` |

### Vows

| Vow | Type | Default | Line |
| --- | --- | --- | --- |
| `card` | `String` | `"4111"` | 70 |
| `cents` | `Int` | required | 71 |
| `sku` | `String` | `"sku-1"` | 72 |
| `hold` | `Duration` | `1h` | 73 |
| `grace` | `Duration` | `30m` | 74 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `authorize` | `card: Card` | `Result<AuthId, PayError>` |
| `capture` | `auth: AuthId` | `Result<Receipt, PayError>` |
| `plan` | `asked: Duration` | `Result<Duration, StockError>` |
| `reserve` | `sku: String, hold: Duration` | `Result<Reservation, StockError>` |
| `dispatch` | `res: Reservation` | `Result<Tracking, ShipError>` |
| `notify` | `tracking: Tracking` | `Result<Unit, ShipError>` |

#### `authorize`

```geas
pledge authorize(card: Card) -> Result<AuthId, PayError>
```

- Line: 77
- Subcontract: `Payment`
- Body: host
- Within: `30s`
- Retry: 3, every 2s, backoff 2.0, cap 30s, on `Timeout`, `Gateway`

#### `capture`

```geas
pledge capture(auth: AuthId) -> Result<Receipt, PayError>
```

- Line: 80
- Subcontract: `Payment`
- Body: host
- Within: `1m`
- After: `authorize`

#### `plan`

```geas
pledge plan(asked: Duration) -> Result<Duration, StockError>
```

The stock is held for what the vow asks plus the grace, and a hold
longer than a day is more than the warehouse gives

- Line: 87
- Body: Geas

#### `reserve`

```geas
pledge reserve(sku: String, hold: Duration) -> Result<Reservation, StockError>
```

- Line: 95
- Body: host

#### `dispatch`

```geas
pledge dispatch(res: Reservation) -> Result<Tracking, ShipError>
```

- Line: 97
- Body: host
- After: `Payment`, `reserve`

#### `notify`

```geas
pledge notify(tracking: Tracking) -> Result<Unit, ShipError>
```

Tells the customer the tracking code of the parcel that just left

- Line: 101
- Body: host
- After: `dispatch`

### Subcontracts

#### `Payment`

- Line: 76
- Members: `authorize`, `capture`
- Transactional: no

### Signals

| Name | Parameters | Returns |
| --- | --- | --- |
| `delivered` | `tracking: Tracking` | |

#### `delivered`

```geas
signal delivered(tracking: Tracking)
```

- Line: 104
- Within: `3d`
- After: `dispatch`

### Remedies

| Name | Parameters | Returns |
| --- | --- | --- |
| `refund` | `receipt: Receipt` | `Result<Unit, PayError>` |
| `release` | `res: Reservation` | `Result<Unit, StockError>` |
| `recall` | `tracking: Tracking` | `Result<Unit, ShipError>` |

#### `refund`

```geas
remedy refund for capture(receipt: Receipt) -> Result<Unit, PayError>
```

- Line: 106
- Body: host
- Retry: 2, every 1m

#### `release`

```geas
remedy release for reserve(res: Reservation) -> Result<Unit, StockError>
```

A reservation that is not the one this saga asked for is not this
saga's to release

- Line: 111
- Body: Geas

#### `recall`

```geas
remedy recall for dispatch(tracking: Tracking) -> Result<Unit, ShipError>
```

A parcel already out comes back to the warehouse

- Line: 119
- Body: host

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `released` | | `Unit` |

#### `released`

```geas
clause released() -> Unit
```

- Line: 121

### Requirements

```geas
fulfill: Payment && reserve && dispatch && notify && delivered
partial: Payment || reserve
break: !Payment || !reserve || !dispatch || !notify || !delivered
```

Written at line 125.

### Course

Every step below is a durable step: a parked saga resumes at the one
it stopped on, with every binding it had made

Written at line 142. Steps are numbered the way `geas_course_info` reports them, in the order they are written.

| Step | Kind | Operation | Line |
| --- | --- | --- | --- |
| 1 | call | `plan(hold)?` | 147 |
| 2 | call | `authorize(Card { number: card })?` | 148 |
| 3 | together | `capture(auth)?`, `reserve(sku, window)?` | 151 |
| 4 | call | `dispatch(held)?` | 154 |
| 5 | call | `notify(tracking)?` | 155 |
| 6 | await | `await delivered` | 158 |

### Amends

#### From version 1

- `vow cents = prior.amount * 100`
- `rename ship -> dispatch`
- `retire chase`
- `latch notify as pending`
- `restart course`

Written at line 131.

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x3b674157a3ce36f3` |
| Course hash | `0x56e41a5d5d0a55f9` |
| Contract descriptor | `__geas_ash_11OrderCourse_0_3b674157a3ce36f3_v2` |
| Pledge `authorize` | `__geas_ash_11OrderCourse_9authorize_3d078794604bf824_v2` |
| Pledge `capture` | `__geas_ash_11OrderCourse_7capture_5f7fe51731b3dd09_v2` |
| Pledge `plan` | `__geas_ash_11OrderCourse_4plan_30ee672754834e1e_v2` |
| Pledge `reserve` | `__geas_ash_11OrderCourse_7reserve_164137f834809cbf_v2` |
| Pledge `dispatch` | `__geas_ash_11OrderCourse_8dispatch_ad537d643b4ebed9_v2` |
| Pledge `notify` | `__geas_ash_11OrderCourse_6notify_ff1ceb266be45f1f_v2` |
| Remedy `refund` | `__geas_ash_11OrderCourse_6refund_2a5cbc30109a1eac_v2` |
| Remedy `release` | `__geas_ash_11OrderCourse_7release_193ad2efdb97ef80_v2` |
| Remedy `recall` | `__geas_ash_11OrderCourse_6recall_ff1ceb266be45f1f_v2` |
