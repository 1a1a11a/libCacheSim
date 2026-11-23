#!/bin/bash
# Compares cachesim wall time and peak memory between a base git ref and the working tree.
# Usage   scripts/perf_compare.sh [BASE_REF]   (default origin/develop)
# Options ALGOS RUNS RSS_LIMIT_PCT RUN_TIMEOUT as environment variables
# Fails if median peak RSS grows by more than RSS_LIMIT_PCT. Wall time is reported but never fails the run because CI runners are noisy.

set -euo pipefail
set -f # Keep ALGOS from expanding as file names
export LC_ALL=C

BASE_REF=${1:-origin/develop}
ALGOS=${ALGOS:-"lru s3fifo arc"}
RUNS=${RUNS:-5}
RSS_LIMIT_PCT=${RSS_LIMIT_PCT:-2}
RUN_TIMEOUT=${RUN_TIMEOUT:-600}
CACHE_SIZE=0.1

die() { echo "$*" >&2; exit 1; }
[[ $RUNS =~ ^[1-9][0-9]?$ ]] || die "RUNS must be an integer from 1 to 99"
[[ $RSS_LIMIT_PCT =~ ^[0-9]{1,4}([.][0-9]{1,4})?$ ]] || die "RSS_LIMIT_PCT must be a number like 10 or 2.5"
[[ $RUN_TIMEOUT =~ ^[1-9][0-9]{0,4}$ ]] || die "RUN_TIMEOUT must be seconds from 1 to 99999"
[[ $ALGOS =~ ^[[:space:]]*[[:alnum:]_][[:alnum:]_-]*([[:space:]]+[[:alnum:]_][[:alnum:]_-]*)*[[:space:]]*$ ]] || die "ALGOS must be algorithm names separated by spaces"
[[ $BASE_REF != -* ]] || die "BASE_REF must be a git ref"

ROOT=$(git rev-parse --show-toplevel)
WORK=$(mktemp -d)
trap 'git -C "$ROOT" worktree remove --force "$WORK/base-src" 2>/dev/null || true; rm -rf "$WORK"' EXIT
WORK=$(CDPATH='' cd -- "$WORK" && pwd) # TMPDIR may be relative

# Long steps run in the background so INT and TERM reach the script at once and stop the active child too
CHILD=
on_signal() { # exit code
	if [[ -n $CHILD ]]; then
		kill -TERM "$CHILD" 2>/dev/null || true
		wait "$CHILD" 2>/dev/null || true
	fi
	exit "$1"
}
trap 'on_signal 130' INT
trap 'on_signal 143' TERM
wait_child() { # waits for $CHILD and returns its status
	local rc=0
	wait "$CHILD" || rc=$?
	CHILD=
	return "$rc"
}

TIME_BIN=/usr/bin/time
[[ -x $TIME_BIN ]] || die "need GNU time at $TIME_BIN (apt install time)"
command -v timeout >/dev/null || die "need timeout from coreutils"

BASE_SHA=$(git -C "$ROOT" rev-parse --verify --quiet "$BASE_REF^{commit}") || die "Unknown base ref $BASE_REF"
git -C "$ROOT" worktree add -q --detach "$WORK/base-src" "$BASE_SHA" >/dev/null

# Both builds replay the trace from the base commit. The csv reader cannot read .zst files.
TRACE="$WORK/twitter_cluster52_10m.csv"
zstd -dcq "$WORK/base-src/data/twitter_cluster52_10m.csv.zst" >"$TRACE" &
CHILD=$!
wait_child || die "Could not decompress the base trace"
PARAMS="time-col=1,obj-id-col=2,obj-size-col=3,obj-id-is-num=1,has-header=1"
# cachesim must report every request in the trace. The trace has one header line.
EXPECTED_REQS=$(awk 'END {print NR - 1}' "$TRACE")
((EXPECTED_REQS > 0)) || die "The trace has no requests"

build() { # src_dir build_dir
	# tcmalloc makes peak RSS vary by a few percent between identical runs, so both builds use the system allocator
	(cmake -S "$1" -B "$2" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_DISABLE_FIND_PACKAGE_Tcmalloc=ON &&
		exec ninja -C "$2" cachesim) >"$WORK/build.log" 2>&1 &
	CHILD=$!
	if ! wait_child; then
		cat "$WORK/build.log" >&2
		die "Build failed in $1"
	fi
}

echo "Building base ($BASE_REF) and head..." >&2
build "$WORK/base-src" "$WORK/base"
build "$ROOT" "$WORK/head"

run() { # prints wall seconds and peak KiB
	# Run from WORK so cachesim writes its result/ folder there. timeout passes INT and TERM on to cachesim.
	(cd "$WORK" && exec timeout -k 10 "$RUN_TIMEOUT" "$TIME_BIN" -f "%e %M" -o t "$1" "$TRACE" csv "$2" "$CACHE_SIZE" -t "$PARAMS" >out 2>err) &
	CHILD=$!
	local rc=0
	wait_child || rc=$?
	if ((rc == 124)); then
		die "cachesim timed out after ${RUN_TIMEOUT}s for $2 with $1"
	elif ((rc != 0)); then
		# t has GNU time's note when cachesim was killed by a signal
		tail -n 20 "$WORK/out" "$WORK/err" "$WORK/t" >&2
		die "cachesim failed for $2 with $1"
	fi
	# The summary line has the cache size, the request count and both miss ratios
	local reqs
	reqs=$(grep -oE 'cache size +[^,]+, +[0-9]+ req, miss ratio [0-9.]+, byte miss ratio [0-9.]+' "$WORK/out" |
		sed -E 's/.*, +([0-9]+) req,.*/\1/' | paste -sd' ' || true)
	[[ $reqs == "$EXPECTED_REQS" ]] || die "$2 with $1 reported ${reqs:-no} requests instead of $EXPECTED_REQS"
	cat "$WORK/t"
}

median() { sort -n | awk '{a[NR]=$1} END {printf "%.2f\n", (NR%2 ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2)}'; }
mib() { awk -v k="$1" 'BEGIN {printf "%.1f", k/1024}'; }
pct() { awk -v a="$1" -v b="$2" 'BEGIN {if (a > 0) printf "%+.1f%%", (b-a)/a*100; else printf "n/a"}'; }

echo "| algo | base wall time (s) | head wall time (s) | time change | base peak RSS (MiB) | head peak RSS (MiB) | RSS change |"
echo "|---|---|---|---|---|---|---|"

failed=0
for algo in $ALGOS; do
	: >"$WORK/base.txt"
	: >"$WORK/head.txt"
	for ((i = 0; i < RUNS; i++)); do
		run "$WORK/base/bin/cachesim" "$algo" >>"$WORK/base.txt"
		run "$WORK/head/bin/cachesim" "$algo" >>"$WORK/head.txt"
	done
	# Each value is its own assignment so that a failing awk stops the script
	bt=$(cut -d' ' -f1 "$WORK/base.txt" | median)
	ht=$(cut -d' ' -f1 "$WORK/head.txt" | median)
	bm=$(cut -d' ' -f2 "$WORK/base.txt" | median)
	hm=$(cut -d' ' -f2 "$WORK/head.txt" | median)
	dt=$(pct "$bt" "$ht")
	dm=$(pct "$bm" "$hm")
	bmib=$(mib "$bm")
	hmib=$(mib "$hm")
	# Scaling avoids rounding errors for whole-number limits
	over=$(awk -v a="$bm" -v b="$hm" -v l="$RSS_LIMIT_PCT" 'BEGIN {print (b * 100 > a * (100 + l)) ? 1 : 0}')
	[[ $over == [01] ]] || die "Could not compare peak RSS for $algo"
	echo "| $algo | $bt | $ht | $dt | $bmib | $hmib | $dm |"
	if ((over)); then
		failed=1
	fi
done

if ((failed)); then
	echo
	echo "Median peak RSS grew by more than ${RSS_LIMIT_PCT}% for at least one algorithm."
	exit 1
fi
