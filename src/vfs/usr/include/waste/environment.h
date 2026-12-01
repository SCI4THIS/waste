#ifndef WASTE_ENVIRONMENT_H
#define WASTE_ENVIRONMENT_H

#ifdef __cplusplus
extern "C" {
#endif
/* Address of this process image's libc environ pointer. Direct access and
 * assignment require the same application synchronization as environ. */
char ***waste_environ_location(void);
#ifdef __cplusplus
}
#endif
#endif
