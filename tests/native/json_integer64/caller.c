#include "abi_symbols.h"
#include <stdint.h>
extern int64_t signed_round_trip(int64_t) __asm__(DYNLEX_SYMBOL(ABI_SIGNED_JSON_ROUND_TRIP));
extern uint64_t unsigned_round_trip(uint64_t) __asm__(DYNLEX_SYMBOL(ABI_UNSIGNED_JSON_ROUND_TRIP));
int main(void) {
    if (signed_round_trip(INT64_MIN) != INT64_MIN) return 1;
    if (signed_round_trip(INT64_MAX) != INT64_MAX) return 2;
    if (unsigned_round_trip(UINT64_C(9007199254740993)) != UINT64_C(9007199254740993)) return 3;
    if (unsigned_round_trip(UINT64_MAX) != UINT64_MAX) return 4;
    return 0;
}
