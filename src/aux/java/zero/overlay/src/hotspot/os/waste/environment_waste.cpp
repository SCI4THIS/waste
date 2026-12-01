/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/os.hpp"
#include <waste/environment.h>

char** os::get_environ() { return *waste_environ_location(); }
