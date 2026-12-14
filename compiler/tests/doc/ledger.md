# ledger.geas

The store walking skeleton: a store-backed Ledger signed against a SQLite
file, one schema reconciled at sign, and loose pledges that read and write
rows through the store surface. The dsn is a vow, so a host points the ledger
at a temp database with a sign-time override and nothing more; the Accounts
schema stands up its table on a fresh file and validates it on an existing
one, so the skeleton needs no setup step. balance reads a row and answers
with its balance or NoSuchAccount, and open writes a row, each returning a
Result whose Err is the ledger's own business, never a store status. A
backend failure rides GEAS_ERR_STORE through the host's wait; a missing
account is Err(NoSuchAccount), the contract working. tests/runtime is the C
host that signs, opens rows, reads them back, and breaks.

Source: `skeleton/ledger.geas`.

## Imports

- `std.store`, from `lib/std/store.geas`

## Sums

### `LedgerError`

The ledger's own errors, the business the store never sees. NoSuchAccount is
a read that found no row; StoreFailed is the surface refusing a value, folded
here so a pledge answers in one error type; Insufficient is a debit against a
balance too small, the transfer's own rule that rolls its transaction back.

| Variant | Payload |
| --- | --- |
| `NoSuchAccount` | |
| `StoreFailed` | |
| `Insufficient` | |

Line 19.

## Contract `Ledger`

| Fact | Value |
| --- | --- |
| Line | 21 |
| Version | 1 |

### Vows

| Vow | Type | Default | Line |
| --- | --- | --- | --- |
| `dsn` | `String` | `"file:ledger.db"` | 22 |

### Pledges

| Name | Parameters | Returns |
| --- | --- | --- |
| `balance` | `id: Int` | `Result<Float, LedgerError>` |
| `open` | `id: Int, owner: String, amount: Float` | `Result<Bool, LedgerError>` |
| `set_balance` | `id: Int, owner: String, amount: Float` | `Result<Bool, LedgerError>` |
| `owned_total` | `owner: String` | `Result<Float, LedgerError>` |
| `rich` | `min: Float` | `Result<Int, LedgerError>` |
| `owned_above` | `owner: String, min: Float` | `Result<Float, LedgerError>` |
| `owners_asc` | `min: Float` | `Result<String, LedgerError>` |
| `owners_desc` | `min: Float` | `Result<String, LedgerError>` |
| `top_owner` | `min: Float` | `Result<String, LedgerError>` |
| `top_owners` | `min: Float, k: Int` | `Result<String, LedgerError>` |
| `extremes` | `lo: Float, hi: Float` | `Result<String, LedgerError>` |
| `notable` | `who: String, floor: Float, vip: Float` | `Result<Int, LedgerError>` |
| `tail_total` | `lo: Float, hi: Float` | `Result<Float, LedgerError>` |
| `mid_owners` | `lo: Float, hi: Float` | `Result<String, LedgerError>` |
| `others` | `who: String` | `Result<Int, LedgerError>` |
| `spread` | `lo: Float` | `Result<Float, LedgerError>` |
| `midpoint` | `lo: Float` | `Result<Option<Float>, LedgerError>` |
| `debit` | `id: Int, amount: Float` | `Result<Unit, LedgerError>` |
| `credit` | `id: Int, amount: Float` | `Result<Unit, LedgerError>` |

#### `balance`

```geas
pledge balance(id: Int) -> Result<Float, LedgerError>
```

The balance of an account by id: the row's balance when it exists,
NoSuchAccount when it does not. The store read is a value, so a hit and a
miss are both Ok answers and only a backend failure leaves this Result
for the status channel.

- Line: 34
- Body: Geas

#### `open`

```geas
pledge open(id: Int, owner: String, amount: Float) -> Result<Bool, LedgerError>
```

Opens an account by inserting its row. The row is the Accounts record, its
fields the schema's columns, and a successful insert answers Ok(true).

- Line: 44
- Body: Geas

#### `set_balance`

```geas
pledge set_balance(id: Int, owner: String, amount: Float) -> Result<Bool, LedgerError>
```

Sets an account's balance by rewriting its row, the write half of the
round trip the gate drives. The whole row is written, its id unchanged, so
update is a full-row replace keyed by the primary key.

- Line: 55
- Body: Geas

#### `owned_total`

```geas
pledge owned_total(owner: String) -> Result<Float, LedgerError>
```

The total an owner holds across every account: Store.sum totals the
balance column over the rows whose owner matches the given name and
answers that one Float, the store's own answer with the rows never
materialized into the process. An owner with no accounts is a clean
Ok(0.0), the empty set summing to the column's own zero, and only a backend
failure leaves this Result as Err(StoreFailed) for the status channel.

- Line: 69
- Body: Geas

#### `rich`

```geas
pledge rich(min: Float) -> Result<Int, LedgerError>
```

The number of accounts holding at least a given balance: Store.count
clears the balance column against the floor with '>=' and answers how many
rows pass, the count the store's own answer with the rows never
materialized into the process. A floor no account clears is a clean Ok(0),
and only a backend failure leaves this Result as Err(StoreFailed) for the
status channel.

- Line: 83
- Body: Geas

#### `owned_above`

```geas
pledge owned_above(owner: String, min: Float) -> Result<Float, LedgerError>
```

The total one owner holds in accounts at or above a floor: Store.query
reads a two term predicate, the owner column bound to the owner parameter
and the balance column cleared against the floor, and folds the matching
balances into one sum. The owner on the left of '==' is the column and the
owner on the right is the parameter; sharing the name is deliberate, since
the left of a comparison is always a column resolved against the schema
and never a value. An owner with no matching row is a clean Ok(0.0), and
only a backend failure leaves this Result as Err(StoreFailed).

- Line: 99
- Body: Geas

#### `owners_asc`

```geas
pledge owners_asc(min: Float) -> Result<String, LedgerError>
```

The owners of every account at or above a floor, listed by ascending
balance: Store.query reads the ordered form, the balance column cleared
against the floor with '>=' and asc(balance) fixing the order, and the
pledge folds the owners of the returned rows into one string in that
order. asc names the balance column as a bare name resolved against the
schema, never a value, the way every column in a query is. A floor no
account clears is a clean Ok(""), the empty list a fold that never runs,
and only a backend failure leaves this Result as Err(StoreFailed).

- Line: 120
- Body: Geas

#### `owners_desc`

```geas
pledge owners_desc(min: Float) -> Result<String, LedgerError>
```

The same owners listed by descending balance: Store.query reads the
ordered form with desc(balance), so the rows arrive largest balance first
and the pledge folds their owners into one string in that order. The only
change from owners_asc is the direction the third argument names.

- Line: 137
- Body: Geas

#### `top_owner`

```geas
pledge top_owner(min: Float) -> Result<String, LedgerError>
```

The single owner of the account with the largest balance at or above a
floor: Store.query reads the bounded form, desc(balance) ordering the
matching rows largest first and limit(1) keeping only the head, and the
pledge folds that lone owner into the answer. limit names its count behind
the order, since a bound with no order ahead of it would cut an undefined
row. A floor no account clears is a clean Ok(""), the empty page a fold
that never runs, and only a backend failure leaves this Result as
Err(StoreFailed).

- Line: 158
- Body: Geas

#### `top_owners`

```geas
pledge top_owners(min: Float, k: Int) -> Result<String, LedgerError>
```

The owners of the top k accounts by balance at or above a floor: the same
bounded form with limit(k), the count a runtime parameter rather than a
literal, so the bound is a value the caller supplies and never a constant
the compiler read. desc(balance) orders the matching rows largest first
and limit(k) keeps the leading k, and the pledge folds their owners into
one string in that order. A count of zero is a clean Ok(""), a count past
the matching rows folds every one, and only a backend failure leaves this
Result as Err(StoreFailed).

- Line: 179
- Body: Geas

#### `extremes`

```geas
pledge extremes(lo: Float, hi: Float) -> Result<String, LedgerError>
```

The owners of the accounts at the two ends of the balance range, listed by
ascending balance: Store.query reads a predicate that joins two
comparisons with '||', the balance at or below a low water mark or at or
above a high one, so a row passes when it sits in either tail. asc(balance)
fixes the order over the whole matching set, low balances first, and the
pledge folds the owners of the returned rows into one string in that order.
'||' widens the predicate the way '&&' narrows it, and query answers every
row either side of the disjunction accepts, the two tails merged into one
ordered list. A range that no account falls outside is a clean Ok(""), the
empty list a fold that never runs, and only a backend failure leaves this
Result as Err(StoreFailed).

- Line: 203
- Body: Geas

#### `notable`

```geas
pledge notable(who: String, floor: Float, vip: Float) -> Result<Int, LedgerError>
```

How many accounts are notable, either one owner's own holdings at or above
a floor or anyone's holdings at or above a higher mark: Store.count reads a
predicate that ors a two comparison group, the owner bound to a name and
the balance cleared against the floor, with a lone balance comparison
against the vip mark, so '&&' binds the owner group tighter than the '||'
that widens it. count reads the same predicate grammar query does, so it
answers the disjunction directly, the store counting the rows behind the
boundary with none materialized into the process. A predicate no account
satisfies is a clean Ok(0), and only a backend failure leaves this Result
as Err(StoreFailed).

- Line: 226
- Body: Geas

#### `tail_total`

```geas
pledge tail_total(lo: Float, hi: Float) -> Result<Float, LedgerError>
```

The total held in the two tails of a balance range: Store.sum totals the
balance column over the rows at or below a low water mark or at or above a
high one, the '||' widening the predicate to either tail, and answers that
one Float with the rows never materialized into the process. It is the sum
twin of extremes, the same disjunction summed rather than listed. A range
that no account falls outside sums the empty set to the column's own zero, a
clean Ok(0.0), and only a backend failure leaves this Result as
Err(StoreFailed).

- Line: 241
- Body: Geas

#### `mid_owners`

```geas
pledge mid_owners(lo: Float, hi: Float) -> Result<String, LedgerError>
```

The owners of the accounts in the middle of a balance range, listed by
ascending balance: the complement of extremes. Store.query reads a negated
predicate, !(balance <= lo || balance >= hi), so a row passes when it sits
in neither tail. The ! is eliminated at compile time: De Morgan turns the
negated '||' into an '&&' of two negated comparisons, and each comparison
flips at the leaf, so the store sees the pure '&&' predicate balance > lo
&& balance < hi, the ordered where form with no '||' in sight. asc(balance)
fixes the order over the matching band, low balances first, and the pledge
folds the owners of the returned rows into one string in that order. A
range no account falls inside is a clean Ok(""), the empty list a fold that
never runs, and only a backend failure leaves this Result as
Err(StoreFailed).

- Line: 260
- Body: Geas

#### `others`

```geas
pledge others(who: String) -> Result<Int, LedgerError>
```

How many accounts belong to anyone but a given owner: Store.count reads a
negated equality, !(owner == who), so a row passes when its owner is not
the named one. The ! is eliminated at compile time by flipping the leaf,
so the store sees the pure '==' twin's opposite, owner != who, the where
count form with no '||' to widen it. count answers the number behind the
boundary with the rows never materialized into the process. An owner no row
holds negates to the whole table, a clean Ok of every row, and only a
backend failure leaves this Result as Err(StoreFailed).

- Line: 281
- Body: Geas

#### `spread`

```geas
pledge spread(lo: Float) -> Result<Float, LedgerError>
```

The width of the balance band across the accounts at or above a floor:
Store.min and Store.max read the least and the greatest balance the floor
admits, each the store's own answer with the rows never materialized into
the process, and the pledge answers their difference. The two reads are
Options, Some on a matching row and None on the empty set, so the match
nests: both Some folds to Ok(max - min), and either None is a clean
Ok(0.0). The width of an empty band is zero, no least and no greatest to
subtract, so the pledge answers zero rather than inventing a bound; only a
backend failure leaves this Result as Err(StoreFailed) for the status
channel.

- Line: 298
- Body: Geas

#### `midpoint`

```geas
pledge midpoint(lo: Float) -> Result<Option<Float>, LedgerError>
```

The mean balance across the accounts at or above a floor: Store.avg reads
the average balance the floor admits, the store's own answer with the rows
never materialized into the process, and the pledge passes it straight
through. avg answers an Option, Some the mean on a matching row and None on
the empty set, since the mean of no rows is absent rather than zero, so the
Option rides all the way out through this pledge's own return type, an
Ok(o) that keeps whichever the store handed back. Only a backend failure
leaves this Result as Err(StoreFailed) for the status channel.

- Line: 318
- Body: Geas

#### `debit`

```geas
pledge debit(id: Int, amount: Float) -> Result<Unit, LedgerError>
```

Debits an account, refusing an overdraft. The balance check is the
contract's own rule, so a shortfall is Err(Insufficient), never a
store status; the write that lands buffers in the open transaction and
is durable only once the transfer commits.

- Line: 337
- Subcontract: `Transfer`, transactional
- Body: Geas

#### `credit`

```geas
pledge credit(id: Int, amount: Float) -> Result<Unit, LedgerError>
```

Credits an account, the second half of the episode. A missing target
is Err(NoSuchAccount), which rolls the whole transfer back so the debit
that already ran leaves nothing durable behind.

- Line: 356
- Subcontract: `Transfer`, transactional
- Body: Geas

### Subcontracts

#### `Transfer`

The transfer: two writes that must both land or both vanish. The
transactional modifier makes the subcontract one all-or-nothing episode,
so the runtime opens a transaction on debit, buffers credit's write in the
same one, and commits only when both latch Ok. A debit past the balance is
Err(Insufficient) and a credit against a missing account is
Err(NoSuchAccount), each the ledger's own business rolling the whole
episode back so neither write survives.

- Line: 332
- Members: `debit`, `credit`
- Transactional: yes

### Schemas

#### `Accounts`

| Column | Type | Key |
| --- | --- | --- |
| `id` | `Int` | primary key |
| `balance` | `Float` | |
| `owner` | `String` | |

### Requirements

No requirements block, so the defaults hold: fulfilled when every subcontract and every loose pledge and signal is fulfilled, partial when at least one subcontract is fulfilled, broken when every one of them is broken.

- Subcontracts: `Transfer`
- Loose pledges and signals: `balance`, `open`, `set_balance`, `owned_total`, `rich`, `owned_above`, `owners_asc`, `owners_desc`, `top_owner`, `top_owners`, `extremes`, `notable`, `tail_total`, `mid_owners`, `others`, `spread`, `midpoint`

### Host names

| Name | Value |
| --- | --- |
| Shape hash | `0xd4d7e971ff99f4e8` |
| Contract descriptor | `__geas_ash_6Ledger_0_d4d7e971ff99f4e8_v1` |
| Pledge `balance` | `__geas_ash_6Ledger_7balance_93da4ddb7e1fb12f_v1` |
| Pledge `open` | `__geas_ash_6Ledger_4open_0dec7644ef072374_v1` |
| Pledge `set_balance` | `__geas_ash_6Ledger_11set_balance_0dec7644ef072374_v1` |
| Pledge `owned_total` | `__geas_ash_6Ledger_11owned_total_fc22786fdc9ce27d_v1` |
| Pledge `rich` | `__geas_ash_6Ledger_4rich_6507ff46de4c993b_v1` |
| Pledge `owned_above` | `__geas_ash_6Ledger_11owned_above_f26bab85d3551c17_v1` |
| Pledge `owners_asc` | `__geas_ash_6Ledger_10owners_asc_06567d7f0ebb153d_v1` |
| Pledge `owners_desc` | `__geas_ash_6Ledger_11owners_desc_06567d7f0ebb153d_v1` |
| Pledge `top_owner` | `__geas_ash_6Ledger_9top_owner_06567d7f0ebb153d_v1` |
| Pledge `top_owners` | `__geas_ash_6Ledger_10top_owners_f756139bad41cc86_v1` |
| Pledge `extremes` | `__geas_ash_6Ledger_8extremes_7eb1797e0b691827_v1` |
| Pledge `notable` | `__geas_ash_6Ledger_7notable_65eae7c204633dd4_v1` |
| Pledge `tail_total` | `__geas_ash_6Ledger_10tail_total_ffe7fca0a4d8b340_v1` |
| Pledge `mid_owners` | `__geas_ash_6Ledger_10mid_owners_7eb1797e0b691827_v1` |
| Pledge `others` | `__geas_ash_6Ledger_6others_137b584aef67e2cc_v1` |
| Pledge `spread` | `__geas_ash_6Ledger_6spread_e9149bb61dede676_v1` |
| Pledge `midpoint` | `__geas_ash_6Ledger_8midpoint_1fa763904c865bbc_v1` |
| Pledge `debit` | `__geas_ash_6Ledger_5debit_a5445a61d72109ed_v1` |
| Pledge `credit` | `__geas_ash_6Ledger_6credit_a5445a61d72109ed_v1` |
