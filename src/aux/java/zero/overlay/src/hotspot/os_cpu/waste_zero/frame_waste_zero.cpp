/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "runtime/frame.inline.hpp"
#include "runtime/javaCalls.hpp"
#include "runtime/os.hpp"
#include "utilities/ostream.hpp"

// The evaluator has explicit guest frames, but it does not expose a native
// signal context or native return PCs to guest code. This frame provides the
// sampled guest stack pointer for VM error diagnostics and has no walkable PC.
frame os::current_frame() {
  frame result;
  result.set_sp((intptr_t*)current_stack_pointer());
  return result;
}

frame os::get_sender_for_C_frame(frame*) { return frame(); }

address os::fetch_frame_from_context(const void*, intptr_t** sp, intptr_t** fp) {
  if (sp) *sp = nullptr;
  if (fp) *fp = nullptr;
  return nullptr;
}

frame os::fetch_frame_from_context(const void*) { return frame(); }

void os::print_context(outputStream* stream, const void*) {
  stream->print_cr("WASTE native context unavailable");
}

void os::print_register_info(outputStream* stream, const void*, int&) {
  stream->print_cr("WASTE native register information unavailable");
}

void os::os_exception_wrapper(java_call_t function, JavaValue* value,
    const methodHandle& method, JavaCallArguments* args, JavaThread* thread) {
  function(value, method, args, thread);
}
