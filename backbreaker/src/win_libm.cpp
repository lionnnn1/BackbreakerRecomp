// Windows only: the C runtime has no roundevenf. Without SSE4.1 (x86-64 baseline build) the compiler
// turns the PowerPC round-to-nearest-even instruction into a call to it. nearbyintf uses the current
// rounding mode, which is round-to-nearest-even by default, so it gives the same result.
#if defined(_WIN32)
#include <math.h>
extern "C" float roundevenf(float x) { return nearbyintf(x); }
#endif
