/*
  libheif unit tests

  MIT License

  Copyright (c) 2026 libheif contributors

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

// Regression test for issue #1978.
//
// The total-memory counters were looked up by the address of the context's
// heif_security_limits, both when allocating and when freeing. A MemoryHandle
// freed after its context (e.g. a heif_image released after
// heif_context_free()) subtracted its size from whatever context had been
// allocated at the same address in the meantime. That counter wrapped below
// zero and the new context rejected every following allocation.
//
// The test reuses one heif_security_limits object for two trackers, which is
// what happens when a new heif_context is allocated where a freed one was.

#include "catch_amalgamated.hpp"
#include "security_limits.h"

#include <memory>


static heif_security_limits limits_with_total_memory(uint64_t max_total_memory)
{
  heif_security_limits limits = *heif_get_global_security_limits();
  limits.max_total_memory = max_total_memory;
  limits.max_memory_block_size = 0;
  return limits;
}


TEST_CASE("memory freed after its tracker is not taken from a new tracker at the same address")
{
  heif_security_limits limits = limits_with_total_memory(1000);

  MemoryHandle stale;
  {
    TotalMemoryTracker old_tracker(&limits);
    REQUIRE(!stale.alloc(600, &limits, "stale test data"));
  }

  // A new tracker registered at the address of the old one.
  TotalMemoryTracker tracker(&limits);

  stale.free();

  MemoryHandle handle;
  Error err = handle.alloc(100, &limits, "test data");
  INFO(err.message);
  REQUIRE(!err);
  REQUIRE(tracker.get_max_total_memory_used() == 100);

  // The full budget is still available to the new tracker.
  handle.free();
  REQUIRE(!handle.alloc(1000, &limits, "test data"));
  REQUIRE(handle.alloc(1, &limits, "test data"));
}


TEST_CASE("partial free after the tracker is gone does not touch a new tracker")
{
  heif_security_limits limits = limits_with_total_memory(1000);

  auto stale = std::make_unique<MemoryHandle>();
  {
    TotalMemoryTracker old_tracker(&limits);
    REQUIRE(!stale->alloc(600, &limits, "stale test data"));
  }

  TotalMemoryTracker tracker(&limits);

  stale->free(200);

  MemoryHandle handle;
  Error err = handle.alloc(100, &limits, "test data");
  INFO(err.message);
  REQUIRE(!err);

  stale.reset();
  REQUIRE(tracker.get_max_total_memory_used() == 100);
}


TEST_CASE("memory added under a new tracker at the same address is freed from that tracker")
{
  heif_security_limits limits = limits_with_total_memory(1000);

  MemoryHandle handle;
  {
    TotalMemoryTracker old_tracker(&limits);
    REQUIRE(!handle.alloc(600, &limits, "test data"));
  }

  TotalMemoryTracker tracker(&limits);

  // The handle grows under the new tracker, then everything is freed.
  REQUIRE(!handle.alloc(100, &limits, "test data"));
  REQUIRE(tracker.get_max_total_memory_used() == 700);
  handle.free();

  // Nothing is left counted against the new tracker.
  MemoryHandle other;
  Error err = other.alloc(1000, &limits, "test data");
  INFO(err.message);
  REQUIRE(!err);
  REQUIRE(other.alloc(1, &limits, "test data"));
}


TEST_CASE("memory moved over to a new tracker counts towards its limit")
{
  heif_security_limits limits = limits_with_total_memory(1000);

  MemoryHandle handle;
  {
    TotalMemoryTracker old_tracker(&limits);
    REQUIRE(!handle.alloc(600, &limits, "test data"));
  }

  TotalMemoryTracker tracker(&limits);

  // 600 bytes are still held, so 500 more do not fit.
  REQUIRE(handle.alloc(500, &limits, "test data"));
  REQUIRE(tracker.get_max_total_memory_used() == 0);

  REQUIRE(!handle.alloc(400, &limits, "test data"));
  REQUIRE(tracker.get_max_total_memory_used() == 1000);
}
