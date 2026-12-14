# foreign.geas

The contracts of test_foreign.c. Every abstract pledge and remedy names a
function through abi: "c" and symbol: "NAME", and the test exports some
of the names and leaves the others out. Exported's ship has a body and
stays open, so a contract whose charge landed is still live at the break
and its refund runs

Source: `tests/runtime/foreign.geas`.

## Contract `Exported`

| Fact | Value |
| --- | --- |
| Line | 6 |
| Version | 1 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `charge` | `amount: Int` | `Result<Int, Int>` |
| `ship` | | `Option<Int>` |

#### `charge`

```geas
pledge charge(amount: Int) -> Result<Int, Int>
```

- Line: 7
- Body: foreign `host_foreign_test_charge`

#### `ship`

```geas
pledge ship() -> Option<Int>
```

- Line: 8
- Body: Geas

### Remedies

| Name | Parameters | Returns |
| --- | --- | --- |
| `refund` | `receipt: Int` | `Unit` |

#### `refund`

```geas
remedy refund for charge(receipt: Int) -> Unit
```

- Line: 11
- Body: foreign `host_foreign_test_refund`

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Loose pledges and signals: `charge`, `ship`

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x0c2c2af3fa4ae702` |
| Contract descriptor | `__geas_ash_8Exported_0_0c2c2af3fa4ae702_v1` |
| Pledge `charge` | `__geas_ash_8Exported_6charge_a7c9229487606e8b_v1` |
| Pledge `ship` | `__geas_ash_8Exported_4ship_a6bca9ba6197572c_v1` |
| Remedy `refund` | `__geas_ash_8Exported_6refund_38a3aab7fdf5db00_v1` |

## Contract `Missing`

| Fact | Value |
| --- | --- |
| Line | 14 |
| Version | 1 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `charge` | `amount: Int` | `Result<Int, Int>` |
| `absent` | | `Option<Int>` |

#### `charge`

```geas
pledge charge(amount: Int) -> Result<Int, Int>
```

- Line: 15
- Body: foreign `host_foreign_test_charge`

#### `absent`

```geas
pledge absent() -> Option<Int>
```

- Line: 16
- Body: foreign `host_foreign_test_absent`

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Loose pledges and signals: `charge`, `absent`

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x07cbfbe12fd2d898` |
| Contract descriptor | `__geas_ash_7Missing_0_07cbfbe12fd2d898_v1` |
| Pledge `charge` | `__geas_ash_7Missing_6charge_a7c9229487606e8b_v1` |
| Pledge `absent` | `__geas_ash_7Missing_6absent_a6bca9ba6197572c_v1` |

## Contract `RemedyMissing`

| Fact | Value |
| --- | --- |
| Line | 19 |
| Version | 1 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `charge` | `amount: Int` | `Result<Int, Int>` |

#### `charge`

```geas
pledge charge(amount: Int) -> Result<Int, Int>
```

- Line: 20
- Body: foreign `host_foreign_test_charge`

### Remedies

| Name | Parameters | Returns |
| --- | --- | --- |
| `refund` | `receipt: Int` | `Unit` |

#### `refund`

```geas
remedy refund for charge(receipt: Int) -> Unit
```

- Line: 21
- Body: foreign `host_foreign_test_absent_refund`

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Loose pledges and signals: `charge`

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0xfec0145b68cf713e` |
| Contract descriptor | `__geas_ash_13RemedyMissing_0_fec0145b68cf713e_v1` |
| Pledge `charge` | `__geas_ash_13RemedyMissing_6charge_a7c9229487606e8b_v1` |
| Remedy `refund` | `__geas_ash_13RemedyMissing_6refund_38a3aab7fdf5db00_v1` |
