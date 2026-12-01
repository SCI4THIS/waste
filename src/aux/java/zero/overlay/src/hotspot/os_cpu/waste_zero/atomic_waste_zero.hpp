/*
 * Copyright (c) 2003, 2023, Oracle and/or its affiliates. All rights reserved.
 * Copyright 2007, 2008, 2011, 2015, Red Hat, Inc.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.
 *
 * This code is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * version 2 for more details (a copy is included in the LICENSE file that
 * accompanied this code).
 *
 * You should have received a copy of the GNU General Public License version
 * 2 along with this work; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
 * or visit www.oracle.com if you need additional information or have any
 * questions.
 *
 */

#ifndef OS_CPU_WASTE_ZERO_ATOMIC_WASTE_ZERO_HPP
#define OS_CPU_WASTE_ZERO_ATOMIC_WASTE_ZERO_HPP

#include "orderAccess_waste_zero.hpp"

// The single-worker WASTE profile implements every order as SC Wasm atomics.
// Use builtin fetch-add directly: subtracting from a signed wrapped result in
// ordinary C++ arithmetic would introduce undefined overflow.
template<size_t byte_size>
struct Atomic::PlatformAdd {
  template<typename D, typename I>
  D add_then_fetch(D volatile* dest, I value, atomic_memory_order) const {
    STATIC_ASSERT(byte_size == sizeof(D));
    STATIC_ASSERT(byte_size == sizeof(I));
    STATIC_ASSERT(byte_size == 1 || byte_size == 2 || byte_size == 4 || byte_size == 8);
    return __atomic_add_fetch(dest, value, __ATOMIC_SEQ_CST);
  }
  template<typename D, typename I>
  D fetch_then_add(D volatile* dest, I value, atomic_memory_order) const {
    STATIC_ASSERT(byte_size == sizeof(D));
    STATIC_ASSERT(byte_size == sizeof(I));
    STATIC_ASSERT(byte_size == 1 || byte_size == 2 || byte_size == 4 || byte_size == 8);
    return __atomic_fetch_add(dest, value, __ATOMIC_SEQ_CST);
  }
};

template<size_t byte_size>
template<typename T>
inline T Atomic::PlatformCmpxchg<byte_size>::operator()(T volatile* dest,
    T compare, T value, atomic_memory_order) const {
  STATIC_ASSERT(byte_size == sizeof(T));
  STATIC_ASSERT(byte_size == 1 || byte_size == 2 || byte_size == 4 || byte_size == 8);
  __atomic_compare_exchange(dest, &compare, &value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
  return compare;
}

template<size_t byte_size>
template<typename T>
inline T Atomic::PlatformXchg<byte_size>::operator()(T volatile* dest,
    T value, atomic_memory_order) const {
  STATIC_ASSERT(byte_size == sizeof(T));
  STATIC_ASSERT(byte_size == 1 || byte_size == 2 || byte_size == 4 || byte_size == 8);
  T result;
  __atomic_exchange(dest, &value, &result, __ATOMIC_SEQ_CST);
  return result;
}

// Replace HotSpot's default plain volatile accesses at every supported width.
#define WASTE_ATOMIC_ACCESS(width) \
  template<> struct Atomic::PlatformLoad<width> { \
    template<typename T> T operator()(T const volatile* source) const { \
      STATIC_ASSERT(width == sizeof(T)); \
      T result; \
      __atomic_load(source, &result, __ATOMIC_SEQ_CST); \
      return result; \
    } \
  }; \
  template<> struct Atomic::PlatformStore<width> { \
    template<typename T> void operator()(T volatile* dest, T value) const { \
      STATIC_ASSERT(width == sizeof(T)); \
      __atomic_store(dest, &value, __ATOMIC_SEQ_CST); \
    } \
  };

WASTE_ATOMIC_ACCESS(1)
WASTE_ATOMIC_ACCESS(2)
WASTE_ATOMIC_ACCESS(4)
WASTE_ATOMIC_ACCESS(8)
#undef WASTE_ATOMIC_ACCESS

inline void atomic_copy64(const volatile void* source, volatile void* dest) {
  uint64_t value;
  __atomic_load(static_cast<const volatile uint64_t*>(source), &value, __ATOMIC_SEQ_CST);
  __atomic_store(static_cast<volatile uint64_t*>(dest), &value, __ATOMIC_SEQ_CST);
}

#endif // OS_CPU_WASTE_ZERO_ATOMIC_WASTE_ZERO_HPP
