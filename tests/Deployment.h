#pragma once
#include <catch2/catch_test_macros.hpp>

// The portable profile must exercise everything distributed with SDRX.
// Private, non-redistributable captures are required only by the lab profile.
#if SDRX_REQUIRE_BUNDLED
#define BUNDLED_MISSING(reason) FAIL(reason)
#else
#define BUNDLED_MISSING(reason) SKIP(reason)
#endif
#if SDRX_REQUIRE_LOCAL_FIXTURES
#define FIXTURE_MISSING(reason) FAIL(reason)
#else
#define FIXTURE_MISSING(reason) SKIP(reason)
#endif
