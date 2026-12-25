// Linked only into test_device_plugins. Counting on the calling thread keeps
// unrelated timer and reader threads out of the hot-path measurement.
#include <cstdlib>
#include <new>
namespace {
thread_local std::size_t calls{};
}
std::size_t thread_new_calls() noexcept {
    return calls;
}
void* operator new(std::size_t n) {
    if (auto* p = std::malloc(n ? n : 1)) {
        ++calls;
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
