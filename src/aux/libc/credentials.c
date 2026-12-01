/* Credentials belong to the selected process kernel, shared by its threads
 * and retained by fork/exec. No libc-side shadow or heap-backed group list. */
#include <unistd.h>
#include <grp.h>
#include <errno.h>
#include <stdint.h>
#include <waste/abi/credentials.h>

extern int64_t waste_kernel_credentials_v1(uint32_t, uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("credentials_v1")));
extern int waste_kernel_groups_get_v1(int, gid_t *)
    __attribute__((import_module("waste_kernel"), import_name("groups_get_v1")));
extern int waste_kernel_groups_set_v1(uint32_t, const gid_t *)
    __attribute__((import_module("waste_kernel"), import_name("groups_set_v1")));

static uint32_t credential(uint32_t operation) {
    int64_t value = waste_kernel_credentials_v1(operation, 0);
    if (value < 0) { errno = (int)-value; return UINT32_MAX; }
    return (uint32_t)value;
}
static int result(int64_t status) {
    if (status < 0) { errno = (int)-status; return -1; }
    return (int)status;
}
uid_t getuid(void) { return credential(WASTE_CREDENTIAL_REAL_UID); }
uid_t geteuid(void) { return credential(WASTE_CREDENTIAL_EFFECTIVE_UID); }
gid_t getgid(void) { return credential(WASTE_CREDENTIAL_REAL_GID); }
gid_t getegid(void) { return credential(WASTE_CREDENTIAL_EFFECTIVE_GID); }
int setuid(uid_t uid) { return result(waste_kernel_credentials_v1(WASTE_CREDENTIAL_SET_UID, uid)); }
int setgid(gid_t gid) { return result(waste_kernel_credentials_v1(WASTE_CREDENTIAL_SET_GID, gid)); }
int getgroups(int capacity, gid_t *groups) { return result(waste_kernel_groups_get_v1(capacity, groups)); }
int setgroups(size_t count, const gid_t *groups) {
    if (count > WASTE_SUPPLEMENTARY_GROUP_MAX) { errno = EINVAL; return -1; }
    return result(waste_kernel_groups_set_v1((uint32_t)count, groups));
}
/* Retained private fixture spelling, with the same privileged transaction. */
int waste_groups_set(uint32_t count, const gid_t *groups) { return setgroups(count, groups); }
