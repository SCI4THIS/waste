/*
 * Copyright (c) 2003, 2020, Oracle and/or its affiliates. All rights reserved.
 * Copyright 2007, 2008, 2009 Red Hat, Inc.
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

#ifndef OS_CPU_WASTE_ZERO_ORDERACCESS_WASTE_ZERO_HPP
#define OS_CPU_WASTE_ZERO_ORDERACCESS_WASTE_ZERO_HPP

// Wasm provides a sequentially consistent fence. Keep every HotSpot ordering
// operation on that instruction; no native CPU or host memory barriers apply.
#define LIGHT_MEM_BARRIER __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define FULL_MEM_BARRIER __atomic_thread_fence(__ATOMIC_SEQ_CST)

inline void OrderAccess::loadload() { FULL_MEM_BARRIER; }
inline void OrderAccess::storestore() { FULL_MEM_BARRIER; }
inline void OrderAccess::loadstore() { FULL_MEM_BARRIER; }
inline void OrderAccess::storeload() { FULL_MEM_BARRIER; }
inline void OrderAccess::acquire() { FULL_MEM_BARRIER; }
inline void OrderAccess::release() { FULL_MEM_BARRIER; }
inline void OrderAccess::fence() { FULL_MEM_BARRIER; }
inline void OrderAccess::cross_modify_fence_impl() { FULL_MEM_BARRIER; }

#endif // OS_CPU_WASTE_ZERO_ORDERACCESS_WASTE_ZERO_HPP
