/* Minimal external JNI DSO acceptance fixture. */
#ifdef WASTE_JNI_DEPENDENT
__attribute__((import_module("java-loader-provider"), import_name("loader_provider_runs")))
extern int loader_provider_runs(void);
__attribute__((import_module("java-loader-provider"), import_name("loader_provider_value")))
extern int loader_provider_value(void);
#ifdef WASTE_JNI_SCOPE
__attribute__((constructor)) static void parent_constructor(void) {
  (void)loader_provider_runs();
  (void)loader_provider_value();
}
#else
static int parent_runs;
__attribute__((constructor)) static void parent_constructor(void) {
  parent_runs++;
  if (loader_provider_runs() != 1 || loader_provider_value() != 73) parent_runs = -100;
}
__attribute__((visibility("default")))
int Java_JavaExternalJniProbe_parentRuns(void *environment, void *klass) {
  return environment && klass ? parent_runs : -1;
}
#endif
#else
#include "external-jni-loader.h"
#endif

#ifndef WASTE_JNI_SCOPE
static unsigned native_parked;
static int native_release;

__attribute__((visibility("default")))
int Java_JavaJniBlockedGcProbe_nativeParked(void *environment, void *klass) {
  return environment && klass ? (int)__atomic_load_n(&native_parked, __ATOMIC_ACQUIRE) : 0;
}

__attribute__((visibility("default")))
void Java_JavaJniBlockedGcProbe_releaseNative(void *environment, void *klass) {
  if (!environment || !klass) return;
  __atomic_store_n(&native_release, 1, __ATOMIC_RELEASE);
  (void)__builtin_wasm_memory_atomic_notify(&native_release, 3);
}

__attribute__((visibility("default")))
int Java_JavaJniBlockedGcProbe_nested(void *environment, void *klass, int worker) {
  if (!environment || !klass) return 0;
  void **f = *(void ***)environment;
  int (*push)(void *, int) = (int (*)(void *, int))f[19];
  void *(*pop)(void *, void *) = (void *(*)(void *, void *))f[20];
  void *(*local)(void *, void *) = (void *(*)(void *, void *))f[25];
  void *(*occurred)(void *) = (void *(*)(void *))f[15];
  void (*clear)(void *) = (void (*)(void *))f[17];
  int (*throw_exception)(void *, void *) = (int (*)(void *, void *))f[13];
  void *(*find)(void *, const char *) = (void *(*)(void *, const char *))f[6];
  unsigned char (*instance)(void *, void *, void *) =
      (unsigned char (*)(void *, void *, void *))f[32];
  unsigned char (*same)(void *, void *, void *) = (unsigned char (*)(void *, void *, void *))f[24];
  void *(*method)(void *, void *, const char *, const char *) =
      (void *(*)(void *, void *, const char *, const char *))f[113];
  void (*call)(void *, void *, void *, const void *) =
      (void (*)(void *, void *, void *, const void *))f[143];
  unsigned char (*exception)(void *) = (unsigned char (*)(void *))f[228];
  if (push(environment, 64)) return 0;
  void *retained_class = local(environment, klass);
  void *parked = method(environment, klass, "handlesParked", "(I)V");
  union { long long alignment; int integer; } argument = {0};
  argument.integer = worker;
  if (retained_class && parked && !exception(environment)) call(environment, klass, parked, &argument);
  if (exception(environment) && worker > 0) {
    void *error = occurred(environment);
    clear(environment);
    void *expected = find(environment, "java/lang/IllegalStateException");
    if (!error || !expected || exception(environment) || !instance(environment, error, expected)) {
      pop(environment, 0);
      return 0;
    }
    if (worker == 2) {
      /* Preserve the original throwable through native cleanup and return. */
      (void)throw_exception(environment, error);
      pop(environment, 0);
      return 0;
    }
  }
  int result = !exception(environment) && retained_class && same(environment, retained_class, klass) ? worker + 1 : 0;
  pop(environment, 0);
  return result;
}

/* JNI slots are from the pinned JNINativeInterface_ (four reserved entries). */
__attribute__((visibility("default")))
int Java_JavaJniBlockedGcProbe_handles(void *environment, void *klass, int worker) {
  if (!environment || !klass || worker < 0 || worker >= 3) return 0;
  void **f = *(void ***)environment;
  int (*push)(void *, int) = (int (*)(void *, int))f[19];
  void *(*pop)(void *, void *) = (void *(*)(void *, void *))f[20];
  void *(*global)(void *, void *) = (void *(*)(void *, void *))f[21];
  void (*delete_global)(void *, void *) = (void (*)(void *, void *))f[22];
  void (*delete_local)(void *, void *) = (void (*)(void *, void *))f[23];
  unsigned char (*same)(void *, void *, void *) = (unsigned char (*)(void *, void *, void *))f[24];
  void *(*local)(void *, void *) = (void *(*)(void *, void *))f[25];
  void *(*find)(void *, const char *) = (void *(*)(void *, const char *))f[6];
  void *(*method)(void *, void *, const char *, const char *) =
      (void *(*)(void *, void *, const char *, const char *))f[113];
  void (*call)(void *, void *, void *, const void *) =
      (void (*)(void *, void *, void *, const void *))f[143];
  void *(*objects)(void *, int, void *, void *) = (void *(*)(void *, int, void *, void *))f[172];
  void (*set_object)(void *, void *, int, void *) = (void (*)(void *, void *, int, void *))f[174];
  void *(*bytes)(void *, int) = (void *(*)(void *, int))f[176];
  void (*get)(void *, void *, int, int, signed char *) =
      (void (*)(void *, void *, int, int, signed char *))f[200];
  void (*set)(void *, void *, int, int, const signed char *) =
      (void (*)(void *, void *, int, int, const signed char *))f[208];
  void *(*weak)(void *, void *) = (void *(*)(void *, void *))f[226];
  void (*delete_weak)(void *, void *) = (void (*)(void *, void *))f[227];
  unsigned char (*exception)(void *) = (unsigned char (*)(void *))f[228];
  void *refs[192] = {0};
  int result = 0;
  if (push(environment, 512)) return 0;
  void *object_class = find(environment, "java/lang/Object");
  void *published = object_class ? objects(environment, 192, object_class, 0) : 0;
  void *entered = method(environment, klass, "handlesEntered", "(I[Ljava/lang/Object;)V");
  if (!published || !entered || exception(environment)) goto done;
  for (int i = 0; i < 192; i++) {
    void *array = bytes(environment, 8192);
    if (!array) goto done;
    signed char mark = (signed char)(1 + (i + worker) % 120);
    set(environment, array, 0, 1, &mark);
    set(environment, array, 8191, 1, &mark);
    set_object(environment, published, i, array);
    if (i % 3 == 0) {
      refs[i] = local(environment, array);
      /* Keep enough live local handles to span several JNIHandleBlocks. */
      if (!local(environment, array) || !local(environment, array)) goto done;
    } else refs[i] = i % 3 == 1 ? global(environment, array) : weak(environment, array);
    delete_local(environment, array);
    if (!refs[i] || exception(environment)) goto done;
  }
  /* Verify promotion through a nested local frame before entering Java. */
  if (push(environment, 32)) goto done;
  void *promoted = local(environment, refs[0]);
  promoted = pop(environment, promoted);
  if (!promoted || !same(environment, promoted, refs[0])) goto done;
  union { long long alignment; int integer; void *object; } arguments[2] = {{0}, {0}};
  arguments[0].integer = worker; arguments[1].object = published;
  call(environment, klass, entered, arguments);
  if (exception(environment)) goto done;
  __atomic_fetch_or(&native_parked, 1u << worker, __ATOMIC_RELEASE);
  while (!__atomic_load_n(&native_release, __ATOMIC_ACQUIRE))
    (void)__builtin_wasm_memory_atomic_wait32(&native_release, 0, 30000000000LL);
  for (int i = 0; i < 192; i++) {
    if (i % 3 == 2) {
      if (!same(environment, refs[i], 0)) goto done;
    } else {
      signed char first = 0, last = 0, mark = (signed char)(1 + (i + worker) % 120);
      get(environment, refs[i], 0, 1, &first);
      get(environment, refs[i], 8191, 1, &last);
      if (exception(environment) || first != mark || last != mark) goto done;
    }
  }
  result = 192;
done:
  for (int i = 0; i < 192; i++) if (refs[i]) {
    if (i % 3 == 1) delete_global(environment, refs[i]);
    else if (i % 3 == 2) delete_weak(environment, refs[i]);
  }
  pop(environment, 0);
  return result;
}

__attribute__((visibility("default")))
int Java_JavaExternalJniProbe_constructorRuns(void *environment, void *klass) {
#ifdef WASTE_JNI_DEPENDENT
  return environment && klass ? loader_provider_runs() : -1;
#else
  return environment && klass && constructor_completed ? constructor_runs : -1;
#endif
}

__attribute__((visibility("default")))
int Java_JavaExternalJniProbe_value(void *environment, void *klass) {
#ifdef WASTE_JNI_DEPENDENT
  return environment && klass ? loader_provider_value() : 0;
#else
  return environment != 0 && klass != 0 ? 73 : 0;
#endif
}

__attribute__((visibility("default")))
int Java_JavaJniBlockedGcProbe_hold(void *environment, void *klass,
                                     void *local_value, void *global_value) {
  typedef void *(*new_global_ref_fn)(void *, void *);
  typedef void (*delete_global_ref_fn)(void *, void *);
  typedef void (*delete_local_ref_fn)(void *, void *);
  typedef int (*get_array_length_fn)(void *, void *);
  typedef void *(*get_static_method_id_fn)(void *, void *, const char *, const char *);
  typedef void (*call_static_void_method_a_fn)(void *, void *, void *, const void *);
  int wait_word = 0;
  if (environment == 0 || klass == 0 || local_value == 0 || global_value == 0) return 0;
  void **functions = *(void ***)environment;
  /* JNI 21 slots: refs=21/22/23, GetStaticMethodID=113,
     CallStaticVoidMethodA=143, GetArrayLength=171. */
  new_global_ref_fn new_global_ref = (new_global_ref_fn)functions[21];
  delete_global_ref_fn delete_global_ref = (delete_global_ref_fn)functions[22];
  delete_local_ref_fn delete_local_ref = (delete_local_ref_fn)functions[23];
  get_array_length_fn get_array_length = (get_array_length_fn)functions[171];
  get_static_method_id_fn get_static_method_id =
      (get_static_method_id_fn)functions[113];
  call_static_void_method_a_fn call_static_void_method_a =
      (call_static_void_method_a_fn)functions[143];

  void *global_reference = new_global_ref(environment, global_value);
  if (global_reference == 0) return 0;
  delete_local_ref(environment, global_value);
  void *entered = get_static_method_id(environment, klass, "entered", "()V");
  if (entered == 0) {
    delete_global_ref(environment, global_reference);
    return 0;
  }
  call_static_void_method_a(environment, klass, entered, 0);
  /* Keep the external native frame parked while its peer forces collection. */
  (void)__builtin_wasm_memory_atomic_wait32(&wait_word, 0, 30000000000LL);
  int local_length = get_array_length(environment, local_value);
  int global_length = get_array_length(environment, global_reference);
  delete_global_ref(environment, global_reference);
  return local_length == global_length ? local_length : 0;
}
#endif
