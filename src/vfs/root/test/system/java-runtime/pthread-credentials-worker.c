#include "pthread-credentials.h"
extern "C" void *java_credentials_worker(void *pointer) {return credential_worker(pointer);}
