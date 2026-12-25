/// @file
/// @brief Which part of a value a reference points to, as far as the borrow checker follows it.
#ifndef SLANG_LIB_SEMA_BORROW_PATH_HPP
#define SLANG_LIB_SEMA_BORROW_PATH_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace slang::sema {

/// @brief The way from a place to a part of it: fields, and pointers that are followed.
///
/// `self.pages[0].title` is the path `pages`, and somewhere in there: elements are not told apart.
/// A path stands for the part it names and everything below. Two parts that lie beside each other,
/// such as `self.pages` and `self.count`, can be lent and changed independently.
class FieldPath {
public:
  /// @brief Goes on to a field of the part.
  /// @param index Its number.
  void enter_field(std::uint32_t index) {
    // Without knowing where in the part the reference points, the field says nothing.
    if (!is_exact_)
      return;
    if (length_ == steps_.size() || index >= kSecondHalf) {
      is_exact_ = false;
      return;
    }
    steps_[length_++] = static_cast<std::uint16_t>(index);
  }

  /// @brief Goes on to what a pointer in the part leads to.
  void follow_pointer() {
    if (!is_exact_)
      return;
    if (length_ == steps_.size()) {
      is_exact_ = false;
      return;
    }
    steps_[length_++] = kPointer;
  }

  /// @brief Goes on to somewhere in the part, such as an element.
  void enter_somewhere() {
    is_exact_ = false;
  }

  /// @brief Goes on to one of the two parts into which a slice was split.
  ///
  /// They do not overlap, wherever the slice is, so this also says something about an inexact path:
  /// only one slice that may change exists of a place at a time.
  /// @param is_second `true` for the part after the cut.
  void enter_half(bool is_second) {
    if (length_ == steps_.size())
      is_exact_ = false;
    else
      steps_[length_++] = is_second ? kSecondHalf : kFirstHalf;
  }

  /// @brief Returns whether two paths from the same place can lead to the same memory.
  /// @param other The other path.
  /// @return `true` if one part is the other or contains it.
  [[nodiscard]] bool overlaps(const FieldPath& other) const {
    const std::size_t shared = std::min(length_, other.length_);
    return std::equal(steps_.begin(), steps_.begin() + shared, other.steps_.begin());
  }

  /// @brief Returns whether this path leads to a whole of which the other names a smaller part.
  /// @param other The other path, from the same place.
  /// @return `false` when both name the same part, or this one is not exact.
  [[nodiscard]] bool contains(const FieldPath& other) const {
    return is_exact_ && length_ < other.length_ && overlaps(other);
  }

  /// @brief Tests whether both name the same part.
  /// @param other The other path.
  /// @return `true` when neither names more or less than the other.
  [[nodiscard]] bool same_part(const FieldPath& other) const {
    return length_ == other.length_ && overlaps(other);
  }

  /// @brief Takes over that another path to the same part does not say where in it.
  /// @param other The other path; same_part() holds.
  /// @return Whether this path says less than before.
  bool widen_to(const FieldPath& other) {
    const bool widens = is_exact_ && !other.is_exact_;
    is_exact_ = is_exact_ && other.is_exact_;
    return widens;
  }

private:
  /// Longer ways are cut off there, so a loop that follows a list comes to an end.
  static constexpr std::size_t kMostSteps = 6;
  static constexpr std::uint16_t kPointer = 0xFFFF;    ///< The step through a pointer.
  static constexpr std::uint16_t kFirstHalf = 0xFFFE;  ///< The step to what is before a cut.
  static constexpr std::uint16_t kSecondHalf = 0xFFFD; ///< The step to what is after it.

  std::array<std::uint16_t, kMostSteps> steps_{};
  std::uint8_t length_ = 0;
  bool is_exact_ = true; ///< The reference points to the part itself, not somewhere in it.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_BORROW_PATH_HPP
