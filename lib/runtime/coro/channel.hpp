/// @file
/// @brief Channels: values passed from one coroutine to another.
///
/// Purpose: a queue of fixed length, or a direct hand-over when the length is 0. A value is copied
/// once: from the sender's frame into the queue or straight into the frame of a waiting receiver.
///
/// What always holds, under the lock:
///  - Receivers wait only while the queue is empty and no sender waits.
///  - Senders wait only while the queue is full and no receiver waits.
///  - Nobody waits on a closed channel.
///
/// Values are bytes here. Compiled code knows their type; whoever takes a value owns it, and a
/// sender whose operation was cancelled still owns the one it wanted to send.
#ifndef SLANG_RUNTIME_CORO_CHANNEL_HPP
#define SLANG_RUNTIME_CORO_CHANNEL_HPP

#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstddef>
#include <cstdint>

namespace slang::rt {

/// @brief Destroys a value that nobody received.
using ValueDestructor = void (*)(void* value);

/// @brief One channel, shared by counting. See the head of this file.
class Channel {
public:
  /// @brief Makes a channel, together with its queue in one block.
  /// @param capacity Length of the queue; 0 hands over directly.
  /// @param value_bytes Size of a value, a multiple of its alignment.
  /// @param value_align Alignment of a value, a power of two.
  /// @param destroy_value Null when destroying a value needs nothing.
  /// @return The channel with one reference.
  [[nodiscard]] static Channel& make(std::size_t capacity, std::size_t value_bytes,
                                     std::size_t value_align, ValueDestructor destroy_value);

  /// @brief Keeps the channel until one more drop_reference().
  void add_reference() noexcept {
    references_.fetch_add(1, std::memory_order_relaxed);
  }

  /// @brief Gives a reference back; the last one destroys the values left inside.
  void drop_reference() noexcept;

  /// @brief Ends the channel. Values in the queue can still be received. Closing twice does
  ///        nothing.
  void close() SLANG_EXCLUDES(lock_);
  /// @brief Whether close() was called.
  /// @return True even while there are values left.
  [[nodiscard]] bool is_closed() SLANG_EXCLUDES(lock_);

  /// @brief Takes a value if one is there now.
  /// @param place Where it goes.
  /// @return False when there is none, whether the channel is closed or not.
  [[nodiscard]] bool receive_now(void* place) SLANG_EXCLUDES(lock_);

  /// @brief What an attempt came to.
  struct Attempt {
    bool is_done = false;        ///< false: the thing is not ready
    WaitNode* to_wake = nullptr; ///< other side; wake its record without the lock
  };

  /// @name Under lock(), which `select` takes for several channels at once
  /// @{

  /// @brief What guards the queue and both lists.
  /// @return The lock, not taken.
  sync::Lock& lock() SLANG_RETURNS(lock_) {
    return lock_;
  }

  /// @brief Takes a value into `node.value`.
  /// @param node Node in no list. `succeeded` says whether there was a value, or the channel has
  ///        ended.
  /// @return Whether it is done, and whom to wake.
  [[nodiscard]] Attempt try_receive(WaitNode& node) SLANG_REQUIRES(lock_);
  /// @brief Gives the value at `node.value`.
  /// @param node Node in no list. `succeeded` is false when the channel is closed.
  /// @return Whether it is done, and whom to wake.
  [[nodiscard]] Attempt try_send(WaitNode& node) SLANG_REQUIRES(lock_);

  /// @brief Lets a receiver wait behind the others.
  /// @param node Node in no list, after try_receive() was not done.
  void link_receiver(WaitNode& node) SLANG_REQUIRES(lock_) {
    receivers_.append(node);
  }

  /// @brief Lets a sender wait behind the others.
  /// @param node Node in no list, after try_send() was not done.
  void link_sender(WaitNode& node) SLANG_REQUIRES(lock_) {
    senders_.append(node);
  }

  /// @brief Takes a receiver out, if it is still in.
  /// @param node Node given to link_receiver().
  void unlink_receiver(WaitNode& node) SLANG_REQUIRES(lock_) {
    receivers_.remove(node);
  }

  /// @brief Takes a sender out, if it is still in.
  /// @param node Node given to link_sender().
  void unlink_sender(WaitNode& node) SLANG_REQUIRES(lock_) {
    senders_.remove(node);
  }

  /// @}

private:
  Channel(std::size_t capacity, std::size_t value_bytes, std::byte* slots,
          ValueDestructor destroy_value) noexcept
      : capacity_(capacity), value_bytes_(value_bytes), slots_(slots),
        destroy_value_(destroy_value) {}

  ~Channel() = default;

  [[nodiscard]] std::byte* slot(std::size_t index) noexcept;
  void push(const void* value) SLANG_REQUIRES(lock_);
  /// @brief Moves the bytes of a value. A value without a size, such as `()`, may have no address.
  /// @param to Where to.
  /// @param from Where from.
  void copy_value(void* to, const void* from) const noexcept;
  void pop_into(void* place) SLANG_REQUIRES(lock_);

  const std::size_t capacity_;
  const std::size_t value_bytes_;
  std::byte* const slots_; // the queue, behind the channel in the same block
  const ValueDestructor destroy_value_;
  sync::Atomic<std::size_t> references_{1}; // orders as in Task::references_
  sync::Lock lock_;
  bool is_closed_ SLANG_GUARDED_BY(lock_) = false;
  std::size_t oldest_ SLANG_GUARDED_BY(lock_) = 0; // index of a slot
  std::size_t count_ SLANG_GUARDED_BY(lock_) = 0;
  WaitList receivers_ SLANG_GUARDED_BY(lock_);
  WaitList senders_ SLANG_GUARDED_BY(lock_);
};

/// @brief `<-ch`
class ReceiveOperation : public WaitOperation {
public:
  using WaitOperation::WaitOperation;
  static constexpr WaitKind kKind = WaitKind::Receive; ///< for reports
  /// @brief Starts receiving.
  /// @param channel Channel that the caller keeps alive.
  /// @param value Where the value goes.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(Channel* channel, void* value);
  /// @brief Ends receiving.
  /// @param has_value 0 when the channel is closed and empty.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(std::int32_t& has_value);

private:
  Channel* channel_ = nullptr;
  WaitNode node_;
};

/// @brief `ch <- value`
class SendOperation : public WaitOperation {
public:
  using WaitOperation::WaitOperation;
  static constexpr WaitKind kKind = WaitKind::Send; ///< for reports
  /// @brief Starts sending.
  /// @param channel Channel that the caller keeps alive.
  /// @param value The value; the caller owns it still when this is cancelled.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(Channel* channel, void* value);
  /// @brief Ends sending. Stops the program when the channel is closed.
  /// @param out Unused.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(Nothing& out);

private:
  Channel* channel_ = nullptr;
  WaitNode node_;
};

/// @brief Stops the program: a value was sent on a closed channel.
void fail_send_on_closed_channel();

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_CHANNEL_HPP
