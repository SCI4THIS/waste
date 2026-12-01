/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "runtime/atomic.hpp"
#include "utilities/copy.hpp"

// HotSpot guarantees element alignment (eight bytes for jlong array elements).
// Atomicity is per element, not for the entire span. Numeric guest addresses
// select the overlap direction without relational comparisons of unrelated
// C++ array pointers. Decrement the count before indexing: count zero never
// creates a pointer before the source/destination object.
template<typename T>
static void conjoint_atomic(const T* from, T* to, size_t count) {
  if (!count || from == to) return;
  if ((uintptr_t)from < (uintptr_t)to) {
    while (count) {
      --count;
      Atomic::store(to + count, Atomic::load(from + count));
    }
  } else {
    for (size_t i = 0; i < count; i++) Atomic::store(to + i, Atomic::load(from + i));
  }
}

extern "C" {
void _Copy_conjoint_jshorts_atomic(const jshort* from, jshort* to, size_t count) {
  conjoint_atomic(from, to, count);
}
void _Copy_conjoint_jints_atomic(const jint* from, jint* to, size_t count) {
  conjoint_atomic(from, to, count);
}
void _Copy_conjoint_jlongs_atomic(const jlong* from, jlong* to, size_t count) {
  conjoint_atomic(from, to, count);
}
void _Copy_arrayof_conjoint_bytes(const HeapWord* from, HeapWord* to, size_t count) {
  conjoint_atomic((const jbyte*)from, (jbyte*)to, count);
}
void _Copy_arrayof_conjoint_jshorts(const HeapWord* from, HeapWord* to, size_t count) {
  conjoint_atomic((const jshort*)from, (jshort*)to, count);
}
void _Copy_arrayof_conjoint_jints(const HeapWord* from, HeapWord* to, size_t count) {
  conjoint_atomic((const jint*)from, (jint*)to, count);
}
void _Copy_arrayof_conjoint_jlongs(const HeapWord* from, HeapWord* to, size_t count) {
  conjoint_atomic((const jlong*)from, (jlong*)to, count);
}
}
