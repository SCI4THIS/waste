#ifndef WASTE_ABI_CREDENTIALS_H
#define WASTE_ABI_CREDENTIALS_H

#define WASTE_CREDENTIAL_REAL_UID 0u
#define WASTE_CREDENTIAL_EFFECTIVE_UID 1u
#define WASTE_CREDENTIAL_REAL_GID 2u
#define WASTE_CREDENTIAL_EFFECTIVE_GID 3u
#define WASTE_CREDENTIAL_SET_UID 4u
#define WASTE_CREDENTIAL_SET_GID 5u
#define WASTE_SUPPLEMENTARY_GROUP_MAX 64u

/* credentials_v1(i32 operation, i32 value) -> i64 unsigned ID or negative
 * errno. groups_get_v1(i32 capacity, i32 output) and groups_set_v1(i32 count,
 * i32 input) return i32 counts/status or negative errno. Arrays are LE u32. */

#endif
