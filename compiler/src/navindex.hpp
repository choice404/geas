// The name index the language server navigates by. It is built from a
// loaded program and, when the program got that far, the checker's side
// tables: every declaration with the span of its name, the line a hover
// shows for it, and the comment above it, and every use of a name with the
// declaration or builtin word it lands on. The compiler never builds one;
// only geas lsp does, so check and emit run exactly as before.
//
// Spans are program wide, the way the loader lays the files out, so a use in
// one file can land on a declaration in another. A program whose parse
// faulted still indexes whatever its recovered tree holds, and one the
// checker never reached indexes everything that needs no type, which leaves
// a member read off a value of unknown type unresolved
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "checked.hpp"
#include "loader.hpp"
#include "types.hpp"

namespace geas::nav {

enum class DeclKind {
    Record,
    Sum,
    Variant,
    Field,
    Provisional,
    ProvisionalClause,
    Contract,
    Attribute,
    Vow,
    Pledge,
    Clause,
    Subcontract,
    Signal,
    Remedy,
    Schema,
    Column,
    Param,
    Local,
    File,
};

// One declaration: the span of its name, the line its hover shows, a line
// placing it in its owner, the comment written right above it, and the
// declaration it sits in: a field's record or schema, a variant's sum, a
// member's contract or subcontract, a subcontract's contract, a parameter's
// callable, -1 for a top level declaration or a local
struct Decl {
    DeclKind kind;
    std::string name;
    std::int64_t lo;
    std::int64_t hi;
    std::string signature;
    std::string detail;
    std::string doc;
    std::vector<int> params;
    int owner = -1;
};

// One use of a name over the span of its token, landing on a declaration of
// the index or on a builtin word, or on neither when it stayed unresolved
struct Use {
    std::int64_t lo;
    std::int64_t hi;
    int decl = -1;
    std::string builtin;
};

// What the language server reads: the declarations, every use sorted by
// span with a declaration's own name among them
struct Index {
    std::vector<Decl> decls;
    std::vector<Use> uses;

    /**
     * The use whose token holds an offset, the token ending there when no
     * token starts at it.
     * @params offset - a program wide byte offset
     * @returns {const Use*} - the use, null when no indexed token is there
     */
    const Use* at(std::int64_t offset) const;
};

// What the checker left behind, when it ran
struct Typing {
    const CheckTables* tables = nullptr;
    const TypeArena* types = nullptr;
};

/**
 * Builds the index of a loaded program.
 * @params program - the program, ok or not, typing - the checker's tables, or none
 * @returns {Index} - the declarations and the uses
 */
Index buildIndex(const Program& program, Typing typing);

}  // namespace geas::nav
