#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wignored-qualifiers"
#pragma clang diagnostic ignored "-Wsometimes-uninitialized"
#pragma clang diagnostic ignored "-Wunused-private-field"
#include "runtime/frame.inline.hpp"
#include "runtime/os.hpp"
#include <stdint.h>
#include <unistd.h>
#include <waste/thread.h>
int main() {
  waste_thread_info info;
  uint32_t r[9];
  r[0] = waste_get_thread_info(0, &info);
  frame current = os::current_frame();
  r[1] = current.pc() == nullptr;
  r[2] = uintptr_t(current.sp()) >= uintptr_t(info.stack_low) && uintptr_t(current.sp()) < uintptr_t(info.stack_high);
  intptr_t *sp = (intptr_t*)1, *fp = (intptr_t*)1;
  r[3] = os::fetch_frame_from_context((void*)1, &sp, &fp) == nullptr;
  r[4] = sp == nullptr; r[5] = fp == nullptr;
  frame unknown = os::fetch_frame_from_context((void*)1);
  r[6] = unknown.pc() == nullptr && unknown.sp() == nullptr;
  frame sender = os::get_sender_for_C_frame(&current);
  r[7] = sender.pc() == nullptr && sender.sp() == nullptr;
  r[8] = os::fetch_frame_from_context(nullptr, nullptr, nullptr) == nullptr;
  return write(1, r, sizeof(r)) == sizeof(r) ? 0 : 1;
}
