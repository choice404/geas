// The value surface: everything that builds, reads, compares, copies, or
// renders a GeasValue. A builder allocates on an instance heap through
// instanceBytes and assumes non null arguments, the shims in abi_values.cpp
// having checked them in the C runtime's order. The limits are the frozen
// ones of geas_abi.h plus the two the copy and the arrays hold
#pragma once

#include <geas/geas.h>

#include <cstddef>
#include <cstdint>

#include "status.hpp"

namespace geas::rt {

// The deepest nesting a deep copy and an equality follow, far above
// GEAS_VALUE_MAX_DEPTH since compiled code copies values that never cross
inline constexpr uint32_t copyMaxDepth = 4096;

// The most GeasValue slots one array may hold, so its byte size never
// overflows
inline constexpr uint64_t valuesMaxCount = (static_cast<uint64_t>(SIZE_MAX) - 64) / sizeof(GeasValue);

// The bytes one block may hold past its header
inline constexpr uint64_t blockMaxBytes = SIZE_MAX - sizeof(void*);

// The tags a value that crosses may carry, and the keyable scalars
bool tagCrosses(uint32_t ty);
bool tagKeyable(uint32_t ty);

// Strict UTF-8: no overlong form, no surrogate, nothing past U+10FFFF, no
// sequence cut short
bool utf8Valid(const uint8_t* ptr, uint64_t len);

// Whether the npairs keys of a map's interleaved slots are distinct. Type on
// a repeated key, OOM when the sort scratch cannot be had
Status mapKeysDistinct(const GeasValue* data, uint64_t npairs);

// ---- builders on an instance heap ----

GeasValue* instanceBox(GeasContract* c);
GeasValue stringCopy(GeasContract* c, const uint8_t* utf8, uint64_t len);
Status stringCopyInto(GeasContract* c, const uint8_t* utf8, uint64_t len, GeasValue& out);
Status stringConcat(GeasContract* c, const GeasValue& a, const GeasValue& b, GeasValue& out);
bool stringEq(const GeasValue& a, const GeasValue& b);

GeasValue bytesCopy(GeasContract* c, const uint8_t* ptr, uint64_t len);
Status bytesCopyInto(GeasContract* c, const uint8_t* ptr, uint64_t len, GeasValue& out);
Status bytesConcat(GeasContract* c, const GeasValue* a, const GeasValue* b, GeasValue& out);
Status bytesFrom(GeasContract* c, const GeasValue& value, GeasValue& out);
Status bytesText(GeasContract* c, const GeasValue* value, GeasValue& out);
Status bytesList(GeasContract* c, const GeasValue* value, GeasValue& out);

Status listNew(GeasContract* c, uint32_t elemTy, uint64_t cap, GeasValue& out);
Status listPush(GeasContract* c, GeasValue& list, const GeasValue& elem);
const GeasValue* listGet(const GeasValue& v, uint64_t idx);
Status listSet(GeasValue& list, uint64_t idx, const GeasValue& elem);

GeasValue mapNew(uint32_t keyTy);
Status mapSet(GeasContract* c, GeasValue& m, const GeasValue& k, const GeasValue& v);
bool mapGet(const GeasValue& m, const GeasValue& k, const GeasValue** out);

Status tupleNew(GeasContract* c, uint64_t count, GeasValue& out);

// ---- the deep operations ----

bool valueEq(const GeasValue* a, const GeasValue* b);
Status deepCopy(GeasContract* c, const GeasValue& src, GeasValue& dst);
Status valueRender(const GeasValue& v, char* buf, size_t cap, size_t* need);

}  // namespace geas::rt
