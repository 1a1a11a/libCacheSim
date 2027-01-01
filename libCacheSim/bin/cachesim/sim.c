#define _GNU_SOURCE

#include "cache_init.h"
#include "libCacheSim/cache.h"
#include "libCacheSim/reader.h"
#include "utils/include/mymath.h"
#include "utils/include/mystr.h"
#include "utils/include/mysys.h"

#ifdef __cplusplus
extern "C" {
#endif

void print_head_requests(request_t *req, uint64_t req_cnt) {
  if (req_cnt < 2) {
    print_request(req);
  }
}

void simulate(reader_t *reader, cache_t *cache, int report_interval,
              int warmup_sec, char *ofilepath, bool ignore_obj_size,
              bool print_head_req, int hashpower) {
  /* random seed */
  srand(time(NULL));
  set_rand_seed(rand());

  request_t *req = new_request();
  uint64_t req_cnt = 0, miss_cnt = 0;
  uint64_t last_req_cnt = 0, last_miss_cnt = 0;
  uint64_t req_byte = 0, miss_byte = 0;
  double req_cost = 0, miss_cost = 0;

  read_one_req(reader, req);
  uint64_t start_ts = (uint64_t)req->clock_time;
  int64_t last_report_ts = warmup_sec;

  char detailed_cache_name[256];
  generate_cache_name(cache, detailed_cache_name, 256);

  double start_time = -1;
  bool warmup_done = false;
  while (req->valid) {
    if (print_head_req) {
      print_head_requests(req, req_cnt);
    }

    req->clock_time -= start_ts;
    // Warmup ends for good at the first request at or after warmup_sec, as in
    // simulator.c. A later request may be stamped before the first one.
    if (!warmup_done && req->clock_time < warmup_sec) {
      cache->get(cache, req);
      read_one_req(reader, req);
      continue;
    } else {
      if (!warmup_done) {
        warmup_done = true;
        start_time = gettime();
      }
    }

    req_cnt++;
    req_byte += req->obj_size;
    req_cost += req->obj_cost;
    if (cache->get(cache, req) == false) {
      miss_cnt++;
      miss_byte += req->obj_size;
      miss_cost += req->obj_cost;
    }
    if (req->clock_time > last_report_ts &&
        req->clock_time - last_report_ts >= report_interval &&
        req->clock_time != 0) {
      INFO(
          "%s %s %.2lf hour: %lu requests, miss ratio %.4lf, interval miss "
          "ratio "
          "%.4lf\n",
          mybasename(reader->trace_path), detailed_cache_name,
          (double)req->clock_time / 3600, (unsigned long)req_cnt,
          (double)miss_cnt / req_cnt,
          (double)(miss_cnt - last_miss_cnt) / (req_cnt - last_req_cnt));
      last_miss_cnt = miss_cnt;
      last_req_cnt = req_cnt;
      last_report_ts = (int64_t)req->clock_time;
    }

    read_one_req(reader, req);
  }

  double runtime = gettime() - start_time;

  char output_str[1024];
  char size_str[64];
  double miss_ratio = req_cnt > 0 ? (double)miss_cnt / (double)req_cnt : 0.0;
  double byte_miss_ratio =
      req_byte > 0 ? (double)miss_byte / (double)req_byte : 0.0;
  double cost_saving_ratio = 1.0 - (req_cost > 0 ? miss_cost / req_cost : 0.0);

  if (!ignore_obj_size)
    convert_size_to_str(cache->cache_size, size_str, 64);
  else
    snprintf(size_str, sizeof(size_str), "%lld", (long long)cache->cache_size);

  bool show_cost = fabs(1 - cost_saving_ratio - miss_ratio) > 1e-9;

  int n = snprintf(output_str, sizeof(output_str),
                   "%s %s cache size %8s, %16lu req, miss ratio %.4lf",
                   reader->trace_path, detailed_cache_name, size_str,
                   (unsigned long)req_cnt, miss_ratio);
  if (!ignore_obj_size)
    n += snprintf(output_str + n, sizeof(output_str) - n,
                  ", byte miss ratio %.4lf", byte_miss_ratio);
  if (show_cost)
    n += snprintf(output_str + n, sizeof(output_str) - n,
                  ", cost saving ratio %.4lf", cost_saving_ratio);
  /* cachesim appends to the same result file across runs, so without this two
   * rows with the same trace, algorithm and cache size are indistinguishable
   * even though a non-default hashpower moves the miss ratio of the policies
   * that draw eviction candidates through the hash mask. Recorded only when it
   * is not the default, so ordinary runs keep the format they have always had,
   * and it is the requested value rather than cache->hashtable->hashpower so
   * that this row and the multi-cache rows in main.c report the same number --
   * several algorithms shrink their own table below what was asked for. */
  if (hashpower != DEFAULT_HASHPOWER)
    n += snprintf(output_str + n, sizeof(output_str) - n, ", hashpower %d",
                  hashpower);
  snprintf(output_str + n, sizeof(output_str) - n, ", throughput %.2lf MQPS\n",
           (double)req_cnt / 1000000.0 / runtime);
  printf("%s", output_str);
  char *output_dir = rindex(ofilepath, '/');
  if (output_dir != NULL) {
    size_t dir_length = output_dir - ofilepath;
    char dir_path[1024];
    snprintf(dir_path, dir_length + 1, "%s", ofilepath);
    create_dir(dir_path);
  }
  FILE *output_file = fopen(ofilepath, "a");
  if (output_file == NULL) {
    ERROR("cannot open file %s %s\n", ofilepath, strerror(errno));
    exit(1);
  }
  fprintf(output_file, "%s", output_str);
  fclose(output_file);

#if defined(TRACK_EVICTION_V_AGE)
  while (cache->get_occupied_byte(cache) > 0) {
    cache->evict(cache, req);
  }

#endif
  free_request(req);
  cache->cache_free(cache);
}

#ifdef __cplusplus
}
#endif
