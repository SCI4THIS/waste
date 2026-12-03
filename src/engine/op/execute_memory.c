#include "../runtime_internal.h"
#include "wasm/opcode.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void invalidate_atomic_waits(exec_memory *memory, uint64_t first, uint64_t count) {
    exec_execution_control *control = memory ? memory->atomic_control : NULL;
    if (control && control->atomic_memory_invalidated)
        control->atomic_memory_invalidated(control->atomic_context, memory,
            first * (uint64_t)EXEC_PAGE_SIZE, count > UINT64_MAX / EXEC_PAGE_SIZE ?
                UINT64_MAX : count * (uint64_t)EXEC_PAGE_SIZE);
}

static void invalidate_mapping_interests(exec_memory *memory, uint64_t first, uint64_t count) {
    invalidate_atomic_waits(memory, first, count);
    exec_execution_control *control = memory ? memory->atomic_control : NULL;
    if (control && control->scalar_result_invalidated)
        control->scalar_result_invalidated(control->atomic_context, memory,
            first * (uint64_t)EXEC_PAGE_SIZE, count > UINT64_MAX / EXEC_PAGE_SIZE ?
                UINT64_MAX : count * (uint64_t)EXEC_PAGE_SIZE);
}

exec_memory_page *exec_memory_page_allocate(waste_resource_budget *resources) {
    if (!waste_resource_reserve(resources, WASTE_RESOURCE_MEMORY, 1)) return NULL;
    exec_memory_page *page = calloc(1, sizeof(*page));
    if (!page) {
        waste_resource_release(resources, WASTE_RESOURCE_MEMORY, 1);
        return NULL;
    }
    page->bytes = calloc(EXEC_PAGE_SIZE, 1);
    if (!page->bytes) {
        free(page);
        waste_resource_release(resources, WASTE_RESOURCE_MEMORY, 1);
        return NULL;
    }
    page->refs = 1;
    page->resources = resources;
    return page;
}

void exec_memory_page_release(exec_memory_page *page) {
    if (!page || !page->refs) return;
    page->refs--;
    if (!page->refs) {
        waste_resource_release(page->resources, WASTE_RESOURCE_MEMORY, 1);
        free(page->bytes);
        free(page);
    } else if (page->refs == 1 && page->on_idle) {
        page->on_idle(page, page->idle_context);
    }
}

void exec_memory_page_retain(exec_memory_page *page) {
    if (page && page->refs != UINT32_MAX) page->refs++;
}

static exec_status detach_memory_page(exec_memory *memory, uint64_t page,
                                      exec_error *error) {
    exec_memory_page *old = memory->page_data[page];
    exec_memory_page *copy;
    if (!old || old->refs <= 1 || old->shared) return EXEC_OK;
    copy = exec_memory_page_allocate(memory->resources);
    if (!copy) return exec_fail(error, EXEC_ERROR_RESOURCE,
                                "memory page allocation failed");
    memcpy(copy->bytes, old->bytes, EXEC_PAGE_SIZE);
    exec_memory_page_release(old);
    memory->page_data[page] = copy;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

/* ---- Arithmetic and memory helpers ---- */

static exec_status memory_fault(exec_error *error,
                                exec_memory_fault_kind kind,
                                uint64_t address, size_t length,
                                uint8_t access, const char *message) {
    if (error) {
        error->memory_fault = kind;
        error->memory_fault_address = address;
        error->memory_fault_length = length;
        error->memory_fault_access = access;
    }
    return exec_fail(error, EXEC_ERROR_TRAP, message);
}

uint64_t load_le(const uint8_t *memory, size_t address, uint32_t width) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < width; i++) value |= (uint64_t)memory[address + i] << (8u * i);
    return value;
}

void store_le(uint8_t *memory, size_t address, uint64_t value, uint32_t width) {
    for (uint32_t i = 0; i < width; i++) memory[address + i] = (uint8_t)(value >> (8u * i));
}

static exec_status memory_range(const exec_memory *memory, uint64_t offset,
                                size_t length, size_t *address,
                                exec_error *error) {
    uint64_t visible_pages = memory && memory->process_virtual_memory ?
        memory->pages : (memory ? memory->linear_pages : 0);
    uint64_t size = (visible_pages <= UINT64_MAX / EXEC_PAGE_SIZE) ?
        visible_pages * EXEC_PAGE_SIZE : 0;
    if (!memory || (memory->pages && (!memory->page_data ||
                                      !memory->page_protection)) ||
        offset > size ||
        (uint64_t)length > size - offset || offset > SIZE_MAX)
        return memory_fault(error, EXEC_MEMORY_FAULT_OUT_OF_RANGE, offset,
                            length, 0, "out of bounds memory access");
    if (address) *address = (size_t)offset;
    return EXEC_OK;
}

static exec_status memory_permissions(const exec_memory *memory,
                                      uint64_t offset, size_t length,
                                      uint8_t required, exec_error *error) {
    if (!length) return EXEC_OK;
    uint64_t first = offset / EXEC_PAGE_SIZE;
    uint64_t last = (offset + (uint64_t)length - 1) / EXEC_PAGE_SIZE;
    for (uint64_t page = first; page <= last; page++) {
        if ((memory->page_protection[page] & required) != required) {
            exec_memory_fault_kind kind = exec_memory_page_is_mapped(
                memory, page) ? EXEC_MEMORY_FAULT_PROTECTION :
                EXEC_MEMORY_FAULT_UNMAPPED;
            return memory_fault(error, kind, offset, length, required,
                                kind == EXEC_MEMORY_FAULT_UNMAPPED ?
                                "unmapped memory access" :
                                "memory protection violation");
        }
    }
    return EXEC_OK;
}

exec_status exec_memory_read(const exec_memory *memory, uint64_t offset,
                             void *destination, size_t length,
                             exec_error *error) {
    size_t address = 0;
    exec_status status = memory_range(memory, offset, length, &address, error);
    if (status != EXEC_OK) return status;
    if (memory->access_check) {
        status = (exec_status)memory->access_check(
            memory, offset, length, EXEC_MEMORY_PROT_READ,
            memory->access_check_context, error);
        if (status != EXEC_OK) return status;
    }
    status = memory_permissions(memory, offset, length, EXEC_MEMORY_PROT_READ,
                                error);
    if (status != EXEC_OK) return status;
    if (length && !destination)
        return exec_fail(error, EXEC_ERROR_FORMAT,
                         "null memory read destination");
    if (length) {
        uint8_t *out = (uint8_t *)destination;
        while (length) {
            uint64_t page = (uint64_t)address / EXEC_PAGE_SIZE;
            size_t in_page = address % EXEC_PAGE_SIZE;
            size_t chunk = EXEC_PAGE_SIZE - in_page;
            if (chunk > length) chunk = length;
            if (memory->page_data[page])
                memcpy(out, memory->page_data[page]->bytes + in_page, chunk);
            else
                memset(out, 0, chunk);
            out += chunk;
            address += chunk;
            length -= chunk;
        }
    }
    return EXEC_OK;
}

exec_status exec_memory_read_backing(const exec_memory *memory,
                                     uint64_t offset, void *destination,
                                     size_t length, exec_error *error) {
    size_t address = 0;
    exec_status status = memory_range(memory, offset, length, &address, error);
    if (status != EXEC_OK) return status;
    if (length && !destination)
        return exec_fail(error, EXEC_ERROR_FORMAT,
                         "null backing read destination");
    if (length) {
        uint8_t *out = (uint8_t *)destination;
        while (length) {
            uint64_t page = (uint64_t)address / EXEC_PAGE_SIZE;
            size_t in_page = address % EXEC_PAGE_SIZE;
            size_t chunk = EXEC_PAGE_SIZE - in_page;
            if (chunk > length) chunk = length;
            if (memory->page_data[page])
                memcpy(out, memory->page_data[page]->bytes + in_page, chunk);
            else
                memset(out, 0, chunk);
            out += chunk;
            address += chunk;
            length -= chunk;
        }
    }
    return EXEC_OK;
}

uint64_t exec_memory_mapped_page_count(const exec_memory *memory) {
    uint64_t total = 0;
    if (!memory) return 0;
    for (uint32_t i = 0; i < memory->mapping_count; i++)
        total += memory->mappings[i].page_count;
    return total;
}

uint64_t exec_memory_resident_page_count(const exec_memory *memory) {
    uint64_t total = 0;
    if (!memory || !memory->page_data) return 0;
    for (uint64_t i = 0; i < memory->pages; i++)
        if (memory->page_data[i]) total++;
    return total;
}

int exec_memory_check_resource_limits(const exec_memory *memory,
                                      uint64_t new_linear_pages,
                                      uint64_t added_virtual_pages,
                                      uint64_t added_resident_pages) {
    if (!memory || !memory->limit_check) return 0;
    return memory->limit_check(memory, new_linear_pages, added_virtual_pages,
                               added_resident_pages,
                               memory->limit_check_context);
}

static exec_status check_missing_resident_pages(const exec_memory *memory,
                                                uint64_t address,
                                                size_t length,
                                                exec_error *error) {
    if (!length || !memory || !memory->limit_check) return EXEC_OK;
    uint64_t first = address / EXEC_PAGE_SIZE;
    uint64_t last = (address + (uint64_t)length - 1) / EXEC_PAGE_SIZE;
    uint64_t missing = 0;
    for (uint64_t page = first; page <= last; page++)
        if (!memory->page_data[page]) missing++;
    if (missing &&
        exec_memory_check_resource_limits(memory, 0, 0, missing) != 0)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "resident set size limit exceeded");
    return EXEC_OK;
}

exec_status exec_memory_prepare_write(exec_memory *memory, uint64_t offset,
                                      size_t length, exec_error *error) {
    exec_status status = memory_range(memory, offset, length, NULL, error);
    if (status != EXEC_OK) return status;
    if (memory->access_check) {
        status = (exec_status)memory->access_check(
            memory, offset, length, EXEC_MEMORY_PROT_WRITE,
            memory->access_check_context, error);
        if (status != EXEC_OK) return status;
    }
    status = memory_permissions(memory, offset, length, EXEC_MEMORY_PROT_WRITE,
                                error);
    if (status != EXEC_OK || !length) return status;
    status = check_missing_resident_pages(memory, offset, length, error);
    if (status != EXEC_OK) return status;
    uint64_t first = offset / EXEC_PAGE_SIZE;
    uint64_t last = (offset + length - 1) / EXEC_PAGE_SIZE;
    for (uint64_t page = first; page <= last; page++) {
        if (!memory->page_data[page]) {
            memory->page_data[page] = exec_memory_page_allocate(memory->resources);
            if (!memory->page_data[page])
                return exec_fail(error, EXEC_ERROR_RESOURCE,
                                 "memory page allocation failed");
            exec_memory_invalidate_fast_cache(memory);
        }
        status = detach_memory_page(memory, page, error);
        if (status != EXEC_OK) return status;
    }
    return EXEC_OK;
}

exec_status exec_memory_write(exec_memory *memory, uint64_t offset,
                              const void *source, size_t length,
                              exec_error *error) {
    size_t address = 0;
    exec_status status = memory_range(memory, offset, length, &address, error);
    if (status != EXEC_OK) return status;
    if (memory->access_check) {
        status = (exec_status)memory->access_check(
            memory, offset, length, EXEC_MEMORY_PROT_WRITE,
            memory->access_check_context, error);
        if (status != EXEC_OK) return status;
    }
    status = memory_permissions(memory, offset, length, EXEC_MEMORY_PROT_WRITE,
                                error);
    if (status != EXEC_OK) return status;
    if (length && !source)
        return exec_fail(error, EXEC_ERROR_FORMAT,
                         "null memory write source");
    if (length) {
        status = check_missing_resident_pages(memory, address, length, error);
        if (status != EXEC_OK) return status;
        const uint8_t *in = (const uint8_t *)source;
        while (length) {
            uint64_t page = (uint64_t)address / EXEC_PAGE_SIZE;
            size_t in_page = address % EXEC_PAGE_SIZE;
            size_t chunk = EXEC_PAGE_SIZE - in_page;
            if (chunk > length) chunk = length;
            if (!memory->page_data[page]) {
                memory->page_data[page] = exec_memory_page_allocate(memory->resources);
                if (!memory->page_data[page])
                    return exec_fail(error, EXEC_ERROR_RESOURCE,
                                     "memory page allocation failed");
                exec_memory_invalidate_fast_cache(memory);
            }
            if (detach_memory_page(memory, page, error) != EXEC_OK)
                return error->status;
            memcpy(memory->page_data[page]->bytes + in_page, in, chunk);
            memory->page_data[page]->dirty = 1;
            in += chunk;
            address += chunk;
            length -= chunk;
        }
    }
    return EXEC_OK;
}

exec_status exec_memory_copy(exec_memory *destination,
                             uint64_t destination_offset,
                             const exec_memory *source,
                             uint64_t source_offset, size_t length,
                             exec_error *error) {
    size_t destination_address = 0, source_address = 0;
    exec_status status = memory_range(destination, destination_offset, length,
                                      &destination_address, error);
    if (status != EXEC_OK) return status;
    status = memory_range(source, source_offset, length, &source_address, error);
    if (status != EXEC_OK) return status;
    if (!length) return EXEC_OK;
    if (destination == source && destination_offset > source_offset &&
        destination_offset - source_offset < length) {
        size_t remaining = length;
        uint8_t chunk[256];
        while (remaining) {
            size_t part = remaining > sizeof(chunk) ? sizeof(chunk) : remaining;
            remaining -= part;
            status = exec_memory_read(source, source_offset + remaining,
                                      chunk, part, error);
            if (status != EXEC_OK) return status;
            status = exec_memory_write(destination, destination_offset + remaining,
                                       chunk, part, error);
            if (status != EXEC_OK) return status;
        }
        return EXEC_OK;
    }
    {
        size_t done = 0;
        uint8_t chunk[256];
        while (done < length) {
            size_t part = length - done;
            if (part > sizeof(chunk)) part = sizeof(chunk);
            status = exec_memory_read(source, source_offset + done,
                                      chunk, part, error);
            if (status != EXEC_OK) return status;
            status = exec_memory_write(destination, destination_offset + done,
                                       chunk, part, error);
            if (status != EXEC_OK) return status;
            done += part;
        }
    }
    return EXEC_OK;
}

exec_status exec_memory_fill(exec_memory *memory, uint64_t offset,
                             uint8_t value, size_t length, exec_error *error) {
    size_t address = 0;
    exec_status status = memory_range(memory, offset, length, &address, error);
    if (status != EXEC_OK) return status;
    if (value != 0) {
        status = check_missing_resident_pages(memory, address, length, error);
        if (status != EXEC_OK) return status;
    }
    while (length) {
        uint64_t page = (uint64_t)address / EXEC_PAGE_SIZE;
        size_t in_page = address % EXEC_PAGE_SIZE;
        size_t chunk = EXEC_PAGE_SIZE - in_page;
        if (chunk > length) chunk = length;
        if (value == 0 && !memory->page_data[page]) {
            address += chunk;
            length -= chunk;
            continue;
        }
        if (!memory->page_data[page]) {
            memory->page_data[page] = exec_memory_page_allocate(memory->resources);
            if (!memory->page_data[page])
                return exec_fail(error, EXEC_ERROR_RESOURCE,
                                 "memory page allocation failed");
            exec_memory_invalidate_fast_cache(memory);
        }
        if (detach_memory_page(memory, page, error) != EXEC_OK)
            return error->status;
        memset(memory->page_data[page]->bytes + in_page, value, chunk);
        memory->page_data[page]->dirty = 1;
        address += chunk;
        length -= chunk;
    }
    return EXEC_OK;
}

void exec_memory_release(exec_memory *memory) {
    invalidate_mapping_interests(memory, 0, UINT64_MAX);
    if (!memory) return;
    if (memory->page_data)
        for (uint64_t i = 0; i < memory->pages; i++)
            exec_memory_page_release(memory->page_data[i]);
    free(memory->page_data);
    memory->page_data = NULL;
    free(memory->page_protection);
    memory->page_protection = NULL;
    free(memory->mappings);
    memory->mappings = NULL;
    memory->mapping_count = 0;
    memory->mapping_capacity = 0;
    exec_memory_invalidate_fast_cache(memory);
}

exec_status exec_memory_resize_pages(exec_memory *memory, uint64_t pages,
                                     exec_error *error) {
    exec_memory_page **grown;
    uint8_t *protection;
    exec_memory_mapping *mappings;
    if (!memory || pages < memory->linear_pages ||
        pages > SIZE_MAX / sizeof(*grown))
        return exec_fail(error, EXEC_ERROR_TRAP, "memory page map too large");
    if (pages == memory->linear_pages) return EXEC_OK;
    if (memory->process_virtual_memory) {
        uint64_t checked_end = pages < memory->pages ? pages : memory->pages;
        for (uint64_t page = memory->linear_pages; page < checked_end; page++)
            if (exec_memory_page_is_mapped(memory, page))
                return exec_fail(error, EXEC_ERROR_TRAP,
                                 "linear growth overlaps a virtual mapping");
    }
    if (exec_memory_check_resource_limits(
            memory, pages, pages - memory->linear_pages, 0) != 0)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "memory resource limit exceeded");
    if (pages <= memory->pages) {
        if (exec_memory_map_pages(memory, memory->linear_pages,
                                  pages - memory->linear_pages,
                                  EXEC_MEMORY_PROT_READ |
                                  EXEC_MEMORY_PROT_WRITE, 0, error) != EXEC_OK)
            return error ? error->status : EXEC_ERROR_TRAP;
        memory->linear_pages = pages;
        return EXEC_OK;
    }
    grown = realloc(memory->page_data, (size_t)pages * sizeof(*grown));
    if (!grown) return exec_fail(error, EXEC_ERROR_RESOURCE,
                                 "memory page map allocation failed");
    protection = realloc(memory->page_protection, (size_t)pages);
    if (!protection) {
        memory->page_data = grown;
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "memory protection map allocation failed");
    }
    if (memory->mapping_count && memory->mappings[
            memory->mapping_count - 1].first_page +
            memory->mappings[memory->mapping_count - 1].page_count ==
            memory->pages &&
        memory->mappings[memory->mapping_count - 1].protection ==
            (EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE)) {
        memory->mappings[memory->mapping_count - 1].page_count +=
            pages - memory->pages;
    } else {
        if (memory->mapping_count == UINT32_MAX) {
            memory->page_data = grown;
            memory->page_protection = protection;
            return exec_fail(error, EXEC_ERROR_TRAP,
                             "memory mapping metadata limit exceeded");
        }
        mappings = realloc(memory->mappings,
                           (size_t)(memory->mapping_count + 1) *
                           sizeof(*mappings));
        if (!mappings) {
            memory->page_data = grown;
            memory->page_protection = protection;
            return exec_fail(error, EXEC_ERROR_RESOURCE,
                             "memory mapping metadata allocation failed");
        }
        mappings[memory->mapping_count] = (exec_memory_mapping){
            memory->pages, pages - memory->pages,
            EXEC_MEMORY_PROT_READ | EXEC_MEMORY_PROT_WRITE, 0};
        memory->mappings = mappings;
        memory->mapping_count++;
        memory->mapping_capacity = memory->mapping_count;
    }
    memset(grown + memory->pages, 0,
           (size_t)(pages - memory->pages) * sizeof(*grown));
    memset(protection + memory->pages, EXEC_MEMORY_PROT_READ |
           EXEC_MEMORY_PROT_WRITE, (size_t)(pages - memory->pages));
    memory->page_data = grown;
    memory->page_protection = protection;
    memory->pages = pages;
    memory->linear_pages = pages;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

exec_status exec_memory_reserve_virtual_pages(exec_memory *memory,
                                              uint64_t pages,
                                              exec_error *error) {
    exec_memory_page **grown;
    uint8_t *protection;
    uint64_t limit;
    if (!memory || pages < memory->pages || pages > SIZE_MAX / sizeof(*grown))
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "virtual page reservation is invalid");
    limit = memory->virtual_max_pages ? memory->virtual_max_pages :
        (memory->has_max ? memory->max_pages :
         (memory->is_64 ? EXEC_MEM64_MAX_PAGES : EXEC_MEM32_MAX_PAGES));
    if (pages > limit)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "virtual page reservation exceeds memory maximum");
    if (pages == memory->pages) return EXEC_OK;
    grown = realloc(memory->page_data, (size_t)pages * sizeof(*grown));
    if (!grown)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "virtual page table allocation failed");
    protection = realloc(memory->page_protection, (size_t)pages);
    if (!protection) {
        memory->page_data = grown;
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "virtual protection table allocation failed");
    }
    memset(grown + memory->pages, 0,
           (size_t)(pages - memory->pages) * sizeof(*grown));
    memset(protection + memory->pages, 0,
           (size_t)(pages - memory->pages));
    memory->page_data = grown;
    memory->page_protection = protection;
    memory->pages = pages;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

exec_status exec_memory_promote_linear_pages(exec_memory *memory,
                                             uint64_t pages,
                                             exec_error *error) {
    if (!memory || pages < memory->linear_pages || pages > memory->pages)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "linear memory promotion is invalid");
    memory->linear_pages = pages;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

static exec_status build_shared_mapping(const exec_memory *memory,
                                        uint64_t first_page,
                                        uint64_t page_count,
                                        exec_memory_mapping **replacement_out,
                                        uint32_t *count_out,
                                        exec_error *error) {
    exec_memory_mapping *replacement;
    uint64_t end_page;
    uint32_t replacement_count = 0;
    *replacement_out = NULL;
    *count_out = 0;
    if (!page_count || !memory->mapping_count) return EXEC_OK;
    end_page = first_page + page_count;
    if (memory->mapping_count > (UINT32_MAX - 1) / 3)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory mapping metadata limit exceeded");
    replacement = calloc((size_t)memory->mapping_count * 3 + 1,
                         sizeof(*replacement));
    if (!replacement)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "memory mapping metadata allocation failed");
    for (uint32_t i = 0; i < memory->mapping_count; i++) {
        exec_memory_mapping old = memory->mappings[i];
        uint64_t old_end = old.first_page + old.page_count;
        uint64_t overlap_start = old.first_page > first_page ?
            old.first_page : first_page;
        uint64_t overlap_end = old_end < end_page ? old_end : end_page;
        if (overlap_start >= overlap_end) {
            replacement[replacement_count++] = old;
            continue;
        }
        if (old.first_page < overlap_start)
            replacement[replacement_count++] = (exec_memory_mapping){
                old.first_page, overlap_start - old.first_page,
                old.protection, old.flags};
        replacement[replacement_count++] = (exec_memory_mapping){
            overlap_start, overlap_end - overlap_start, old.protection,
            (uint8_t)(old.flags | EXEC_MEMORY_MAPPING_SHARED)};
        if (overlap_end < old_end)
            replacement[replacement_count++] = (exec_memory_mapping){
                overlap_end, old_end - overlap_end, old.protection,
                old.flags};
    }
    *replacement_out = replacement;
    *count_out = replacement_count;
    return EXEC_OK;
}

exec_status exec_memory_share_pages(exec_memory *destination,
                                    uint64_t destination_first,
                                    exec_memory *source, uint64_t source_first,
                                    uint64_t page_count, exec_error *error) {
    exec_memory_page **pages;
    exec_memory_mapping *destination_mappings = NULL;
    exec_memory_mapping *source_mappings = NULL;
    uint32_t destination_mapping_count = 0;
    uint32_t source_mapping_count = 0;
    if (!destination || !source ||
        (destination->pages && !destination->page_data) ||
        (source->pages && !source->page_data) ||
        destination_first > destination->pages ||
        source_first > source->pages ||
        page_count > destination->pages - destination_first ||
        page_count > source->pages - source_first ||
        page_count > SIZE_MAX / sizeof(*pages))
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "shared memory range invalid");
    if (!page_count) return EXEC_OK;
    pages = calloc((size_t)page_count, sizeof(*pages));
    if (!pages)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "shared memory page map allocation failed");
    if (build_shared_mapping(destination, destination_first, page_count,
                             &destination_mappings,
                             &destination_mapping_count, error) != EXEC_OK)
        goto mapping_fail;
    if (source != destination &&
        build_shared_mapping(source, source_first, page_count,
                             &source_mappings, &source_mapping_count,
                             error) != EXEC_OK)
        goto mapping_fail;
    for (uint64_t i = 0; i < page_count; i++) {
        pages[i] = source->page_data[source_first + i];
        if (pages[i]) exec_memory_page_retain(pages[i]);
    }
    free(destination->mappings);
    destination->mappings = destination_mappings;
    destination->mapping_count = destination_mapping_count;
    destination->mapping_capacity = destination_mapping_count;
    destination_mappings = NULL;
    if (source != destination) {
        free(source->mappings);
        source->mappings = source_mappings;
        source->mapping_count = source_mapping_count;
        source->mapping_capacity = source_mapping_count;
        source_mappings = NULL;
    }
    for (uint64_t i = 0; i < page_count; i++)
        if (pages[i]) pages[i]->shared = 1;
    for (uint64_t i = 0; i < page_count; i++) {
        exec_memory_page_release(destination->page_data[destination_first + i]);
        destination->page_data[destination_first + i] = pages[i];
    }
    invalidate_mapping_interests(destination, destination_first, page_count);
    exec_memory_invalidate_fast_cache(destination);
    if (source != destination) exec_memory_invalidate_fast_cache(source);
    free(pages);
    return EXEC_OK;
mapping_fail:
    free(destination_mappings);
    free(source_mappings);
    free(pages);
    return error ? error->status : EXEC_ERROR_TRAP;
}

exec_status exec_memory_bind_shared_page(exec_memory *memory,
                                         uint64_t page_index,
                                         exec_memory_page *page,
                                         exec_error *error) {
    if (!memory || page_index >= memory->pages || !memory->page_data || !page)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "shared memory page binding invalid");
    exec_memory_page_retain(page);
    page->shared = 1;
    if (memory->page_data[page_index] != page)
        invalidate_mapping_interests(memory, page_index, 1);
    exec_memory_page_release(memory->page_data[page_index]);
    memory->page_data[page_index] = page;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

exec_status exec_memory_mark_shared_pages(exec_memory *memory,
                                          uint64_t first_page,
                                          uint64_t page_count,
                                          exec_error *error) {
    if (!memory || first_page > memory->pages ||
        page_count > memory->pages - first_page)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "shared memory range invalid");
    for (uint64_t page = first_page; page < first_page + page_count; page++)
        if (memory->page_data[page]) memory->page_data[page]->shared = 1;
    return EXEC_OK;
}

int exec_memory_page_is_dirty(const exec_memory *memory, uint64_t page) {
    return memory && page < memory->pages && memory->page_data &&
           memory->page_data[page] && memory->page_data[page]->dirty;
}

exec_status exec_memory_clear_dirty_pages(exec_memory *memory,
                                          uint64_t first_page,
                                          uint64_t page_count,
                                          exec_error *error) {
    if (!memory || first_page > memory->pages ||
        page_count > memory->pages - first_page)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "dirty memory range invalid");
    for (uint64_t page = first_page; page < first_page + page_count; page++)
        if (memory->page_data[page]) memory->page_data[page]->dirty = 0;
    return EXEC_OK;
}

exec_status exec_memory_unmap_pages(exec_memory *memory, uint64_t first_page,
                                    uint64_t page_count, exec_error *error) {
    exec_memory_mapping *replacement;
    uint64_t end_page;
    uint32_t replacement_count = 0;
    if (!memory || (memory->pages &&
                    (!memory->page_data || !memory->page_protection)) ||
        first_page > memory->pages ||
        page_count > memory->pages - first_page)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory unmap range invalid");
    if (!page_count) return EXEC_OK;
    end_page = first_page + page_count;
    if (memory->mapping_count > (UINT32_MAX - 1) / 2)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory mapping metadata limit exceeded");
    replacement = calloc((size_t)memory->mapping_count * 2 + 1,
                         sizeof(*replacement));
    if (!replacement)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "memory mapping metadata allocation failed");
    for (uint32_t i = 0; i < memory->mapping_count; i++) {
        exec_memory_mapping old = memory->mappings[i];
        uint64_t old_end = old.first_page + old.page_count;
        uint64_t overlap_start = old.first_page > first_page ?
            old.first_page : first_page;
        uint64_t overlap_end = old_end < end_page ? old_end : end_page;
        if (overlap_start >= overlap_end) {
            replacement[replacement_count++] = old;
            continue;
        }
        if (old.first_page < overlap_start)
            replacement[replacement_count++] = (exec_memory_mapping){
                old.first_page, overlap_start - old.first_page,
                old.protection, old.flags};
        if (overlap_end < old_end)
            replacement[replacement_count++] = (exec_memory_mapping){
                overlap_end, old_end - overlap_end, old.protection,
                old.flags};
    }
    for (uint64_t page = first_page; page < end_page; page++) {
        exec_memory_page_release(memory->page_data[page]);
        memory->page_data[page] = NULL;
    }
    memset(memory->page_protection + first_page, 0, (size_t)page_count);
    invalidate_mapping_interests(memory, first_page, page_count);
    free(memory->mappings);
    memory->mappings = replacement;
    memory->mapping_count = replacement_count;
    memory->mapping_capacity = replacement_count;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

static exec_status memory_map_backing_pages(exec_memory *memory, uint64_t first_page,
                                  uint64_t page_count, uint8_t protection,
                                  uint8_t flags, exec_memory_page **backing, int allow_growth,
                                  exec_memory_map_commit_hook hook, void *hook_context,
                                  exec_error *error) {
    exec_memory_mapping *replacement;
    uint64_t end_page;
    uint32_t replacement_count = 0;
    uint32_t i;
    int replacing = (flags & EXEC_MEMORY_MAPPING_REPLACE) != 0;
    uint64_t allowed_pages = memory ? (allow_growth ?
        (memory->virtual_max_pages ? memory->virtual_max_pages :
         (memory->has_max ? memory->max_pages :
          (memory->is_64 ? EXEC_MEM64_MAX_PAGES : EXEC_MEM32_MAX_PAGES))) : memory->pages) : 0;
    if (!memory || (memory->pages &&
                    (!memory->page_data || !memory->page_protection)) ||
        (protection & ~(EXEC_MEMORY_PROT_READ |
                        EXEC_MEMORY_PROT_WRITE |
                        EXEC_MEMORY_PROT_EXEC)) ||
        (flags & ~(EXEC_MEMORY_MAPPING_SHARED |
                   EXEC_MEMORY_MAPPING_FIXED_NOREPLACE |
                   EXEC_MEMORY_MAPPING_REPLACE |
                   EXEC_MEMORY_MAPPING_NORESERVE)) ||
        (replacing && (flags & EXEC_MEMORY_MAPPING_FIXED_NOREPLACE)) ||
        first_page > allowed_pages ||
        page_count > allowed_pages - first_page)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory map range invalid");
    if (!page_count) return EXEC_OK;
    end_page = first_page + page_count;
    for (uint64_t page = first_page; page < end_page && page < memory->pages; page++)
        if (!replacing && exec_memory_page_is_mapped(memory, page))
            return exec_fail(error, EXEC_ERROR_TRAP,
                             "memory map range is already mapped");
    if (backing) {
        if (page_count > SIZE_MAX / sizeof(*backing))
            return exec_fail(error, EXEC_ERROR_RESOURCE, "backing table size overflow");
        for (uint64_t page = 0; page < page_count; page++)
            if (backing[page] && (!backing[page]->refs || !backing[page]->bytes ||
                !!backing[page]->shared != !!(flags & EXEC_MEMORY_MAPPING_SHARED)))
                return exec_fail(error, EXEC_ERROR_TRAP, "prepared backing page invalid");
    }
    uint64_t capacity = (uint64_t)memory->mapping_count * 2 + 1;
    if (capacity > UINT32_MAX || capacity > SIZE_MAX / sizeof(*replacement))
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory mapping metadata limit exceeded");
    replacement = calloc((size_t)memory->mapping_count * 2 + 1,
                         sizeof(*replacement));
    if (!replacement)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "memory mapping metadata allocation failed");
    int inserted = 0;
    for (i = 0; i < memory->mapping_count; i++) {
        exec_memory_mapping old = memory->mappings[i];
        uint64_t old_end = old.first_page + old.page_count;
        if (old_end <= first_page) {
            replacement[replacement_count++] = old;
            continue;
        }
        if (old.first_page < first_page)
            replacement[replacement_count++] = (exec_memory_mapping){
                old.first_page, first_page - old.first_page, old.protection, old.flags};
        if (!inserted) {
            replacement[replacement_count++] = (exec_memory_mapping){
                first_page, page_count, protection, flags};
            inserted = 1;
        }
        if (old.first_page >= end_page)
            replacement[replacement_count++] = old;
        else if (old_end > end_page)
            replacement[replacement_count++] = (exec_memory_mapping){
                end_page, old_end - end_page, old.protection, old.flags};
    }
    if (!inserted)
        replacement[replacement_count++] = (exec_memory_mapping){
            first_page, page_count, protection, flags};
    exec_memory_page **grown = NULL;
    uint8_t *grown_protection = NULL;
    if (end_page > memory->pages) {
        if (end_page <= SIZE_MAX / sizeof(*grown)) {
            grown = calloc((size_t)end_page, sizeof(*grown));
            grown_protection = calloc((size_t)end_page, 1);
        }
        if (!grown || !grown_protection) {
            free(grown); free(grown_protection); free(replacement);
            return exec_fail(error, EXEC_ERROR_RESOURCE, "prepared virtual tables allocation failed");
        }
        if (memory->pages) {
            memcpy(grown, memory->page_data, (size_t)memory->pages * sizeof(*grown));
            memcpy(grown_protection, memory->page_protection, (size_t)memory->pages);
        }
    }
    /* No allocation or guest scheduling remains. Invalidate interests while
     * their old bytes and metadata are still live, then transfer ownership. */
    if (hook) {
        exec_status status = hook(hook_context, error);
        if (status != EXEC_OK) {
            free(grown); free(grown_protection); free(replacement);
            return status;
        }
    }
    if (replacing) invalidate_mapping_interests(memory, first_page, page_count);
    exec_memory_page **target = grown ? grown : memory->page_data;
    if (replacing || backing) {
        for (uint64_t page = first_page; page < end_page; page++) {
            exec_memory_page_release(target[page]);
            target[page] = backing ? backing[page - first_page] : NULL;
            if (backing) backing[page - first_page] = NULL;
        }
    }
    if (grown) {
        free(memory->page_data); free(memory->page_protection);
        memory->page_data = grown;
        memory->page_protection = grown_protection;
        memory->pages = end_page;
    }
    memset(memory->page_protection + first_page, protection, (size_t)page_count);
    free(memory->mappings);
    memory->mappings = replacement;
    memory->mapping_count = replacement_count;
    memory->mapping_capacity = replacement_count;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

exec_status exec_memory_map_pages(exec_memory *memory, uint64_t first_page,
                                  uint64_t page_count, uint8_t protection,
                                  uint8_t flags, exec_error *error) {
    return memory_map_backing_pages(memory, first_page, page_count, protection,
        flags, NULL, 0, NULL, NULL, error);
}

exec_status exec_memory_map_backing_pages(exec_memory *memory, uint64_t first_page,
    uint64_t page_count, uint8_t protection, uint8_t flags,
    exec_memory_page **backing, exec_memory_map_commit_hook hook, void *hook_context,
    exec_error *error) {
    return memory_map_backing_pages(memory, first_page, page_count, protection,
        flags, backing, 1, hook, hook_context, error);
}

int exec_memory_page_is_mapped(const exec_memory *memory, uint64_t page) {
    if (!memory || page >= memory->pages) return 0;
    for (uint32_t i = 0; i < memory->mapping_count; i++) {
        const exec_memory_mapping *mapping = &memory->mappings[i];
        if (page < mapping->first_page) break;
        if (page - mapping->first_page < mapping->page_count) return 1;
    }
    return 0;
}

exec_status exec_memory_set_protection(exec_memory *memory, uint64_t first_page,
                                       uint64_t page_count, uint8_t protection,
                                       exec_error *error) {
    exec_memory_mapping *replacement;
    uint64_t end_page;
    uint32_t replacement_count = 0;
    if (!memory || (memory->pages && !memory->page_protection) ||
        (protection & ~(EXEC_MEMORY_PROT_READ |
                                   EXEC_MEMORY_PROT_WRITE |
                                   EXEC_MEMORY_PROT_EXEC)) ||
        first_page > memory->pages || page_count > memory->pages - first_page)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory protection range invalid");
    if (!page_count) return EXEC_OK;
    end_page = first_page + page_count;
    if (memory->mapping_count > (UINT32_MAX - 1) / 3)
        return exec_fail(error, EXEC_ERROR_TRAP,
                         "memory mapping metadata limit exceeded");
    replacement = calloc((size_t)memory->mapping_count * 3 + 1,
                         sizeof(*replacement));
    if (!replacement)
        return exec_fail(error, EXEC_ERROR_RESOURCE,
                         "memory mapping metadata allocation failed");
    for (uint32_t i = 0; i < memory->mapping_count; i++) {
        exec_memory_mapping old = memory->mappings[i];
        uint64_t old_end = old.first_page + old.page_count;
        uint64_t overlap_start = old.first_page > first_page ?
            old.first_page : first_page;
        uint64_t overlap_end = old_end < end_page ? old_end : end_page;
        if (overlap_start >= overlap_end) {
            replacement[replacement_count++] = old;
            continue;
        }
        if (old.first_page < overlap_start) {
            replacement[replacement_count++] = (exec_memory_mapping){
                old.first_page, overlap_start - old.first_page,
                old.protection, old.flags};
        }
        replacement[replacement_count++] = (exec_memory_mapping){
            overlap_start, overlap_end - overlap_start, protection,
            old.flags};
        if (overlap_end < old_end) {
            replacement[replacement_count++] = (exec_memory_mapping){
                overlap_end, old_end - overlap_end, old.protection,
                old.flags};
        }
    }
    if (replacement_count > memory->mapping_capacity) {
        /* The replacement is already independently allocated, so committing
         * it cannot fail after page permissions are changed. */
        memory->mapping_capacity = replacement_count;
    }
    if (page_count)
        memset(memory->page_protection + first_page, protection,
               (size_t)page_count);
    if (!(protection & EXEC_MEMORY_PROT_READ))
        invalidate_atomic_waits(memory, first_page, page_count);
    free(memory->mappings);
    memory->mappings = replacement;
    memory->mapping_count = replacement_count;
    exec_memory_invalidate_fast_cache(memory);
    return EXEC_OK;
}

exec_status memory_address(exec_memory *memory, uint64_t base, uint64_t offset,
                           uint32_t width, size_t *address,
                           exec_error *err) {
    uint64_t visible_pages = memory && memory->process_virtual_memory ?
        memory->pages : (memory ? memory->linear_pages : 0);
    uint64_t size = (visible_pages <= UINT64_MAX / EXEC_PAGE_SIZE) ?
        visible_pages * EXEC_PAGE_SIZE : 0;
    if (!memory || (memory->pages && (!memory->page_data ||
                                      !memory->page_protection)) ||
        base > UINT64_MAX - offset)
        return memory_fault(err, EXEC_MEMORY_FAULT_OUT_OF_RANGE, base,
                            width, 0, "out of bounds memory access");
    uint64_t effective = base + offset;
    if (effective > size || width > size - effective || effective > SIZE_MAX)
        return memory_fault(err, EXEC_MEMORY_FAULT_OUT_OF_RANGE, effective,
                            width, 0, "out of bounds memory access");
    *address = (size_t)effective;
    return EXEC_OK;
}

typedef struct {
    uint8_t width;
    uint8_t valtype;
    uint8_t sign_extend;
} exec_scalar_mem_desc;

static const exec_scalar_mem_desc EXEC_SCALAR_MEM_DESCS[0x3f - 0x28] = {
    [0x28 - 0x28] = {4, WASM_VALTYPE_I32, 0},
    [0x29 - 0x28] = {8, WASM_VALTYPE_I64, 0},
    [0x2a - 0x28] = {4, WASM_VALTYPE_F32, 0},
    [0x2b - 0x28] = {8, WASM_VALTYPE_F64, 0},
    [0x2c - 0x28] = {1, WASM_VALTYPE_I32, 1},
    [0x2d - 0x28] = {1, WASM_VALTYPE_I32, 0},
    [0x2e - 0x28] = {2, WASM_VALTYPE_I32, 1},
    [0x2f - 0x28] = {2, WASM_VALTYPE_I32, 0},
    [0x30 - 0x28] = {1, WASM_VALTYPE_I64, 1},
    [0x31 - 0x28] = {1, WASM_VALTYPE_I64, 0},
    [0x32 - 0x28] = {2, WASM_VALTYPE_I64, 1},
    [0x33 - 0x28] = {2, WASM_VALTYPE_I64, 0},
    [0x34 - 0x28] = {4, WASM_VALTYPE_I64, 1},
    [0x35 - 0x28] = {4, WASM_VALTYPE_I64, 0},
    [0x36 - 0x28] = {4, WASM_VALTYPE_I32, 0},
    [0x37 - 0x28] = {8, WASM_VALTYPE_I64, 0},
    [0x38 - 0x28] = {4, WASM_VALTYPE_F32, 0},
    [0x39 - 0x28] = {8, WASM_VALTYPE_F64, 0},
    [0x3a - 0x28] = {1, WASM_VALTYPE_I32, 0},
    [0x3b - 0x28] = {2, WASM_VALTYPE_I32, 0},
    [0x3c - 0x28] = {1, WASM_VALTYPE_I64, 0},
    [0x3d - 0x28] = {2, WASM_VALTYPE_I64, 0},
    [0x3e - 0x28] = {4, WASM_VALTYPE_I64, 0},
};

exec_status exec_memory_instruction(waste_exec_context *context,
                                    const exec_instr *instr,
                                    exec_error *err) {
    waste_exec_engine *eng = context->engine;
    exec_stack *stack = context->operand_stack;

    if (instr->opcode >= 0x28 && instr->opcode <= 0x35) {
        if (stack->top <= 0)
            return exec_fail(err, EXEC_ERROR_TRAP, "load address missing");
        wasm_value *base = &stack->vals[stack->top - 1];
        size_t address = 0;
        exec_memory *memory = eng->memories[instr->memory_index];
        exec_scalar_mem_desc desc = EXEC_SCALAR_MEM_DESCS[instr->opcode - 0x28];
        uint32_t width = desc.width;
        if (!width || width > 8)
            return exec_fail(err, EXEC_ERROR_TRAP, "invalid scalar load width");
        uint64_t base_address = memory->is_64 ? (uint64_t)base->i64 :
                                               (uint64_t)(uint32_t)base->i32;
        exec_status status = exec_memory_address_inline(
            memory, base_address, instr->u64_imm, width, &address, err);
        if (status != EXEC_OK) return status;
        uint64_t bits = 0;
        status = exec_memory_read_scalar_fast(memory, address, width, &bits, err);
        if (status != EXEC_OK) return status;
        if (desc.sign_extend && width < 8 &&
            (bits & ((uint64_t)1 << (width * 8u - 1u))))
            bits |= UINT64_MAX << (width * 8u);
        if (desc.valtype == WASM_VALTYPE_I32) {
            base->type = WASM_VALTYPE_I32;
            base->i32 = (int32_t)(uint32_t)bits;
        } else if (desc.valtype == WASM_VALTYPE_I64) {
            base->type = WASM_VALTYPE_I64;
            base->i64 = (int64_t)bits;
        } else {
            base->type = (wasm_valtype)desc.valtype;
            memset(base->nan_mode, 0, sizeof(base->nan_mode));
            if (desc.valtype == WASM_VALTYPE_F32) {
                uint32_t word = (uint32_t)bits;
                memcpy(&base->f32, &word, sizeof(word));
            } else {
                memcpy(&base->f64, &bits, sizeof(bits));
            }
        }
        return EXEC_OK;
    }

    if (instr->opcode >= 0x36 && instr->opcode <= 0x3e) {
        if (stack->top < 2)
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "store operands missing");
        const wasm_value *value = &stack->vals[stack->top - 1];
        const wasm_value *base = &stack->vals[stack->top - 2];
        size_t address = 0;
        uint64_t bits;
        exec_memory *memory = eng->memories[instr->memory_index];
        exec_scalar_mem_desc desc = EXEC_SCALAR_MEM_DESCS[instr->opcode - 0x28];
        uint32_t width = desc.width;
        if (!width || width > 8)
            return exec_fail(err, EXEC_ERROR_TRAP, "invalid scalar store width");
        if (desc.valtype == WASM_VALTYPE_F32) {
            uint32_t word;
            memcpy(&word, &value->f32, sizeof(word));
            bits = word;
        } else if (desc.valtype == WASM_VALTYPE_F64) {
            memcpy(&bits, &value->f64, sizeof(bits));
        } else if (desc.valtype == WASM_VALTYPE_I64) {
            bits = (uint64_t)value->i64;
        } else {
            bits = (uint32_t)value->i32;
        }
        uint64_t base_address = memory->is_64 ? (uint64_t)base->i64 :
                                               (uint64_t)(uint32_t)base->i32;
        exec_status status = exec_memory_address_inline(
            memory, base_address, instr->u64_imm, width, &address, err);
        if (status != EXEC_OK) return status;
        stack->top -= 2;
        return exec_memory_write_scalar_fast(memory, address, bits, width, err);
    }

    exec_memory *memory = instr->memory_index < eng->memory_count ?
                          eng->memories[instr->memory_index] : NULL;
    if (!memory)
        return exec_fail(err, EXEC_ERROR_TRAP, "memory missing");
    if (instr->opcode == 0x3f) {
        wasm_value size = memory->is_64 ? i64_value(memory->linear_pages) :
                                         i32_value((uint32_t)memory->linear_pages);
        if (!stack_push(stack, size))
            return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
        return EXEC_OK;
    }

    wasm_value delta;
    if (!stack_pop(stack, &delta) ||
        delta.type != (memory->is_64 ? WASM_VALTYPE_I64 : WASM_VALTYPE_I32))
        return exec_fail(err, EXEC_ERROR_TRAP,
                         "memory.grow operand missing");
    uint64_t add = memory->is_64 ? (uint64_t)delta.i64 :
                                   (uint64_t)(uint32_t)delta.i32;
    uint64_t res = 0;
    exec_status st = exec_fast_memory_grow(eng, instr->memory_index, &add, err);
    if (st != EXEC_OK) return st;
    res = add;
    wasm_value out = memory->is_64 ? i64_value(res) : i32_value((uint32_t)res);
    if (!stack_push(stack, out))
        return exec_fail(err, EXEC_ERROR_TRAP, "stack overflow");
    return EXEC_OK;
}

exec_status exec_fast_memory_grow(waste_exec_engine *eng,
                                  uint32_t memory_index,
                                  uint64_t *slot_inout,
                                  exec_error *err) {
    exec_memory *memory = memory_index < eng->memory_count ?
                          eng->memories[memory_index] : NULL;
    if (!memory)
        return exec_fail(err, EXEC_ERROR_TRAP, "memory missing");
    uint64_t old_pages = memory->linear_pages;
    uint64_t add = memory->is_64 ? *slot_inout : (uint64_t)(uint32_t)*slot_inout;
    uint64_t limit = memory->is_64 ? EXEC_MEM64_MAX_PAGES :
                                     EXEC_MEM32_MAX_PAGES;
    int failed = old_pages > UINT64_MAX - add;
    uint64_t pages = failed ? 0 : old_pages + add;
    exec_error resize_error = {0};
    if (failed || pages > limit ||
        (memory->has_max && pages > memory->max_pages) ||
        pages > SIZE_MAX / EXEC_PAGE_SIZE ||
        exec_memory_resize_pages(memory, pages, &resize_error) != EXEC_OK) {
        *slot_inout = memory->is_64 ? UINT64_MAX : (uint64_t)UINT32_MAX;
        return EXEC_OK;
    }
    *slot_inout = memory->is_64 ? old_pages : (uint64_t)(uint32_t)old_pages;
    (void)err;
    return EXEC_OK;
}

static exec_status memory_copy_bounds(exec_memory *dst_memory,
                                      exec_memory *src_memory,
                                      uint64_t dst, uint64_t src, uint64_t n,
                                      exec_error *err) {
    uint64_t dst_pages = dst_memory->process_virtual_memory ?
        dst_memory->pages : dst_memory->linear_pages;
    uint64_t src_pages = src_memory->process_virtual_memory ?
        src_memory->pages : src_memory->linear_pages;
    uint64_t dst_size = dst_pages * EXEC_PAGE_SIZE;
    uint64_t src_size = src_pages * EXEC_PAGE_SIZE;
    if (dst > dst_size || n > dst_size - dst ||
        src > src_size || n > src_size - src || n > SIZE_MAX)
        return exec_fail(err, EXEC_ERROR_TRAP, "out of bounds memory access");
    return exec_memory_copy(dst_memory, dst, src_memory, src, (size_t)n, err);
}

static exec_status memory_fill_bounds(exec_memory *memory, uint64_t dst,
                                      uint8_t val, uint64_t n, exec_error *err) {
    uint64_t visible_pages = memory->process_virtual_memory ?
        memory->pages : memory->linear_pages;
    uint64_t size = visible_pages * EXEC_PAGE_SIZE;
    if (dst > size || n > size - dst || n > SIZE_MAX)
        return exec_fail(err, EXEC_ERROR_TRAP, "out of bounds memory access");
    return exec_memory_fill(memory, dst, val, (size_t)n, err);
}

static exec_status memory_init_bounds(waste_exec_engine *eng,
                                      exec_memory *memory, uint32_t seg,
                                      uint64_t dst, uint32_t src, uint32_t n,
                                      exec_error *err) {
    uint32_t data_length = eng->data_dropped[seg] ? 0 : eng->data_seg_lengths[seg];
    uint64_t visible_pages = memory->process_virtual_memory ?
        memory->pages : memory->linear_pages;
    uint64_t size = visible_pages * EXEC_PAGE_SIZE;
    if (dst > size || n > size - dst || src > data_length || n > data_length - src)
        return exec_fail(err, EXEC_ERROR_TRAP, "out of bounds memory access");
    return exec_memory_write(memory, dst, eng->data_segs[seg] + src, n, err);
}

exec_status exec_memory_bulk(waste_exec_context *context,
                             const exec_instr *instr, uint32_t subopcode,
                             exec_error *err) {
    waste_exec_engine *eng = context->engine;
    exec_stack *stack = context->operand_stack;

    if (subopcode == 10) { /* memory.copy */
        wasm_value n_v, src_v, dst_v;
        if (!stack_pop(stack, &n_v) || !stack_pop(stack, &src_v) ||
            !stack_pop(stack, &dst_v))
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.copy operands missing");
        if (instr->memory_index >= eng->memory_count ||
            instr->source_memory_index >= eng->memory_count)
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory index out of range");
        exec_memory *dst_memory = eng->memories[instr->memory_index];
        exec_memory *src_memory = eng->memories[instr->source_memory_index];
        uint64_t dst, src, n;
        int length_is_64 = dst_memory->is_64 && src_memory->is_64;
        if (!address_value(&dst_v, dst_memory->is_64, &dst) ||
            !address_value(&src_v, src_memory->is_64, &src) ||
            !address_value(&n_v, length_is_64, &n))
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.copy operand type mismatch");
        return memory_copy_bounds(dst_memory, src_memory, dst, src, n, err);
    }

    if (subopcode == 11) { /* memory.fill */
        wasm_value n_v, value, dst_v;
        if (!stack_pop(stack, &n_v) || !stack_pop(stack, &value) ||
            !stack_pop(stack, &dst_v))
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.fill operands missing");
        if (instr->memory_index >= eng->memory_count)
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory index out of range");
        exec_memory *memory = eng->memories[instr->memory_index];
        uint64_t dst, n;
        if (!address_value(&dst_v, memory->is_64, &dst) ||
            !address_value(&n_v, memory->is_64, &n) ||
            value.type != WASM_VALTYPE_I32)
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.fill operand type mismatch");
        return memory_fill_bounds(memory, dst, (uint8_t)value.i32, n, err);
    }

    if (subopcode == 8) { /* memory.init */
        wasm_value n_v, src_v, dst_v;
        if (!stack_pop(stack, &n_v) || !stack_pop(stack, &src_v) ||
            !stack_pop(stack, &dst_v))
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.init operands missing");
        if (instr->memory_index >= eng->memory_count ||
            instr->u32_imm >= eng->data_count)
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.init index out of range");
        exec_memory *memory = eng->memories[instr->memory_index];
        uint64_t dst;
        uint32_t src = (uint32_t)src_v.i32;
        uint32_t n = (uint32_t)n_v.i32;
        if (!address_value(&dst_v, memory->is_64, &dst) ||
            src_v.type != WASM_VALTYPE_I32 || n_v.type != WASM_VALTYPE_I32)
            return exec_fail(err, EXEC_ERROR_TRAP,
                             "memory.init operand type mismatch");
        return memory_init_bounds(eng, memory, instr->u32_imm, dst, src, n, err);
    }

    if (instr->u32_imm >= eng->data_count)
        return exec_fail(err, EXEC_ERROR_TRAP,
                         "data segment index out of range");
    eng->data_dropped[instr->u32_imm] = 1;
    return EXEC_OK;
}

exec_status exec_fast_memory_bulk(waste_exec_engine *eng,
                                  const exec_fast_op *op,
                                  uint64_t **sp_inout,
                                  exec_error *err) {
    uint64_t *sp = *sp_inout;
    uint32_t sub = op->subop;
    if (sub == 10u) {
        if (op->aux16 >= eng->memory_count || op->u1 >= eng->memory_count)
            return exec_fail(err, EXEC_ERROR_TRAP, "memory index out of range");
        exec_memory *dst_m = eng->memories[op->aux16];
        exec_memory *src_m = eng->memories[(uint32_t)op->u1];
        sp -= 3;
        *sp_inout = sp;
        uint64_t dst = dst_m->is_64 ? sp[0] : (uint64_t)(uint32_t)sp[0];
        uint64_t src = src_m->is_64 ? sp[1] : (uint64_t)(uint32_t)sp[1];
        uint64_t n = (dst_m->is_64 && src_m->is_64) ? sp[2] : (uint64_t)(uint32_t)sp[2];
        return memory_copy_bounds(dst_m, src_m, dst, src, n, err);
    }
    if (sub == 11u) {
        if (op->aux16 >= eng->memory_count)
            return exec_fail(err, EXEC_ERROR_TRAP, "memory index out of range");
        exec_memory *memory = eng->memories[op->aux16];
        sp -= 3;
        *sp_inout = sp;
        uint64_t dst = memory->is_64 ? sp[0] : (uint64_t)(uint32_t)sp[0];
        uint64_t n = memory->is_64 ? sp[2] : (uint64_t)(uint32_t)sp[2];
        return memory_fill_bounds(memory, dst, (uint8_t)sp[1], n, err);
    }
    if (sub == 8u) {
        if (op->aux16 >= eng->memory_count || op->u0 >= eng->data_count)
            return exec_fail(err, EXEC_ERROR_TRAP, "memory.init index out of range");
        exec_memory *memory = eng->memories[op->aux16];
        sp -= 3;
        *sp_inout = sp;
        uint64_t dst = memory->is_64 ? sp[0] : (uint64_t)(uint32_t)sp[0];
        return memory_init_bounds(eng, memory, op->u0, dst,
                                  (uint32_t)sp[1], (uint32_t)sp[2], err);
    }
    if (op->u0 >= eng->data_count)
        return exec_fail(err, EXEC_ERROR_TRAP, "data segment index out of range");
    eng->data_dropped[op->u0] = 1;
    return EXEC_OK;
}

static exec_status atomic_core_execute(waste_exec_engine *engine,
                                      exec_memory *memory,
                                      const wasm_atomic_info *info,
                                      uint64_t imm_offset,
                                      uint64_t address,
                                      uint64_t operand,
                                      uint64_t replacement,
                                      int64_t timeout_val,
                                      uint64_t *result_out,
                                      exec_error *error) {
    uint32_t width = info->width;
    if (!width || width > 8u || (width & (width - 1u)))
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid atomic access width");
    if (info->kind == WASM_ATOMIC_WAIT && !memory->is_shared)
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic wait on unshared memory");
    if ((address + imm_offset) & (width - 1u))
        return exec_fail(error, EXEC_ERROR_TRAP, "unaligned atomic memory access");
    size_t effective = 0;
    exec_status status = exec_memory_address_inline(
        memory, address, imm_offset, width, &effective, error);
    if (status != EXEC_OK) return status;
    uint64_t old = 0, next = operand;
    int write = info->kind != WASM_ATOMIC_LOAD && info->kind != WASM_ATOMIC_WAIT &&
                info->kind != WASM_ATOMIC_NOTIFY;
    if (info->kind != WASM_ATOMIC_STORE) {
        status = exec_memory_read_scalar_fast(memory, effective, width, &old, error);
        if (status != EXEC_OK) return status;
    }
    uint32_t wait_result = 0;
    exec_execution_control *control = engine->execution_control;
    if (info->kind == WASM_ATOMIC_WAIT) {
        if (control && control->atomic_wait) {
            status = control->atomic_wait(control->atomic_context, engine, memory,
                effective, operand, width, timeout_val, &wait_result, error);
            if (status != EXEC_OK) return status;
        } else if (old != operand) wait_result = 1;
        else if (!timeout_val) wait_result = 2;
        else return exec_fail(error, EXEC_ERROR_UNSUPPORTED, "atomic wait requires a scheduler");
    } else if (info->kind == WASM_ATOMIC_NOTIFY) {
        if (memory->is_shared && control && control->atomic_notify) {
            status = control->atomic_notify(control->atomic_context, memory, effective,
                (uint32_t)operand, &wait_result, error);
            if (status != EXEC_OK) return status;
        }
    } else {
        switch (info->kind) {
        case WASM_ATOMIC_ADD: next = old + operand; break;
        case WASM_ATOMIC_SUB: next = old - operand; break;
        case WASM_ATOMIC_AND: next = old & operand; break;
        case WASM_ATOMIC_OR: next = old | operand; break;
        case WASM_ATOMIC_XOR: next = old ^ operand; break;
        case WASM_ATOMIC_CMPXCHG: {
            uint64_t mask = width == 8 ? UINT64_MAX :
                (UINT64_C(1) << (8 * width)) - 1;
            write = old == (operand & mask);
            next = replacement;
            break;
        }
        default: break;
        }
        if (write) {
            status = exec_memory_write_scalar_fast(memory, effective, next, width, error);
            if (status != EXEC_OK) return status;
        }
    }
    if (info->kind == WASM_ATOMIC_WAIT || info->kind == WASM_ATOMIC_NOTIFY)
        *result_out = (uint64_t)wait_result;
    else
        *result_out = old;
    return EXEC_OK;
}

exec_status exec_fast_atomic_slow(waste_exec_engine *engine,
                                  const exec_fast_op *op,
                                  uint64_t **sp_inout,
                                  exec_error *error) {
    wasm_atomic_info info;
    if (!wasm_atomic_get_info(op->subop, &info))
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid atomic opcode");
    if (info.kind == WASM_ATOMIC_FENCE) return EXEC_OK;
    uint32_t width = info.width;
    if (!width || width > 8 || (width & (width - 1u)))
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid atomic access width");
    if (op->aux16 >= engine->memory_count)
        return exec_fail(error, EXEC_ERROR_TRAP, "unknown atomic memory");
    exec_memory *memory = engine->memories[op->aux16];
    uint64_t *sp = *sp_inout;
    int pop_n = info.kind == WASM_ATOMIC_WAIT ? 3 :
                info.kind == WASM_ATOMIC_CMPXCHG ? 3 :
                info.kind == WASM_ATOMIC_LOAD ? 1 : 2;
    uint64_t base_raw = sp[-pop_n];
    uint64_t address = memory->is_64 ? base_raw : (uint64_t)(uint32_t)base_raw;
    uint64_t operand = 0, replacement = 0;
    int64_t timeout_val = 0;
    if (info.kind == WASM_ATOMIC_WAIT) {
        operand = info.value_type == WASM_VALTYPE_I32 ?
            (uint64_t)(uint32_t)sp[-2] : sp[-2];
        timeout_val = (int64_t)sp[-1];
    } else if (info.kind == WASM_ATOMIC_CMPXCHG) {
        operand = info.value_type == WASM_VALTYPE_I32 ?
            (uint64_t)(uint32_t)sp[-2] : sp[-2];
        replacement = info.value_type == WASM_VALTYPE_I32 ?
            (uint64_t)(uint32_t)sp[-1] : sp[-1];
    } else if (info.kind != WASM_ATOMIC_LOAD) {
        operand = info.value_type == WASM_VALTYPE_I32 ?
            (uint64_t)(uint32_t)sp[-1] : sp[-1];
    }
    uint64_t result_bits = 0;
    exec_status st = atomic_core_execute(
        engine, memory, &info, op->u1, address, operand, replacement,
        timeout_val, &result_bits, error);
    if (st == EXEC_YIELD) {
        /* Leave base, expected, and timeout on *sp_inout for retry on resume. */
        return st;
    }
    if (st != EXEC_OK) return st;
    sp -= pop_n;
    if (info.kind != WASM_ATOMIC_STORE) {
        int i32_out = (info.kind == WASM_ATOMIC_WAIT ||
                       info.kind == WASM_ATOMIC_NOTIFY ||
                       info.value_type == WASM_VALTYPE_I32);
        *sp++ = i32_out ? (uint64_t)(uint32_t)result_bits : result_bits;
    }
    *sp_inout = sp;
    return EXEC_OK;
}

/* Each complete instruction runs between scheduler safepoints. Read/modify/
 * write uses the same bounded, protected page accessors as ordinary memory;
 * no host call or evaluator yield can split the operation. A future concurrent
 * backend must serialize these with every shared-memory access and growth. */
exec_status exec_atomic_instruction(waste_exec_context *context,
        const exec_instr *instr, exec_error *error) {
    wasm_atomic_info info;
    if (!wasm_atomic_get_info(instr->simd_op, &info))
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid atomic opcode");
    if (info.kind == WASM_ATOMIC_FENCE) return EXEC_OK;
    uint32_t width = info.width;
    if (!width || width > 8 || (width & (width - 1u)))
        return exec_fail(error, EXEC_ERROR_TRAP, "invalid atomic access width");
    waste_exec_engine *engine = context->engine;
    exec_stack *stack = context->operand_stack;
    if (instr->memory_index >= engine->memory_count)
        return exec_fail(error, EXEC_ERROR_TRAP, "unknown atomic memory");
    exec_memory *memory = engine->memories[instr->memory_index];
    wasm_value base, value = {0}, expected = {0}, timeout = {0};
    if (info.kind == WASM_ATOMIC_WAIT &&
        (!stack_pop(stack, &timeout) || timeout.type != WASM_VALTYPE_I64))
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic timeout missing");
    if (info.kind == WASM_ATOMIC_CMPXCHG &&
        (!stack_pop(stack, &value) || value.type != info.value_type))
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic replacement missing");
    if (info.kind != WASM_ATOMIC_LOAD &&
        (!stack_pop(stack, &expected) || expected.type != info.value_type))
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic operand missing");
    if (!stack_pop(stack, &base)) return exec_fail(error, EXEC_ERROR_TRAP, "atomic address missing");
    uint64_t address;
    if (!address_value(&base, memory->is_64, &address))
        return exec_fail(error, EXEC_ERROR_TRAP, "atomic address type mismatch");
    uint64_t operand = info.value_type == WASM_VALTYPE_I32 ?
        (uint64_t)(uint32_t)expected.i32 : (uint64_t)expected.i64;
    uint64_t replacement = info.value_type == WASM_VALTYPE_I32 ?
        (uint64_t)(uint32_t)value.i32 : (uint64_t)value.i64;
    uint64_t result_bits = 0;
    exec_status status = atomic_core_execute(
        engine, memory, &info, instr->u64_imm, address, operand, replacement,
        timeout.i64, &result_bits, error);
    if (status == EXEC_YIELD) {
        if (!stack_push(stack, base) || !stack_push(stack, expected) || !stack_push(stack, timeout))
            return exec_fail(error, EXEC_ERROR_TRAP, "atomic retry stack overflow");
        return status;
    }
    if (status != EXEC_OK) return status;
    if (info.kind == WASM_ATOMIC_STORE) return EXEC_OK;
    wasm_value output = {0};
    output.type = info.kind == WASM_ATOMIC_WAIT || info.kind == WASM_ATOMIC_NOTIFY ?
        WASM_VALTYPE_I32 : info.value_type;
    if (info.kind == WASM_ATOMIC_WAIT || info.kind == WASM_ATOMIC_NOTIFY)
        output.i32 = (int32_t)(uint32_t)result_bits;
    else if (output.type == WASM_VALTYPE_I32)
        output.i32 = (int32_t)(uint32_t)result_bits;
    else
        output.i64 = (int64_t)result_bits;
    return stack_push(stack, output) ? EXEC_OK :
        exec_fail(error, EXEC_ERROR_TRAP, "atomic result stack overflow");
}
