#!/bin/sh
# Benchmark the native port against Java WorldPainter 2.27.1. See bench/README.md.
# Usage: bench/run.sh <java-worldpainter-dir> [runs]   (run from the repository root after a Release build)
set -eu
WP_JAVA_DIR=${1:?path to the Java WorldPainter 2.27.1 distribution}
RUNS=${2:-3}
JAVA=${JAVA:-/opt/homebrew/opt/openjdk@17/bin/java}
OUT=${BENCH_OUT:-build/bench}
mkdir -p "$OUT"
J() { "$JAVA" -Djava.awt.headless=true -Duser.home="$OUT/home" -cp "$WP_JAVA_DIR/lib/*" bench/BenchReference.java "$@" 2>&1 | grep -E '^load ' ; }
N() { build/wp_bench "$@"; }

[ -f "$OUT/small.world" ] || "$JAVA" -Djava.awt.headless=true -Duser.home="$OUT/home" -cp "$WP_JAVA_DIR/lib/*" bench/BenchReference.java build 4 "$OUT/small.world" >/dev/null 2>&1
[ -f "$OUT/large.world" ] || "$JAVA" -Djava.awt.headless=true -Duser.home="$OUT/home" -cp "$WP_JAVA_DIR/lib/*" bench/BenchReference.java build 16 "$OUT/large.world" >/dev/null 2>&1

for size in small large; do
  for i in $(seq "$RUNS"); do
    echo "native export $size: $(N export "$OUT/$size.world" "$OUT/native-$size" full)"
    echo "java export $size: $(J export "$OUT/$size.world" "$OUT/java-$size" full)"
    rm -rf "$OUT/native-$size" "$OUT/java-$size"
  done
done
for i in $(seq "$RUNS"); do
  echo "native opensave large: $(N opensave "$OUT/large.world" "$OUT/native-copy.world" "$OUT/native-copy.wpnative")"
  echo "java opensave large: $(J opensave "$OUT/large.world" "$OUT/java-copy.world")"
done
# Peak memory of one large export, in bytes (exec keeps it one process).
# Java runs single-threaded for byte comparisons only (see README); timings use its default thread count.
rss() { /usr/bin/time -l sh -c 'exec "$@" >/dev/null 2>&1' sh "$@" 2>&1 | awk '/maximum resident/ {print $1}'; }
echo "native peak rss large: $(rss build/wp_bench export "$OUT/large.world" "$OUT/native-large" full)"
echo "java peak rss large: $(rss "$JAVA" -Djava.awt.headless=true -Duser.home="$OUT/home" -cp "$WP_JAVA_DIR/lib/*" bench/BenchReference.java export "$OUT/large.world" "$OUT/java-large" full)"
