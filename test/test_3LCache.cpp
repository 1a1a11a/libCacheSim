#include <glib.h>

#include "cache/eviction/3LCache/ThreeLCache.hpp"

enum class GhostCase { Present, ExpiredAtHead, ExpiredAfterResident };

// Expiring a ghost must not change which residents are sampled (issue #338).
static void check_quick_demotion(GhostCase ghost) {
  ThreeLCache::ThreeLCacheCache cache{};
  cache._currentSize = 100;
  cache.reserved_space = 2;
  cache.in_cache.metas.emplace_back(2, 1, 0);
  cache.in_cache.metas.emplace_back(3, 2, 0);
  cache.in_cache.metas.emplace_back(4, 97, 0);
  cache.key_map[2] = {0, 0};
  cache.key_map[3] = {0, 1};
  cache.key_map[4] = {0, 2};
  cache.out_cache.metas.emplace_back(1, 5, 0);
  cache.key_map[1] = {1, 0};
  cache.new_objects = {{1, 5}, {2, 1}, {3, 2}};
  cache.new_obj_size = 8;

  if (ghost == GhostCase::ExpiredAfterResident) {
    // Sample key 2 first, then consume the expired entry to reach 2 bytes.
    cache.new_objects = {{2, 1}, {1, 5}, {3, 2}};
  }

  if (ghost != GhostCase::Present) {
    // Fill the history window so the oldest ghost is discarded.
    for (int key = 5; key <= 8; ++key) {
      cache.key_map[key] = {1, key - 4};
      cache.out_cache.metas.emplace_back(key, 1, 0);
    }
    cache.erase_out_cache();
    g_assert_true(cache.key_map.find(1) == cache.key_map.end());
  }

  const auto sampled = cache.quick_demotion();
  g_assert_cmpuint(sampled.size(), ==, 1);
  g_assert_cmpint(sampled[0], ==, 0);
  g_assert_cmpuint(cache.new_objects.size(), ==, 1);
  g_assert_cmpuint(cache.new_objects.front().key, ==, 3);
  g_assert_cmpuint(cache.new_obj_size, ==, 2);
}

static void check_all_ghosts_expired() {
  ThreeLCache::ThreeLCacheCache cache{};
  cache._currentSize = 100;
  cache.reserved_space = 2;
  // Both keys have left key_map. The last entry alone exceeds the 2-byte
  // reserve, so quick_demotion must consume the entire queue.
  cache.new_objects = {{1, 5}, {2, 3}};
  cache.new_obj_size = 8;

  const auto sampled = cache.quick_demotion();
  g_assert_true(sampled.empty());
  g_assert_true(cache.new_objects.empty());
  g_assert_cmpuint(cache.new_obj_size, ==, 0);
}

int main() {
  check_quick_demotion(GhostCase::Present);
  check_quick_demotion(GhostCase::ExpiredAtHead);
  check_quick_demotion(GhostCase::ExpiredAfterResident);
  check_all_ghosts_expired();
  return 0;
}
