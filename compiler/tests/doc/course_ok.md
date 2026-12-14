# course_ok.geas

The course: own pledges by bare name, a pledge inside a subcontract included,
together bindings visible after the block, sleep, await in each payload shape,
select, a bare return, and ? on a Result and an Option alike

Source: `tests/check/course_ok.geas`.

## Records

### `Item`

| Field | Type |
| --- | --- |
| `sku` | `String` |

Line 4.

### `Receipt`

| Field | Type |
| --- | --- |
| `id` | `String` |

Line 8.

## Sums

### `PayError`

| Variant | Payload |
| --- | --- |
| `Declined` | `reason: String` |
| `Timeout` | |
| `Gateway` | `code: Int` |

Line 12.

## Contract `Flow`

| Fact | Value |
| --- | --- |
| Line | 14 |
| Version | 1 |

### Vows

| Vow | Type | Default | Line |
| --- | --- | --- | --- |
| `limit` | `Duration` | `1h` | 15 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `first` | `n: Int` | `Result<Int, PayError>` |
| `second` | `n: Int` | `Option<Int>` |
| `third` | | `Unit` |

#### `first`

```geas
pledge first(n: Int) -> Result<Int, PayError>
```

- Line: 18
- Subcontract: `Steps`
- Body: host

#### `second`

```geas
pledge second(n: Int) -> Option<Int>
```

- Line: 20
- Body: host

#### `third`

```geas
pledge third() -> Unit
```

- Line: 21
- Body: host

### Subcontracts

#### `Steps`

- Line: 17
- Members: `first`
- Transactional: no

### Signals

| Name | Parameters | Returns |
| --- | --- | --- |
| `approved` | `by: String` | |
| `rejected` | | |
| `moved` | `sku: String, count: Int` | |

#### `approved`

```geas
signal approved(by: String)
```

- Line: 22

#### `rejected`

```geas
signal rejected()
```

- Line: 23

#### `moved`

```geas
signal moved(sku: String, count: Int)
```

- Line: 24

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `grace` | | `Duration` |

#### `grace`

```geas
clause grace() -> Duration
```

- Line: 26

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Subcontracts: `Steps`
- Loose pledges and signals: `second`, `third`, `approved`, `rejected`, `moved`

### Course

Written at line 30. Steps are numbered the way `geas_course_info` reports them, in the order they are written.

| Step | Kind | Operation | Line |
| --- | --- | --- | --- |
| 1 | call | `first(1)?` | 31 |
| 2 | together | `first(2)?`, `second(3)?` | 33 |
| 3 | sleep | `sleep 1h` | 36 |
| 4 | sleep | `sleep grace() * 2` | 37 |
| 5 | call | `third()` | 38 |
| 6 | await | `await approved` | 39 |
| 7 | await | `await rejected` | 40 |
| 8 | await | `await moved` | 41 |
| 9 | await | `await approved within 24h` | 42 |
| 10 | select | `await approved`, `await rejected`, `await moved`, `timeout 3d` | 43 |
| 11 | call | `first(total)?` | 57 |

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x8fe20527ac68b37e` |
| Course hash | `0x48f69cebb4d691de` |
| Contract descriptor | `__geas_ash_4Flow_0_8fe20527ac68b37e_v1` |
| Pledge `first` | `__geas_ash_4Flow_5first_e91432aef8c897b2_v1` |
| Pledge `second` | `__geas_ash_4Flow_6second_1da73ef4d721fbeb_v1` |
| Pledge `third` | `__geas_ash_4Flow_5third_0e2ba22315b89a85_v1` |
