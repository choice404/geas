# order_course.geas

The order saga, engine driven. The host never calls a step here: the
contract carries a course, and the runtime runs it from the moment the
saga signs. It plans the hold, authorizes the card, captures the payment
and reserves the stock at the same time, ships, and then waits on the
delivered signal. A parcel quiet for two days gets chased with the time it
has been out, and the course keeps waiting after that. The host only binds
the bodies a gateway, a warehouse, and a carrier own, and hands the
delivered signal in when the carrier reports it.

The terms are the ones the host driven saga keeps, and they hold for the
course the same way: authorize has thirty seconds and three retries on a
Timeout or a Gateway hiccup, capture waits on authorize, ship waits on the
whole Payment subcontract and on reserve, the delivered signal has three
days from the moment ship landed, and the saga as a whole has a week. When
a step answers Err the course ends on its `?`, the break line fires, and
every step that already landed is undone through its remedy, newest
first, each remedy handed the Ok value its step produced.

plan and release are written in Geas, the hold is the requested one plus
the grace vow, and release checks the reservation it was handed before it
lets the stock go. authorize, capture, reserve, ship, chase, and refund
are the host's.

Source: `skeleton/order_course.geas`.

## Records

### `Card`

| Field | Type |
| --- | --- |
| `number` | `String` |

Line 24.

### `AuthId`

| Field | Type |
| --- | --- |
| `token` | `String` |

Line 28.

### `Receipt`

| Field | Type |
| --- | --- |
| `id` | `String` |
| `amount` | `Int` |

Line 32.

### `Reservation`

| Field | Type |
| --- | --- |
| `id` | `String` |
| `sku` | `String` |
| `hold` | `Duration` |

Line 37.

### `Tracking`

| Field | Type |
| --- | --- |
| `carrier` | `String` |
| `code` | `String` |

Line 43.

## Sums

### `PayError`

| Variant | Payload |
| --- | --- |
| `Declined` | `reason: String` |
| `Timeout` | |
| `Gateway` | `code: Int` |

Line 48.

### `StockError`

| Variant | Payload |
| --- | --- |
| `OutOfStock` | `sku: String` |
| `Unavailable` | |

Line 50.

### `ShipError`

| Variant | Payload |
| --- | --- |
| `NoCarrier` | |
| `Refused` | `reason: String` |

Line 52.

## Contract `OrderCourse`

| Fact | Value |
| --- | --- |
| Line | 54 |
| Version | 1 |
| Term | `7d` |

### Vows

| Vow | Type | Default | Line |
| --- | --- | --- | --- |
| `card` | `String` | `"4111"` | 55 |
| `amount` | `Int` | `100` | 56 |
| `sku` | `String` | `"sku-1"` | 57 |
| `hold` | `Duration` | `1h` | 58 |
| `grace` | `Duration` | `30m` | 59 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `authorize` | `card: Card` | `Result<AuthId, PayError>` |
| `capture` | `auth: AuthId` | `Result<Receipt, PayError>` |
| `plan` | `asked: Duration` | `Result<Duration, StockError>` |
| `reserve` | `sku: String, hold: Duration` | `Result<Reservation, StockError>` |
| `ship` | `res: Reservation` | `Result<Tracking, ShipError>` |
| `chase` | `tracking: Tracking, waited: Duration` | `Result<Unit, ShipError>` |

#### `authorize`

```geas
pledge authorize(card: Card) -> Result<AuthId, PayError>
```

- Line: 62
- Subcontract: `Payment`
- Body: host
- Within: `30s`
- Retry: 3, every 2s, backoff 2.0, cap 30s, on `Timeout`, `Gateway`

#### `capture`

```geas
pledge capture(auth: AuthId) -> Result<Receipt, PayError>
```

- Line: 65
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

- Line: 72
- Body: Geas

#### `reserve`

```geas
pledge reserve(sku: String, hold: Duration) -> Result<Reservation, StockError>
```

- Line: 80
- Body: host

#### `ship`

```geas
pledge ship(res: Reservation) -> Result<Tracking, ShipError>
```

- Line: 82
- Body: host
- After: `Payment`, `reserve`

#### `chase`

```geas
pledge chase(tracking: Tracking, waited: Duration) -> Result<Unit, ShipError>
```

Asks the carrier where a quiet parcel is, told how long it has been out

- Line: 86
- Body: host
- After: `ship`

### Subcontracts

#### `Payment`

- Line: 61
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

- Line: 89
- Within: `3d`
- After: `ship`

### Remedies

| Name | Parameters | Returns |
| --- | --- | --- |
| `refund` | `receipt: Receipt` | `Result<Unit, PayError>` |
| `release` | `res: Reservation` | `Result<Unit, StockError>` |

#### `refund`

```geas
remedy refund for capture(receipt: Receipt) -> Result<Unit, PayError>
```

- Line: 91
- Body: host
- Retry: 2, every 1m

#### `release`

```geas
remedy release for reserve(res: Reservation) -> Result<Unit, StockError>
```

A reservation that is not the one this saga asked for is not this
saga's to release

- Line: 96
- Body: Geas

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `released` | | `Unit` |

#### `released`

```geas
clause released() -> Unit
```

- Line: 103

### Requirements

```geas
fulfill: Payment && reserve && ship && delivered
partial: Payment || reserve
break: !Payment || !reserve || !ship || !delivered
```

Written at line 107.

### Course

Every step below is a durable step: a parked saga resumes at the one
it stopped on, with every binding it had made

Written at line 115. Steps are numbered the way `geas_course_info` reports them, in the order they are written.

| Step | Kind | Operation | Line |
| --- | --- | --- | --- |
| 1 | call | `plan(hold)?` | 120 |
| 2 | call | `authorize(Card { number: card })?` | 121 |
| 3 | together | `capture(auth)?`, `reserve(sku, window)?` | 124 |
| 4 | call | `ship(held)?` | 127 |
| 5 | select | `await delivered`, `timeout 2d` | 131 |
| 6 | call | `chase(tracking, now() - shipped)?` | 134 |
| 7 | await | `await delivered` | 135 |

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0xa5fa4f6bf483ba55` |
| Course hash | `0x9fb3ca94771a30a3` |
| Contract descriptor | `__geas_ash_11OrderCourse_0_a5fa4f6bf483ba55_v1` |
| Pledge `authorize` | `__geas_ash_11OrderCourse_9authorize_3d078794604bf824_v1` |
| Pledge `capture` | `__geas_ash_11OrderCourse_7capture_5f7fe51731b3dd09_v1` |
| Pledge `plan` | `__geas_ash_11OrderCourse_4plan_30ee672754834e1e_v1` |
| Pledge `reserve` | `__geas_ash_11OrderCourse_7reserve_164137f834809cbf_v1` |
| Pledge `ship` | `__geas_ash_11OrderCourse_4ship_ad537d643b4ebed9_v1` |
| Pledge `chase` | `__geas_ash_11OrderCourse_5chase_e0012bf58579e307_v1` |
| Remedy `refund` | `__geas_ash_11OrderCourse_6refund_2a5cbc30109a1eac_v1` |
| Remedy `release` | `__geas_ash_11OrderCourse_7release_193ad2efdb97ef80_v1` |
