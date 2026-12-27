// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// Single DSP producer, single audio engine consumer. The owner serializes
// open/close with the device lock, with the consumer stopped on open.
// Odd generation = open. Atomically publishing generation + write index
// rejects a late completion even if a new session reuses the same index.
namespace opd_mic {
struct Cursor {
    uint64_t published;
    uint32_t read;
    static constexpr uint64_t generation = 1ULL << 32;
    static constexpr uint64_t high = 0xffffffff00000000ULL;
    void open() {
        const uint64_t state = __atomic_load_n(&published, __ATOMIC_ACQUIRE);
        __atomic_store_n(&read, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&published, ((state & high) + 2 * generation) | generation, __ATOMIC_RELEASE);
    }
    void close() {
        __atomic_fetch_and(&published, ~generation, __ATOMIC_ACQ_REL);
    }
    uint64_t snapshot() const { return __atomic_load_n(&published, __ATOMIC_ACQUIRE); }
    bool commit(uint64_t ticket, uint32_t count) {
        if (!(ticket & generation)) return false;
        uint64_t next = (ticket & high) | (static_cast<uint32_t>(ticket) + count);
        return __atomic_compare_exchange_n(&published, &ticket, next, false,
                                           __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
};
}
