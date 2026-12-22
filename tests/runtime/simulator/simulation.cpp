/// @file
/// @brief Running simulated threads: who goes on, waiting, and time.

#include "simulation.hpp"

#include <algorithm>
#include <utility>

namespace slang::rt::sim {

namespace {

/// Not 0, so that code that takes 0 for "no time" is found out.
constexpr std::int64_t kStartTime = 1'000'000'000;

/// A thread that did so many steps in a row lets others go on. A loop that waits for
/// another thread would otherwise never end under a strategy that prefers it.
constexpr std::uint32_t kMostStepsInARow = 200;

} // namespace

Simulation* Simulation::active_ = nullptr;

Simulation::Simulation(std::uint32_t max_steps) : max_steps_(max_steps) {}

Simulation::~Simulation() = default;

Simulation::Result Simulation::run(Strategy& strategy, const std::function<void()>& body)
{
    threads_.clear();
    strategy_ = &strategy;
    body_ = &body;
    now_ns_ = kStartTime;
    steps_ = 0;
    steps_without_switch_ = 0;
    finding_.reset();

    current_ = start_thread(&Simulation::run_body, this);
    active_ = this;
    Fiber::switch_to(host_, *threads_[current_].fiber);
    active_ = nullptr;

    // After a finding the stacks stay as they are, for print_stacks(), and are then
    // freed with threads_: nobody can go on with a thread that was given up.
    if (!finding_)
        for (SimulatedThread& thread : threads_)
            idle_fibers_.push_back(std::move(thread.fiber));
    return {.finding = finding_, .steps = steps_};
}

void Simulation::run_body(void* simulation)
{
    (*static_cast<Simulation*>(simulation)->body_)();
}

/// What every fiber runs: one thread after the other. A stack that is reused keeps
/// AddressSanitizer's bookkeeping, which is slow to make.
void Simulation::run_threads_forever()
{
    while (true) {
        Simulation& simulation = *active_;
        SimulatedThread& thread = simulation.threads_[simulation.current_];
        thread.has_begun = true;
        const Entry entry = thread.entry;
        void* const argument = thread.argument;
        entry(argument);
        simulation.end_current_thread();
    }
}

ThreadIndex Simulation::start_thread(Entry entry, void* argument)
{
    SimulatedThread thread;
    thread.entry = entry;
    thread.argument = argument;
    if (idle_fibers_.empty()) {
        thread.fiber = std::make_unique<Fiber>(&Simulation::run_threads_forever);
    } else {
        thread.fiber = std::move(idle_fibers_.back());
        idle_fibers_.pop_back();
    }
    threads_.push_back(std::move(thread));
    return static_cast<ThreadIndex>(threads_.size() - 1);
}

/// Returns when the fiber has been given another thread to run.
void Simulation::end_current_thread()
{
    threads_[current_].state = ThreadState::Ended;
    if (current_ == 0) {
        check_all_joined();
        Fiber::switch_to(*threads_[current_].fiber, host_);
        return;
    }
    wake_waiters({.kind = WaitKind::Thread, .thread = current_});
    go_on_with_any(false);
}

void Simulation::check_all_joined()
{
    for (std::size_t i = 1; i < threads_.size(); ++i)
        if (!threads_[i].is_joined)
            end_run_with({FindingKind::ThreadMisuse,
                          "the scenario ended, but nobody joined thread " +
                              std::to_string(i) + "\n" + describe_threads()});
}

void Simulation::join_thread(ThreadIndex thread)
{
    if (thread == 0 || thread >= threads_.size() || threads_[thread].is_joined)
        fail(FindingKind::ThreadMisuse,
             "joins a thread that was joined before or never started");
    while (threads_[thread].state != ThreadState::Ended)
        block({.kind = WaitKind::Thread, .thread = thread});
    threads_[thread].is_joined = true;
    point();
}

void Simulation::count_step()
{
    ++steps_without_switch_;
    if (++steps_ > max_steps_)
        end_run_with({FindingKind::StepLimit,
                      "the run did not end within " + std::to_string(max_steps_) +
                          " steps\n" + describe_threads()});
}

void Simulation::point()
{
    count_step();
    if (steps_without_switch_ < kMostStepsInARow) {
        go_on_with_any(true);
        return;
    }
    steps_without_switch_ = 0;
    collect_candidates(false);
    if (candidates_.empty())
        return;
    // The next one in turn, without asking: a strategy could hand the turn back and
    // forth between two threads that both wait for a third.
    strategy_->let_others_go_on(current_);
    switch_to(candidates_.front());
}

void Simulation::block(const WaitReason& reason, std::int64_t deadline_ns)
{
    {
        SimulatedThread& thread = threads_[current_];
        thread.state = ThreadState::Waiting;
        thread.waits_for = reason;
        thread.deadline_ns = deadline_ns;
    }
    go_on_with_any(false);
    SimulatedThread& thread = threads_[current_]; // It may have moved meanwhile
    thread.waits_for = {};
    thread.deadline_ns = kNoDeadline;
}

void Simulation::wake_waiters(const WaitReason& reason)
{
    for (SimulatedThread& thread : threads_)
        if (thread.state == ThreadState::Waiting && thread.waits_for == reason)
            thread.state = ThreadState::Ready;
}

void Simulation::hold_back_waiters(const WaitReason& reason)
{
    for (SimulatedThread& thread : threads_)
        if (thread.state == ThreadState::Ready && thread.waits_for == reason)
            thread.state = ThreadState::Waiting;
}

bool Simulation::has_waiters(const WaitReason& reason) const
{
    return std::ranges::any_of(threads_, [&](const SimulatedThread& thread) {
        return thread.waits_for == reason;
    });
}

void Simulation::collect_candidates(bool with_current)
{
    candidates_.clear();
    if (with_current)
        candidates_.push_back(current_);
    const std::size_t count = threads_.size();
    for (std::size_t distance = 1; distance < count; ++distance) {
        const std::size_t index = (current_ + distance) % count;
        if (threads_[index].state == ThreadState::Ready)
            candidates_.push_back(static_cast<ThreadIndex>(index));
    }
}

void Simulation::go_on_with_any(bool current_can_go_on)
{
    collect_candidates(current_can_go_on);
    if (candidates_.empty()) {
        advance_time();
        collect_candidates(threads_[current_].state == ThreadState::Ready);
    }
    const ThreadIndex next =
        candidates_.size() == 1
            ? candidates_.front()
            : strategy_->pick_thread(
                  {.candidates = candidates_, .current_can_go_on = current_can_go_on});
    switch_to(next);
}

void Simulation::advance_time()
{
    std::int64_t next = kNoDeadline;
    for (const SimulatedThread& thread : threads_)
        if (thread.state == ThreadState::Waiting)
            next = std::min(next, thread.deadline_ns);
    if (next == kNoDeadline)
        end_run_with({FindingKind::Deadlock,
                      "every thread waits, and no deadline is left\n" +
                          describe_threads()});
    now_ns_ = std::max(now_ns_, next);
    for (SimulatedThread& thread : threads_)
        if (thread.state == ThreadState::Waiting && thread.deadline_ns <= now_ns_)
            thread.state = ThreadState::Ready;
}

void Simulation::switch_to(ThreadIndex next)
{
    if (next == current_)
        return;
    steps_without_switch_ = 0;
    Fiber& from = *threads_[current_].fiber;
    current_ = next;
    Fiber::switch_to(from, *threads_[next].fiber);
    print_stack_if_asked();
}

void*& Simulation::slot_value(const void* slot)
{
    auto& slots = threads_[current_].slots;
    for (auto& [key, value] : slots)
        if (key == slot)
            return value;
    return slots.emplace_back(slot, nullptr).second;
}

std::uint32_t Simulation::choose(std::uint32_t alternatives)
{
    return alternatives < 2 ? 0 : strategy_->choose(alternatives);
}

} // namespace slang::rt::sim
