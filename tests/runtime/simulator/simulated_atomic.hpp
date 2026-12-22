/// @file
/// @brief `std::atomic` for the simulator. simulated_sync.hpp includes it and says what
///        is not modelled, above all that memory orders are ignored.
#ifndef SLANG_TESTS_SIMULATOR_SIMULATED_ATOMIC_HPP
#define SLANG_TESTS_SIMULATOR_SIMULATED_ATOMIC_HPP

#include "simulation.hpp"

#include <atomic>
#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace slang::rt::sync {

/// @brief Types that the runtime shares without a lock.
template <class T>
concept AtomicValue = std::integral<T> || std::is_enum_v<T> || std::is_pointer_v<T>;

/// @brief Types with `fetch_add` and `fetch_sub`.
template <class T>
concept AtomicCounter =
    (std::integral<T> && !std::same_as<T, bool>) || std::is_pointer_v<T>;

/// @brief Types with `fetch_and`, `fetch_or` and `fetch_xor`.
template <class T>
concept AtomicBits = std::integral<T> && !std::same_as<T, bool>;

/// @brief A value that threads share without a lock, with the operations and
///        signatures of `std::atomic`.
/// @tparam T Type of the value.
template <AtomicValue T>
class Atomic {
public:
    /// @brief Type of the value.
    using value_type = T;
    /// @brief What is added to it: a number of elements for a pointer.
    using difference_type =
        std::conditional_t<std::is_pointer_v<T>, std::ptrdiff_t, value_type>;
    /// Like the real one for these types.
    static constexpr bool is_always_lock_free = true;

    /// @brief Starts as zero, null or false.
    constexpr Atomic() noexcept = default;
    /// @brief Starts with @p desired. Not an operation: nobody else knows it yet.
    /// @param desired First value.
    constexpr Atomic(T desired) noexcept : value_(desired) {} // NOLINT: as std::atomic
    Atomic(const Atomic&) = delete;
    Atomic& operator=(const Atomic&) = delete;

    /// @brief Reads the value.
    /// @return The value.
    T load(std::memory_order = std::memory_order_seq_cst) const noexcept
    {
        const T seen = value_;
        end_operation();
        return seen;
    }

    /// @brief Writes the value.
    /// @param desired New value.
    void store(T desired, std::memory_order = std::memory_order_seq_cst) noexcept
    {
        value_ = desired;
        end_operation();
    }

    /// @brief Writes the value and says what it was.
    /// @param desired New value.
    /// @return The old value.
    T exchange(T desired, std::memory_order = std::memory_order_seq_cst) noexcept
    {
        return replace(desired);
    }

    /// @brief Writes @p desired if the value is @p expected.
    /// @param expected Receives the value when it is another.
    /// @param desired New value.
    /// @return Whether it was written.
    bool compare_exchange_strong(T& expected, T desired,
                                 std::memory_order = std::memory_order_seq_cst) noexcept
    {
        return replace_if(expected, desired, false);
    }
    /// @brief The same with an order for each outcome.
    /// @param expected Receives the value when it is another.
    /// @param desired New value.
    /// @return Whether it was written.
    bool compare_exchange_strong(T& expected, T desired, std::memory_order /*success*/,
                                 std::memory_order /*failure*/) noexcept
    {
        return replace_if(expected, desired, false);
    }

    /// @brief Like the strong one, but may fail although the value is @p expected.
    /// @param expected Receives the value.
    /// @param desired New value.
    /// @return Whether it was written.
    bool compare_exchange_weak(T& expected, T desired,
                               std::memory_order = std::memory_order_seq_cst) noexcept
    {
        return replace_if(expected, desired, true);
    }
    /// @brief The same with an order for each outcome.
    /// @param expected Receives the value.
    /// @param desired New value.
    /// @return Whether it was written.
    bool compare_exchange_weak(T& expected, T desired, std::memory_order /*success*/,
                               std::memory_order /*failure*/) noexcept
    {
        return replace_if(expected, desired, true);
    }

    /// @brief Adds to the value; numbers wrap around.
    /// @param amount What to add.
    /// @return The old value.
    T fetch_add(difference_type amount,
                std::memory_order = std::memory_order_seq_cst) noexcept
        requires AtomicCounter<T>
    {
        return replace(sum(value_, amount));
    }
    /// @brief Subtracts from the value; numbers wrap around.
    /// @param amount What to subtract.
    /// @return The old value.
    T fetch_sub(difference_type amount,
                std::memory_order = std::memory_order_seq_cst) noexcept
        requires AtomicCounter<T>
    {
        return replace(difference(value_, amount));
    }
    /// @brief Keeps only the bits in @p bits.
    /// @param bits Mask.
    /// @return The old value.
    T fetch_and(T bits, std::memory_order = std::memory_order_seq_cst) noexcept
        requires AtomicBits<T>
    {
        return replace(static_cast<T>(value_ & bits));
    }
    /// @brief Sets the bits in @p bits.
    /// @param bits Mask.
    /// @return The old value.
    T fetch_or(T bits, std::memory_order = std::memory_order_seq_cst) noexcept
        requires AtomicBits<T>
    {
        return replace(static_cast<T>(value_ | bits));
    }
    /// @brief Turns over the bits in @p bits.
    /// @param bits Mask.
    /// @return The old value.
    T fetch_xor(T bits, std::memory_order = std::memory_order_seq_cst) noexcept
        requires AtomicBits<T>
    {
        return replace(static_cast<T>(value_ ^ bits));
    }

    /// @brief load().
    operator T() const noexcept { return load(); } // NOLINT: as std::atomic
    /// @brief store().
    /// @param desired New value.
    /// @return @p desired.
    T operator=(T desired) noexcept // NOLINT: as std::atomic
    {
        store(desired);
        return desired;
    }
    /// @brief fetch_add() of one.
    /// @return The new value.
    T operator++() noexcept
        requires AtomicCounter<T>
    {
        return sum(fetch_add(1), 1);
    }
    /// @brief fetch_add() of one.
    /// @return The old value.
    T operator++(int) noexcept
        requires AtomicCounter<T>
    {
        return fetch_add(1);
    }
    /// @brief fetch_sub() of one.
    /// @return The new value.
    T operator--() noexcept
        requires AtomicCounter<T>
    {
        return difference(fetch_sub(1), 1);
    }
    /// @brief fetch_sub() of one.
    /// @return The old value.
    T operator--(int) noexcept
        requires AtomicCounter<T>
    {
        return fetch_sub(1);
    }
    /// @brief fetch_add().
    /// @param amount What to add.
    /// @return The new value.
    T operator+=(difference_type amount) noexcept
        requires AtomicCounter<T>
    {
        return sum(fetch_add(amount), amount);
    }
    /// @brief fetch_sub().
    /// @param amount What to subtract.
    /// @return The new value.
    T operator-=(difference_type amount) noexcept
        requires AtomicCounter<T>
    {
        return difference(fetch_sub(amount), amount);
    }

private:
    static T sum(T value, difference_type amount) noexcept
    {
        if constexpr (std::is_pointer_v<T>) {
            return value + amount;
        } else {
            T result{};
            (void)__builtin_add_overflow(value, amount, &result);
            return result;
        }
    }
    static T difference(T value, difference_type amount) noexcept
    {
        if constexpr (std::is_pointer_v<T>) {
            return value - amount;
        } else {
            T result{};
            (void)__builtin_sub_overflow(value, amount, &result);
            return result;
        }
    }

    // Nothing touches this object after end_operation(): the operation may have been
    // the last one before another thread frees it.
    static void end_operation() noexcept
    {
        if (sim::Simulation* const run = sim::Simulation::current())
            run->point();
    }

    T replace(T desired) noexcept
    {
        const T old = std::exchange(value_, desired);
        end_operation();
        return old;
    }

    bool replace_if(T& expected, T desired, bool may_fail_weakly) noexcept
    {
        sim::Simulation* const run = sim::Simulation::current();
        const T seen = value_;
        const bool replaced =
            seen == expected && !(may_fail_weakly && run != nullptr && run->fail_weakly());
        if (replaced)
            value_ = desired;
        else
            expected = seen;
        end_operation();
        return replaced;
    }

    T value_{};
};

} // namespace slang::rt::sync

#endif // SLANG_TESTS_SIMULATOR_SIMULATED_ATOMIC_HPP
