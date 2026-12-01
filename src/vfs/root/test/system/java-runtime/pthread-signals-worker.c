#include "pthread-signals.h"
extern "C" void *java_signal_worker(void *pointer) {
    signal_probe *probe=static_cast<signal_probe *>(pointer);
    return probe->entry(pointer);
}
