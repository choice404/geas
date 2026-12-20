// What a hover says about a word the language brings with it: the builtin
// types, the builtin callees and constructors, the contract methods every
// contract answers, the Store and Process operations, the builtin attribute
// keys, and the contextual words. One small table beside vocabulary.hpp, so
// the server never spells these out anywhere else. A Store or Process
// operation is keyed by its dotted name
#pragma once

#include <array>
#include <string_view>

namespace geas {

// A builtin word, the line a hover shows in a geas block, and one line of
// prose under it
struct BuiltinDoc {
    std::string_view name;
    std::string_view signature;
    std::string_view text;
};

inline constexpr auto builtinDocs = std::to_array<BuiltinDoc>({
    {"Int", "type Int", "A signed 64 bit integer; an overflow stops the body."},
    {"UInt", "type UInt", "An unsigned 64 bit integer; an overflow stops the body."},
    {"Float", "type Float", "A 64 bit IEEE float; it never faults and has no '%'."},
    {"Bool", "type Bool", "true or false."},
    {"Byte", "type Byte", "An unsigned 8 bit integer."},
    {"Char", "type Char", "One Unicode scalar value."},
    {"String", "type String", "UTF-8 text; '+' concatenates."},
    {"Bytes", "type Bytes", "Any bytes, with no UTF-8 rule; not a map key or a schema column."},
    {"Unit", "type Unit", "The type with one value, also written Unit."},
    {"Duration", "type Duration", "A span of time in milliseconds, written 30s, 250ms, 1h30m."},
    {"Time", "type Time", "A point in time in milliseconds; Time - Time is a Duration."},
    {"List", "type List<T>", "An ordered list, built as List<T>(a, b)."},
    {"Map", "type Map<K, V>", "An insertion ordered map with scalar keys; m[k] reads Option<V>."},
    {"Tuple", "type Tuple<A, B>", "A fixed group of values, built as Tuple<A, B>(a, b)."},
    {"Option", "type Option<T>", "Some(value) or None; '?' hands None back."},
    {"Result", "type Result<T, E>", "Ok(value) or Err(error); '?' hands Err back."},
    {"StoreError", "type StoreError", "The error a Store operation answers with."},
    {"PartialResult", "record PartialResult { state: String, fulfilled: List<String>, "
                      "pending: List<String>, broken: List<String> }",
     "What instance.partial() answers."},
    {"len", "len(value) -> Int", "The length of a List, a Map, or Bytes."},
    {"bytes", "bytes(value) -> Bytes", "The bytes of a String or a List<Byte>."},
    {"text", "text(value: Bytes) -> Option<String>", "The bytes as text, None when not UTF-8."},
    {"byte_list", "byte_list(value: Bytes) -> List<Byte>", "The bytes as a list."},
    {"now", "now() -> Time", "The current time, kept in the frame across a park; course only."},
    {"Some", "Some(value) -> Option<T>", "An Option holding a value."},
    {"None", "None", "The empty Option."},
    {"Ok", "Ok(value) -> Result<T, E>", "A Result holding a value."},
    {"Err", "Err(error) -> Result<T, E>", "A Result holding an error."},
    {"mut", "mut(value)", "A mutable copy of a vow."},
    {"sign", "Contract.sign(vow: value, ...) -> Contract", "Signs an instance, vows by name."},
    {"resume", "Contract.resume(dsn: String, key: String) -> Contract",
     "Resumes an instance parked under the key."},
    {"status", "instance.status() -> String",
     "Unsigned, Signed, Fulfilled, Partial, Remedying, or Broken."},
    {"partial", "instance.partial() -> PartialResult",
     "The state and the pledges fulfilled, pending, and broken."},
    {"park", "instance.park(dsn: String, key: String)",
     "Writes the instance's durable state; it stays live."},
    {"break", "instance.break()", "Cancels the instance, runs its due remedies, and frees it."},
    {"Store", "Store", "The store of a schema bearing contract, import std.store."},
    {"Store.find", "Store.find(Schema, key) -> Result<Option<Row>, StoreError>",
     "The row under a primary key."},
    {"Store.query", "Store.query(Schema, predicate [, asc(col) | desc(col) [, limit(n)]])",
     "The rows a predicate or a column and value select."},
    {"Store.count", "Store.count(Schema, predicate) -> Result<Int, StoreError>",
     "How many rows match."},
    {"Store.sum", "Store.sum(Schema, column, predicate)", "The sum of a column over the match."},
    {"Store.min", "Store.min(Schema, column, predicate)", "The least value, None when empty."},
    {"Store.max", "Store.max(Schema, column, predicate)", "The greatest value, None when empty."},
    {"Store.avg", "Store.avg(Schema, column, predicate)", "The mean as Option<Float>."},
    {"Store.insert", "Store.insert(Schema, row) -> Result<Unit, StoreError>", "Adds a row."},
    {"Store.update", "Store.update(Schema, row) -> Result<Unit, StoreError>",
     "Replaces the row under its key."},
    {"Store.delete", "Store.delete(Schema, key) -> Result<Unit, StoreError>",
     "Removes the row under a key."},
    {"asc", "asc(column)", "Orders the rows of a Store.query by a column, least first."},
    {"desc", "desc(column)", "Orders the rows of a Store.query by a column, greatest first."},
    {"limit", "limit(count)", "Keeps the first rows of an ordered Store.query."},
    {"Process", "Process", "Program steps, import std.process."},
    {"Process.run", "Process.run(command: Command) -> Result<Unit, ExitError>",
     "Runs a program with no shell, Ok on exit 0."},
    {"prior", "prior", "The parked version's instance inside an amends block, read as prior.NAME."},
    {"version", "version: Int", "The contract's version attribute, 1 to 4294967295."},
    {"term", "term: Duration", "The contract's term attribute; past it the contract lapses."},
    {"abi", "abi: \"c\"", "Binds an abstract pledge or remedy to a foreign symbol."},
    {"symbol", "symbol: String", "The foreign symbol an abi binding resolves."},
    {"fulfill", "fulfill: formula", "When the requirements read the contract fulfilled."},
    {"every", "every Duration", "The delay between retries."},
    {"backoff", "backoff Float", "The factor each retry delay grows by, at least 1.0."},
    {"cap", "cap Duration", "The longest retry delay."},
    {"on", "on Variant, ...", "The error variants a retry retries."},
    {"as", "as pattern", "Binds the payload of an awaited signal."},
    {"timeout", "timeout Duration -> body", "The select arm taken when nothing arrives in time."},
    {"rename", "rename old -> new", "An item the parked version names differently."},
    {"retire", "retire name", "An item the parked version has and this one drops."},
    {"latch", "latch name as state", "Seeds the latch of an item this version adds."},
    {"fulfilled", "latch name as fulfilled", "The item resumes fulfilled; it carries no value."},
    {"pending", "latch name as pending", "The item resumes pending."},
    {"broken", "latch name as broken", "The item resumes broken."},
    {"restart", "restart course", "Enters this version's course at step 0."},
    {"branch", "branch { ... }",
     "A lane of a together, its statements run in order beside the together's others."},
    {"attribute", "attribute name: Type on target", "Declares a host setting."},
});

/**
 * The hover text of a builtin word.
 * @params name - the word, or Store.op and Process.op for an operation
 * @returns {const BuiltinDoc*} - the entry, null when the word is no builtin
 */
inline const BuiltinDoc* builtinDoc(std::string_view name) {
    for (const BuiltinDoc& doc : builtinDocs) {
        if (doc.name == name) {
            return &doc;
        }
    }
    return nullptr;
}

}  // namespace geas
