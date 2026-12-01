/*
 * Copyright (c) 1999, 2022, Oracle and/or its affiliates. All rights reserved.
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

#ifndef OS_WASTE_OS_WASTE_INLINE_HPP
#define OS_WASTE_OS_WASTE_INLINE_HPP

#include "runtime/os.hpp"
#include "os_posix.inline.hpp"

// Guest address zero is ordinary linear memory. Zero must do explicit Java
// null checks instead of expecting the engine to fabricate a native SIGSEGV.
inline bool os::zero_page_read_protected() { return false; }

// Engine C-stack guards remain enforced. They are process faults, not JVM
// yellow/red pages with a native signal context to recover into Java code.
// Zero's Java stack limit checks must report Java stack overflow explicitly.
inline bool os::uses_stack_guard_pages() { return false; }
inline bool os::must_commit_stack_guard_pages() { return false; }

// The engine's admitted C-stack arena is already committed in full.
inline void os::map_stack_shadow_pages(address) { }

// There is no native malloc/RSS trimming capability in the guest provider.
inline bool os::can_trim_native_heap() { return false; }
inline bool os::trim_native_heap(os::size_change_t*) { return false; }

#endif // OS_WASTE_OS_WASTE_INLINE_HPP
