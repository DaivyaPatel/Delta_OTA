#include <stdint.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "poison_faults.h"

#if defined(POISON_NULL_DEREF) || defined(POISON_WDT_HANG) || defined(POISON_HEAP_LEAK)
static const char *TAG = "poison";
#endif

#ifdef POISON_NULL_DEREF
__attribute__((noinline)) static void poison_trigger_null_deref(void)
{
    ESP_LOGE(TAG, "Triggering POISON_NULL_DEREF...");
    vTaskDelay(pdMS_TO_TICKS(500));
    volatile uint32_t *ptr = (volatile uint32_t *)0;
    *ptr = 0xDEADU;
}
#endif

#ifdef POISON_WDT_HANG
__attribute__((noinline)) static void poison_trigger_wdt_hang(void)
{
    ESP_LOGE(TAG, "Triggering POISON_WDT_HANG...");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_task_wdt_add(NULL);
    for (;;) {
        __asm__ volatile("nop");
    }
}
#endif

#ifdef POISON_HEAP_LEAK
__attribute__((noinline)) static void poison_trigger_heap_leak(void)
{
    ESP_LOGE(TAG, "Triggering POISON_HEAP_LEAK...");
    for (int i = 0; i < 64; i++) {
        void *p = malloc(16384);
        if (p == NULL) {
            break;
        }
        /* Touch memory so optimizer cannot elide allocation */
        ((volatile uint8_t *)p)[0] = (uint8_t)i;
    }
}
#endif

#ifdef OTA_BULK_TEST_ASSET
__attribute__((noinline)) static void ota_bulk_test_hook(void)
{
    static volatile uint32_t s_sink = 0x12345678U;
    for (uint32_t i = 0; i < 16U; i++) {
        s_sink ^= (i * 0x9E3779B9U);
    }
    ESP_LOGD("bulk", "hook=0x%08x", (unsigned)s_sink);
}
#endif

void poison_faults_check_and_trigger(void)
{
#ifdef POISON_NULL_DEREF
    poison_trigger_null_deref();
#elif defined(POISON_WDT_HANG)
    poison_trigger_wdt_hang();
#elif defined(POISON_HEAP_LEAK)
    poison_trigger_heap_leak();
#elif defined(OTA_BULK_TEST_ASSET)
    ota_bulk_test_hook();
#endif
}
