#include "runtime/os.hpp"
#include "os_posix.hpp"
#include <stdint.h>
#include <string.h>
#include <unistd.h>

int os::_processor_count = 0;
os::PageSizes os::_page_sizes;
static int mode;
extern "C" long sysconf(int selector) {
  if (selector == _SC_PAGESIZE) return mode == 1 ? 0 : mode == 2 ? 3 : 65536;
  if (selector == _SC_NPROCESSORS_CONF) return mode == 3 ? 0 : 1;
  return -1;
}
void os::PageSizes::add(size_t) { (void)::write(1, "PAGE", 4); }
void os::Posix::init() { (void)::write(1, "POSX", 4); }
int main(int argc, char** argv) {
  if (argc != 2) return 90;
  if (!strcmp(argv[1], "page-zero")) mode = 1;
  else if (!strcmp(argv[1], "page-invalid")) mode = 2;
  else if (!strcmp(argv[1], "cpu-zero")) mode = 3;
  else return 91;
  (void)::write(1, "STRT", 4);
  os::init();
  return 92;
}
