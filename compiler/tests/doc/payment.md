# payment.geas

The M7 partial fulfillment skeleton: the README PaymentService reshaped to
what the M3 code generator lowers today. Parameters are scalars and
strings, the error slot is Int, and no records appear. Two named
subcontracts group the validation and processing pledges, notify_user
stays loose, and the requirements block is the README policy verbatim, so
the compiled descriptor carries a real source policy for the runtime
evaluator and the partial result gate to chew on. charge is abstract on
purpose: the C host binds it and steers it between Ok and Err to walk the
partial, broken, fulfilled, and automatic break paths.

Source: `skeleton/payment.geas`.

## Contract `PaymentService`

| Fact | Value |
| --- | --- |
| Line | 11 |
| Version | 1 |

### Vows

| Vow | Type | Default | Line |
| --- | --- | --- | --- |
| `currency` | `String` | `"USD"` | 12 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `validate_card` | `card: String` | `Result<Bool, Int>` |
| `validate_amount` | `amount: Float` | `Result<Bool, Int>` |
| `charge` | `card: String, amount: Float` | `Result<Bool, Int>` |
| `notify_user` | `ok: Bool` | `Result<Bool, Int>` |

#### `validate_card`

```geas
pledge validate_card(card: String) -> Result<Bool, Int>
```

- Line: 15
- Subcontract: `Validation`
- Body: Geas

#### `validate_amount`

```geas
pledge validate_amount(amount: Float) -> Result<Bool, Int>
```

- Line: 18
- Subcontract: `Validation`
- Body: Geas

#### `charge`

```geas
pledge charge(card: String, amount: Float) -> Result<Bool, Int>
```

- Line: 27
- Subcontract: `Processing`
- Body: host

#### `notify_user`

```geas
pledge notify_user(ok: Bool) -> Result<Bool, Int>
```

- Line: 30
- Body: Geas

### Subcontracts

#### `Validation`

- Line: 14
- Members: `validate_card`, `validate_amount`
- Transactional: no

#### `Processing`

- Line: 26
- Members: `charge`
- Transactional: no

### Requirements

```geas
fulfill: Validation && Processing && notify_user
partial: Validation || Processing
break: !Validation && !Processing && !notify_user
```

Written at line 34.

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x7cfb9eb304e41193` |
| Contract descriptor | `__geas_ash_14PaymentService_0_7cfb9eb304e41193_v1` |
| Pledge `validate_card` | `__geas_ash_14PaymentService_13validate_card_f87e6e53e535b87a_v1` |
| Pledge `validate_amount` | `__geas_ash_14PaymentService_15validate_amount_da0dd6bb5b07e61b_v1` |
| Pledge `charge` | `__geas_ash_14PaymentService_6charge_b11c26ed126b5f30_v1` |
| Pledge `notify_user` | `__geas_ash_14PaymentService_11notify_user_68beb7ec91457117_v1` |
