/// @file
/// @brief Monotonic bump-pointer arena allocator for AST nodes, spans, and strings.

#ifndef SLANG_AST_ARENA_HPP
#define SLANG_AST_ARENA_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slang {
/// @brief Span-preserving Abstract Syntax Tree types and formatting utilities.
namespace ast {

/// @brief Contiguous bump-pointer arena owning AST nodes and interned slices.
/// @note Non-trivially-destructible objects (such as AST nodes carrying `BigInt`)
///       are automatically registered and destroyed in reverse allocation order
///       on arena teardown so ASan reports zero leaks.
class BumpArena {
public:
    /// @brief Default chunk size in bytes for newly allocated slabs.
    static constexpr std::size_t kDefaultBlockSize = 8192;

    /// @brief Constructs an empty arena with the given slab size.
    /// @param block_size Minimum byte size per allocated slab.
    explicit BumpArena(std::size_t block_size = kDefaultBlockSize) noexcept
        : block_size_(block_size > 256 ? block_size : 256)
    {
    }

    /// @brief Runs registered destructors in reverse order and frees all slabs.
    ~BumpArena() { reset(); }

    BumpArena(const BumpArena&) = delete;
    BumpArena& operator=(const BumpArena&) = delete;

    /// @brief Move-constructs an arena, transferring ownership of all slabs.
    /// @param other Source arena left empty after move.
    BumpArena(BumpArena&& other) noexcept
        : block_size_(other.block_size_),
          blocks_(std::move(other.blocks_)),
          current_(other.current_),
          remaining_(other.remaining_),
          dtor_head_(other.dtor_head_)
    {
        other.current_ = nullptr;
        other.remaining_ = 0;
        other.dtor_head_ = nullptr;
    }

    /// @brief Move-assigns an arena after tearing down any existing allocations.
    /// @param other Source arena left empty after move.
    /// @return Reference to `*this`.
    BumpArena& operator=(BumpArena&& other) noexcept
    {
        if (this != &other) {
            reset();
            block_size_ = other.block_size_;
            blocks_ = std::move(other.blocks_);
            current_ = other.current_;
            remaining_ = other.remaining_;
            dtor_head_ = other.dtor_head_;
            other.current_ = nullptr;
            other.remaining_ = 0;
            other.dtor_head_ = nullptr;
        }
        return *this;
    }

    /// @brief Allocates raw aligned storage inside the arena.
    /// @param bytes Number of bytes to allocate.
    /// @param alignment Power-of-two alignment requirement.
    /// @return Pointer to uninitialized storage valid until reset() or destruction.
    [[nodiscard]] void* allocate(std::size_t bytes, std::size_t alignment)
    {
        if (bytes == 0)
            bytes = 1;
        if (alignment < alignof(std::max_align_t))
            alignment = alignof(std::max_align_t);

        void* ptr = current_;
        std::size_t space = remaining_;
        if (ptr == nullptr || std::align(alignment, bytes, ptr, space) == nullptr) {
            const std::size_t alloc_size =
                bytes + alignment > block_size_ ? (bytes + alignment) : block_size_;
            auto block = std::make_unique<std::byte[]>(alloc_size);
            current_ = block.get();
            remaining_ = alloc_size;
            blocks_.push_back(std::move(block));
            ptr = current_;
            space = remaining_;
            (void)std::align(alignment, bytes, ptr, space);
        }

        current_ = static_cast<std::byte*>(ptr) + bytes;
        remaining_ = space - bytes;
        return ptr;
    }

    /// @brief Constructs a `T` directly inside the arena.
    /// @tparam T Object type to construct.
    /// @tparam Args Constructor argument types.
    /// @param args Arguments forwarded to `T`'s constructor.
    /// @return Non-owning pointer valid for the lifetime of this arena.
    template <typename T, typename... Args>
    [[nodiscard]] T* make(Args&&... args)
    {
        void* mem = allocate(sizeof(T), alignof(T));
        T* obj = ::new (mem) T(std::forward<Args>(args)...);
        if constexpr (!std::is_trivially_destructible_v<T>)
            register_destructor(obj);
        return obj;
    }

    /// @brief Copies a contiguous slice into arena-owned storage.
    /// @tparam T Element type (trivially copyable or copy-constructible).
    /// @param items Source span to copy.
    /// @return Arena-backed span over the copied elements.
    template <typename T>
    [[nodiscard]] std::span<T> alloc_span(std::span<const T> items)
    {
        if (items.empty())
            return {};
        void* mem = allocate(sizeof(T) * items.size(), alignof(T));
        T* dst = static_cast<T*>(mem);
        for (std::size_t i = 0; i < items.size(); ++i) {
            ::new (dst + i) T(items[i]);
            if constexpr (!std::is_trivially_destructible_v<T>)
                register_destructor(dst + i);
        }
        return std::span<T>(dst, items.size());
    }

    /// @brief Convenience overload copying a `std::vector<T>` into an arena span.
    /// @tparam T Element type.
    /// @param items Source vector to copy.
    /// @return Arena-backed span over the copied elements.
    template <typename T>
    [[nodiscard]] std::span<T> alloc_span(const std::vector<T>& items)
    {
        return alloc_span<T>(std::span<const T>(items.data(), items.size()));
    }

    /// @brief Copies string bytes into arena memory with a NUL terminator.
    /// @param text String view to copy.
    /// @return Arena-backed `std::string_view` valid for the arena's lifetime.
    [[nodiscard]] std::string_view intern(std::string_view text)
    {
        if (text.empty())
            return {};
        char* buf = static_cast<char*>(allocate(text.size() + 1, alignof(char)));
        std::memcpy(buf, text.data(), text.size());
        buf[text.size()] = '\0';
        return std::string_view(buf, text.size());
    }

    /// @brief Destroys all registered objects and releases every allocated slab.
    void reset() noexcept
    {
        for (DestructorNode* node = dtor_head_; node != nullptr;
             node = node->next) {
            node->destroy(node->object);
        }
        dtor_head_ = nullptr;
        blocks_.clear();
        current_ = nullptr;
        remaining_ = 0;
    }

private:
    struct DestructorNode {
        void (*destroy)(void*) noexcept;
        void* object;
        DestructorNode* next;
    };

    template <typename T>
    void register_destructor(T* obj)
    {
        void* node_mem =
            allocate(sizeof(DestructorNode), alignof(DestructorNode));
        auto* node = ::new (node_mem) DestructorNode{
            .destroy = [](void* p) noexcept { static_cast<T*>(p)->~T(); },
            .object = obj,
            .next = dtor_head_,
        };
        dtor_head_ = node;
    }

    std::size_t block_size_;
    std::vector<std::unique_ptr<std::byte[]>> blocks_;
    std::byte* current_ = nullptr;
    std::size_t remaining_ = 0;
    DestructorNode* dtor_head_ = nullptr;
};

} // namespace ast
} // namespace slang

#endif // SLANG_AST_ARENA_HPP
