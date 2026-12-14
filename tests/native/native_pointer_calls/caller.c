#include "abi_symbols.h"
#include <stdbool.h>
#include <stdint.h>

extern uint64_t zero(void *) __asm__(DYNLEX_SYMBOL(ABI_CALL_ZERO_ARGUMENTS));
extern int32_t add(void *, int32_t, int32_t) __asm__(DYNLEX_SYMBOL(ABI_CALL_ADDITION));
extern void increment(void *, int32_t *) __asm__(DYNLEX_SYMBOL(ABI_CALL_INCREMENT));
extern float float32(void *, float) __asm__(DYNLEX_SYMBOL(ABI_CALL_FLOAT32));
extern double float64(void *, double) __asm__(DYNLEX_SYMBOL(ABI_CALL_FLOAT64));
extern void *pointer_result(void *, void *) __asm__(DYNLEX_SYMBOL(ABI_CALL_POINTER_RESULT));
extern bool predicate(void *, bool) __asm__(DYNLEX_SYMBOL(ABI_CALL_PREDICATE));
extern int8_t signed_octet_result(void *) __asm__(DYNLEX_SYMBOL(ABI_CALL_SIGNED_OCTET_RESULT));
extern uint8_t unsigned_octet_result(void *) __asm__(DYNLEX_SYMBOL(ABI_CALL_UNSIGNED_OCTET_RESULT));
extern int16_t signed_halfword_result(void *) __asm__(DYNLEX_SYMBOL(ABI_CALL_SIGNED_HALFWORD_RESULT));
extern uint16_t unsigned_halfword_result(void *) __asm__(DYNLEX_SYMBOL(ABI_CALL_UNSIGNED_HALFWORD_RESULT));
extern uint64_t scalar(void *, bool, int8_t, uint8_t, int16_t, uint16_t, uint64_t) __asm__(DYNLEX_SYMBOL(ABI_CALL_SCALAR));

static uint64_t return_max(void) { return UINT64_MAX; }
static int32_t add_values(int32_t left, int32_t right) { return left + right; }
static void increment_value(int32_t *value) { ++*value; }
static float double_float(float value) { return value * 2.0f; }
static double halve_double(double value) { return value / 2.0; }
static void *identity_pointer(void *value) { return value; }
static bool negate(bool value) { return !value; }
static int8_t return_signed_octet(void) { return INT8_MIN; }
static uint8_t return_unsigned_octet(void) { return UINT8_MAX; }
static int16_t return_signed_halfword(void) { return INT16_MIN; }
static uint16_t return_unsigned_halfword(void) { return UINT16_MAX; }
static uint64_t check_scalars(bool flag, int8_t signed_octet, uint8_t unsigned_octet, int16_t signed_halfword, uint16_t unsigned_halfword, uint64_t wide) {
    return flag && signed_octet == INT8_MIN && unsigned_octet == UINT8_MAX && signed_halfword == INT16_MIN && unsigned_halfword == UINT16_MAX && wide == UINT64_C(0xfedcba9876543210) ? wide : 0;
}

int main(void) {
    int32_t value = 41;
    if (zero((void *)return_max) != UINT64_MAX) return 1;
    if (add((void *)add_values, 19, 23) != 42) return 2;
    increment((void *)increment_value, &value);
    if (value != 42) return 3;
    if (float32((void *)double_float, 1.25f) != 2.5f) return 4;
    if (float64((void *)halve_double, 9.0) != 4.5) return 5;
    if (pointer_result((void *)identity_pointer, &value) != &value) return 6;
    if (predicate((void *)negate, false) != true || predicate((void *)negate, true) != false) return 7;
    if (signed_octet_result((void *)return_signed_octet) != INT8_MIN) return 8;
    if (unsigned_octet_result((void *)return_unsigned_octet) != UINT8_MAX) return 9;
    if (signed_halfword_result((void *)return_signed_halfword) != INT16_MIN) return 10;
    if (unsigned_halfword_result((void *)return_unsigned_halfword) != UINT16_MAX) return 11;
    if (scalar((void *)check_scalars, true, INT8_MIN, UINT8_MAX, INT16_MIN, UINT16_MAX, UINT64_C(0xfedcba9876543210)) != UINT64_C(0xfedcba9876543210)) return 12;
    return 0;
}
