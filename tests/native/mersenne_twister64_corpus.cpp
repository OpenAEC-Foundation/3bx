#include "abi_symbols.h"
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include "random_reference.h"

struct Engine { std::uint64_t state[312]; std::uint64_t index; };
static_assert(sizeof(Engine) == 2504);
extern "C" void seed_fn(void*, std::uint64_t) __asm__(DYNLEX_SYMBOL(ABI_SEED));
extern "C" std::uint64_t next_fn(void*) __asm__(DYNLEX_SYMBOL(ABI_NEXT));
extern "C" double fraction64_fn(void*) __asm__(DYNLEX_SYMBOL(ABI_FRACTION64));
extern "C" float fraction32_fn(void*) __asm__(DYNLEX_SYMBOL(ABI_FRACTION32));

static std::uint64_t undoRight(std::uint64_t value, int shift, std::uint64_t mask) {
    std::uint64_t result = value;
    for (int iteration = 0; iteration < 8; ++iteration) result = value ^ ((result >> shift) & mask);
    return result;
}

static std::uint64_t undoLeft(std::uint64_t value, int shift, std::uint64_t mask) {
    std::uint64_t result = value;
    for (int iteration = 0; iteration < 8; ++iteration) result = value ^ ((result << shift) & mask);
    return result;
}

static std::uint64_t untemper(std::uint64_t value) {
    value = undoRight(value, 43, UINT64_MAX);
    value = undoLeft(value, 37, UINT64_C(0xFFF7EEE000000000));
    value = undoLeft(value, 17, UINT64_C(0x71D67FFFEDA60000));
    return undoRight(value, 29, UINT64_C(0x5555555555555555));
}

struct OneDraw {
    using result_type = std::uint64_t;
    std::uint64_t value;
    bool consumed = false;
    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return UINT64_MAX; }
    result_type operator()() {
        if (consumed) std::abort();
        consumed = true;
        return value;
    }
};

static int checkEndpoint(std::uint64_t output) {
    Engine rawCheck{};
    rawCheck.index = 0;
    rawCheck.state[0] = untemper(output);
    if (next_fn(&rawCheck) != output) return 9;
    Engine actual{};
    actual.index = 0;
    actual.state[0] = untemper(output);
    OneDraw expected{output};
    const float actual32 = fraction32_fn(&actual);
    const float expected32 = random_reference::unit_fraction<float>(expected);
    if (std::bit_cast<std::uint32_t>(actual32) != std::bit_cast<std::uint32_t>(expected32)) {
        std::cerr << "f32 endpoint mismatch " << output << " got "
                  << std::hex << std::bit_cast<std::uint32_t>(actual32) << " expected "
                  << std::bit_cast<std::uint32_t>(expected32) << std::dec << "\n";
        return 6;
    }

    actual.index = 0;
    actual.state[0] = untemper(output);
    expected = OneDraw{output};
    const double actual64 = fraction64_fn(&actual);
    const double expected64 = random_reference::unit_fraction<double>(expected);
    if (std::bit_cast<std::uint64_t>(actual64) != std::bit_cast<std::uint64_t>(expected64)) {
        std::cerr << "f64 endpoint mismatch " << output << " got "
                  << std::hex << std::bit_cast<std::uint64_t>(actual64) << " expected "
                  << std::bit_cast<std::uint64_t>(expected64) << std::dec << "\n";
        return 7;
    }
    return 0;
}

int main() {
    const std::uint64_t seeds[] = {0, 1, 5489, UINT64_C(1) << 63, UINT64_MAX};
    for (std::uint64_t seed : seeds) {
        Engine actual{};
        std::mt19937_64 expected(seed);
        seed_fn(&actual, seed);
        for (int draw = 0; draw < 10000; ++draw) {
            if (next_fn(&actual) != expected()) return 1;
        }

        Engine actualFractions{};
        std::mt19937_64 expectedFractions(seed);
        seed_fn(&actualFractions, seed);
        for (int draw = 0; draw < 10000; ++draw) {
            const float actual32 = fraction32_fn(&actualFractions);
            const float expected32 = random_reference::unit_fraction<float>(expectedFractions);
            if (std::bit_cast<std::uint32_t>(actual32) != std::bit_cast<std::uint32_t>(expected32)) return 2;
            const double actual64 = fraction64_fn(&actualFractions);
            const double expected64 = random_reference::unit_fraction<double>(expectedFractions);
            if (std::bit_cast<std::uint64_t>(actual64) != std::bit_cast<std::uint64_t>(expected64)) return 3;
        }

        Engine first{}, second{};
        seed_fn(&first, seed);
        seed_fn(&second, seed);
        if (next_fn(&first) != next_fn(&second)) return 4;
        std::mt19937_64 advancedExpected(seed);
        advancedExpected();
        for (int draw = 0; draw < 17; ++draw) {
            if (next_fn(&first) != advancedExpected()) return 5;
        }
        std::mt19937_64 resetExpected(seed);
        seed_fn(&second, seed);
        if (next_fn(&second) != resetExpected()) return 8;
    }
    const std::uint64_t endpointValues[] = {
        0,
        1,
        UINT64_C(1) << 32,
        UINT64_C(1) << 63,
        UINT64_MAX / 2,
        UINT64_MAX - (UINT64_C(1) << 39) - 1,
        UINT64_MAX - (UINT64_C(1) << 39),
        UINT64_MAX - (UINT64_C(1) << 39) + 1,
        UINT64_MAX - 2049,
        UINT64_MAX - 2048,
        UINT64_MAX - 2047,
        UINT64_MAX - 1024,
        UINT64_MAX - 1023,
        UINT64_MAX - 1022,
        UINT64_MAX,
    };
    for (std::uint64_t output : endpointValues) {
        const int result = checkEndpoint(output);
        if (result != 0) return result;
    }
    return 0;
}
