#include <stdint.h>
#include <stdbool.h>

#define SUM_SYMBOL sum_3a_32_bit_integer8left5_and_3a_32_bit_integer8right5_callable_i32_i32
#define INCREMENT_SYMBOL increment_3a_pointer_to_a_32_bit_integer8value5_callable_i32_2a_
#define PREDICATE_SYMBOL predicate_332_bit_floating5point_number8left5_above_332_bit_floating5point_number8right5_minimum_332_bit_floating5point_number8minimum5_callable_f32_f32_f32
#define NEGATE_SYMBOL negate_3boolean8flag5_callable_bool
#define FOREIGN_PREDICATE_SYMBOL foreign_predicate_332_bit_floating5point_number8left5_above_332_bit_floating5point_number8right5_minimum_332_bit_floating5point_number8minimum5_callable_f32_f32_f32
#define OCTET_SYMBOL signed_octet_38_bit_integer8value5_callable_i8
#define HALFWORD_SYMBOL signed_halfword_316_bit_integer8value5_callable_i16
#define FOREIGN_OCTET_SYMBOL foreign_signed_octet_38_bit_integer8value5_callable_i8
#define UNSIGNED_OCTET_SYMBOL unsigned_octet_38_bit_unsigned_integer8value5_callable_u8
#define UNSIGNED_HALFWORD_SYMBOL unsigned_halfword_316_bit_unsigned_integer8value5_callable_u16
#define FOREIGN_UNSIGNED_OCTET_SYMBOL foreign_unsigned_octet_38_bit_unsigned_integer8value5_callable_u8
#define FOREIGN_UNSIGNED_HALFWORD_SYMBOL foreign_unsigned_halfword_316_bit_unsigned_integer8value5_callable_u16
#define FOREIGN_UNSIGNED_RESULT_SYMBOL foreign_unsigned_result_callable

extern int32_t SUM_SYMBOL(int32_t left, int32_t right);
extern void INCREMENT_SYMBOL(int32_t *value);
extern bool PREDICATE_SYMBOL(float left, float right, float minimum);
extern bool NEGATE_SYMBOL(bool value);
extern int32_t FOREIGN_PREDICATE_SYMBOL(float left, float right, float minimum);
extern int8_t OCTET_SYMBOL(int8_t value);
extern int16_t HALFWORD_SYMBOL(int16_t value);
extern int32_t FOREIGN_OCTET_SYMBOL(int8_t value);
extern uint8_t UNSIGNED_OCTET_SYMBOL(uint8_t value);
extern uint16_t UNSIGNED_HALFWORD_SYMBOL(uint16_t value);
extern uint32_t FOREIGN_UNSIGNED_OCTET_SYMBOL(uint8_t value);
extern uint32_t FOREIGN_UNSIGNED_HALFWORD_SYMBOL(uint16_t value);
extern uint16_t FOREIGN_UNSIGNED_RESULT_SYMBOL(void);

int32_t bool_value(bool value) { return value; }
int32_t octet_value(int8_t value) { return value; }
uint32_t unsigned_octet_value(uint8_t value) { return value; }
uint32_t unsigned_halfword_value(uint16_t value) { return value; }
uint16_t unsigned_halfword_result(void) { return UINT16_MAX; }

int main(void) {
    int32_t value = 41;
    INCREMENT_SYMBOL(&value);
    if (SUM_SYMBOL(19, 23) != 42 || value != 42) return 1;
    if ((int)PREDICATE_SYMBOL(100.0f, 98.8f, 1.0f) != 1) return 2;
    if ((int)PREDICATE_SYMBOL(100.0f, 99.4f, 1.0f) != 0) return 3;
    if ((int)NEGATE_SYMBOL(true) != 0 || (int)NEGATE_SYMBOL(false) != 1) return 4;
    if (FOREIGN_PREDICATE_SYMBOL(100.0f, 98.8f, 1.0f) != 1) return 5;
    if (FOREIGN_PREDICATE_SYMBOL(100.0f, 99.4f, 1.0f) != 0) return 6;
    if ((int)OCTET_SYMBOL(-128) != -128 || (int)OCTET_SYMBOL(127) != 127) return 7;
    if ((int)HALFWORD_SYMBOL(-32768) != -32768 || (int)HALFWORD_SYMBOL(32767) != 32767) return 8;
    if (FOREIGN_OCTET_SYMBOL(-128) != -128 || FOREIGN_OCTET_SYMBOL(127) != 127) return 9;
    if ((int)UNSIGNED_OCTET_SYMBOL(0) != 0 || (int)UNSIGNED_OCTET_SYMBOL(UINT8_MAX) != UINT8_MAX) return 10;
    if ((int)UNSIGNED_HALFWORD_SYMBOL(0) != 0 || (int)UNSIGNED_HALFWORD_SYMBOL(UINT16_MAX) != UINT16_MAX) return 11;
    if (FOREIGN_UNSIGNED_OCTET_SYMBOL(UINT8_MAX) != UINT8_MAX) return 12;
    if (FOREIGN_UNSIGNED_HALFWORD_SYMBOL(UINT16_MAX) != UINT16_MAX) return 13;
    if ((int)FOREIGN_UNSIGNED_RESULT_SYMBOL() != UINT16_MAX) return 14;
    return 0;
}
