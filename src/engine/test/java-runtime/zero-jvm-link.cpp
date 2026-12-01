// Link the actual VM entry and shutdown graph. This is a porting probe, not the
// Java command: the matching runtime image and normal launcher remain required.
#include "jni.h"

int main(int, char**) {
  JavaVM* vm = nullptr;
  JNIEnv* env = nullptr;
  JavaVMOption options[2] = {};
  options[0].optionString = const_cast<char*>("-Xint");
  options[1].optionString = const_cast<char*>("-Xmx16m");
  JavaVMInitArgs arguments = {};
  arguments.version = JNI_VERSION_1_8;
  arguments.nOptions = 2;
  arguments.options = options;
  arguments.ignoreUnrecognized = JNI_FALSE;
  jint status = JNI_CreateJavaVM(&vm, reinterpret_cast<void**>(&env), &arguments);
  if (status != JNI_OK) return 1;
  return vm->DestroyJavaVM() == JNI_OK ? 0 : 2;
}
