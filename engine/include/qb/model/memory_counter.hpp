#pragma once
// Counts every request for memory in a program, also those from inside the
// standard library: operator new ends in malloc. For tests and benchmarks only.
// Include it in exactly ONE .cpp file, because it replaces malloc itself.
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace qb::model {
inline std::atomic<std::uint64_t> g_memory_requests{0};
}

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define QB_SANITIZER_MALLOC 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define QB_SANITIZER_MALLOC 1
#endif
#endif
#if defined(QB_SANITIZER_MALLOC)  // a sanitizer brings its own malloc, and offers a hook
// gcc ships this function without its header.
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*)(const volatile void*,
                                                                  std::size_t),
                                                         void (*)(const volatile void*));
[[maybe_unused]] static const int g_memory_hook = __sanitizer_install_malloc_and_free_hooks(
    [](const volatile void*, std::size_t) { ++qb::model::g_memory_requests; },
    [](const volatile void*) {});
#else
extern "C" {
void* __libc_malloc(std::size_t);
void* __libc_calloc(std::size_t, std::size_t);
void* __libc_realloc(void*, std::size_t);
void* __libc_memalign(std::size_t, std::size_t);
void* malloc(std::size_t n) { return ++qb::model::g_memory_requests, __libc_malloc(n); }
void* calloc(std::size_t n, std::size_t size) {
    return ++qb::model::g_memory_requests, __libc_calloc(n, size);
}
void* realloc(void* p, std::size_t n) {
    return ++qb::model::g_memory_requests, __libc_realloc(p, n);
}
void* aligned_alloc(std::size_t align, std::size_t n) {
    return ++qb::model::g_memory_requests, __libc_memalign(align, n);
}
}
#endif
