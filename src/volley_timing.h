#ifndef KEEPERFX_VOLLEY_TIMING_H
#define KEEPERFX_VOLLEY_TIMING_H
#include <stdint.h>
/* All offsets are relative to the already scaled first action. */
static inline uint32_t volley_nominal_offset(unsigned n, unsigned spacing, unsigned num, unsigned den)
{
    return (uint32_t)(((uint64_t)n * (spacing + 1u) * num) / den);
}
static inline uint32_t volley_offset(unsigned n, unsigned spacing, unsigned num, unsigned den)
{
    uint32_t offset = volley_nominal_offset(n, spacing, num, den);
    return offset < n ? n : offset;
}
static inline uint32_t volley_duration(unsigned total, unsigned first, unsigned n, unsigned spacing, unsigned num, unsigned den)
{
    uint32_t nominal = volley_nominal_offset(n, spacing, num, den);
    uint32_t actual = volley_offset(n, spacing, num, den);
    uint32_t nominal_end = first + nominal;
    return first + actual + (total > nominal_end ? total - nominal_end : 0);
}
#endif
