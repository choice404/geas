// geas doc, the reference a host author and a contract reviewer read. One
// checked program comes out as one plain value, the facts below, read off
// the checked tree for what only the source spells (the file's opening
// comment, its imports, attribute declarations, provisional clause sets,
// incorporations, the requirements lines as written, the amends items) and
// off the contract IR for everything else, so every hash, mangled name,
// and course step number is the one geas build hands a host. The facts then
// render as Markdown or as JSON, each the same bytes for the same input.
//
// Only the root file's own declarations are documented; an import is
// listed with the file it loaded, and that file is documented by a run of
// its own
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace geas::doc {

// A name and its type as the surface language spells it
struct Typed {
    std::string name;
    std::string type;
};

struct Retry {
    std::int64_t count = 0;
    std::optional<std::int64_t> everyMilliseconds;
    std::optional<std::string> backoff;
    std::optional<std::int64_t> capMilliseconds;
    std::vector<std::string> on;
};

// The terms one declaration carries, after naming pledges, signals, and
// subcontracts
struct Terms {
    std::optional<std::int64_t> withinMilliseconds;
    std::vector<std::string> after;
    std::optional<Retry> retry;
};

// A declared attribute and its value as written
struct AttrValue {
    std::string key;
    std::string value;
};

enum class ItemKind { Pledge, Signal, Remedy, Clause };

// Where a pledge or remedy body comes from: Geas, a host binding, or a
// foreign symbol resolved at sign
enum class BodyKind { Geas, Host, Foreign };

// A pledge, signal, remedy, or clause. A remedy names its target; a pledge
// or signal inside a subcontract names it, and a pledge or remedy carries
// the mangled name a host binds
struct Item {
    ItemKind kind = ItemKind::Pledge;
    std::string name;
    int line = 0;
    std::string doc;
    std::vector<Typed> params;
    std::string returns;
    Terms terms;
    std::vector<AttrValue> attrs;
    BodyKind body = BodyKind::Geas;
    std::string symbol;
    std::optional<std::string> subcontract;
    bool isTransactional = false;
    std::string target;
    std::string mangled;
};

struct Vow {
    std::string name;
    int line = 0;
    std::string doc;
    std::string type;
    std::optional<std::string> defaultValue;
};

struct Subcontract {
    std::optional<std::string> name;
    int line = 0;
    std::string doc;
    bool isTransactional = false;
    Terms terms;
    std::vector<AttrValue> attrs;
    std::vector<std::string> members;
};

struct Schema {
    std::string name;
    int line = 0;
    std::string doc;
    std::vector<Typed> columns;
};

// The written lines, or the items the synthesized defaults fold over
struct Requirements {
    bool isWritten = false;
    int line = 0;
    std::string fulfill;
    std::string partial;
    std::string breakLine;
    std::vector<std::string> subcontracts;
    std::vector<std::string> items;
};

// One numbered course step: its kind, its operation as written, the
// arms of a select, the calls of a together, and the lane of a fork it
// runs in, none for a step of the course itself
struct Step {
    std::uint32_t number = 0;
    std::string kind;
    std::string text;
    int line = 0;
    std::optional<std::int64_t> withinMilliseconds;
    std::vector<std::string> arms;
    std::vector<std::string> calls;
    std::optional<std::uint32_t> lane;
};

// hasFork says a together in the course holds a branch, the only course
// whose steps name their lanes
struct Course {
    int line = 0;
    std::string doc;
    std::vector<Step> steps;
    bool hasFork = false;
};

struct Amends {
    std::int64_t version = 0;
    int line = 0;
    std::vector<std::string> items;
};

struct Contract {
    std::string name;
    bool isInternal = false;
    int line = 0;
    std::string doc;
    std::int64_t version = 1;
    std::optional<std::int64_t> termMilliseconds;
    std::vector<AttrValue> attrs;
    std::vector<std::string> incorporates;
    std::vector<Vow> vows;
    std::vector<Item> pledges;
    std::vector<Subcontract> subcontracts;
    std::vector<Item> signals;
    std::vector<Item> remedies;
    std::vector<Item> clauses;
    std::vector<Schema> schemas;
    Requirements requirements;
    std::optional<Course> course;
    std::vector<Amends> amends;
    std::string shapeHash;
    std::optional<std::string> courseHash;
    std::string descriptor;
};

struct Record {
    std::string name;
    int line = 0;
    std::string doc;
    std::vector<Typed> fields;
};

struct Variant {
    std::string name;
    std::vector<Typed> fields;
};

struct Sum {
    std::string name;
    int line = 0;
    std::string doc;
    std::vector<Variant> variants;
};

struct Attribute {
    std::string name;
    int line = 0;
    std::string doc;
    std::string type;
    std::string target;
    bool isInternal = false;
};

struct Provisional {
    std::string name;
    int line = 0;
    std::string doc;
    bool isInternal = false;
    std::vector<std::string> clauses;
};

struct Import {
    std::string path;
    std::string file;
};

struct File {
    std::string source;
    std::string intro;
    std::vector<Import> imports;
    std::vector<Record> records;
    std::vector<Sum> sums;
    std::vector<Attribute> attributes;
    std::vector<Provisional> provisionals;
    std::vector<Contract> contracts;
};

/**
 * Checks the program rooted at a file and reads its facts.
 * @params path - the root .geas file
 * @returns {std::expected<File, std::vector<std::string>>} - the facts, or the faults geas
 * check prints for the program, in order
 */
std::expected<File, std::vector<std::string>> documentProgram(std::string_view path);

/**
 * The facts as Markdown, the same bytes for the same facts.
 * @params file - the facts
 * @returns {std::string} - the document, ending in one newline
 */
std::string renderMarkdown(const File& file);

/**
 * The facts as JSON, keys in a fixed order, indented two spaces.
 * @params file - the facts
 * @returns {std::string} - the document, ending in one newline
 */
std::string renderJSON(const File& file);

/**
 * A duration in the literal form the language writes, 1h30m, 250ms, 7d.
 * @params milliseconds - a duration of zero or more
 * @returns {std::string} - the literal
 */
std::string durationText(std::int64_t milliseconds);

}  // namespace geas::doc

namespace geas {

/**
 * The geas doc command.
 * @params args - the arguments after doc
 * @returns {int} - 0 when every file documented, 1 otherwise
 */
int runDoc(std::span<char*> args);

}  // namespace geas
