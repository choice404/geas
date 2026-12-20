# course_branch_ok.geas

Branches of a together: each runs its own sequence of calls beside the
others, may read what was bound before the together, keeps its lets to
itself, and a bound branch hands its final value on once every branch
and call of the together has ended

Source: `tests/check/course_branch_ok.geas`.

## Contract `Flow`

| Fact | Value |
| --- | --- |
| Line | 5 |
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

- Line: 6
- Body: host

#### `confirm`

```geas
pledge confirm(n: Int) -> Result<Int, Int>
```

- Line: 7
- Body: host

#### `quote`

```geas
pledge quote(n: Int) -> Option<Int>
```

- Line: 8
- Body: host

#### `notify`

```geas
pledge notify(n: Int) -> Option<Int>
```

- Line: 9
- Body: host

#### `audit`

```geas
pledge audit(n: Int) -> Option<Int>
```

- Line: 10
- Body: host

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `double` | `n: Int` | `Int` |

#### `double`

```geas
clause double(n: Int) -> Int
```

- Line: 11

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Loose pledges and signals: `reserve`, `confirm`, `quote`, `notify`, `audit`

### Course

Written at line 13. Steps are numbered the way `geas_course_info` reports them, in the order they are written.

A step with a lane runs in that branch of its fork, the lanes numbered across the course in the order they are written.

| Step | Kind | Lane | Operation | Line |
| --- | --- | --- | --- | --- |
| 1 | fork | | `fork` | 17 |
| 2 | call | 0 | `reserve(order)?` | 18 |
| 3 | call | 0 | `confirm(held)?` | 19 |
| 4 | call | 1 | `quote(order)?` | 22 |
| 5 | call | 2 | `audit(seen)?` | 40 |
| 6 | call | 3 | `notify(order)?` | 42 |

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x1ecaf37bfc74ea7e` |
| Course hash | `0x3167df3f9a07d4cc` |
| Contract descriptor | `__geas_ash_4Flow_0_1ecaf37bfc74ea7e_v1` |
| Pledge `reserve` | `__geas_ash_4Flow_7reserve_a7c9229487606e8b_v1` |
| Pledge `confirm` | `__geas_ash_4Flow_7confirm_a7c9229487606e8b_v1` |
| Pledge `quote` | `__geas_ash_4Flow_5quote_1da73ef4d721fbeb_v1` |
| Pledge `notify` | `__geas_ash_4Flow_6notify_1da73ef4d721fbeb_v1` |
| Pledge `audit` | `__geas_ash_4Flow_5audit_1da73ef4d721fbeb_v1` |
