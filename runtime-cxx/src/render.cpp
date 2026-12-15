// The debug renderer, the text a standalone executable prints for a Main.run
// Err. A counting sink runs the render once with no buffer to size the text
// and once more to write it, so a cap too small writes nothing, the size
// protocol geas_iname_dump keeps. Recursion is cut with "..." past a fixed
// depth, and an arm with a length and no data renders as <?>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "values.hpp"

namespace geas::rt {

namespace {

// The bytes of a Bytes value shown before the count
constexpr uint64_t renderBytes = 32;
constexpr unsigned renderDepth = 8;

class RenderSink {
public:
    RenderSink(char* buf, size_t cap) : buf_(buf), cap_(cap) {}

    void put(const char* bytes, size_t n) {
        if (buf_ && pos_ < cap_) {
            size_t room = cap_ - pos_;
            memcpy(buf_ + pos_, bytes, n < room ? n : room);
        }
        pos_ += n;
    }

    void str(const char* z) { put(z, strlen(z)); }

    __attribute__((format(printf, 2, 3))) void fmt(const char* format, ...) {
        char tmp[64];
        va_list ap;
        va_start(ap, format);
        int n = vsnprintf(tmp, sizeof tmp, format, ap);
        va_end(ap);
        if (n > 0) put(tmp, static_cast<size_t>(n));
    }

    size_t pos() const { return pos_; }

    void value(const GeasValue& v, unsigned depth);

private:
    void text(const GeasString& s);
    void bytes(const GeasString& b);
    void elems(const GeasValue& v, unsigned depth, const char* open, const char* close);
    void map(const GeasValue& v, unsigned depth);
    void boxed(const GeasValue& v, unsigned depth, const char* name);

    char* buf_;
    size_t cap_;
    size_t pos_ = 0;
};

bool armMissing(const void* data, uint64_t len) {
    return len != 0 && data == nullptr;
}

// Quote and backslash escaped, control bytes as \xNN, UTF-8 passing through
void RenderSink::text(const GeasString& s) {
    if (armMissing(s.ptr, s.len)) return str("<?>");
    put("\"", 1);
    for (uint64_t i = 0; i < s.len; i++) {
        uint8_t b = s.ptr[i];
        if (b == '"') put("\\\"", 2);
        else if (b == '\\') put("\\\\", 2);
        else if (b < 0x20 || b == 0x7f) fmt("\\x%02x", static_cast<unsigned>(b));
        else put(reinterpret_cast<const char*>(&s.ptr[i]), 1);
    }
    put("\"", 1);
}

// Hex with a bounded prefix and the full byte count
void RenderSink::bytes(const GeasString& b) {
    if (armMissing(b.ptr, b.len)) return str("<?>");
    str("Bytes(");
    uint64_t count = b.len < renderBytes ? b.len : renderBytes;
    for (uint64_t i = 0; i < count; i++) fmt("%02x", static_cast<unsigned>(b.ptr[i]));
    if (count < b.len) str("...");
    fmt("; %llu bytes)", static_cast<unsigned long long>(b.len));
}

void RenderSink::elems(const GeasValue& v, unsigned depth, const char* open, const char* close) {
    const auto* xs = static_cast<const GeasValue*>(v.as.list.data);
    if (armMissing(xs, v.as.list.len)) return str("<?>");
    str(open);
    for (uint64_t i = 0; i < v.as.list.len; i++) {
        if (i) str(", ");
        value(xs[i], depth + 1);
    }
    str(close);
}

// {k: v, ...} pairs in insertion order, the only order a map has
void RenderSink::map(const GeasValue& v, unsigned depth) {
    const auto* xs = static_cast<const GeasValue*>(v.as.list.data);
    if (armMissing(xs, v.as.list.len)) return str("<?>");
    put("{", 1);
    for (uint64_t i = 0; i + 1 < v.as.list.len; i += 2) {
        if (i) str(", ");
        value(xs[i], depth + 1);
        str(": ");
        value(xs[i + 1], depth + 1);
    }
    put("}", 1);
}

void RenderSink::boxed(const GeasValue& v, unsigned depth, const char* name) {
    str(name);
    put("(", 1);
    if (v.as.box) value(*static_cast<const GeasValue*>(v.as.box), depth + 1);
    else put("?", 1);
    put(")", 1);
}

void RenderSink::value(const GeasValue& v, unsigned depth) {
    if (depth > renderDepth) return str("...");
    switch (v.ty) {
    case GEAS_TY_UNIT: return str("()");
    case GEAS_TY_INT: return fmt("%lld", static_cast<long long>(v.as.i));
    case GEAS_TY_UINT: return fmt("%llu", static_cast<unsigned long long>(v.as.u));
    case GEAS_TY_FLOAT: return fmt("%g", v.as.f);
    case GEAS_TY_BOOL: return str(v.as.b ? "true" : "false");
    case GEAS_TY_BYTE: return fmt("%u", static_cast<unsigned>(v.as.b));
    case GEAS_TY_CHAR: return fmt("U+%04X", static_cast<unsigned>(v.as.ch));
    case GEAS_TY_BYTES: return bytes(v.as.s);
    case GEAS_TY_STRING: return text(v.as.s);
    case GEAS_TY_LIST: return elems(v, depth, "[", "]");
    case GEAS_TY_TUPLE: return elems(v, depth, "(", ")");
    case GEAS_TY_RECORD: return elems(v, depth, "{", "}");
    case GEAS_TY_SUM:
        fmt("#%u", static_cast<unsigned>(v.tag));
        if (v.as.list.len) elems(v, depth, "(", ")");
        return;
    case GEAS_TY_OPTION:
        if (v.tag == 0) return str("None");
        return boxed(v, depth, "Some");
    case GEAS_TY_RESULT: return boxed(v, depth, v.tag == 0 ? "Ok" : "Err");
    case GEAS_TY_MAP: return map(v, depth);
    case GEAS_TY_PLEDGE_REF: return str("<pledge>");
    case GEAS_TY_INSTANCE: return str("<instance>");
    default: return str("<?>");
    }
}

}  // namespace

Status valueRender(const GeasValue& v, char* buf, size_t cap, size_t* need) {
    if (!buf) cap = 0;
    RenderSink sizing(nullptr, 0);
    sizing.value(v, 0);
    *need = sizing.pos() + 1;
    if (cap < *need) return Status::OOM;
    RenderSink writing(buf, cap);
    writing.value(v, 0);
    buf[writing.pos()] = '\0';
    return Status::Ok;
}

}  // namespace geas::rt
