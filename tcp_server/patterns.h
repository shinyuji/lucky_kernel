#ifndef LK_PATTERNS_H
#define LK_PATTERNS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint8_t bytes[20000]; size_t length; } SamplePattern;
int pattern_init(SamplePattern *pattern, const char *name);
void pattern_fill(const SamplePattern *pattern, uint64_t first_sample, uint8_t *out, size_t count);
#ifdef __cplusplus
}
#endif
#endif
