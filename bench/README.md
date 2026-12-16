# Benchmarks

Compares the native port with Java WorldPainter 2.27.1 on the same `.world` files.

- `BenchReference.java` runs in Java WorldPainter. `build` creates the test maps, `export` and `opensave` time the Java side.
- `wp_bench` (built with the project) times the native side with the same commands.
- `run.sh` builds the maps, runs everything and prints one line per measurement.

## Test maps

`build <tiles>` creates a hills map of `tiles × tiles` 128-block tiles (`4` = 512 × 512, `16` = 2048 × 2048) from the Java noise
tile factory, with sea level 62 and beaches. It paints Grass, Podzol, Desert, Rock, Mesa and Snow on Rock in 64-block patches,
Caverns and Caves in stripes, a Plants layer (grass, flowers), and a Custom Objects layer with three bo2 objects from
`tests/fixtures/objects`. Resources use the default settings.

## Run

From the repository root, after a Release build:

```sh
cmake --build build --target wp_bench
bench/run.sh /path/to/worldpainter-2.27.1 3 | tee build/bench/results.txt
```

`JAVA` selects the Java runtime (default `/opt/homebrew/opt/openjdk@17/bin/java`). Java runs with its default heap, like the
distribution's `worldpainter.vmoptions`, which sets none. Outputs go to `build/bench`.

- **export full**: Minecraft 1.21.11 with caves, resources, lighting and leaf distances. Times exclude JVM and process start; `load` is the
  `.world` read, `export` the Minecraft write.
- **opensave**: read the large `.world` and write it back. Native also times writing a `.wpnative` workspace.
- **peak rss**: `maximum resident set size` from `/usr/bin/time -l` for a whole large export process, JVM included.

## Byte comparison

`wp_bench export <world> <dir> fullparity [1.12]` and `BenchReference.java export <world> <dir> fullparity` export with every
step on, fix the clock and seed the plant and fluid random generators like the parity fixtures. `parity` instead skips caves,
resources, lighting and leaves on both sides. Run Java with `-Dorg.pepsoft.worldpainter.threads=1`: with several threads its
regions share those random generators in an unpredictable order, so its own output changes from run to run. Then compare the
saves file by file, or chunk by chunk:

- `bench/compare_regions.py <native>/region <java>/region` lists the differing chunks;
- `bench/diff_summary.py` and `bench/block_diffs.py` summarise block, light and other NBT differences (`legacy_diffs.py` for
  1.12 saves), and `bench/nbt_diff.py` and `bench/chunk_blocks.py` show one chunk or column.

`wp_bench verify <world> <digests>` runs the parity export and checks each file against a `shasum -a 256` listing, and
`wp_bench verify-full <world> <digests> [1.12]` does the same with every step on. The tests run them on
`tests/fixtures/bench-512.world` (`bench_parity`, `bench_parity_full`) and on two 640 × 640 maps with Frost across the region
borders, built with `-Dbench.frost=true` (and `-Dbench.platform=1.12`): `bench_parity_frost` and `bench_parity_frost_1_12`.

## Profiling

`wp_bench load <world> <n>` times `n` loads of a `.world`. `WP_PROFILE=1 build/wp_bench export ...` prints the time spent in each export stage (rendering, caves, layers,
post-processing, fluids, writing, fixups).
