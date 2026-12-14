# jobstep.geas

Source: `skeleton/jobstep.geas`.

## Imports

- `jobattrs`, from `skeleton/jobattrs.geas`

## Sums

### `CopyError`

| Variant | Payload |
| --- | --- |
| `CopyFailed` | |

Line 3.

## Contract `Job`

| Fact | Value |
| --- | --- |
| Line | 5 |
| Version | 1 |
| Attributes | `queue: "batch"`, `priority: -2`, `weight: -1.5`, `enabled: true`, `delay: -250ms` |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `copy` | `target: String` | `Result<Unit, CopyError>` |
| `flush` | | `Unit` |

#### `copy`

```geas
pledge copy(target: String) -> Result<Unit, CopyError>
```

- Line: 7
- Body: Geas
- Attributes: `program: "/bin/copy"`, `region: 64M`, `region_max: 512M`, `threads: 1`

#### `flush`

```geas
pledge flush() -> Unit
```

- Line: 11
- Subcontract: `Finish`
- Body: Geas

### Subcontracts

#### `Finish`

- Line: 10
- Members: `flush`, `ready`
- Transactional: no
- Attributes: `pool: "local"`

### Signals

| Name | Parameters | Returns |
| --- | --- | --- |
| `ready` | | |

#### `ready`

```geas
signal ready()
```

- Line: 12
- Subcontract: `Finish`
- Attributes: `channel: "job.ready"`

### Remedies

| Name | Parameters | Returns |
| --- | --- | --- |
| `undo` | | `Unit` |

#### `undo`

```geas
remedy undo for copy() -> Unit
```

- Line: 14
- Body: Geas
- Attributes: `program: "/bin/remove"`

### Clauses

| Name | Parameters | Returns |
| --- | --- | --- |
| `complete` | | `Unit` |

#### `complete`

```geas
clause complete() -> Unit
```

- Line: 6

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Subcontracts: `Finish`
- Loose pledges and signals: `copy`

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0xbbd73e1e06b95eff` |
| Contract descriptor | `__geas_ash_3Job_0_bbd73e1e06b95eff_v1` |
| Pledge `copy` | `__geas_ash_3Job_4copy_acb18827992a1a53_v1` |
| Pledge `flush` | `__geas_ash_3Job_5flush_0e2ba22315b89a85_v1` |
| Remedy `undo` | `__geas_ash_3Job_4undo_0e2ba22315b89a85_v1` |
