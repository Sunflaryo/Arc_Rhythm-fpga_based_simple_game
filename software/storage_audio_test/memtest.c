#include "memtest.h"
#include <stdio.h>
#include <stdlib.h>

int memtest_words(volatile uint32_t *buf, size_t words) {
    if (!buf || words == 0) return -1;

    for (size_t i = 0; i < words; i++) {
        buf[i] = 0xA5A50000u ^ (uint32_t)i;
    }

    int errors = 0;
    for (size_t i = 0; i < words; i++) {
        uint32_t expected = 0xA5A50000u ^ (uint32_t)i;
        uint32_t got = buf[i];
        if (got != expected) {
            errors++;
            if (errors < 10) {
                printf("mem error @ word %lu: got 0x%08lx expected 0x%08lx\n",
                       (unsigned long)i, (unsigned long)got, (unsigned long)expected);
            }
        }
    }
    return errors;
}

int memtest_malloc_bytes(size_t bytes) {
    if (bytes < sizeof(uint32_t)) bytes = sizeof(uint32_t);
    bytes &= ~(sizeof(uint32_t) - 1u);

    printf("malloc SDRAM/heap test: %lu bytes\n", (unsigned long)bytes);
    uint32_t *buf = (uint32_t *)malloc(bytes);
    if (!buf) {
        printf("malloc failed; check BSP heap location/size and SDRAM setup\n");
        return -1;
    }

    int errors = memtest_words(buf, bytes / sizeof(uint32_t));
    printf("memtest complete: errors = %d\n", errors);
    free(buf);
    return errors;
}
