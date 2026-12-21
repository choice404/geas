// The wire surface of geas_wire.h
#include <cstring>

#include "status.hpp"
#include "wire.hpp"

using namespace geas::rt;

GEAS_EXPORT GeasStatus geas_wire_frame_write(uint32_t kind, uint64_t request_id,
                                             uint32_t payload_len, uint8_t* out) {
    if (!out) return GEAS_ERR_TYPE;
    return toC(wireFrameWrite(kind, request_id, payload_len, out));
}

GEAS_EXPORT GeasStatus geas_wire_frame_read(const uint8_t* in, GeasWireFrame* out) {
    if (!in || !out) return GEAS_ERR_TYPE;
    return toC(wireFrameRead(in, out));
}

// A value past the node budget reports need 0, since no buffer would do
GEAS_EXPORT GeasStatus geas_wire_encode_value(const GeasValue* v, uint8_t* buf, size_t cap,
                                              size_t* need) {
    if (!v || !need) return GEAS_ERR_TYPE;
    WireWriter writer;
    size_t total = 0;
    Status st = writer.size(*v, &total);
    if (st == Status::OOM && writer.isPastNodes()) *need = 0;
    if (st != Status::Ok) return toC(st);
    *need = total;
    if (!buf || cap < total) return GEAS_ERR_OOM;
    WireWriter::write(*v, buf);
    return GEAS_OK;
}

// A decode that fails leaves out all zero
GEAS_EXPORT GeasStatus geas_wire_decode_value(GeasContract* owner, const uint8_t* buf, size_t len,
                                              GeasValue* out, size_t* consumed) {
    if (consumed) *consumed = 0;
    if (!owner || !out) return GEAS_ERR_TYPE;
    if (!buf && len) return GEAS_ERR_TYPE;
    WireReader reader(owner, buf, len);
    Status st = reader.read(*out);
    if (st != Status::Ok) {
        memset(out, 0, sizeof(*out));
        return toC(st);
    }
    if (consumed) *consumed = len - reader.left();
    return GEAS_OK;
}
