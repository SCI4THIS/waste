/* Retained ownership checks for session budgets. Guest behavior stays in the
 * installed command fixtures; these assertions inspect backing-object identity. */
#include "runtime_internal.h"
#include "instantiate.h"
#include "lib/include/kernel.h"
#include "session/adapter.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(condition) do { checks++; if (!(condition)) { \
    fprintf(stderr, "resource budget:%d: %s\n", __LINE__, #condition); exit(1); \
} } while (0)

static void pages(void) {
    waste_resource_budget budget = {.memory_limit = 2};
    exec_memory memory = {0}; exec_error error = {0};
    CHECK(wasm_instance_allocate_memory(&memory, 2, 2, 1, &error) == EXEC_OK);
    memory.resources = &budget;
    uint8_t byte = 1;
    CHECK(exec_memory_write(&memory, 0, &byte, 1, &error) == EXEC_OK);
    CHECK(budget.memory_pages == 1 && budget.memory_peak == 1);
    exec_memory_page *original = memory.page_data[0];
    exec_memory_page_retain(original);
    CHECK(budget.memory_pages == 1);
    byte = 2;
    CHECK(exec_memory_write(&memory, 0, &byte, 1, &error) == EXEC_OK);
    CHECK(memory.page_data[0] != original && original->bytes[0] == 1);
    CHECK(budget.memory_pages == 2 && budget.memory_peak == 2);
    CHECK(exec_memory_write(&memory, EXEC_PAGE_SIZE, &byte, 1, &error) != EXEC_OK);
    CHECK(budget.exhausted == WASTE_RESOURCE_MEMORY && budget.memory_pages == 2);
    CHECK(memory.page_data[1] == NULL);
    exec_memory_page_release(original);
    CHECK(budget.memory_pages == 1);
    budget.exhausted = WASTE_RESOURCE_NONE;
    CHECK(exec_memory_write(&memory, EXEC_PAGE_SIZE, &byte, 1, &error) == EXEC_OK);
    exec_memory_release(&memory);
    CHECK(!budget.memory_pages);

    exec_memory first = {0}, alias = {0};
    budget.memory_limit = 1; budget.memory_peak = 0;
    CHECK(wasm_instance_allocate_memory(&first, 1, 1, 1, &error) == EXEC_OK);
    CHECK(wasm_instance_allocate_memory(&alias, 1, 1, 1, &error) == EXEC_OK);
    first.resources = alias.resources = &budget;
    CHECK(exec_memory_write(&first, 0, &byte, 1, &error) == EXEC_OK);
    CHECK(exec_memory_bind_shared_page(&alias, 0, first.page_data[0], &error) == EXEC_OK);
    CHECK(budget.memory_pages == 1);
    byte = 3;
    CHECK(exec_memory_write(&alias, 0, &byte, 1, &error) == EXEC_OK);
    CHECK(first.page_data[0]->bytes[0] == 3 && budget.memory_peak == 1);
    exec_memory_release(&first);
    CHECK(budget.memory_pages == 1);
    exec_memory_release(&alias);
    CHECK(!budget.memory_pages);
}

static void files(void) {
    waste_resource_budget budget = {.file_limit = 8};
    posix_kernel *kernel = posix_kernel_create(0);
    CHECK(kernel != NULL);
    kernel->resources = &budget;
    posix_path_metadata info = {POSIX_NODE_REGULAR, 0644, 0, 0, 4,
        posix_kernel_allocate_inode(kernel), 0, 0};
    CHECK(!posix_kernel_path_add_data(kernel, "/data", &info, (const uint8_t *)"data", 4));
    CHECK(budget.file_bytes == 4);
    CHECK(!posix_kernel_linkat(kernel, POSIX_AT_FDCWD, (const uint8_t *)"/data", 5,
        POSIX_AT_FDCWD, (const uint8_t *)"/alias", 6, 0));
    CHECK(budget.file_bytes == 4);
    posix_kernel *clone = posix_kernel_clone(kernel);
    CHECK(clone != NULL && budget.file_bytes == 4);
    int fd = posix_kernel_open(kernel, (const uint8_t *)"/data", 5, 2, 0);
    CHECK(fd >= 0);
    CHECK(posix_kernel_file_write_at(kernel, fd, 6, "x", 1) == 1);
    CHECK(budget.file_bytes == 7);
    uint8_t copied[8] = {0xff};
    CHECK(posix_kernel_file_read_at(kernel, fd, 0, copied, 7) == 7);
    CHECK(!memcmp(copied, "data\0\0x", 7));
    CHECK(!posix_kernel_ftruncate(kernel, fd, 5) && budget.file_bytes == 5);
    CHECK(!posix_kernel_ftruncate(kernel, fd, 8) && budget.file_bytes == 8);
    CHECK(posix_kernel_ftruncate(kernel, fd, 9) < 0 && budget.file_bytes == 8);
    CHECK(budget.exhausted == WASTE_RESOURCE_FILESYSTEM && budget.file_peak == 8);
    uint64_t size;
    CHECK(!posix_kernel_file_size(kernel, fd, &size) && size == 8);
    posix_kernel_destroy(clone);
    CHECK(budget.file_bytes == 8);
    CHECK(!posix_kernel_path_unlink(kernel, (const uint8_t *)"/data", 5, 0));
    CHECK(!posix_kernel_path_unlink(kernel, (const uint8_t *)"/alias", 6, 0));
    CHECK(budget.file_bytes == 8); /* The open descriptor retains the charge. */
    CHECK(!posix_kernel_close(kernel, fd) && !budget.file_bytes);
    posix_kernel_destroy(kernel);
    CHECK(!budget.file_bytes);
}

static void file_size_limit(void) {
    waste_resource_budget budget = {.file_limit = 32};
    posix_kernel *kernel = posix_kernel_create(0);
    CHECK(kernel != NULL);
    kernel->resources = &budget;
    posix_path_metadata info = {POSIX_NODE_REGULAR, 0644, 0, 0, 4,
        posix_kernel_allocate_inode(kernel), 0, 0};
    CHECK(!posix_kernel_path_add_data(kernel, "/fsize", &info,
                                      (const uint8_t *)"data", 4));
    int fd = posix_kernel_open(kernel, (const uint8_t *)"/fsize", 6, 2, 0);
    CHECK(fd >= 0);
    uint64_t current, maximum, size;
    CHECK(!posix_kernel_getrlimit(kernel, WASTE_RLIMIT_FSIZE, &current, &maximum) &&
          current == UINT64_MAX && maximum == UINT64_MAX);
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_FSIZE, 6, 6));
    CHECK(posix_kernel_file_write_at(kernel, fd, 4, "abcd", 4) == 2);
    CHECK(posix_kernel_signal_pending(kernel, POSIX_SIGXFSZ));
    CHECK(!posix_kernel_signal_clear(kernel, POSIX_SIGXFSZ));
    CHECK(!posix_kernel_file_size(kernel, fd, &size) && size == 6);
    CHECK(posix_kernel_pwrite(kernel, fd, "x", 1, 6) == -POSIX_EFBIG);
    CHECK(posix_kernel_signal_pending(kernel, POSIX_SIGXFSZ));
    CHECK(!posix_kernel_signal_clear(kernel, POSIX_SIGXFSZ));
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_FSIZE, 5, 6));
    CHECK(posix_kernel_file_write_at(kernel, fd, 4, "xy", 2) == 2);
    CHECK(posix_kernel_file_write_at(kernel, fd, 6, "z", 1) == -POSIX_EFBIG);
    CHECK(posix_kernel_ftruncate(kernel, fd, 7) == -POSIX_EFBIG);
    CHECK(posix_kernel_fallocate(kernel, fd, 6, 1) == -POSIX_EFBIG);
    CHECK(posix_kernel_signal_pending(kernel, POSIX_SIGXFSZ));
    CHECK(!posix_kernel_signal_clear(kernel, POSIX_SIGXFSZ));
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_FSIZE, UINT64_MAX, UINT64_MAX));
    CHECK(!posix_kernel_close(kernel, fd));
    posix_kernel_destroy(kernel);
}

static void adapter_budget(void) {
    waste_session *session = NULL;
    exec_error error = {0};
    CHECK(waste_session_adapter_create(&session, &error) == EXEC_OK && session);
    CHECK(waste_session_adapter_set_memory_budget(session, 0, &error) == EXEC_ERROR_FORMAT);
    CHECK(waste_session_adapter_set_memory_budget(session, 32769, &error) == EXEC_ERROR_FORMAT);
    CHECK(waste_session_adapter_set_memory_budget(session, 1, &error) == EXEC_OK);
    native_store *store = waste_session_adapter_store(session);
    waste_resource_budget *budget = store->execution_control.resources;
    CHECK(budget && budget->memory_limit == 1 && budget->memory_pages == 1 && budget->memory_peak == 1);
    CHECK(store->spectest_memory.resources == budget && store->kernel->resources == budget);
    CHECK(waste_session_adapter_set_memory_budget(session, 2, &error) == EXEC_ERROR_FORMAT);
    CHECK(exec_memory_resize_pages(&store->spectest_memory, 2, &error) == EXEC_OK);
    uint8_t value = 42;
    CHECK(exec_memory_write(&store->spectest_memory, EXEC_PAGE_SIZE, &value, 1, &error) == EXEC_ERROR_RESOURCE);
    CHECK(budget->memory_pages == 1 && budget->exhausted == WASTE_RESOURCE_MEMORY &&
          !store->spectest_memory.page_data[1]);
    waste_session_delete(&session);
    CHECK(!session);
    CHECK(waste_session_adapter_create(&session, &error) == EXEC_OK && session);
    CHECK(waste_session_adapter_set_memory_budget(session, 2, &error) == EXEC_OK);
    store = waste_session_adapter_store(session);
    budget = store->execution_control.resources;
    CHECK(exec_memory_resize_pages(&store->spectest_memory, 2, &error) == EXEC_OK);
    CHECK(exec_memory_write(&store->spectest_memory, EXEC_PAGE_SIZE, &value, 1, &error) == EXEC_OK);
    CHECK(budget->memory_pages == 2 && budget->memory_peak == 2);
    waste_session_delete(&session);
    CHECK(!session);
}

static int embedding_limit_callback(const exec_memory *memory,
                                    uint64_t new_linear_pages,
                                    uint64_t added_virtual_pages,
                                    uint64_t added_resident_pages,
                                    void *context) {
    return native_store_check_kernel_memory_limits(
        (const posix_kernel *)context, memory, 0,
        new_linear_pages, added_virtual_pages, added_resident_pages);
}

static void memory_resource_limits(void) {
    posix_kernel *kernel = posix_kernel_create(0);
    CHECK(kernel != NULL);
    exec_memory memory = {0}; exec_error error = {0};
    CHECK(wasm_instance_allocate_memory(&memory, 1, 8, 1, &error) == EXEC_OK);
    memory.limit_check = embedding_limit_callback;
    memory.limit_check_context = kernel;

    /* RLIMIT_CORE is 0/0 and never raisable. */
    uint64_t current = 1, maximum = 1;
    CHECK(!posix_kernel_getrlimit(kernel, WASTE_RLIMIT_CORE, &current, &maximum) &&
          !current && !maximum);
    CHECK(posix_kernel_setrlimit(kernel, WASTE_RLIMIT_CORE, 0, 1) == -POSIX_EPERM);

    /* RLIMIT_DATA bounds linear memory growth without shrinking existing pages. */
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_DATA, 2 * EXEC_PAGE_SIZE,
                                  3 * EXEC_PAGE_SIZE));
    CHECK(exec_memory_resize_pages(&memory, 2, &error) == EXEC_OK);
    CHECK(exec_memory_resize_pages(&memory, 3, &error) == EXEC_ERROR_RESOURCE &&
          memory.linear_pages == 2);
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_DATA, EXEC_PAGE_SIZE / 2,
                                  3 * EXEC_PAGE_SIZE));
    CHECK(memory.linear_pages == 2 &&
          exec_memory_resize_pages(&memory, 3, &error) == EXEC_ERROR_RESOURCE);

    /* RLIMIT_AS bounds virtual pages beyond RLIMIT_DATA. */
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_DATA, UINT64_MAX, UINT64_MAX));
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_AS, 3 * EXEC_PAGE_SIZE,
                                  4 * EXEC_PAGE_SIZE));
    CHECK(exec_memory_resize_pages(&memory, 3, &error) == EXEC_OK);
    CHECK(exec_memory_resize_pages(&memory, 4, &error) == EXEC_ERROR_RESOURCE &&
          memory.linear_pages == 3);

    /* RLIMIT_RSS bounds newly committed pages transactionally across ranges. */
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_RSS, EXEC_PAGE_SIZE,
                                  2 * EXEC_PAGE_SIZE));
    uint8_t byte = 7;
    CHECK(exec_memory_write(&memory, 0, &byte, 1, &error) == EXEC_OK);
    CHECK(exec_memory_prepare_write(&memory, EXEC_PAGE_SIZE, 1, &error) ==
          EXEC_ERROR_RESOURCE && !memory.page_data[1]);
    uint8_t spanning[EXEC_PAGE_SIZE + 1] = {1, 2, 3};
    CHECK(exec_memory_write(&memory, EXEC_PAGE_SIZE - 1, spanning, 2, &error) ==
          EXEC_ERROR_RESOURCE && memory.page_data[0]->bytes[EXEC_PAGE_SIZE - 1] == 0 &&
          !memory.page_data[1]);
    /* Verify cross-page zero -> new pages fail together without partial mutation. */
    CHECK(!posix_kernel_setrlimit(kernel, WASTE_RLIMIT_RSS, 2 * EXEC_PAGE_SIZE,
                                  2 * EXEC_PAGE_SIZE));
    CHECK(exec_memory_fill(&memory, EXEC_PAGE_SIZE, 0, EXEC_PAGE_SIZE, &error) == EXEC_OK &&
          !memory.page_data[1]);
    CHECK(exec_memory_fill(&memory, EXEC_PAGE_SIZE, 5, 2 * EXEC_PAGE_SIZE, &error) ==
          EXEC_ERROR_RESOURCE && !memory.page_data[1] && !memory.page_data[2]);
    CHECK(exec_memory_prepare_write(&memory, EXEC_PAGE_SIZE, 2 * EXEC_PAGE_SIZE, &error) ==
          EXEC_ERROR_RESOURCE && !memory.page_data[1] && !memory.page_data[2]);

    /* Clone inherits DATA/AS/RSS/CORE privately. */
    posix_kernel *child = posix_kernel_clone(kernel);
    CHECK(child && child->data_cur == UINT64_MAX &&
          child->as_cur == 3 * EXEC_PAGE_SIZE &&
          child->rss_cur == 2 * EXEC_PAGE_SIZE && child->core_max == 0);
    if (child) {
        CHECK(!posix_kernel_setrlimit(child, WASTE_RLIMIT_AS, 8 * EXEC_PAGE_SIZE,
                                      8 * EXEC_PAGE_SIZE));
        CHECK(kernel->as_cur == 3 * EXEC_PAGE_SIZE && kernel->as_max == 4 * EXEC_PAGE_SIZE);
        posix_kernel_destroy(child);
    }

    exec_memory_release(&memory);
    posix_kernel_destroy(kernel);
}

int main(void) {
    pages(); files(); file_size_limit(); adapter_budget(); memory_resource_limits();
    printf("embedding resource ownership: %u checks passed\n", checks);
    return 0;
}
