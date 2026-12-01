#ifndef WASTE_SCALAR_CALL_H
#define WASTE_SCALAR_CALL_H
#include <waste/abi/scalar-call.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Invoke a process-owned table entry with the exact scalar Wasm type. Returns
 * zero or negative errno, without changing errno. The request and arguments
 * are copied once; their storage may change while the target is suspended.
 * Result storage must be writable at entry and completion. Removing/replacing
 * its mapping causes EFAULT even if that address is reused. Traps/nonlocal
 * process transitions propagate through the ordinary engine call path. */
int waste_call_scalar(uint32_t, const waste_scalar_request *);
#ifdef __cplusplus
}
#endif
#endif
