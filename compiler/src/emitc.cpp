// The shared state of the C emitter and its small toolbox, see emitc.hpp
#include "emitc.hpp"
#include "emitunread.hpp"

#include <utility>

#include "emittext.hpp"
#include "strbody.hpp"

namespace geas {

namespace {

constexpr std::string_view indentUnit = "    ";
constexpr int octalDigitBits = 3;
constexpr unsigned octalDigitMask = 7;
constexpr unsigned char firstPrintable = 32;
constexpr unsigned char lastPrintable = 126;

// Appends one byte of a C string literal in a spelling every C compiler
// reads back exactly: printable ASCII as itself, quote, backslash, and
// question mark escaped, and everything else as a three digit octal escape,
// which cannot swallow a digit that follows the way a hex escape can. The
// escaped question mark keeps any run of them from spelling a trigraph
void pushCByte(std::string& out, unsigned char byte) {
    if (byte == '"' || byte == '\\' || byte == '?') {
        out.push_back('\\');
        out.push_back(static_cast<char>(byte));
        return;
    }
    if (byte >= firstPrintable && byte <= lastPrintable) {
        out.push_back(static_cast<char>(byte));
        return;
    }
    out.push_back('\\');
    for (int digit = 2; digit >= 0; --digit) {
        const unsigned value = (byte >> (octalDigitBits * digit)) & octalDigitMask;
        out.push_back(static_cast<char>('0' + value));
    }
}

}  // namespace

std::string contractStem(std::string_view contract) {
    return joined("k", decimal(static_cast<std::int64_t>(contract.size())), "_", contract);
}

std::string clauseFunctionName(std::string_view contract, std::string_view clause) {
    return joined("geas_clause", decimal(static_cast<std::int64_t>(contract.size())), "_",
                  contract, "_", clause);
}

CEmitter::CEmitter(ModuleIR& ir, std::vector<Diagnostic>& diagnostics)
    : lookup_{ir, diagnostics} {}

TyNode CEmitter::nodeOf(TyId type) const {
    return type.isSet() ? types().node(type) : TyNode{};
}

// A fresh thunk local temporary name, t0, t1, and so on
std::string CEmitter::freshName() {
    return joined("t", decimal(nextTemporary_++));
}

// Pushes one line of the current body at the current indent
void CEmitter::line(std::string_view text) {
    for (int i = 0; i < indent_ + 1; ++i) {
        body_.append(indentUnit);
    }
    body_.append(text);
    body_.push_back('\n');
}

// Pushes one line of the finished file, no indent
void CEmitter::top(std::string_view text) {
    out_.append(text);
    out_.push_back('\n');
}

// The C spelling of a local: a frame parameter is its args slot, a vow of
// an amends vows function its vows slot, and every binding the name it was
// given where it was bound
std::string CEmitter::localName(LocalId local) const {
    const LLocal& entry = lowered().local(local);
    if (entry.kind == LLocalKind::Param) {
        return joined("args[", decimal(entry.index), "]");
    }
    if (entry.kind == LLocalKind::VowSlot) {
        return joined("vows[", decimal(entry.index), "]");
    }
    const auto index = static_cast<std::size_t>(local.index);
    return index < localNames_.size() ? localNames_[index] : std::string{"bad"};
}

void CEmitter::bindLocal(LocalId local, std::string name) {
    const auto index = static_cast<std::size_t>(local.index);
    if (localNames_.size() <= index) {
        localNames_.resize(lowered().locals.size());
    }
    localNames_[index] = std::move(name);
}

CValue CEmitter::badValue() const {
    return CValue{"bad", unknown()};
}

// Opens a fresh zeroed GeasValue temporary and returns its name
std::string CEmitter::newValue() {
    std::string value = freshName();
    line(joined("GeasValue ", value, " = {0};"));
    return value;
}

void CEmitter::setTag(std::string_view value, std::string_view tag) {
    line(joined(value, ".ty = ", tag, ";"));
}

// The exit every runtime helper shares: a status that is not GEAS_OK leaves
// the enclosing body with it
void CEmitter::returnUnlessOk(std::string_view status) {
    line(joined("if (", status, " != GEAS_OK) ", failExit(status)));
}

// The statement that leaves the enclosing function on a failed status: a
// thunk or clause returns it, a course records it in its frame and stops
std::string CEmitter::failExit(std::string_view status) const {
    if (course_ != nullptr) {
        return joined("{ f->status = ", status, "; return GEAS_COURSE_STOPPED; }");
    }
    return joined("return ", status, ";");
}

// Lowers a canonical string body to a C string literal and its length
CString CEmitter::cString(std::string_view body) const {
    return cBytes(decodeStringBody(body));
}

// The C string literal of raw bytes and their length
CString CEmitter::cBytes(std::string_view raw) const {
    std::string literal{"\""};
    for (const char byte : raw) {
        pushCByte(literal, static_cast<unsigned char>(byte));
    }
    literal.push_back('"');
    return CString{std::move(literal), static_cast<std::int64_t>(raw.size())};
}

// Starts a fresh thunk, clause, course, or vows function body
void CEmitter::beginBody() {
    body_.clear();
    nextTemporary_ = 0;
    indent_ = 0;
}

// Lands the lowered body in the file with the tail every body shares: a
// Unit body that runs off its end reports Unit, and the checker holds every
// other body to a return on every path, so none of them reaches it. A
// temporary the body never reads is marked on the way, see emitunread.hpp
void CEmitter::endBody() {
    out_.append(markUnreadLocals(body_));
    body_.clear();
    top("    out->ty = GEAS_TY_UNIT;");
    top("    return GEAS_OK;");
    top("}");
    top("");
}

}  // namespace geas
