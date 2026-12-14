# incorporate.geas

Two provisional clauses incorporated side by side: every signature has a
same named clause in the contract, and the contributed names never collide.

Source: `tests/check/incorporate.geas`.

## Sums

### `LogError`

| Variant | Payload |
| --- | --- |
| `LogFailed` | |

Line 4.

### `AuditError`

| Variant | Payload |
| --- | --- |
| `AuditFailed` | |

Line 5.

### `LedgerError`

| Variant | Payload |
| --- | --- |
| `Unbalanced` | |

Line 6.

## Provisional clause sets

### `Loggable`

- `clause log(message: String) -> Result<Unit, LogError>`

Line 8.

### `Audited`

- `clause audit(event: String) -> Result<Unit, AuditError>`
- `clause audit_count() -> Int`

Line 12, internal.

## Contract `Ledger`

| Fact | Value |
| --- | --- |
| Line | 17 |
| Version | 1 |
| Incorporates | `Loggable`, `Audited` |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `post` | `amount: Int` | `Result<Unit, LedgerError>` |

#### `post`

```geas
pledge post(amount: Int) -> Result<Unit, LedgerError>
```

- Line: 21
- Body: host

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `log` | `message: String` | `Result<Unit, LogError>` |
| `audit` | `event: String` | `Result<Unit, AuditError>` |
| `audit_count` | | `Int` |

#### `log`

```geas
clause log(message: String) -> Result<Unit, LogError>
```

- Line: 23

#### `audit`

```geas
clause audit(event: String) -> Result<Unit, AuditError>
```

- Line: 28

#### `audit_count`

```geas
clause audit_count() -> Int
```

- Line: 33

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Loose pledges and signals: `post`

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0x41583108b5afcebe` |
| Contract descriptor | `__geas_ash_6Ledger_0_41583108b5afcebe_v1` |
| Pledge `post` | `__geas_ash_6Ledger_4post_058542dc96e282a8_v1` |
