#include "runtime/os.hpp"
#include "runtime/osInfo.hpp"
#include "os_posix.hpp"
#include <stdint.h>
#include <unistd.h>

// The full VM is not linked by this probe. Retain real OSInfo storage while
// observing the calls to the shared VM's page-set and POSIX initializers.
int os::_processor_count = 0;
os::PageSizes os::_page_sizes;
static uint32_t observations[10];
void os::PageSizes::add(size_t value) {
  observations[2]++;
  observations[3] = value;
  observations[4] = OSInfo::vm_page_size();
  observations[5] = OSInfo::vm_allocation_granularity();
  observations[6] = os::processor_count();
}
void os::Posix::init() {
  observations[7]++;
  observations[8] = OSInfo::vm_page_size();
  observations[9] = os::processor_count();
}
int main() {
  observations[0] = OSInfo::vm_page_size();
  observations[1] = os::processor_count();
  os::init();
  return write(1, observations, sizeof(observations)) == sizeof(observations) ? 0 : 1;
}
