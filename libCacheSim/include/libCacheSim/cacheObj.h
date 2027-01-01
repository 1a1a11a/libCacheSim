//
// Created by Juncheng Yang on 11/17/19.
//

#pragma once

#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

#include "../config.h"
#include "macro.h"
#include "mem.h"
#include "request.h"

#ifdef __cplusplus
extern "C" {
#endif

// ############## per object metadata used in eviction algorithm cache obj
typedef struct {
  int64_t freq;
} LFU_obj_metadata_t;

typedef struct {
  int freq;
} Clock_obj_metadata_t;

typedef enum { CLOCKPRO_TEST, CLOCKPRO_COLD, CLOCKPRO_HOT } clockpro_status_e;

typedef struct {
  clockpro_status_e status;
  bool referenced;
  bool in_test;  // a resident cold page that is still in its test period
} ClockPro_obj_metadata_t;

typedef struct {
  void *pq_node;
} Size_obj_metadata_t;

typedef struct {
  int lru_id;
  bool ghost;
} ARC_obj_metadata_t;

typedef struct {
  void *lfu_next;
  void *lfu_prev;
  int64_t eviction_vtime : 40;
  int64_t freq : 24;
  bool is_ghost;
  int8_t evict_expert;  // 1: LRU, 2: LFU
} __attribute__((packed)) LeCaR_obj_metadata_t;

typedef struct {
  int64_t last_access_vtime;
} Cacheus_obj_metadata_t;

typedef struct {
  bool demoted;
  bool new_obj;
} SR_LRU_obj_metadata_t;

typedef struct {
  int64_t last_access_vtime;
  int64_t freq;
} CR_LFU_obj_metadata_t;

typedef struct {
  int64_t vtime_enter_cache : 40;
  int64_t freq : 24;
  void *pq_node;
} Hyperbolic_obj_metadata_t;

typedef struct Belady_obj_metadata {
  void *pq_node;
  int64_t next_access_vtime;
} Belady_obj_metadata_t;

typedef struct {
  bool is_LIR;
  bool in_cache;
} LIRS_obj_metadata_t;

typedef struct FIFOMerge_obj_metadata {
  int32_t freq;
  int32_t last_access_vtime;
} FIFO_Merge_obj_metadata_t;

typedef struct {
  int32_t freq;
  int32_t last_access_vtime;
} FIFO_Reinsertion_obj_metadata_t;

typedef struct {
  void *segment;
  int32_t freq;
  int32_t last_access_rtime;
  int32_t last_access_vtime;
  int16_t idx_in_segment;
  int16_t active : 2;  // whether this object has been accessed
  int16_t in_cache : 2;
  int16_t seen_after_snapshot : 2;
} GLCache_obj_metadata_t;

typedef struct {
  int lru_id;
} SLRU_obj_metadata_t;

typedef struct {
  // written on every queue entry for uniformity; Adjust() never reads it
  // for objects in queue 0 (there is no lower queue to demote to)
  int64_t expire_time;
  int16_t queue_id;
} MQ_obj_metadata_t;

typedef struct {
  int64_t last_access_vtime;
  int64_t insertion_time;
  int32_t oracle_idx;
} Random_obj_metadata_t;

typedef struct {
  int64_t last_access_vtime;
  int32_t freq;
  int8_t fifo_id;
} SFIFO_obj_metadata_t;

typedef struct {
  int32_t freq;
  int32_t last_access_time;
  int32_t cache_id;  // 1: fifo, 2: clock, 3: fifo_ghost
  bool visited;
} QDLP_obj_metadata_t;

typedef struct {
  int64_t insertion_time;  // measured in number of objects inserted
  int64_t freq;
  int32_t main_insert_freq;
} S3FIFO_obj_metadata_t;

// Merlin's bounded frequency and ghost/staging overlap marker.
typedef struct {
  uint8_t freq;
  bool inghost;
} MERLIN_obj_metadata_t;

typedef struct {
  int64_t insert_seq;  // insert sequence number (of whichever sub-FIFO the
                       // object currently lives in), at insertion time
  int32_t freq;
  int32_t insert_bucket;  // ghost FIFO only: histogram bucket at insertion,
                          // used by the optional learned control plane
} S4FIFO_obj_metadata_t;

typedef struct {
  // int32_t freq;
  int lru_id;
  bool reference;
  bool ghost;
} CAR_obj_metadata_t;

typedef struct {
  int64_t insertion_time;  // measured in number of objects inserted
  int64_t freq;
} Clock2QPlus_obj_metadata_t;

typedef struct {
  int32_t freq;
} __attribute__((packed)) Sieve_obj_params_t;

// ############################## cache obj ###################################
struct cache_obj;
typedef struct cache_obj {
  struct cache_obj *hash_next;
  obj_id_t obj_id;
  int64_t obj_size;
  struct {
    struct cache_obj *prev;
    struct cache_obj *next;
  } queue;  // for LRU, FIFO, etc.

  int64_t next_access_vtime;
  int32_t freq;
  int32_t cost;  // the cost of computing or fetching this object, used by some
                 // eviction algorithms

#ifdef SUPPORT_TTL
  uint32_t exp_time;
#endif
/* age is defined as the time since the object entered the cache */
#if defined(TRACK_EVICTION_V_AGE) || defined(TRACK_DEMOTION) || \
    defined(TRACK_CREATE_TIME)
  int64_t create_time;
#endif

  union {
    LFU_obj_metadata_t lfu;            // for LFU
    Clock_obj_metadata_t clock;        // for Clock
    ClockPro_obj_metadata_t clockpro;  // for ClockPro
    Size_obj_metadata_t Size;          // for Size
    ARC_obj_metadata_t ARC;            // for ARC
    LeCaR_obj_metadata_t LeCaR;        // for LeCaR
    Cacheus_obj_metadata_t Cacheus;    // for Cacheus
    SR_LRU_obj_metadata_t SR_LRU;
    CR_LFU_obj_metadata_t CR_LFU;
    Hyperbolic_obj_metadata_t hyperbolic;
    Random_obj_metadata_t Random;
    Belady_obj_metadata_t Belady;
    FIFO_Merge_obj_metadata_t FIFO_Merge;
    FIFO_Reinsertion_obj_metadata_t FIFO_Reinsertion;
    SFIFO_obj_metadata_t SFIFO;
    SLRU_obj_metadata_t SLRU;
    MQ_obj_metadata_t MQ;
    QDLP_obj_metadata_t QDLP;
    LIRS_obj_metadata_t LIRS;
    S3FIFO_obj_metadata_t S3FIFO;
    MERLIN_obj_metadata_t MERLIN;
    S4FIFO_obj_metadata_t S4FIFO;
    Sieve_obj_params_t sieve;
    CAR_obj_metadata_t CAR;
    Clock2QPlus_obj_metadata_t Clock2QPlus;

#if defined(ENABLE_GLCACHE) && ENABLE_GLCACHE == 1
    GLCache_obj_metadata_t GLCache;
#endif
  };
} __attribute__((packed)) cache_obj_t;

struct request;

/**
 * copy the cache_obj to req_dest
 * @param req_dest
 * @param cache_obj
 */
static inline void copy_cache_obj_to_request(request_t *req_dest,
                                             const cache_obj_t *cache_obj) {
  req_dest->obj_id = cache_obj->obj_id;
  req_dest->obj_size = cache_obj->obj_size;
  req_dest->next_access_vtime = cache_obj->next_access_vtime;
  req_dest->obj_cost = cache_obj->cost;
  req_dest->valid = true;
}

/**
 * copy the data from request into cache_obj
 * @param cache_obj
 * @param req
 */
static inline void copy_request_to_cache_obj(cache_obj_t *cache_obj,
                                             const request_t *req) {
  cache_obj->obj_size = req->obj_size;
#ifdef SUPPORT_TTL
  if (req->ttl != 0)
    cache_obj->exp_time = req->clock_time + req->ttl;
  else
    cache_obj->exp_time = 0;
#endif
  cache_obj->obj_id = req->obj_id;
  cache_obj->cost = (int32_t)req->obj_cost;
}

/**
 * create a cache_obj from request
 * @param req
 * @return
 */
static inline cache_obj_t *create_cache_obj_from_request(const request_t *req) {
  cache_obj_t *cache_obj = my_malloc(cache_obj_t);
  memset(cache_obj, 0, sizeof(cache_obj_t));
  if (req != NULL) copy_request_to_cache_obj(cache_obj, req);
  return cache_obj;
}

/* Eviction pinning is described below ("eviction pinning"). These are declared
 * here so that the list helpers can tell cache_skip_pinned when an object it
 * remembers leaves its place in a list. */
typedef bool (*cache_pin_pred_f)(void *ctx, obj_id_t obj_id);
extern __thread cache_pin_pred_f g_cache_pin_pred;
void cache_pin_scan_forget(const cache_obj_t *obj);

/** Call before unlinking, moving or freeing an object. */
static inline void cache_pin_scan_obj_leaves(const cache_obj_t *obj) {
  if (unlikely(g_cache_pin_pred != NULL)) cache_pin_scan_forget(obj);
}

/** remove the object from the built-in doubly linked list
 *
 * @param head
 * @param tail
 * @param cache_obj
 */
static inline void remove_obj_from_list(cache_obj_t **head, cache_obj_t **tail,
                                        cache_obj_t *cache_obj) {
  cache_pin_scan_obj_leaves(cache_obj);
  if (head != NULL && cache_obj == *head) {
    *head = cache_obj->queue.next;
    if (cache_obj->queue.next != NULL) cache_obj->queue.next->queue.prev = NULL;
  }
  if (tail != NULL && cache_obj == *tail) {
    *tail = cache_obj->queue.prev;
    if (cache_obj->queue.prev != NULL) cache_obj->queue.prev->queue.next = NULL;
  }

  if (cache_obj->queue.prev != NULL)
    cache_obj->queue.prev->queue.next = cache_obj->queue.next;

  if (cache_obj->queue.next != NULL)
    cache_obj->queue.next->queue.prev = cache_obj->queue.prev;

  cache_obj->queue.prev = NULL;
  cache_obj->queue.next = NULL;
}

/**
 * move an object to the tail of the doubly linked list
 * @param head
 * @param tail
 * @param cache_obj
 */
static inline void move_obj_to_tail(cache_obj_t **head, cache_obj_t **tail,
                                    cache_obj_t *cache_obj) {
  cache_pin_scan_obj_leaves(cache_obj);
  if (*head == *tail) {
    // the list only has one element
    DEBUG_ASSERT(cache_obj == *head);
    DEBUG_ASSERT(cache_obj->queue.next == NULL);
    DEBUG_ASSERT(cache_obj->queue.prev == NULL);
    return;
  }
  if (cache_obj == *head) {
    // change head
    *head = cache_obj->queue.next;
    cache_obj->queue.next->queue.prev = NULL;

    // move to tail
    (*tail)->queue.next = cache_obj;
    cache_obj->queue.next = NULL;
    cache_obj->queue.prev = *tail;
    *tail = cache_obj;
    return;
  }
  if (cache_obj == *tail) {
    return;
  }

  // bridge list_prev and next
  cache_obj->queue.prev->queue.next = cache_obj->queue.next;
  cache_obj->queue.next->queue.prev = cache_obj->queue.prev;

  // handle current tail
  (*tail)->queue.next = cache_obj;

  // handle this moving object
  cache_obj->queue.next = NULL;
  cache_obj->queue.prev = *tail;

  // handle tail
  *tail = cache_obj;
}

/**
 * move an object to the head of the doubly linked list
 * @param head
 * @param tail
 * @param cache_obj
 */
static inline void move_obj_to_head(cache_obj_t **head, cache_obj_t **tail,
                                    cache_obj_t *cache_obj) {
  DEBUG_ASSERT(head != NULL);
  cache_pin_scan_obj_leaves(cache_obj);

  if (tail != NULL && *head == *tail) {
    // the list only has one element
    DEBUG_ASSERT(cache_obj == *head);
    DEBUG_ASSERT(cache_obj->queue.next == NULL);
    DEBUG_ASSERT(cache_obj->queue.prev == NULL);
    return;
  }

  if (cache_obj == *head) {
    // already at head
    return;
  }

  if (tail != NULL && cache_obj == *tail) {
    // change tail
    cache_obj->queue.prev->queue.next = cache_obj->queue.next;
    *tail = cache_obj->queue.prev;

    // move to head
    (*head)->queue.prev = cache_obj;
    cache_obj->queue.prev = NULL;
    cache_obj->queue.next = *head;
    *head = cache_obj;
    return;
  }

  // bridge list_prev and next
  cache_obj->queue.prev->queue.next = cache_obj->queue.next;
  cache_obj->queue.next->queue.prev = cache_obj->queue.prev;

  // handle current head
  (*head)->queue.prev = cache_obj;

  // handle this moving object
  cache_obj->queue.prev = NULL;
  cache_obj->queue.next = *head;

  // handle head
  *head = cache_obj;
}

/**
 * prepend the object to the head of the doubly linked list
 * the object is not in the list, otherwise, use move_obj_to_head
 * @param head
 * @param tail
 * @param cache_obj
 */
static inline void prepend_obj_to_head(cache_obj_t **head, cache_obj_t **tail,
                                       cache_obj_t *cache_obj) {
  DEBUG_ASSERT(head != NULL);

  cache_obj->queue.prev = NULL;
  cache_obj->queue.next = *head;

  if (tail != NULL && *tail == NULL) {
    // the list is empty
    DEBUG_ASSERT(*head == NULL);
    *tail = cache_obj;
  }

  if (*head != NULL) {
    // the list has at least one element
    (*head)->queue.prev = cache_obj;
  }

  *head = cache_obj;
}

/**
 * append the object to the tail of the doubly linked list
 * the object is not in the list, otherwise, use move_obj_to_tail
 * @param head
 * @param tail
 * @param cache_obj
 */
static inline void append_obj_to_tail(cache_obj_t **head, cache_obj_t **tail,
                                      cache_obj_t *cache_obj) {
  cache_obj->queue.next = NULL;
  cache_obj->queue.prev = *tail;

  if (head != NULL && *head == NULL) {
    // the list is empty
    DEBUG_ASSERT(*tail == NULL);
    *head = cache_obj;
  }

  if (*tail != NULL) {
    // the list has at least one element
    (*tail)->queue.next = cache_obj;
  }

  *tail = cache_obj;
}

/**
 * the cache_obj has built-in a doubly list, in the case the list is used as
 * a singly list (list_prev is not used, next is used)
 * so this function finds the list_prev element in the list
 *
 * NOTE: this is an expensive op
 * @param head
 * @param cache_obj
 * @return
 */
static inline cache_obj_t *prev_obj_in_slist(cache_obj_t *head,
                                             cache_obj_t *cache_obj) {
  DEBUG_ASSERT(head != cache_obj);
  while (head != NULL && head->queue.next != cache_obj) head = head->queue.next;
  return head;
}

// ***********************************************************************
// ****                                                               ****
// ****                      eviction pinning                         ****
// ****                                                               ****
// ***********************************************************************
/**
 * A per-thread switch that makes a set of objects temporarily unevictable. It
 * exists for prefixsim, which serves a *multi-block* request: a real LLM engine
 * ref-counts the blocks of the request it is running, so they cannot be chosen
 * as victims while room is being made for that same request's missing blocks.
 *
 * Without it, an algorithm freely evicts a block the arriving request already
 * holds ("self-eviction"). prefixsim's own accounting is unaffected -- the
 * block was matched read-only before allocation, so it still counts as a hit
 * -- but the *algorithm's* state is corrupted: the block leaves and comes back
 * through insert(), which for a multi-queue policy means it re-enters at the
 * probationary end. S3FIFO is the clearest case: a main-queue eviction writes
 * no ghost entry, so the block is re-admitted into the small queue and loses
 * the promotion it had earned.
 *
 * Nothing sets a predicate unless prefixsim asks for one, so cachesim and
 * every library user keep the unpinned behaviour exactly.
 *
 * The predicate is thread-local: it applies to every cache the calling thread
 * drives, including a composite's sub-caches, and to none on other threads, so
 * caches simulated in parallel (as cachesim runs its cache sizes) cannot see
 * each other's pins. Two caches driven from one thread share it, so set it
 * only around the eviction it is meant for, as prefixsim does.
 */
/** Install (pred=NULL to remove) the calling thread's pin predicate. The
 * predicate must not change its answer for any object while it is installed;
 * install it again (with the same arguments, if need be) after it does.
 */
void cache_set_pin_predicate(cache_pin_pred_f pred, void *ctx);

/* Definitions live in cache.c; declared here so the check can inline.
 * g_cache_pin_pred and cache_pin_pred_f are declared above the list helpers. */
extern __thread void *g_cache_pin_ctx;

/** Whether any pinning is in force. Lets callers keep a pin-free fast path. */
static inline bool cache_pinning_active(void) {
  return g_cache_pin_pred != NULL;
}

static inline bool cache_obj_is_pinned(const cache_obj_t *obj) {
  return g_cache_pin_pred != NULL &&
         g_cache_pin_pred(g_cache_pin_ctx, obj->obj_id);
}

/**
 * The first object at or before `candidate` -- walking towards the head, i.e.
 * from the best victim to the next-best -- that is not pinned.
 *
 * Pinning is deliberately *best-effort*: if every object in the list is pinned
 * this returns `candidate` unchanged rather than NULL, so an eviction always
 * frees something. That keeps the change to a single expression per algorithm
 * -- no caller has to learn a new "this queue has nothing to give" case, and
 * more importantly nothing can deadlock. The ghost queues of the composite
 * policies (S3FIFO's ghost_fifo, TwoQ's Aout, ARC's B1/B2, LIRS's LRU_nh, ...)
 * are themselves FIFO/LRU instances, so they see the same pin set; a ghost that
 * refused to evict would hang cache_get_base()'s "evict until there is room"
 * loop. A pinned block evicted because its whole queue was pinned still shows
 * up in prefixsim's n_self_eviction, so the residue stays measurable.
 *
 * The scan resumes where the last one from the same `candidate` stopped. A
 * queue's victim end does not move while its pinned objects stay put, so the
 * evictions that make room for one request would otherwise each walk the same
 * pinned objects again, which is quadratic in the request's size. See
 * cache_skip_pinned_scan in cache.c for when a remembered position is dropped.
 */
cache_obj_t *cache_skip_pinned_scan(cache_obj_t *candidate);

static inline cache_obj_t *cache_skip_pinned(cache_obj_t *candidate) {
  if (likely(g_cache_pin_pred == NULL)) return candidate;
  return cache_skip_pinned_scan(candidate);
}

static inline void free_cache_obj(cache_obj_t *cache_obj) {
  my_free(sizeof(cache_obj_t), cache_obj);
}

#ifdef __cplusplus
}
#endif
