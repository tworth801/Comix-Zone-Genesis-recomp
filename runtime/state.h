// Save states: every field goes through io(), in one order for saving and loading.
#pragma once
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>
struct StateIO {
    std::vector<uint8_t>& b; bool saving; size_t at = 0; bool ok = true;
    void raw(void* p, size_t n) {
        if (saving) { const uint8_t* q = static_cast<const uint8_t*>(p); b.insert(b.end(), q, q + n); return; }
        if (!ok || b.size() - at < n) { ok = false; return; }
        std::memcpy(p, b.data() + at, n); at += n;
    }
    template <class T> void io(T& v) { static_assert(std::is_trivially_copyable_v<T>); raw(&v, sizeof v); }
};
