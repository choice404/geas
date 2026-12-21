# course_branch_wait_ok.geas

Waits and calls mixed across the branches of one together: two branches
await the same signal and each sees its payload, a branch calls, waits,
and calls again, and a single call runs beside them all

Source: `tests/check/course_branch_wait_ok.geas`.

## Contract `Flow`

| Fact | Value |
| --- | --- |
| Line | 4 |
| Version | 1 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `reserve` | `n: Int` | `Result<Int, Int>` |
| `confirm` | `n: Int` | `Result<Int, Int>` |
| `quote` | `n: Int` | `Option<Int>` |
| `notify` | `n: Int` | `Option<Int>` |
| `audit` | `n: Int` | `Option<Int>` |

#### `reserve`

```geas
pledge reserve(n: Int) -> Result<Int, Int>
```

- Line: 5
- Body: host

#### `confirm`

```geas
pledge confirm(n: Int) -> Result<Int, Int>
```

- Line: 6
- Body: host

#### `quote`

```geas
pledge quote(n: Int) -> Option<Int>
```

- Line: 7
- Body: host

#### `notify`

```geas
pledge notify(n: Int) -> Option<Int>
```

- Line: 8
- Body: host

#### `audit`

```geas
pledge audit(n: Int) -> Option<Int>
```

- Line: 9
- Body: host

### Signals

| Name | Parameters | Returns |
| --- | --- | --- |
| `approved` | `n: Int` | |
| `cancelled` | | |

#### `approved`

```geas
signal approved(n: Int)
```

- Line: 10

#### `cancelled`

```geas
signal cancelled()
```

- Line: 11

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Loose pledges and signals: `reserve`, `confirm`, `quote`, `notify`, `audit`, `approved`, `cancelled`

### Course

Written at line 13. Steps are numbered the way `geas_course_info` reports them, in the order they are written.

A step with a lane runs in that branch of its fork, the lanes numbered across the course in the order they are written.

| Step | Kind | Lane | Operation | Line |
| --- | --- | --- | --- | --- |
| 1 | fork | | `fork` | 16 |
| 2 | call | 0 | `reserve(order)?` | 17 |
| 3 | await | 0 | `await approved` | 18 |
| 4 | call | 0 | `confirm(held + grant)?` | 19 |
| 5 | await | 1 | `await approved` | 22 |
| 6 | call | 1 | `quote(grant)?` | 23 |
| 7 | sleep | 1 | `sleep 1s` | 24 |
| 8 | select | 1 | `await cancelled`, `timeout 30s` | 25 |
| 9 | sleep | 2 | `sleep 100ms` | 36 |
| 10 | call | 2 | `audit(item)?` | 37 |
| 11 | call | 3 | `notify(order)?` | 40 |
| 12 | call | | `notify(first + second)?` | 42 |

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x872099e9f022049d` |
| Course hash | `0xd09d757a5327c7a4` |
| Contract descriptor | `__geas_ash_4Flow_0_872099e9f022049d_v1` |
| Pledge `reserve` | `__geas_ash_4Flow_7reserve_a7c9229487606e8b_v1` |
| Pledge `confirm` | `__geas_ash_4Flow_7confirm_a7c9229487606e8b_v1` |
| Pledge `quote` | `__geas_ash_4Flow_5quote_1da73ef4d721fbeb_v1` |
| Pledge `notify` | `__geas_ash_4Flow_6notify_1da73ef4d721fbeb_v1` |
| Pledge `audit` | `__geas_ash_4Flow_5audit_1da73ef4d721fbeb_v1` |
