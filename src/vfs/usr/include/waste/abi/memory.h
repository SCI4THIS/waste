#ifndef WASTE_ABI_MEMORY_H
#define WASTE_ABI_MEMORY_H

/* memory_budget_v1(output:u32, bytes:u32) returns a 32-byte LE snapshot:
 * version:u32, flags:u32, then limit, used and peak page counts as u64. */
#define WASTE_MEMORY_BUDGET_VERSION 1
#define WASTE_MEMORY_BUDGET_BYTES 32
#define WASTE_MEMORY_BUDGET_ACCOUNTED 1u
#endif
