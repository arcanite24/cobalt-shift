#include "native_renderer/forzatech_bridge/readable_page_cache.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>

#define CHECK(cond)                                                                           \
  do {                                                                                        \
    if (!(cond)) {                                                                            \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond);          \
      std::exit(1);                                                                           \
    }                                                                                         \
  } while (0)

namespace {

using cobalt::native_renderer::forzatech_bridge::ReadablePageCache;
using cobalt::native_renderer::forzatech_bridge::ScopedReadablePageCache;

struct MockMemory {
  std::set<uint32_t> mapped_pages;
  uint64_t query_calls = 0;
  uint32_t last_low = 0;
  uint32_t last_high = 0;

  bool Query(uint32_t low, uint32_t high) {
    ++query_calls;
    last_low = low;
    last_high = high;
    const uint32_t p0 = low >> 12;
    const uint32_t p1 = high >> 12;
    for (uint32_t p = p0;; ++p) {
      if (mapped_pages.find(p) == mapped_pages.end()) return false;
      if (p == p1) break;
    }
    return true;
  }
};

void TestSamePageCaching() {
  MockMemory mem;
  mem.mapped_pages.insert(0x82000u);
  ReadablePageCache cache;
  {
    ScopedReadablePageCache scope(cache);
    auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };
    for (uint32_t off = 0; off < 4096; off += 16) {
      CHECK(cache.CheckReadable(0x82000000u + off, 4u, q));
    }
    CHECK(mem.query_calls == 1u);
    CHECK(cache.GetStats().misses == 1u);
    CHECK(cache.GetStats().hits == 255u);
  }
  CHECK(!cache.IsActive());
}

void TestNegativeControlUnmappedPage() {
  MockMemory mem;
  mem.mapped_pages.insert(0x82000u);
  ReadablePageCache cache;
  ScopedReadablePageCache scope(cache);
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  CHECK(!cache.CheckReadable(0x82005000u, 4u, q));
  CHECK(!cache.CheckReadable(0x82005000u, 4u, q));
  CHECK(mem.query_calls == 2u);
  CHECK(cache.GetStats().rejects == 2u);

  mem.mapped_pages.insert(0x82005u);
  CHECK(cache.CheckReadable(0x82005000u, 4u, q));
  CHECK(cache.CheckReadable(0x82005100u, 4u, q));
  CHECK(mem.query_calls == 3u);
}

void TestNegativeControlResetOnUnmap() {
  MockMemory mem;
  mem.mapped_pages.insert(0x83000u);
  ReadablePageCache cache;
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  {
    ScopedReadablePageCache frame1(cache);
    CHECK(cache.CheckReadable(0x83000010u, 4u, q));
    CHECK(mem.query_calls == 1u);
  }
  mem.mapped_pages.erase(0x83000u);
  {
    ScopedReadablePageCache frame2(cache);
    CHECK(!cache.CheckReadable(0x83000010u, 4u, q));
    CHECK(mem.query_calls == 2u);
  }
}

void TestNegativeControlInactiveCache() {
  MockMemory mem;
  mem.mapped_pages.insert(0x84000u);
  ReadablePageCache cache;
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  CHECK(cache.CheckReadable(0x84000000u, 4u, q));
  CHECK(cache.CheckReadable(0x84000000u, 4u, q));
  CHECK(mem.query_calls == 2u);
}

void TestMultiPageRangeAndPartialHit() {
  MockMemory mem;
  for (uint32_t p = 0x85000u; p <= 0x85005u; ++p) mem.mapped_pages.insert(p);
  ReadablePageCache cache;
  ScopedReadablePageCache scope(cache);
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  CHECK(cache.CheckReadable(0x85000000u, 6u * 4096u, q));
  CHECK(mem.query_calls == 1u);
  CHECK(cache.CheckReadable(0x85001000u, 4u, q));
  CHECK(cache.CheckReadable(0x85005FFCu, 4u, q));
  CHECK(mem.query_calls == 1u);

  CHECK(!cache.CheckReadable(0x85000000u, 7u * 4096u, q));
  CHECK(mem.query_calls == 2u);
  CHECK(mem.last_low == 0x85006000u);
  CHECK(mem.last_high == 0x85006FFFu);

  mem.mapped_pages.insert(0x85006u);
  CHECK(cache.CheckReadable(0x85000000u, 7u * 4096u, q));
  CHECK(mem.query_calls == 3u);
  CHECK(mem.last_low == 0x85006000u);
  CHECK(cache.CheckReadable(0x85000000u, 7u * 4096u, q));
  CHECK(mem.query_calls == 3u);
}

void TestNegativeControlBoundsAndOverflow() {
  MockMemory mem;
  mem.mapped_pages.insert(0xFFFFFu);
  ReadablePageCache cache;
  ScopedReadablePageCache scope(cache);
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  CHECK(!cache.CheckReadable(0u, 4u, q));
  CHECK(!cache.CheckReadable(0x0FFFCu, 4u, q));
  CHECK(!cache.CheckReadable(0x82000000u, 0u, q));
  CHECK(!cache.CheckReadable(0xFFFFFFF8u, 16u, q));
  CHECK(mem.query_calls == 0u);

  CHECK(cache.CheckReadable(0xFFFFFFFCu, 4u, q));
  CHECK(mem.query_calls == 1u);
}

void TestSaturationAndEviction() {
  MockMemory mem;
  ReadablePageCache cache;
  ScopedReadablePageCache scope(cache);
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  static_assert(ReadablePageCache::kSlotCount >= 4096u);
  const uint32_t count = uint32_t(ReadablePageCache::kSlotCount) * 2u;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t p = 0x90000u + i;
    mem.mapped_pages.insert(p);
    CHECK(cache.CheckReadable(p << 12, 4u, q));
  }
  CHECK(cache.GetStats().evictions > 0u);
  CHECK(mem.query_calls == count);
}

void TestEpochAndPerHeapIsolation() {
  MockMemory mem;
  mem.mapped_pages.insert(0x82000u);
  mem.mapped_pages.insert(0xE0000u);
  ReadablePageCache cache;
  auto q = [&](uint32_t l, uint32_t h) { return mem.Query(l, h); };

  const int owner = 1;
  std::array<uint64_t, ReadablePageCache::kHeapBucketCount> epochs{1u, 1u, 1u, 1u, 1u};
  {
    ScopedReadablePageCache f1(cache, &owner, 1u, epochs);
    CHECK(cache.CheckReadable(0x82000000u, 4u, q));
    CHECK(cache.CheckReadable(0xE0000000u, 4u, q));
    CHECK(mem.query_calls == 2u);
  }
  mem.mapped_pages.erase(0xE0000u);
  epochs[4] = 2u;
  {
    ScopedReadablePageCache f2(cache, &owner, 1u, epochs);
    CHECK(cache.CheckReadable(0x82000000u, 4u, q));
    CHECK(mem.query_calls == 2u);
    CHECK(!cache.CheckReadable(0xE0000000u, 4u, q));
    CHECK(mem.query_calls == 3u);
  }
  mem.mapped_pages.erase(0x82000u);
  {
    ScopedReadablePageCache f3(cache, &owner, 2u, epochs);
    CHECK(!cache.CheckReadable(0x82000000u, 4u, q));
    CHECK(mem.query_calls == 4u);
  }
}

}  // namespace

int main() {
  TestSamePageCaching();
  TestNegativeControlUnmappedPage();
  TestNegativeControlResetOnUnmap();
  TestNegativeControlInactiveCache();
  TestMultiPageRangeAndPartialHit();
  TestNegativeControlBoundsAndOverflow();
  TestSaturationAndEviction();
  TestEpochAndPerHeapIsolation();
  return 0;
}
