// The Windows compiler and LLVM use the static MSVC CRT. Replace C++ new
// and delete together, leaving CRT-owned buffers with their original allocator.
#define JEMALLOC_NO_DEMANGLE
#define JEMALLOC_EXPORT
#include <jemalloc/jemalloc.h>
#include <new>

namespace {
void *allocate(std::size_t size, int flags) {
	while (true) {
		if (void *result = je_mallocx(size ? size : 1, flags))
			return result;
		auto handler = std::get_new_handler();
		if (!handler)
			throw std::bad_alloc();
		handler();
	}
}
} // namespace

void *operator new(std::size_t size) { return allocate(size, 0); }
void *operator new[](std::size_t size) { return ::operator new(size); }
void *operator new(std::size_t size, std::align_val_t alignment) {
	return allocate(size, MALLOCX_ALIGN(static_cast<std::size_t>(alignment)));
}
void *operator new[](std::size_t size, std::align_val_t alignment) { return ::operator new(size, alignment); }
void operator delete(void *ptr) noexcept { je_free(ptr); }
void operator delete[](void *ptr) noexcept { je_free(ptr); }
void operator delete(void *ptr, std::size_t) noexcept { je_free(ptr); }
void operator delete[](void *ptr, std::size_t) noexcept { je_free(ptr); }
void operator delete(void *ptr, std::align_val_t) noexcept { je_free(ptr); }
void operator delete[](void *ptr, std::align_val_t) noexcept { je_free(ptr); }
void operator delete(void *ptr, std::size_t, std::align_val_t) noexcept { je_free(ptr); }
void operator delete[](void *ptr, std::size_t, std::align_val_t) noexcept { je_free(ptr); }
