/// @file
/// @brief Tests of slang::support::Closest.

#include <catch2/catch_test_macros.hpp>

#include "slang/support/spelling.hpp"

using slang::support::Closest;
using slang::support::edit_distance;

TEST_CASE("Edit distance counts swaps as one step", "[spelling]")
{
    CHECK(edit_distance("lenght", "length") == 1);
    CHECK(edit_distance("push", "push") == 0);
    CHECK(edit_distance("", "abc") == 3);
    CHECK(edit_distance("kitten", "sitting") == 3);
}

TEST_CASE("The nearest name is suggested when it is a slip", "[spelling]")
{
    Closest c("prnitln");
    for (const char* name : {"print", "println", "eprintln"})
        c.offer(name);
    CHECK(c.best() == "println");
    CHECK(c.hint() == "did you mean 'println'?");
}

TEST_CASE("A name too far away is not suggested", "[spelling]")
{
    Closest far("total");
    far.offer("count");
    CHECK(far.best().empty());
    CHECK(far.hint().empty());

    // Short names allow one step only: 'ab' is not 'xy'.
    Closest short_name("ab");
    short_name.offer("xy");
    short_name.offer("ax");
    CHECK(short_name.best() == "ax");
}

TEST_CASE("Of equally near names, one that starts like the word wins", "[spelling]")
{
    Closest elif("elif");
    elif.offer("Self"); // two steps, another first letter
    elif.offer("else"); // two steps, same first letter
    elif.offer("ekse"); // two steps too, but 'else' came first
    CHECK(elif.best() == "else");

    Closest first("vlaue");
    first.offer("value");
    first.offer("valve");
    CHECK(first.best() == "value");
}
