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

#ifndef OS_WASTE_OSTHREAD_WASTE_HPP
#define OS_WASTE_OSTHREAD_WASTE_HPP

 private:
  typedef uint64_t thread_id_t;
  int _thread_type;
  pthread_t _pthread_id;
  sigset_t _caller_sigmask;
  Monitor* _startThread_lock;

 public:
  int thread_type() const { return _thread_type; }
  void set_thread_type(int type) { _thread_type = type; }
  pthread_t pthread_id() const { return _pthread_id; }
  void set_pthread_id(pthread_t id) { _pthread_id = id; }
  sigset_t caller_sigmask() const { return _caller_sigmask; }
  void set_caller_sigmask(sigset_t mask) { _caller_sigmask = mask; }
  Monitor* startThread_lock() const { return _startThread_lock; }
#ifndef PRODUCT
  uint64_t thread_identifier() const { return _pthread_id; }
#endif

  // WASTE retains explicit Zero frames. There is no native signal context,
  // alternate signal stack or signal-based thread-suspension record here.
 private:
  void pd_initialize();
  void pd_destroy();

#endif // OS_WASTE_OSTHREAD_WASTE_HPP
