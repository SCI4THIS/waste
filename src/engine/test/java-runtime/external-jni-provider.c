/* A separate imported DSO must finish initialization before its JNI parent. */
#include "external-jni-loader.h"
__attribute__((visibility("default")))
int loader_provider_runs(void) { return constructor_completed ? constructor_runs : -1; }
__attribute__((visibility("default")))
int loader_provider_value(void) { return constructor_completed ? 73 : 0; }

/* A JNI method may live only in an automatically loaded dependency. */
__attribute__((visibility("default")))
int Java_JavaExternalJniProbe_value(void *environment, void *klass) {
  return environment && klass ? loader_provider_value() : 0;
}
__attribute__((visibility("default")))
int Java_JavaExternalJniProbe_constructorRuns(void *environment, void *klass) {
  return environment && klass ? loader_provider_runs() : -1;
}
