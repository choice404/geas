// The places the flow meets the park row and the handoff. Each is called
// where the C runtime writes an autopark row or carries a release, and does
// nothing until the park row, autopark, and release arrive with the handoff
#include "core.hpp"

namespace geas::rt {

// TODO: an armed autopark marks the instance dirty here
void autoparkMark(GeasContract*) {}

// TODO: an armed autopark writes its row here, a failed write reported by
// the flush itself
void autoparkFlush(GeasContract*) {}

// TODO: an armed autopark writes the Broken row a break leaves behind here,
// while the heap it reads still stands
void breakLastRow(GeasContract*) {}

// TODO: a release a body, a delivery, or a pass left pending reclaims the
// heap here with no remedy and no state change
void releaseCarry(GeasContract*) {}

}  // namespace geas::rt
