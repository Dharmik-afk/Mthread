module;
#include <mthread/macros.hpp>

export module mthread.memory:slab;

import std;
import mthread.core;

namespace mthread::memory {

struct slab_state;

} // namespace mthread::memory

export namespace mthread {

// Move-only thread-local slab allocator covering fixed size classes from 64B to 1024B
// with lock-free MPSC remote-free inboxes. Safe under `-fno-exceptions -fno-rtti`.
class slab_allocator {
public:
    static constexpr std::size_t min_size_class = 64;
    static constexpr std::size_t max_size_class = 1024;
    static constexpr std::size_t size_class_count = 5;

    explicit MTHREAD_MEMORY_API slab_allocator(std::size_t blocks_per_page = 64);
    inline ~slab_allocator() noexcept = default;

    slab_allocator(const slab_allocator&) = delete;
    slab_allocator& operator=(const slab_allocator&) = delete;

    inline slab_allocator(slab_allocator&&) noexcept = default;
    inline slab_allocator& operator=(slab_allocator&&) noexcept = default;

    [[nodiscard]] static MTHREAD_MEMORY_API result<slab_allocator>
    create(std::size_t blocks_per_page = 64);

    // Allocates at least `size` bytes (clamped up to the smallest power-of-two class in
    // [64, 1024]). Returns `nullptr` if `size > max_size_class` or backing allocation fails.
    [[nodiscard]] MTHREAD_MEMORY_API void* allocate(std::size_t size) noexcept;

    // Returns a block allocated by this allocator (may be called from any thread).
    // Passing `nullptr` is a no-op.
    MTHREAD_MEMORY_API void deallocate(void* ptr) noexcept;

    [[nodiscard]] MTHREAD_MEMORY_API std::size_t blocks_per_page() const noexcept;

private:
    explicit inline slab_allocator(std::shared_ptr<memory::slab_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<memory::slab_state> state_;
};

} // namespace mthread
