# saga.geas

The order saga, host driven. The host signs it and calls each step itself,
and the contract keeps the terms: authorize has thirty seconds and three
retries on a Timeout or a Gateway hiccup, capture waits on authorize, ship
waits on the whole Payment subcontract and on reserve, and the delivered
signal has three days from the moment ship landed. The contract as a whole
has a week. When any of it breaks, by an Err, by a lapse, or by the week
running out, every step that already landed is undone through its remedy,
newest first, each remedy handed the Ok value its step produced.

Most steps are abstract, since a payment gateway and a carrier are the
host's to call, so the host binds authorize, capture, ship, and refund.
reserve and release are written in Geas: the hold is the requested one
plus the grace vow, and release checks the reservation it was handed
before it lets the stock go, so a host reading the remedy's outcome reads
whether the right value crossed.

Source: `skeleton/saga.geas`.

## Records

### `Card`

| Field | Type |
| --- | --- |
| `number` | `String` |

Line 17.

### `AuthId`

| Field | Type |
| --- | --- |
| `token` | `String` |

Line 21.

### `Receipt`

| Field | Type |
| --- | --- |
| `id` | `String` |
| `amount` | `Int` |

Line 25.

### `Reservation`

| Field | Type |
| --- | --- |
| `id` | `String` |
| `sku` | `String` |
| `hold` | `Duration` |

Line 30.

### `Tracking`

| Field | Type |
| --- | --- |
| `carrier` | `String` |
| `code` | `String` |

Line 36.

## Sums

### `PayError`

| Variant | Payload |
| --- | --- |
| `Declined` | `reason: String` |
| `Timeout` | |
| `Gateway` | `code: Int` |

Line 41.

### `StockError`

| Variant | Payload |
| --- | --- |
| `OutOfStock` | `sku: String` |
| `Unavailable` | |

Line 43.

### `ShipError`

| Variant | Payload |
| --- | --- |
| `NoCarrier` | |
| `Refused` | `reason: String` |

Line 45.

## Contract `OrderSaga`

| Fact | Value |
| --- | --- |
| Line | 47 |
| Version | 1 |
| Term | `7d` |

### Vows

| Vow | Type | Default | Line |
| --- | --- | --- | --- |
| `amount` | `Int` | `100` | 48 |
| `grace` | `Duration` | `30m` | 49 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `authorize` | `card: Card` | `Result<AuthId, PayError>` |
| `capture` | `auth: AuthId` | `Result<Receipt, PayError>` |
| `reserve` | `sku: String, hold: Duration` | `Result<Reservation, StockError>` |
| `ship` | `res: Reservation` | `Result<Tracking, ShipError>` |

#### `authorize`

```geas
pledge authorize(card: Card) -> Result<AuthId, PayError>
```

- Line: 52
- Subcontract: `Payment`
- Body: host
- Within: `30s`
- Retry: 3, every 2s, backoff 2.0, cap 30s, on `Timeout`, `Gateway`

#### `capture`

```geas
pledge capture(auth: AuthId) -> Result<Receipt, PayError>
```

- Line: 55
- Subcontract: `Payment`
- Body: host
- Within: `1m`
- After: `authorize`

#### `reserve`

```geas
pledge reserve(sku: String, hold: Duration) -> Result<Reservation, StockError>
```

The stock is held for what the host asked plus the grace, and a hold
longer than a day is more than the warehouse gives

- Line: 62
- Body: Geas

#### `ship`

```geas
pledge ship(res: Reservation) -> Result<Tracking, ShipError>
```

- Line: 73
- Body: host
- After: `Payment`, `reserve`

### Subcontracts

#### `Payment`

- Line: 51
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

- Line: 76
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

- Line: 78
- Body: host
- Retry: 2, every 1m

#### `release`

```geas
remedy release for reserve(res: Reservation) -> Result<Unit, StockError>
```

A reservation that is not the one reserve produced is not this
saga's to release

- Line: 83
- Body: Geas

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `released` | | `Unit` |

#### `released`

```geas
clause released() -> Unit
```

- Line: 90

### Requirements

```geas
fulfill: Payment && reserve && ship && delivered
partial: Payment || reserve
break: !Payment || !reserve || !ship || !delivered
```

Written at line 94.

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x4636836322acf73d` |
| Contract descriptor | `__geas_ash_9OrderSaga_0_4636836322acf73d_v1` |
| Pledge `authorize` | `__geas_ash_9OrderSaga_9authorize_3d078794604bf824_v1` |
| Pledge `capture` | `__geas_ash_9OrderSaga_7capture_5f7fe51731b3dd09_v1` |
| Pledge `reserve` | `__geas_ash_9OrderSaga_7reserve_164137f834809cbf_v1` |
| Pledge `ship` | `__geas_ash_9OrderSaga_4ship_ad537d643b4ebed9_v1` |
| Remedy `refund` | `__geas_ash_9OrderSaga_6refund_2a5cbc30109a1eac_v1` |
| Remedy `release` | `__geas_ash_9OrderSaga_7release_193ad2efdb97ef80_v1` |
