/// @file
/// @brief Everything that a coroutine can wait for, see wait_source_check.hpp. Add each new
///        operation here.

#include "channel.hpp"
#include "mutex.hpp"
#include "rw_lock.hpp"
#include "select.hpp"
#include "semaphore.hpp"
#include "wait_group.hpp"
#include "wait_source_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <tuple>

namespace slang::rt::test {
namespace {

/// A channel that lives as long as its owner.
class OwnedChannel {
public:
  explicit OwnedChannel(std::size_t capacity)
      : channel_(&Channel::make(capacity, sizeof(int), alignof(int), nullptr)) {}

  OwnedChannel(const OwnedChannel&) = delete;
  OwnedChannel& operator=(const OwnedChannel&) = delete;

  ~OwnedChannel() {
    channel_->drop_reference();
  }

  Channel* get() const {
    return channel_;
  }

  /// @return Whether a value was there without waiting.
  bool try_receive(int& value) {
    WaitNode node;
    node.value = &value;
    return attempt(node, &Channel::try_receive) && node.succeeded;
  }

  /// @return Whether there was room without waiting.
  bool try_send(int value) {
    WaitNode node;
    node.value = &value;
    return attempt(node, &Channel::try_send) && node.succeeded;
  }

private:
  bool attempt(WaitNode& node, Channel::Attempt (Channel::*what)(WaitNode&))
      SLANG_UNCHECKED_LOCKING {
    Channel::Attempt result;
    {
      const sync::LockScope scope(channel_->lock());
      result = (channel_->*what)(node);
    }
    if (result.to_wake != nullptr)
      result.to_wake->record->wake();
    return result.is_done;
  }

  Channel* channel_;
};

struct ReceiveSource {
  using Operation = ReceiveOperation;
  using Result = std::int32_t;
  static constexpr bool kTakesIt = true;
  OwnedChannel channel{1};
  int received = 0;

  auto arguments() {
    return std::tuple(channel.get(), static_cast<void*>(&received));
  }

  void make_ready() {
    SIM_CHECK(channel.try_send(7));
  }

  bool is_ready() {
    int value = 0;
    const bool was_there = channel.try_receive(value);
    SIM_CHECK(was_there ? value == 7 : received == 7);
    return was_there;
  }
};

struct SendSource {
  using Operation = SendOperation;
  using Result = Nothing;
  static constexpr bool kTakesIt = true; // the free place
  OwnedChannel channel{1};
  int sent = 2;

  SendSource() {
    SIM_CHECK(channel.try_send(1));
  }

  auto arguments() {
    return std::tuple(channel.get(), static_cast<void*>(&sent));
  }

  void make_ready() {
    int value = 0;
    SIM_CHECK(channel.try_receive(value));
    SIM_CHECK(value == 1);
  }

  bool is_ready() {
    return channel.try_send(3);
  }
};

/// The second of two channels gets a value.
struct SelectSource {
  using Operation = SelectOperation;
  using Result = std::int32_t;
  static constexpr bool kTakesIt = true;

  // In one object, so that the order of their locks is the same in every run.
  struct Channels {
    OwnedChannel quiet{1};
    OwnedChannel used{1};
  } channels;

  int values[2] = {};
  SelectArm arms[2];

  auto arguments() {
    for (int i = 0; i < 2; ++i) {
      arms[i].node.value = &values[i];
      arms[i].channel = (i == 0 ? channels.quiet : channels.used).get();
    }
    return std::tuple(&arms[0], std::uint32_t{2}, std::int32_t{0});
  }

  void make_ready() {
    SIM_CHECK(channels.used.try_send(7));
  }

  bool is_ready() {
    int value = 0;
    SIM_CHECK(channels.quiet.try_send(1)); // no arm is left behind to take it
    SIM_CHECK(channels.quiet.try_receive(value));
    return channels.used.try_receive(value);
  }
};

struct MutexSource {
  using Operation = LockOperation;
  using Result = std::int64_t; // always 0 here: nobody else takes the mutex
  static constexpr bool kTakesIt = true;
  Mutex mutex;

  MutexSource() {
    SIM_CHECK(mutex.try_acquire());
  }

  auto arguments() {
    return std::tuple(&mutex, std::int64_t{0});
  }

  void make_ready() {
    mutex.release();
  }

  bool is_ready() {
    return mutex.try_acquire();
  }
};

/// Waits while @p kHeld has the lock.
template <Access kWanted, Access kHeld> struct RwLockSource {
  using Operation = RwLockOperation<kWanted>;
  using Result = std::conditional_t<kWanted == Access::Write, std::int64_t, Nothing>;
  static constexpr bool kTakesIt = true;
  RwLock lock;

  RwLockSource() {
    SIM_CHECK(lock.try_acquire(kHeld));
  }

  auto arguments() {
    if constexpr (kWanted == Access::Write)
      return std::tuple(&lock, std::int64_t{0});
    else
      return std::tuple(&lock);
  }

  void make_ready() {
    lock.release(kHeld);
  }

  bool is_ready() {
    return lock.try_acquire(Access::Write);
  }
};

struct SemaphoreSource {
  using Operation = AcquireOperation;
  using Result = std::int64_t; // always 0 here: nobody else takes the permit
  static constexpr bool kTakesIt = true;
  Semaphore semaphore{0};

  auto arguments() {
    return std::tuple(&semaphore, std::int64_t{0});
  }

  void make_ready() {
    semaphore.release();
  }

  bool is_ready() {
    return semaphore.try_acquire();
  }
};

struct WaitGroupSource {
  using Operation = WaitGroupOperation;
  using Result = Nothing;
  static constexpr bool kTakesIt = false; // all waiters go on
  WaitGroup group;

  WaitGroupSource() {
    group.add(1);
  }

  auto arguments() {
    return std::tuple(&group);
  }

  void make_ready() {
    group.add(-1);
  }

  bool is_ready() {
    WaitNode node;
    const bool is_zero = group.is_zero_or_link(node);
    if (!is_zero)
      group.unlink(node);
    return is_zero;
  }
};

TEST_CASE("Receiving is a correct wait", "[coro][sim]") {
  check_wait_source<ReceiveSource>("receive");
}

TEST_CASE("Sending is a correct wait", "[coro][sim]") {
  check_wait_source<SendSource>("send");
}

TEST_CASE("Selecting is a correct wait", "[coro][sim]") {
  check_wait_source<SelectSource>("select");
}

TEST_CASE("Locking a mutex is a correct wait", "[coro][sim]") {
  check_wait_source<MutexSource>("mutex");
}

TEST_CASE("Taking a RwLock is a correct wait", "[coro][sim]") {
  check_wait_source<RwLockSource<Access::Read, Access::Write>>("read a RwLock");
  check_wait_source<RwLockSource<Access::Write, Access::Write>>("write after a writer");
  check_wait_source<RwLockSource<Access::Write, Access::Read>>("write after a reader");
}

/// A writer waits behind a reader, and a second reader behind the writer. When the writer is
/// cancelled, nothing keeps the second reader waiting any more.
TestCoroutine cancelled_writer_between_readers() {
  RwLock lock;
  SIM_CHECK(lock.try_acquire(Access::Read));
  const auto take_write = [](RwLock& what) -> TestCoroutine {
    std::int64_t waits_since = 0;
    (void)co_await run_operation<RwLockOperation<Access::Write>>(&waits_since, &what, waits_since);
  };
  const auto take_read = [](RwLock& what) -> TestCoroutine {
    (void)co_await run_operation<RwLockOperation<Access::Read>>(static_cast<Nothing*>(nullptr),
                                                                &what);
  };
  Task* const writer = spawn(take_write(lock));
  Task* const reader = spawn(take_read(lock));
  (void)co_await cancel_and_drop(writer); // it ends without the lock: we still read
  SIM_CHECK(co_await join(reader));
  lock.release(Access::Read);
  lock.release(Access::Read);
  SIM_CHECK(lock.try_acquire(Access::Write));
}

TEST_CASE("Cancelling a writer lets the readers behind it in", "[coro][sim]") {
  sim::explore("RwLock: cancelled writer", scheduler_search(),
               [] { run_program(simulated_workers(2), cancelled_writer_between_readers); });
}

/// A waiting writer comes before a reader that asks later, though the lock is only read.
TestCoroutine writer_comes_first() {
  RwLock lock;
  int turns = 0;
  int writer_turn = 0;
  int reader_turn = 0;
  const auto take_write = [](RwLock& what, int& clock, int& turn) -> TestCoroutine {
    std::int64_t waits_since = 0;
    bool has_it = false;
    do
      has_it =
          co_await run_operation<RwLockOperation<Access::Write>>(&waits_since, &what, waits_since);
    while (has_it && waits_since != 0);
    SIM_CHECK(has_it);
    turn = ++clock;
    what.release(Access::Write);
  };
  const auto take_read = [](RwLock& what, int& clock, int& turn) -> TestCoroutine {
    SIM_CHECK(co_await run_operation<RwLockOperation<Access::Read>>(static_cast<Nothing*>(nullptr),
                                                                    &what));
    turn = ++clock;
    what.release(Access::Read);
  };
  SIM_CHECK(lock.try_acquire(Access::Read));
  Task* const writer = spawn(take_write(lock, turns, writer_turn));
  co_await YieldTurn(); // with one worker, the writer waits when this goes on
  Task* const reader = spawn(take_read(lock, turns, reader_turn));
  co_await YieldTurn();
  SIM_CHECK(turns == 0);
  lock.release(Access::Read);
  SIM_CHECK(co_await join(writer));
  SIM_CHECK(co_await join(reader));
  SIM_CHECK(writer_turn == 1);
  SIM_CHECK(reader_turn == 2);
}

TEST_CASE("Later readers do not pass a waiting writer", "[coro][sim]") {
  sim::explore("RwLock: writer comes first", scheduler_search(),
               [] { run_program(simulated_workers(1), writer_comes_first); });
}

/// Two readers wait for a writer. Each keeps the lock until the other has it too, so they end only
/// when both were let in.
TestCoroutine readers_enter_together() {
  RwLock lock;
  WaitGroup both;
  both.add(2);
  const auto meet = [](RwLock& what, WaitGroup& others) -> TestCoroutine {
    (void)co_await run_operation<RwLockOperation<Access::Read>>(static_cast<Nothing*>(nullptr),
                                                                &what);
    others.add(-1);
    (void)co_await run_operation<WaitGroupOperation>(static_cast<Nothing*>(nullptr), &others);
    what.release(Access::Read);
  };
  SIM_CHECK(lock.try_acquire(Access::Write));
  Task* const first = spawn(meet(lock, both));
  Task* const second = spawn(meet(lock, both));
  co_await YieldTurn(); // so that both wait already in some orderings
  lock.release(Access::Write);
  SIM_CHECK(co_await join(first));
  SIM_CHECK(co_await join(second));
  SIM_CHECK(lock.try_acquire(Access::Write));
}

TEST_CASE("Waiting readers are let in together", "[coro][sim]") {
  sim::explore("RwLock: readers together", scheduler_search(),
               [] { run_program(simulated_workers(2), readers_enter_together); });
}

TEST_CASE("Taking a permit is a correct wait", "[coro][sim]") {
  check_wait_source<SemaphoreSource>("semaphore");
}

TEST_CASE("Waiting for a group is a correct wait", "[coro][sim]") {
  check_wait_source<WaitGroupSource>("wait group");
}

/// Both waiters have to go on after one event.
/// @tparam Source As for check_wait_source(), without is_ready().
template <class Source> TestCoroutine two_waiters() {
  Source source;
  bool has_it[2] = {};
  Task* const first = spawn(wait_for(source, has_it[0]));
  Task* const second = spawn(wait_for(source, has_it[1]));
  source.make_ready();
  SIM_CHECK(co_await join(first));
  SIM_CHECK(co_await join(second));
  SIM_CHECK(has_it[0] && has_it[1]);
}

struct ClosedSource {
  using Operation = ReceiveOperation;
  using Result = std::int32_t;
  OwnedChannel channel{0};
  int received = 0;

  auto arguments() {
    return std::tuple(channel.get(), static_cast<void*>(&received));
  }

  void make_ready() {
    channel.get()->close();
  }
};

TEST_CASE("An event for all wakes every waiter", "[coro][sim]") {
  sim::explore("wait group: two waiters", scheduler_search(), [] {
    run_program(simulated_workers(2), [] { return two_waiters<WaitGroupSource>(); });
  });
  sim::explore("channel: two receivers and the end", scheduler_search(), [] {
    run_program(simulated_workers(2), [] { return two_waiters<ClosedSource>(); });
  });
}

} // namespace
} // namespace slang::rt::test
