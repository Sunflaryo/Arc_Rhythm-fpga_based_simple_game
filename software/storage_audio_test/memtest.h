#ifndef MEMTEST_H
#define MEMTEST_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int memtest_words(volatile uint32_t *buf, size_t words);
int memtest_malloc_bytes(size_t bytes);

#ifdef __cplusplus
}
#endif

#endif
