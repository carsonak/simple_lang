/// @file
/// @brief The table of lock orders, and the report.

#include "lock_order.hpp"

#include "turn_hooks.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>

#ifdef SLANG_RT_LOCK_ORDER
extern "C" { // of ThreadSanitizer
void AnnotateIgnoreSyncBegin(const char* file, int line);
void AnnotateIgnoreSyncEnd(const char* file, int line);
void AnnotateIgnoreReadsBegin(const char* file, int line);
void AnnotateIgnoreReadsEnd(const char* file, int line);
void AnnotateIgnoreWritesBegin(const char* file, int line);
void AnnotateIgnoreWritesEnd(const char* file, int line);
}
#endif

namespace slang::rt {

using sync::LockScope;

namespace {

/// @brief While it lives, ThreadSanitizer does not see what the thread does.
///
/// Every lock of the program passes through the one lock of the table. To
/// ThreadSanitizer this would look as if they put everybody into an order, and it would
/// miss races between coroutines that use different locks.
class Unseen {
public:
#ifdef SLANG_RT_LOCK_ORDER
    Unseen()
    {
        AnnotateIgnoreSyncBegin(__FILE__, __LINE__);
        AnnotateIgnoreReadsBegin(__FILE__, __LINE__);
        AnnotateIgnoreWritesBegin(__FILE__, __LINE__);
    }
    ~Unseen()
    {
        AnnotateIgnoreWritesEnd(__FILE__, __LINE__);
        AnnotateIgnoreReadsEnd(__FILE__, __LINE__);
        AnnotateIgnoreSyncEnd(__FILE__, __LINE__);
    }
#else
    Unseen() {}
    ~Unseen() {}
#endif
    Unseen(const Unseen&) = delete;
    Unseen& operator=(const Unseen&) = delete;
};

} // namespace

bool LockOrder::find_way(const void* from, const void* to, const Locks& guards,
                         Locks& visited, std::vector<Step>& way) const
{
    visited.push_back(from);
    const auto after = edges_.find(from);
    if (after == edges_.end())
        return false;
    for (const auto& [taken, edge] : after->second) {
        // Under a common guard the steps cannot happen at the same time.
        const bool excludes = std::ranges::any_of(edge.guards, [&](const void* guard) {
            return std::ranges::contains(guards, guard);
        });
        if (excludes || std::ranges::contains(visited, taken))
            continue;
        way.push_back({from, taken, edge.held_at, edge.taken_at});
        if (taken == to)
            return true;
        Locks all_guards = guards;
        all_guards.insert(all_guards.end(), edge.guards.begin(), edge.guards.end());
        if (find_way(taken, to, all_guards, visited, way))
            return true;
        way.pop_back();
    }
    return false;
}

std::vector<LockOrder::Step> LockOrder::took(LockOwner owner, const void* lock,
                                             std::uintptr_t place)
{
    const Unseen unseen;
    const LockScope scope(lock_);
    std::vector<Held>& held = held_[owner];
    std::vector<Step> wrong;
    for (const Held& before : held) {
        if (before.lock == lock)
            continue; // reading twice
        Locks guards;
        for (const Held& other : held)
            if (other.lock != before.lock && other.lock != lock)
                guards.push_back(other.lock);
        auto& after = edges_[before.lock];
        if (const auto known = after.find(lock); known != after.end()) {
            const std::size_t dropped = std::erase_if(
                known->second.guards, [&](const void* guard) {
                    return !std::ranges::contains(guards, guard);
                });
            if (dropped == 0)
                continue; // nothing new, so nothing newly wrong
            guards = known->second.guards;
        } else {
            after.emplace(lock, Edge{before.place, place, guards});
        }
        std::vector<Step> way;
        Locks visited;
        if (wrong.empty() && find_way(lock, before.lock, guards, visited, way)) {
            wrong.push_back({before.lock, lock, before.place, place});
            wrong.insert(wrong.end(), way.begin(), way.end());
        }
    }
    held.push_back({lock, place});
    return wrong;
}

void LockOrder::took_without_waiting(LockOwner owner, const void* lock)
{
    const Unseen unseen;
    const LockScope scope(lock_);
    held_[owner].push_back({lock, 0});
}

void LockOrder::gave_back(LockOwner owner, const void* lock)
{
    const Unseen unseen;
    const LockScope scope(lock_);
    const auto found = held_.find(owner);
    if (found == held_.end())
        return;
    std::vector<Held>& held = found->second;
    // Often the last one that was taken.
    const auto last = std::ranges::find(held.rbegin(), held.rend(), lock, &Held::lock);
    if (last != held.rend())
        held.erase(std::next(last).base());
    if (held.empty())
        held_.erase(found);
}

void LockOrder::forget(const void* lock)
{
    const Unseen unseen;
    const LockScope scope(lock_);
    edges_.erase(lock);
    for (auto& [held, after] : edges_) {
        after.erase(lock);
        for (auto& [taken, edge] : after)
            std::erase(edge.guards, lock);
    }
}

LockOrder& program_lock_order()
{
    // Never destroyed: threads may still use locks while the process ends.
    static LockOrder* const all = new LockOrder;
    return *all;
}

void check_lock_order(const void* lock, std::uintptr_t place)
{
    const auto wrong = program_lock_order().took(current_lock_owner(), lock, place);
    if (wrong.empty())
        return;
    std::string text = "locks are taken in different orders";
    for (const LockOrder::Step& step : wrong) {
        if (step.held_at != 0)
            text += "\n  one lock was taken here:\n" + describe_place(step.held_at, nullptr);
        else
            text += "\n  one lock was held\n";
        text += "  and then another one";
        if (step.taken_at != 0) {
            text += " here:\n" + describe_place(step.taken_at, nullptr);
            text.pop_back(); // the last line's end
        }
    }
    slang_rt_panic("RT0028", text.c_str());
}

} // namespace slang::rt
