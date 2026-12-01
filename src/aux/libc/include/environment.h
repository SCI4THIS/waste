#ifndef WASTE_LIBC_ENVIRONMENT_H
#define WASTE_LIBC_ENVIRONMENT_H

/* Bootstrap-only reset; the old image heap has already been discarded. */
void waste_environment_reset(void);
/* Private owned vector with stable borrowed strings. Free the vector after a
 * failed exec; a successful exec discards the old image and its entire heap. */
char **waste_environment_snapshot(void);

#endif
