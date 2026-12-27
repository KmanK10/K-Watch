#include "big_heap.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "lvgl.h"

#define PREFER_PSRAM  2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT

void *big_malloc(size_t size)
{
    return heap_caps_malloc_prefer(size, PREFER_PSRAM);
}

void *big_realloc(void *p, size_t size)
{
    return heap_caps_realloc_prefer(p, size, PREFER_PSRAM);
}

char *big_strdup(const char *s)
{
    size_t size = strlen(s) + 1;
    char *copy = big_malloc(size);
    if (copy) {
        memcpy(copy, s, size);
    }
    return copy;
}

// ---- LVGL's allocator (CONFIG_LV_USE_CUSTOM_MALLOC) ----

#if LV_USE_STDLIB_MALLOC != LV_STDLIB_CUSTOM
#error "Generated config is out of date: delete firmware/sdkconfig.twatch-* and build again."
#endif

void lv_mem_init(void)
{
}

void lv_mem_deinit(void)
{
}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    (void)mem;
    (void)bytes;
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    (void)pool;
}

void *lv_malloc_core(size_t size)
{
    return big_malloc(size);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    return big_realloc(p, new_size);
}

void lv_free_core(void *p)
{
    free(p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    (void)mon_p;
}

lv_result_t lv_mem_test_core(void)
{
    return LV_RESULT_OK;
}
