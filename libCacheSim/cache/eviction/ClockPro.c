//
// ClockPro replacement algorithm
// https://www.usenix.org/legacy/event/usenix05/tech/general/full_papers/jiang/jiang.pdf
//
// Inspirations are taken from
// https://blog.yufeng.info/wp-content/uploads/2010/08/8-Clock-Pro.pdf
//
// compared with https://bitbucket.org/SamiLehtinen/pyclockpro/src/master/ using
// --ignore-obj-size using cloudPhysicsIO as traces
//
//    Size	      This Implementation	PyClockPro
//   ======	    =======================	==========
//    4897	            0.7658	          0.7420
//    9794	            0.6860	          0.7076
//    14692	            0.6128	          0.6214
//    19589	            0.5328	          0.5848
//    24487	            0.4770	          0.5654
//    29384	            0.4619	          0.5653
//    34281	            0.4481	          0.5646
//    39179	            0.4453	          0.5049
//    44076	            0.4308	          0.4302
//    48974	            0.4301	          0.4301
//
// Test periods follow Section 4 of the paper. A cold page gets one when it
// enters the clock, and it ends when HAND_hot or HAND_test passes the page; the
// cold target shrinks then, unless the page had been accessed again. A
// referenced cold page turns hot only during its test period, otherwise it just
// moves to the list head.
//
// one thing to note is the difference in the clock hand movement (this
// implementation vs PyClockPro) this implementation checks the object pointed
// by the hand first before moving the hand (as per the material in
// blog.yufeng.info) PyClockPro implementation moves the hand first before
// checking the object pointed by the hand
//
// libCacheSim
//
// Created by Marthen on 2/12/25.
// Copyright © 2025 Marthen. All rights reserved.
//

#include "dataStructure/hashtable/hashtable.h"
#include "libCacheSim/evictionAlgo.h"

#ifdef __cplusplus
extern "C" {
#endif

// #define USE_BELADY
#undef USE_BELADY

typedef struct ClockPro_params {
  cache_obj_t *hand_hot;
  cache_obj_t *hand_cold;
  cache_obj_t *hand_test;

  int64_t mem_cold_max;
  int64_t mem_cold;
  int64_t mem_test;
  int64_t mem_hot;

  hashtable_t *ht_test;

  bool init_ref;

  // The test entry of the page that evict() is making room for, if it has one
  cache_obj_t *incoming_test;
} ClockPro_params_t;

static const char *DEFAULT_PARAMS = "init-ref=0,init-ratio-cold=1";

// ***********************************************************************
// ****                                                               ****
// ****                   function declarations                       ****
// ****                                                               ****
// ***********************************************************************

static void ClockPro_parse_params(cache_t *cache,
                                  const char *cache_specific_params);
static void ClockPro_free(cache_t *cache);
static bool ClockPro_get(cache_t *cache, const request_t *req);
static cache_obj_t *ClockPro_find(cache_t *cache, const request_t *req,
                                  bool update_cache);
static cache_obj_t *ClockPro_insert(cache_t *cache, const request_t *req);
static void ClockPro_evict(cache_t *cache, const request_t *req);
static bool ClockPro_remove(cache_t *cache, obj_id_t obj_id);
static void ClockPro_promote(cache_t *cache, cache_obj_t *obj);
static void ClockPro_run_test(cache_t *cache);
static void ClockPro_run_cold(cache_t *cache);
static void ClockPro_run_hot(cache_t *cache);
static void ClockPro_end_test_period(cache_t *cache, cache_obj_t *obj);
static void ClockPro_unlink(ClockPro_params_t *params, cache_obj_t *obj);
static void ClockPro_move_to_head(ClockPro_params_t *params, cache_obj_t *obj);

// ***********************************************************************
// ****                                                               ****
// ****                   end user facing functions                   ****
// ****                                                               ****
// ***********************************************************************

/**
 * @brief initialize a ClockPro cache
 *
 * @param ccache_params some common cache parameters
 * @param cache_specific_params Clock specific parameters as a string
 */
cache_t *ClockPro_init(const common_cache_params_t ccache_params,
                       const char *cache_specific_params) {
  cache_t *cache =
      cache_struct_init("ClockPro", ccache_params, cache_specific_params);
  cache->cache_init = ClockPro_init;
  cache->cache_free = ClockPro_free;
  cache->get = ClockPro_get;
  cache->find = ClockPro_find;
  cache->insert = ClockPro_insert;
  cache->evict = ClockPro_evict;
  cache->remove = ClockPro_remove;
  cache->can_insert = cache_can_insert_default;
  cache->get_n_obj = cache_get_n_obj_default;
  cache->get_occupied_byte = cache_get_occupied_byte_default;
  cache->obj_md_size = 0;

  cache->eviction_params = my_malloc_n(ClockPro_params_t, 1);
  ClockPro_params_t *params = (ClockPro_params_t *)(cache->eviction_params);

  params->hand_hot = NULL;
  params->hand_cold = NULL;
  params->hand_test = NULL;
  params->mem_cold = 0;
  params->mem_test = 0;
  params->mem_hot = 0;
  params->incoming_test = NULL;
  params->mem_cold_max =
      cache->cache_size;  // default to the cache size (fallback)
  /* ht_test tracks objects in their test period. It is private to ClockPro,
   * so cache_struct_init never sizes it, and hard-coding HASH_POWER_DEFAULT
   * meant cachesim's --hashpower reached only the main table: at a 1GB cache
   * size, --hashpower=12 still left the run at 77.7MiB peak RSS against lru's
   * 14.0MiB, the difference being this table's 2^23 pointer slots.
   *
   * Cap rather than mirror. Mirroring the main table would raise the default
   * from 205.4MiB to 269.4MiB here, because cachesim's default hashpower is 24
   * while HASH_POWER_DEFAULT is 23 -- a request to use less memory must not
   * turn into more for everyone who makes no request. The main table has
   * already applied the "0 means HASH_POWER_DEFAULT" sentinel and the upper
   * bound, so reading it back is enough. ClockPro's miss ratio does not depend
   * on this table's size -- measured identical at hashpower 12, 18 and 24 --
   * so a smaller one costs rehashing and nothing else. */
  int test_hashpower = HASH_POWER_DEFAULT;
  if (cache->hashtable->hashpower < test_hashpower) {
    test_hashpower = cache->hashtable->hashpower;
  }
  params->ht_test = create_hashtable(test_hashpower);

  ClockPro_parse_params(cache, DEFAULT_PARAMS);
  if (cache_specific_params != NULL) {
    ClockPro_parse_params(cache, cache_specific_params);
  }

  return cache;
}

/**
 * free resources used by this cache
 *
 * @param cache
 */
static void ClockPro_free(cache_t *cache) {
  ClockPro_params_t *params = (ClockPro_params_t *)(cache->eviction_params);
  free_hashtable(params->ht_test);
  my_free(sizeof(ClockPro_params_t), params);
  cache_struct_free(cache);
}

/**
 * @brief this function is the user facing API
 * it performs the following logic
 *
 * ```
 * if obj in cache:
 *    update_metadata
 *    return true
 * else:
 *    if cache does not have enough space:
 *        evict until it has space to insert
 *    insert the object
 *    return false
 * ```
 *
 * @param cache
 * @param req
 * @return
 */
static bool ClockPro_get(cache_t *cache, const request_t *req) {
  return cache_get_base(cache, req);
}

// ***********************************************************************
// ****                                                               ****
// ****       developer facing APIs (used by cache developer)         ****
// ****                                                               ****
// ***********************************************************************

/**
 * @brief check whether an object is in the cache
 *
 * @param cache
 * @param req
 * @param update_cache whether to update the cache,
 * if true, the object is promoted or set as referenced
 * and if the object is expired, it is removed from the cache
 * @return true on hit, false on miss
 */
static cache_obj_t *ClockPro_find(cache_t *cache, const request_t *req,
                                  bool update_cache) {
  cache_obj_t *obj = cache_find_base(cache, req, update_cache);

  if (obj != NULL && update_cache) {
    if (!obj->clockpro.referenced) {
      obj->clockpro.referenced = true;
    }
  }

  return obj;
}

/**
 * @brief insert an object into the cache,
 * update the hash table and cache metadata
 * this function assumes the cache has enough space
 * and eviction is not part of this function
 *
 * @param cache
 * @param req
 * @return the inserted object
 */
static cache_obj_t *ClockPro_insert(cache_t *cache, const request_t *req) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;

  // request to insert a test object
  cache_obj_t *test_obj = hashtable_find_obj_id(params->ht_test, req->obj_id);
  if (test_obj != NULL) {
    // A page in the test period is being re-referenced, so it becomes hot.
    // Promoting the test entry in place is not enough: it lives in ht_test, not
    // in cache->hashtable, and cache_insert_base() was never called for it. The
    // page therefore counted as hot in mem_hot while staying invisible to
    // cache->find() and absent from occupied_byte/n_obj -- and when the cold
    // hand later evicted it, cache_evict_base() tripped the
    // "delete an object that is not in the table" assertion in the hash table.
    // Hand its clock slot over to a real resident object instead.
    cache_obj_t *next = test_obj->queue.next;
    cache_obj_t *prev = test_obj->queue.prev;
    cache_obj_t *obj = cache_insert_base(cache, req);
    obj->clockpro.referenced = test_obj->clockpro.referenced;
    obj->clockpro.status = CLOCKPRO_TEST;  // so promote() debits mem_test
    if (next == test_obj) {  // the test entry was alone on the clock
      obj->queue.next = obj;
      obj->queue.prev = obj;
    } else {
      obj->queue.next = next;
      obj->queue.prev = prev;
      next->queue.prev = obj;
      prev->queue.next = obj;
    }
    if (params->hand_hot == test_obj) params->hand_hot = obj;
    if (params->hand_cold == test_obj) params->hand_cold = obj;
    if (params->hand_test == test_obj) params->hand_test = obj;
    hashtable_delete(params->ht_test, test_obj);

    ClockPro_promote(cache, obj);
    return obj;
  }

  cache_obj_t *obj = cache_insert_base(cache, req);
  obj->clockpro.referenced = params->init_ref;
  obj->clockpro.status = CLOCKPRO_COLD;
  obj->clockpro.in_test = true;  // a page's test period starts when it enters

  if (params->hand_hot == NULL) {  // Initial insertion
    prepend_obj_to_head(&params->hand_hot, &params->hand_hot, obj);
    params->hand_hot->queue.next = params->hand_hot;
    params->hand_hot->queue.prev = params->hand_hot;
    params->hand_cold = params->hand_hot;
    params->hand_test = params->hand_hot;
  } else {
    cache_obj_t *hand_hot_prev = params->hand_hot->queue.prev;
    prepend_obj_to_head(&params->hand_hot, &hand_hot_prev, obj);
    obj->queue.prev = hand_hot_prev;
    obj->queue.prev->queue.next = obj;
    params->hand_hot = obj->queue.next;
  }

  params->mem_cold += obj->obj_size;

  return obj;
}

/**
 * @brief evict an object from the cache
 * it needs to call cache_evict_base before returning
 * which updates some metadata such as n_obj, occupied size, and hash table
 *
 * @param cache
 * @param req not used
 */
static void ClockPro_evict(cache_t *cache, const request_t *req) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;

  if (params->hand_cold == NULL) {
    return;  // nothing has ever been inserted; there is no clock to turn
  }

  // The page being made room for may still be in its test period. This access
  // falls inside that period, so the hands must not end it before insert() has
  // seen it.
  params->incoming_test =
      req != NULL ? hashtable_find_obj_id(params->ht_test, req->obj_id) : NULL;

  // One ClockPro_run_cold() is one tick of the cold hand, and a tick does not
  // always free a page (it may only advance the hand, promote a page or move it
  // to the head), so tick until one is freed. If no resident page is cold,
  // HAND_hot has to turn a hot page into a cold one first.
  const int64_t occupied_before = cache->occupied_byte;
  while (cache->occupied_byte == occupied_before) {
    if (params->mem_cold > 0) {
      ClockPro_run_cold(cache);
    } else if (params->mem_hot > 0) {
      ClockPro_run_hot(cache);
    } else {
      break;  // nothing is resident
    }
  }

  params->incoming_test = NULL;
}

/**
 * @brief remove the given object from the cache
 * note that eviction should not call this function, but rather call
 * `cache_evict_base` because we track extra metadata during eviction
 *
 * and this function is different from eviction
 * because this is used for user trigger
 * remove, and eviction is used by the cache to make space for new objects
 *
 * it needs to call cache_remove_obj_base before returning
 * which updates some metadata such as n_obj, occupied size, and hash table
 *
 * @param cache
 * @param obj
 */
static void ClockPro_remove_obj(cache_t *cache, cache_obj_t *obj) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;

  DEBUG_ASSERT(obj != NULL);

  if (obj->clockpro.status == CLOCKPRO_TEST) {
    params->mem_test -= obj->obj_size;
  } else if (obj->clockpro.status == CLOCKPRO_COLD) {
    params->mem_cold -= obj->obj_size;
  } else if (obj->clockpro.status == CLOCKPRO_HOT) {
    params->mem_hot -= obj->obj_size;
  }

  ClockPro_unlink(params, obj);
  cache_remove_obj_base(cache, obj, true);
}

/**
 * @brief remove an object from the cache
 * this is different from cache_evict because it is used to for user trigger
 * remove, and eviction is used by the cache to make space for new objects
 *
 * it needs to call cache_remove_obj_base before returning
 * which updates some metadata such as n_obj, occupied size, and hash table
 *
 * @param cache
 * @param obj_id
 * @return true if the object is removed, false if the object is not in the
 * cache
 */
static bool ClockPro_remove(cache_t *cache, obj_id_t obj_id) {
  cache_obj_t *obj = hashtable_find_obj_id(cache->hashtable, obj_id);
  if (obj == NULL) {
    return false;
  }

  ClockPro_remove_obj(cache, obj);

  return true;
}

/* Take a page off the clock, moving any hand that is on it one step on. */
static void ClockPro_unlink(ClockPro_params_t *params, cache_obj_t *obj) {
  if (obj->queue.next == obj) {  // the only page: the clock becomes empty
    params->hand_hot = NULL;
    params->hand_cold = NULL;
    params->hand_test = NULL;
    return;
  }

  if (params->hand_hot == obj) params->hand_hot = obj->queue.next;
  if (params->hand_cold == obj) params->hand_cold = obj->queue.next;
  if (params->hand_test == obj) params->hand_test = obj->queue.next;

  obj->queue.prev->queue.next = obj->queue.next;
  obj->queue.next->queue.prev = obj->queue.prev;
}

/* Move a page to the list head, the newest position: just behind HAND_hot. */
static void ClockPro_move_to_head(ClockPro_params_t *params, cache_obj_t *obj) {
  if (obj->queue.next == obj) {  // a one-page clock has nothing to rotate
    return;
  }

  ClockPro_unlink(params, obj);

  cache_obj_t *hot = params->hand_hot;
  obj->queue.next = hot;
  obj->queue.prev = hot->queue.prev;
  hot->queue.prev->queue.next = obj;
  hot->queue.prev = obj;
}

/* End the test period of a page, if it has one. The page was not accessed again
 * in time, so the cold target goes down. A non-resident page also leaves the
 * clock; a resident one stays as an ordinary cold page. */
static void ClockPro_end_test_period(cache_t *cache, cache_obj_t *obj) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;

  if (obj == params->incoming_test) {
    return;  // it is being accessed right now
  }

  if (obj->clockpro.status != CLOCKPRO_TEST) {
    if (obj->clockpro.status != CLOCKPRO_COLD || !obj->clockpro.in_test) {
      return;  // no test period to end
    }
    obj->clockpro.in_test = false;
    if (obj->clockpro.referenced) {
      return;  // it was accessed again, so this does not count against cold
    }
  }

  if (params->mem_cold_max > (int64_t)obj->obj_size) {
    params->mem_cold_max -= obj->obj_size;
  } else {
    params->mem_cold_max = 0;
  }

  if (obj->clockpro.status == CLOCKPRO_TEST) {
    params->mem_test -= obj->obj_size;
    ClockPro_unlink(params, obj);
    hashtable_delete(params->ht_test, obj);
  }
}

/* One step of HAND_test. */
static void ClockPro_run_test(cache_t *cache) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;
  cache_obj_t *obj = params->hand_test;

  params->hand_test = obj->queue.next;
  ClockPro_end_test_period(cache, obj);
}

/* One step of HAND_cold. */
static void ClockPro_run_cold(cache_t *cache) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;
  cache_obj_t *obj = params->hand_cold;

  if (obj->clockpro.status != CLOCKPRO_COLD) {
    params->hand_cold = obj->queue.next;
    return;
  }

  if (obj->clockpro.referenced) {
    if (obj->clockpro.in_test) {  // accessed in its test period: turn hot
      ClockPro_promote(cache, obj);
    } else {  // too late for that: stays cold and gets another round
      obj->clockpro.referenced = false;
      ClockPro_move_to_head(params, obj);
    }
    return;
  }

  params->mem_cold -= obj->obj_size;

  // Keep the non-resident pages within one cache size. HAND_test can reach this
  // page as well, which ends its test period.
  while (obj->clockpro.in_test &&
         params->mem_test + obj->obj_size > cache->cache_size) {
    ClockPro_run_test(cache);
  }

  if (!obj->clockpro.in_test) {  // nothing to remember about it
    ClockPro_unlink(params, obj);
    cache_evict_base(cache, obj, true);
    return;
  }

  request_t req;
  copy_cache_obj_to_request(&req, obj);
  cache_obj_t *demoted_obj = hashtable_insert(params->ht_test, &req);
  demoted_obj->clockpro.referenced = params->init_ref;
  demoted_obj->clockpro.status = CLOCKPRO_TEST;
  demoted_obj->clockpro.in_test = true;

  params->mem_test += obj->obj_size;

  // the non-resident entry takes over the page's place on the clock
  if (obj->queue.next == obj) {  // the only page: link the entry to itself
    demoted_obj->queue.next = demoted_obj;
    demoted_obj->queue.prev = demoted_obj;
  } else {
    demoted_obj->queue.next = obj->queue.next;
    demoted_obj->queue.prev = obj->queue.prev;

    obj->queue.next->queue.prev = demoted_obj;
    obj->queue.prev->queue.next = demoted_obj;
  }

  if (params->hand_hot == obj) {
    params->hand_hot = demoted_obj;
  }
  if (params->hand_test == obj) {
    params->hand_test = demoted_obj;
  }

  cache_evict_base(cache, obj, true);
  params->hand_cold = demoted_obj->queue.next;
}

/* Turn HAND_hot until it has passed a hot page that it turns cold or whose
 * reference bit it clears; test periods end for the cold pages it passes. */
static void ClockPro_run_hot(cache_t *cache) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;
  cache_obj_t *obj = params->hand_hot;

  params->hand_hot = obj->queue.next;

  if (obj->clockpro.status != CLOCKPRO_HOT) {
    ClockPro_end_test_period(cache, obj);
    return;
  }

  if (obj->clockpro.referenced) {
    obj->clockpro.referenced = false;
    return;
  }

  // A demoted page stays resident, so nothing has to be evicted here
  obj->clockpro.status = CLOCKPRO_COLD;
  obj->clockpro.referenced = params->init_ref;
  obj->clockpro.in_test = false;

  if (params->hand_cold == obj) {
    params->hand_cold = obj->queue.next;
  }
  if (params->hand_test == obj) {
    params->hand_test = obj->queue.next;
  }

  params->mem_hot -= obj->obj_size;
  params->mem_cold += obj->obj_size;

  // HAND_hot stops at the next hot page
  while (params->mem_hot > 0 &&
         params->hand_hot->clockpro.status != CLOCKPRO_HOT) {
    obj = params->hand_hot;
    params->hand_hot = obj->queue.next;
    ClockPro_end_test_period(cache, obj);
  }
}

/* A page was accessed during its test period: it becomes a hot page. */
static void ClockPro_promote(cache_t *cache, cache_obj_t *obj) {
  ClockPro_params_t *params = (ClockPro_params_t *)cache->eviction_params;

  // such an access says that cold pages deserve more room
  if (params->mem_cold_max + (int64_t)obj->obj_size > cache->cache_size) {
    params->mem_cold_max = cache->cache_size;
  } else {
    params->mem_cold_max += (int64_t)obj->obj_size;
  }

  // Until it is hot the page counts as an ordinary cold page, and the cold and
  // test hands step off it, so that making room below cannot come back to it.
  if (obj->clockpro.status == CLOCKPRO_TEST) {
    params->mem_test -= obj->obj_size;
    params->mem_cold += obj->obj_size;
  }
  obj->clockpro.status = CLOCKPRO_COLD;
  obj->clockpro.in_test = false;

  if (params->hand_cold == obj) {
    params->hand_cold = obj->queue.next;
  }
  if (params->hand_test == obj) {
    params->hand_test = obj->queue.next;
  }

  // Make room in the hot list. `mem_hot > 0` ends the loop when the hot budget
  // (cache_size - mem_cold_max) is smaller than the object itself.
  while ((params->mem_hot + obj->obj_size) >
             (cache->cache_size - params->mem_cold_max) &&
         params->mem_hot > 0) {
    ClockPro_run_hot(cache);
  }

  obj->clockpro.status = CLOCKPRO_HOT;
  obj->clockpro.referenced = params->init_ref;
  ClockPro_move_to_head(params, obj);

  params->mem_cold -= obj->obj_size;
  params->mem_hot += obj->obj_size;
}

// ***********************************************************************
// ****                                                               ****
// ****                  parameter set up functions                   ****
// ****                                                               ****
// ***********************************************************************
static const char *ClockPro_current_params(cache_t *cache,
                                           ClockPro_params_t *params) {
  static __thread char params_str[128];
  snprintf(params_str, 128, "init-ref=%d\n", params->init_ref);
  return params_str;
}

static void ClockPro_parse_params(cache_t *cache,
                                  const char *cache_specific_params) {
  ClockPro_params_t *params = (ClockPro_params_t *)(cache->eviction_params);
  char *params_str = strdup(cache_specific_params);
  char *old_params_str = params_str;
  char *end;

  while (params_str != NULL && params_str[0] != '\0') {
    char *key = strsep((char **)&params_str, "=");
    char *value = strsep((char **)&params_str, ",");

    while (params_str != NULL && *params_str == ' ') {
      params_str++;
    }

    if (strcasecmp(key, "init-ref") == 0) {
      params->init_ref = strtol(value, &end, 10);
    } else if (strcasecmp(key, "init-ratio-cold") == 0) {
      const double ratio = strtod(value, &end);
      params->mem_cold_max = (int64_t)(cache->cache_size * ratio);
    } else if (strcasecmp(key, "print") == 0) {
      printf("current parameters: %s\n",
             ClockPro_current_params(cache, params));
      free(old_params_str);
      exit(0);
    } else {
      ERROR("%s does not have parameter %s\n", cache->cache_name, key);
    }
  }
  free(old_params_str);
}

#ifdef __cplusplus
}
#endif
