/// @file
/// @brief Which parts of a value two references can both reach.

#include "borrow_path.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <initializer_list>

using slang::sema::FieldPath;

namespace {

/// @brief Returns the path through fields.
/// @param fields Their numbers.
FieldPath path_of(std::initializer_list<std::uint32_t> fields) {
  FieldPath path;
  for (const std::uint32_t field : fields)
    path.enter_field(field);
  return path;
}

} // namespace

TEST_CASE("Paths overlap when one leads into the other", "[sema][borrow]") {
  CHECK(path_of({1}).overlaps(path_of({1})));
  CHECK(path_of({}).overlaps(path_of({1, 2})));
  CHECK(path_of({1, 2}).overlaps(path_of({1})));
  CHECK_FALSE(path_of({1}).overlaps(path_of({2})));
  CHECK_FALSE(path_of({1, 2}).overlaps(path_of({1, 3})));

  // What a field points to is not the field beside it.
  FieldPath behind = path_of({1});
  behind.follow_pointer();
  CHECK(behind.overlaps(path_of({1})));
  CHECK_FALSE(behind.overlaps(path_of({1, 0})));
}

TEST_CASE("Only an exact path contains a smaller part", "[sema][borrow]") {
  CHECK(path_of({1}).contains(path_of({1, 2})));
  CHECK_FALSE(path_of({1}).contains(path_of({1})));
  CHECK_FALSE(path_of({1, 2}).contains(path_of({1})));
  CHECK_FALSE(path_of({1}).contains(path_of({2, 1})));

  FieldPath element = path_of({1});
  element.enter_somewhere();
  CHECK_FALSE(element.contains(path_of({1, 2})));
  CHECK(element.overlaps(path_of({1, 2})));
}

TEST_CASE("Fields of an unknown element are not told apart", "[sema][borrow]") {
  FieldPath a = path_of({1});
  a.enter_somewhere();
  FieldPath b = a;
  a.enter_field(0);
  b.enter_field(1);
  CHECK(a.same_part(b));
  CHECK(a.overlaps(b));
}

TEST_CASE("A path that grows for ever stops at a limit and stays safe", "[sema][borrow]") {
  FieldPath list;
  FieldPath before;
  for (int i = 0; i < 100; ++i) {
    before = list;
    list.follow_pointer();
    list.enter_field(0);
  }
  CHECK(list.same_part(before));
  CHECK(list.overlaps(before));

  // Cut off at the same place, two different long paths count as the same.
  CHECK(path_of({1, 1, 1, 1, 1, 1, 7}).overlaps(path_of({1, 1, 1, 1, 1, 1, 8})));
}

TEST_CASE("Joining paths keeps the one that says less", "[sema][borrow]") {
  FieldPath exact = path_of({1});
  FieldPath element = exact;
  element.enter_somewhere();
  CHECK_FALSE(element.widen_to(exact));
  CHECK(exact.widen_to(element));
  CHECK_FALSE(exact.widen_to(element));
  CHECK_FALSE(exact.contains(path_of({1, 2})));
}
