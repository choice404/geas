# jobattrs.geas

Settings a job runner reads before sign

Source: `skeleton/jobattrs.geas`.

## Attributes

| Attribute | Type | On | Scope | Line |
| --- | --- | --- | --- | --- |
| `queue` | `String` | contract | | 2 |
| `priority` | `Int` | contract | | 3 |
| `weight` | `Float` | contract | | 4 |
| `enabled` | `Bool` | contract | | 5 |
| `delay` | `Duration` | contract | | 6 |
| `program` | `String` | pledge | | 7 |
| `region` | `Int` | pledge | | 8 |
| `region_max` | `Int` | pledge | | 9 |
| `threads` | `Int` | pledge | internal | 10 |
| `pool` | `String` | subcontract | | 11 |
| `channel` | `String` | signal | | 12 |
| `program` | `String` | remedy | | 13 |
