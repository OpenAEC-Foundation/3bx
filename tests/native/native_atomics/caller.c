#include "abi_symbols.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <pthread.h>
extern uint64_t increment(void *) __asm__(DYNLEX_SYMBOL(ABI_INCREMENT));
extern uint64_t load_count(void *) __asm__(DYNLEX_SYMBOL(ABI_LOAD_COUNT));
extern void publish(void *) __asm__(DYNLEX_SYMBOL(ABI_PUBLISH));
extern bool is_ready(void *) __asm__(DYNLEX_SYMBOL(ABI_IS_READY));
extern bool exchange_boolean(void *, bool) __asm__(DYNLEX_SYMBOL(ABI_EXCHANGE_BOOLEAN));
extern int8_t add_signed_octet(void *) __asm__(DYNLEX_SYMBOL(ABI_ADD_SIGNED_OCTET));
extern uint8_t subtract_unsigned_octet(void *) __asm__(DYNLEX_SYMBOL(ABI_SUBTRACT_UNSIGNED_OCTET));
extern float exchange_float(void *, float) __asm__(DYNLEX_SYMBOL(ABI_EXCHANGE_FLOAT));
extern void *exchange_pointer(void *, void *) __asm__(DYNLEX_SYMBOL(ABI_EXCHANGE_POINTER));
extern bool *exchange_boolean_pointer(void *, bool *) __asm__(DYNLEX_SYMBOL(ABI_EXCHANGE_BOOLEAN_POINTER));
extern uint32_t wrapped_exchange(void *, uint32_t) __asm__(DYNLEX_SYMBOL(ABI_WRAPPED_EXCHANGE));
extern uint32_t wrapped_increment(void *) __asm__(DYNLEX_SYMBOL(ABI_WRAPPED_INCREMENT));
extern uint32_t wrapped_load(void *) __asm__(DYNLEX_SYMBOL(ABI_WRAPPED_LOAD));
extern void wrapped_store(void *, uint32_t) __asm__(DYNLEX_SYMBOL(ABI_WRAPPED_STORE));
static _Atomic uint64_t count;
static _Atomic bool flag;
static int payload;
static float float_from_bits(uint32_t bits) {
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}
static uint32_t float_bits(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}
static void *worker(void *unused) {
    (void)unused;
    for (int index = 0; index < 10000; ++index)
        increment(&count);
    return 0;
}
static void *consumer(void *unused) {
    (void)unused;
    while (!is_ready(&flag)) {}
    return payload == 42 ? 0 : (void *)1;
}
int main(void) {
    pthread_t workers[4], reader;
    for (int index = 0; index < 4; ++index)
        if (pthread_create(&workers[index], 0, worker, 0)) return 1;
    for (int index = 0; index < 4; ++index)
        if (pthread_join(workers[index], 0)) return 2;
    if (load_count(&count) != 40000) return 3;
    if (pthread_create(&reader, 0, consumer, 0)) return 4;
    payload = 42;
    publish(&flag);
    void *result = 0;
    if (pthread_join(reader, &result) || result) return 5;
    _Atomic bool boolean = true;
    if (!exchange_boolean(&boolean, false) || atomic_load(&boolean)) return 6;
    _Atomic int8_t signed_octet = INT8_MAX;
    if (add_signed_octet(&signed_octet) != INT8_MAX || atomic_load(&signed_octet) != INT8_MIN) return 7;
    _Atomic uint8_t unsigned_octet = 0;
    if (subtract_unsigned_octet(&unsigned_octet) != 0 || atomic_load(&unsigned_octet) != UINT8_MAX) return 8;
    _Atomic float floating = 0;
    atomic_store(&floating, float_from_bits(UINT32_C(0x7fc01234)));
    if (float_bits(exchange_float(&floating, float_from_bits(UINT32_C(0x3f800001)))) != UINT32_C(0x7fc01234)) return 9;
    if (float_bits(atomic_load(&floating)) != UINT32_C(0x3f800001)) return 10;
    _Atomic(void *) pointer = (void *)(uintptr_t)UINT32_C(0x1234);
    void *replacement = (void *)(uintptr_t)UINT32_C(0x5678);
    if (exchange_pointer(&pointer, replacement) != (void *)(uintptr_t)UINT32_C(0x1234)) return 11;
    if (atomic_load(&pointer) != replacement) return 12;
    bool old_boolean = false;
    bool new_boolean = true;
    _Atomic(bool *) boolean_pointer = &old_boolean;
    if ((uintptr_t)exchange_boolean_pointer(&boolean_pointer, &new_boolean) != (uintptr_t)&old_boolean) return 13;
    if ((uintptr_t)atomic_load(&boolean_pointer) != (uintptr_t)&new_boolean) return 14;
    _Atomic uint32_t wrapped = 7;
    if (wrapped_exchange(&wrapped, 9) != 7 || wrapped_increment(&wrapped) != 9) return 15;
    if (wrapped_load(&wrapped) != 10) return 16;
    wrapped_store(&wrapped, 11);
    return atomic_load(&wrapped) == 11 ? 0 : 17;
}
