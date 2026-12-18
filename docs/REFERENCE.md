# WorldPainter Native

A C++20 and Qt 6 port of WorldPainter with a redesigned desktop editor. The native application runs without a Java runtime. Java is used to generate and verify reference test data.

## Build and run

On macOS with Homebrew, install `qtbase`, `libtiff`, `cmake`, and `ninja` if they are missing. Run from the repository root.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qtbase)"
cmake --build build
ctest --test-dir build --output-on-failure
open build/WorldPainterNative.app
```

On Linux or Windows, use the same CMake configure and build steps with `CMAKE_PREFIX_PATH` set to the Qt installation. The compiler must support C++20. Qt 6.5 or later, zlib, and libtiff 4.5 or later are required. The current build was verified on macOS arm64.

## Editor

- **File → New world** offers the ported WorldPainter noise and flat factories and three native landscape presets. The WorldPainter factories use 128-block tiles. Both `.wpnative` and Java `.world` saves carry their settings forward for future tiles.
- Sculpt height, smooth slopes, flatten terrain, paint materials and biomes, place layers, control water or lava, and set spawn. Each stroke is one undo operation. Space plus drag pans, and the wheel zooms around the pointer. The 3D preview supports orbiting and PNG snapshots.
- Use **River** (R) to extend an existing pool of water or lava. The starting column sets the channel depth and fluid. Low banks can lower the water level as you drag.
- With **Material**, **Biome**, or **Layer** active, choose **Fill connected area** in the tool options and click a starting column. The raise modes raise the connected basin by one block above the starting elevation, with optional paint or theme application. Each fill supports undo.
- **Brush filters** restrict edits by elevation, slope, material, biome, or layer. **Only on** and **Except on** also accept named Ground Cover and Underground Pockets layers and the Annotations layer. Elevation filters can fade gradually across their limits.
- Use the **Selection** brush to mark terrain and secondary click to remove it. Brush filters can keep edits inside or outside the mark. **Selection → Copy selection** lets you choose which terrain data to copy, including annotation colours. **Blend edges** feathers the paste over 16 blocks. Enable **Create missing tiles** and zoom out to paste beyond the existing terrain. Selection edits, pastes, and new destination tiles support undo.
- **View → Reference images** places local images over the map with per-image scale, opacity, visibility, and world coordinates. Native projects store those settings and keep the original image files as references. Imported Java projects retain their existing placement settings.
- Open or drop `.wpnative` and gzip `.world` projects into the editor. Java project import opens supported dimensions and keeps all 66 built-in WorldPainter terrains; it converts only layers outside the current editor palette. Native saves of imported projects embed the original Java file. **Save Java WorldPainter copy** carries over supported terrain and layer edits, resized terrain, and added dimensions in modern Java projects. Retained tiles keep their original custom layer data.
- **Save as Java WorldPainter project** creates a `.world` from a new native project, including its tiles, dimensions, and supported layer settings. The native writer uses the bundled WorldPainter 2.27.1 class schema and runs without Java.
- Import height maps with explicit sample and elevation ranges, an X/Z offset, and an optional void threshold. TIFF import includes 32-bit integer samples and floating-point elevations. **Export height map** offers whole-block or 1/256-block WorldPainter samples in PNG or TIFF, including 32-bit TIFF for taller worlds. It also offers a 16-bit PNG scaled across the full Overworld elevation range of −64 to 319.
- Switch dimensions in the header. **Edit → Add dimension** creates a Nether, End, Master, or ceiling. Set the roof altitude when creating a ceiling. Minecraft export inverts the ceiling into the corresponding playable dimension and uses the 16× Master terrain where detail terrain is absent. Save the whole project in one `.wpnative` file.
- **File → Import Minecraft world** ports WorldPainter's JavaMapImporter for McRegion and Anvil saves (numeric, flattened and modern chunk layouts). Like the Java import dialog, it marks chunks read-only (nothing, man-made blocks, man-made blocks above ground, or every chunk), imports the Nether and End on request, and skips the chunks outside an optional rectangle. Each column gets Java's terrain mapping, height (`y - 0.4375`, raised by snow layers), water or lava level, Frost and Void, and the save's biome where it differs from WorldPainter's automatic biome. Whole 128-block tiles are created from Java's noise tile factory, seeded with the Minecraft seed, and chunks the save lacks keep that factory terrain under NotPresent. The level's name, spawn, game type, difficulty, structures and world border carry over. Export the Overworld, Nether, and End using any of the nine Java format targets in WorldPainter 2.27.1. Exporting to a legacy format uses its lower build-height limits and converts block IDs where needed.
- **File → Export Overworld tiles** exports a rectangle of 128-block tiles. If the original spawn is outside the selection, the save uses the selected area's center or the nearest available terrain.
- **Edit → Dimension border** configures finite or endless water, lava, void, and barrier borders, plus bedrock or barrier walls and roofs. Selected-tile export skips finite borders and outer walls. Native projects store these settings, and Java imports retain them.
- **Generate underground resources** uses resource layer intensity, vertical ranges, and per-material placement settings from an imported Java project. Paint the Resources layer to change local intensity.
- **Edit → Underground Pockets** creates, edits, and removes deposits in new and imported projects. Choose a terrain or material mix, elevation range, frequency, and scale. Paint or erase the named layer's intensity and enable **Generate underground resources** to include the deposits in Minecraft export.
- **Project materials** exports the dimension's stored subsurface, including WorldPainter's Stone Mix with granite, diorite, andesite, tuff, and oriented deepslate.
- **Edit → Custom terrain** creates, edits, duplicates, and removes material mixes. The material picker shows each mix by name. Both `.wpnative` and Java `.world` saves carry the definitions, including block states, property order, weights, noise, and layer variation. **Edit → Terrain layers** chooses the dimension's subsurface material and whether layers follow the terrain.
- Import Java `.terrain` presets from the **Custom terrain** dialog, the **File** menu, or by dropping them on the editor. The dialog also exports presets, replaces a slot while preserving its painted columns, and imports selected presets from Java or native projects.
- **Edit → Ground Cover** creates, edits, and removes Ground Cover layers in new and imported projects. Select a layer by name in the **Layer** brush. Paint with the primary button and erase with the secondary button. Native workspaces and Java projects retain the definitions and painted areas. Minecraft export applies the saved material, thickness, edge shape, layer anchor, and variation.
- **Edit → Combined Layers** creates and edits recipes whose ordered parts can include terrain, biomes, and weighted layers. Combined Layers appear in the **Layer** brush and on the map. Paint, erase, filter, and copy their intensities using the same controls as Underground Pockets. Both project formats keep the settings and paint. Minecraft export expands supported components within the exported tiles. The native exporter seeds their randomized paint from the project's terrain seed.
- Import standalone Ground Cover and Underground Pockets `.layer` presets from either layer dialog, the **File** menu, or by dropping the files on the editor. Export a selected layer from its dialog. Presets carry the material, layer settings, icon, and map paint pattern.
- All 91 WorldPainter biomes (the Java ids of `Minecraft1_21Biomes`, table generated by `reference/BiomesReference.java` into `src/data/biomes.inc`) paint, fill, filter and import natively. Exports write the Java id in 1.12, 1.15 and 1.17 and the modern name from 1.18 on; ids that share a modern name share one palette entry, as in Java. Native workspaces store them from format 31. Tests: `biomes_export_1_21_11`, `biomes_export_1_17` and `biomes_export_1_12` match Java's export of every biome its scheme knows byte for byte (`ExportReference.java controlledBiomes[17|12]`); `biomes_saves` checks the workspace and Java copy round trips, and Java reads the copy back with only the painted columns changed. Custom biomes (`Dimension.customBiomes`) are kept: every Java id from 0 to 254 that no WorldPainter biome uses is a native custom biome with its name and colour. Java projects import their list, workspaces (format 32) and Java copies keep it, and exports write each custom name from 1.18 on and its id before. Importing a Minecraft save keeps a biome name WorldPainter does not know as a custom biome, numbered from 51 like JavaMapImporter (skipping WorldPainter's ids); numbered saves keep the id under the name "Biome <id>". Tests: `custom_biomes_export_1_21_11` and `custom_biomes_export_1_12` match Java's region byte for byte (`ExportReference.java controlledCustomBiomes[12]`); `custom_biomes_import_1_21_11` and `custom_biomes_import_1_12` import those saves, check the workspace round trip and keep a digest that includes the list. Java's importer gives identical tiles and the same list (`ProjectReference.java import-map`, then `compare-tiles`, which now also compares custom biome lists).
- WorldPainter's **Populate** layer (a bit per chunk) and the dimension's populate flag import from Java projects and from unpopulated McRegion and 1.12 chunks (JavaMapImporter), stay in native workspaces (format 31, presence bit 32) and new Java projects, and export like WorldPainterChunkFactory: `TerrainPopulated` 0 in McRegion and 1.12, status `liquid_carvers` from 1.18, nothing in 1.15 to 1.17, which cannot leave chunks unpopulated. Border chunks follow the dimension flag. Tests: `populate_export_1_21_11`, `populate_export_1_12` and `populate_export_mcregion` match Java's region byte for byte (`ExportReference.java controlledPopulate[12|Region]`); `populate_round_trips` checks the saves and the import of a native export, and Java's importer gives identical tiles (`ProjectReference.java import-map` then `compare-tiles`). The **Layer** brush paints Populate a chunk at a time, like Read Only (also from MCP and selection copies), and **Edit → Dimension export settings** sets the dimension flag; both have undo. Edited Java copies write the brush and the flag: `populate_round_trips` checks them, and Java reads the copies back with `ProjectReference.java check-populate`.
- Nether and End imports follow JavaMapImporter: noise factories seeded with the Minecraft seed plus 1 and 2, built from height 0 (the dimension's stored minimum height), Netherrack or End Stone throughout. Java's importer and the native one give identical tiles for all three dimensions of 1.21.11 and 1.12 saves with missing chunks (`ExportReference.java controlledNetherEnd[12]`, `ProjectReference.java import-map … nether,end`, then `compare-tiles … nether|end`). `import_nether_end_1_12` keeps the 1.12 import as a digest of all three dimensions.
- **Edit → Underground biome** sets the biome beneath the terrain's top layer. The surface keeps its painted or automatic biome.
- **Carve Caverns, Chasms and Caves** applies the painted layers with the depth limits and intensity from an imported Java project. The editor supports painting these layers and keeping their settings in a native project.
- **Decorate caves** uses the saved settings for mushrooms, glow lichen, lush caves, and dripstone. Glow lichen and both patch types are available from Minecraft 1.17 onward. The patches set underground biomes where the terrain cover allows it. **Edit → Cave patches** controls elevation and noise separately for Caverns, Chasms, and Caves. Native workspaces and Java projects retain these settings.
- **Calculate skylight and block light** works across all nine format targets. Lighting propagates between neighboring chunks and uses the selected format's water attenuation and light storage. **Schedule water and lava flow** writes ticks for exposed sources in the 1.18 or later formats.
- The **Frost** layer freezes surface water and places snow with the thickness mode stored in the project. Exports using WorldPainter encoding choose frozen or snowy biomes from Frost coverage where no explicit biome has been painted.
- **File → Merge terrain into a Minecraft copy** merges the project into a copy of a Java Edition save, from Beta 1.3 on, the way WorldPainter's Merge dialog does (JavaWorldMerger). Choose between merging and replacing whole chunks. When merging, choose whether blocks and biomes above and below ground are merged, the surface layer thickness, and whether trees, vegetation, man-made blocks above or below ground, and resources are removed and caves filled. Each region with new terrain is exported through WorldPainter's first and second passes, every chunk is merged into the chunk read from the save with Java's rules, the region is post-processed like Java1_15PostProcessor, and the chunks are written back with Java's NBT key order. Regions without new terrain are copied byte for byte, and regions the save does not have are exported in full. The original save stays available.

  The `merge_default`, `merge_replace`, `merge_clear` and `merge_underground` tests merge `tests/fixtures/merge-edited.world` (the trees fixture raised, lowered, repainted, frosted and voided in places) into `tests/fixtures/merge-existing` (Java's export of the trees fixture) and compare the region with Java's merge byte for byte. Regenerate the Java side with `reference/MergeReference.java`:

  ```sh
  java -Dorg.pepsoft.worldpainter.threads=1 -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/MergeReference.java merge tests/fixtures/merge-edited.world "$ref/save" default
  ```

  Like the other harnesses, the Java side skips caves, lighting, leaf distances and resources and pins the clock and random seeds. With lighting or leaf distances on, the merged region then gets WorldPainter's block properties pass (AbstractWorldExporter.blockPropertiesPass with BlockPropertiesCalculator's per-chunk first pass, propagation and final pass, over the region and its ring of chunks). `merge_default_lit` and `merge_clear_lit` run the `default-lit` and `clear-lit` variants, where both sides keep lighting and leaf distances, and match Java's region byte for byte. Like JavaWorldMerger, each region is merged with its own rendering of the chunks around it (its WorldRegion), and objects that reach past their region become fixups, performed on the merged map once every neighbouring region is written (performFixupsIfNecessary, then the remaining ones). `merge_two_regions` and `merge_two_regions_lit` merge the bench map shifted 256 blocks east (`MergeReference.java shift`, so it spans two regions and 21 objects cross a region border) into its own export and match Java's two region files byte for byte; the test builds the existing save with the native export, which matches Java's. Fixups of regions that do not exist in the save use the full export's own fixups. Merges flatten the detail dimension over its Master dimension like JavaWorldMerger's combined dimension. As in Java, where FlatteningDimension inherits getTiles from the detail dimension, only regions holding detail tiles are merged (the Master fills in their other chunks) and the rest are copied. ScalingHelper truncates toward zero, so the columns just west or north of zero read the missing Master tile on the other side and keep the scaled flat tile factory's terrain. `merge_master` merges TerrainReference's Master fixture, edited with `MergeReference.java edit-master`, into its own export and matches all 16 of Java's region files byte for byte. Saves from Minecraft 1.15 to 1.17 merge through a port of MC115AnvilChunk (sections with a palette under `Level`, indices packed across longs for 1.15 data and for new sections, numeric 3D biomes, entities and liquid ticks in the chunk); like WorldPainter, the 1.15 - 1.16 platform has no 3D biomes, so merging biomes above ground merges the whole column and merging them underground is refused, and the separate `entities` folder of a 1.17 save is dropped. `merge_115_default`, `merge_115_default_lit`, `merge_115_replace`, `merge_117_default`, `merge_117_clear` and `merge_117_clear_lit` merge `tests/fixtures/merge-115-edited.world` and `merge-117-edited.world` (the 1.15 and 1.17 terrain fixtures, edited with `MergeReference.java edit`) into Java's exports of the unedited fixtures (`merge-existing-115`, `merge-existing-117`) and match Java's merged region byte for byte; the harness also seeds MC115AnvilChunk's liquid tick random. Minecraft 1.2 to 1.12 saves merge through a port of MC12AnvilChunk (numeric block ids and data values, with flowing water and lava kept apart from the still blocks, flat biomes, the height map, no DataVersion on the written chunk) and Java1_2PostProcessor, which works on block ids (falling water and lava are the legacy blocks 9:9 and 11:10). Like WorldPainter, leaf distances are not calculated for these saves, the lighting pass also updates the height map, and the merge updates each merged column's height like JavaWorldMerger. `merge_112_default`, `merge_112_default_lit`, `merge_112_replace`, `merge_112_trees_default` and `merge_112_trees_default_lit` merge the 1.12 terrain and trees fixtures and match Java's merged region byte for byte. Minecraft Beta (McRegion) saves merge through a port of MCRegionChunk (one 128 block high array per chunk, a byte height map, no biomes, `.mcr` region files); as in WorldPainter, Beta maps refuse merging biomes. MCRegionChunk stamps each chunk's LastUpdate with the wall clock, so `merge_beta_blocks`, `merge_beta_blocks_lit` and `merge_beta_replace` (the Beta Populate fixture, edited with `MergeReference.java edit`, merged with the `blocks`, `blocks-lit` and `replace` variants) compare the slot number and uncompressed NBT of every chunk with LastUpdate zeroed; those match Java's merge exactly. Before a merged chunk is written, block entities whose block is not one of their tile entity's blocks, and further block entities at an occupied position, are removed like MCNamedBlocksChunk.normalise (`merge_block_entities`: a chest and a sign injected on stone with `MergeReference.java inject-block-entities` are dropped, and the region matches Java's merge byte for byte; ids missing from `mc-materials.csv` are kept). Saves from 1.2 to 1.12 and Beta use MCNumberedBlocksChunk.normalise instead: each tile entity id, in its Beta or modern spelling, is checked against the raw block IDs of LEGACY_TILE_ENTITY_MAP (`merge_beta_block_entities`: a Trap on stone is dropped and an unknown id at the same position is kept, matching Java's merge). Objects that cross a region border in a 1.2 - 1.12 or Beta merge are post-processed with Java1_2PostProcessor, like WPObjectFixup on those platforms (`merge_two_regions_112` and `merge_two_regions_112_lit`: the bench map retargeted to 1.2 - 1.12 with `BuildLimitsReference.java resize`, matching Java byte for byte; `merge_two_regions_beta` and `merge_two_regions_beta_lit`: the same map retargeted to Beta, `tests/fixtures/merge-wide-beta.world` and `merge-wide-edited-beta.world`, matching Java's merge chunk for chunk with LastUpdate zeroed). As on WorldPainter's McRegion platform, lighting a Beta merge uses a water opacity of 3. The merged `level.dat` is written in the key order of Java's NBT reader, because JavaLevel.load reads it into hash maps; `merge_default`, `merge_115_default`, `merge_117_default`, `merge_112_default` and `merge_beta_blocks` also compare the uncompressed `level.dat` with Java's merge byte for byte (`tests/fixtures/merge-level-*.nbt`). Like JavaLevel.setSeed, the merge gives the level the project's Minecraft seed (`WorldGenSettings.seed`, `RandomSeed` in older levels, or `data/minecraft/world_gen_settings.dat` for 26.1) and the new spawn; the merge tests first give the existing save another seed and check the merged level has the project's.
- The **Read-only** layer marks whole 16-block chunks. New exports skip those chunks and merges preserve their existing Minecraft data.
- The **Annotations** layer paints map notes in 15 colours. **Edit → Export annotations as wool** includes them in Minecraft saves. Native workspaces and Java projects retain the annotation paint.
- **Edit → Place text** previews multiline text before painting it on the map. Choose a font, style, and compass direction. The active material, biome, or layer supplies the paint. The editor uses the annotation colour when a sculpting or navigation tool is active. Each placement is one undo operation.

## MCP connections

Open **MCP** in the header. Select **Streamable HTTP** and enter the server endpoint, with a bearer token when required, or select **Local process (stdio)** and enter the executable and arguments. Put paths with spaces in double quotes. The tool list includes each server tool's argument schema. Enter a JSON object and click **Run selected tool** to see its response.

The client supports the `2026-07-28` discovery protocol and falls back to the initialization-based revisions supported by the selected transport. It discovers paginated tools and accepts JSON or SSE responses over Streamable HTTP. The token stays in the connection window's memory. The editor runs whichever tool you select with the arguments you provide.

To let an MCP host operate the terrain engine, configure a local server with the native executable and arguments `--mcp --project /path/to/your.wpnative` or pass a Java `.world` project. Add `--export /path/to/new-save` to expose Minecraft export, with optional format and generation settings. The server opens its own editing session and offers inspection, brush shapes and pressure, material, biome and layer painting, undo, redo, and an explicit save. On macOS, point the host to `WorldPainterNative.app/Contents/MacOS/WorldPainterNative` inside the build directory.

`world_info` lists the active dimension's custom materials, Ground Cover, Underground Pockets, and Combined Layers. Pass a custom layer's `id` as `layerId` to `terrain_stamp` with `tool` set to `layer`, or use a unique layer name as `target`. Use `onlyOnLayerId` and `exceptOnLayerId` to filter brushes by custom layer paint. `terrain_sample` reports Ground Cover as a boolean and Underground Pockets and Combined Layers as intensities from 0 to 15. Use `selection_copy` with the destination's upper-left column to paste the selection reported by `world_info`. Optional `blendEdges`, `annotations`, and `createNewTiles` flags mirror the editor's paste options. With a material, biome, or layer stamp, set `fillMode` to fill connected columns or raise the area. Use `project_save` to persist edits to the configured project.

## Parity checks

The reference is WorldPainter 2.27.1 at `d0891cfd`. The source clone is at `8e3329aa`, whose only changes from that release are four Maven version fields. The standard test suite checks stored fixture digests. To compare the actual Java bytes, use the official 2.27.1 portable distribution and run these commands from the repository root, substituting its directory for `/path/to/worldpainter`.

```sh
ref=$(mktemp -d)
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/TerrainReference.java "$ref/tiles"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/BrushReference.java "$ref/tiles"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlled "$ref/exports"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlled26 "$ref/exports26"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledOre "$ref/ores"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledCaverns "$ref/caverns"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledChasms "$ref/chasms"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/HeightMapReference.java "$ref/heightmaps"
for version in 205 19 18 17 15 12 Region; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlled$version" "$ref/exports$version"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledLights "$ref/skylight"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledLightsCave "$ref/lava-light"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledCaves "$ref/tunnels"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledCeiling "$ref/ceiling"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledFrost "$ref/frost"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledFrozenLake "$ref/frozen-lake"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledSelection "$ref/tile-selection"
for material in Water Lava Void Barrier; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlled${material}Border" "$ref/border$material"
done
for profile in Water Lava Void Barrier Barrier26 Lava17 Water15 Void12 VoidRegion; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlledEndless$profile" "$ref/endless$profile"
done
for layer in Caverns Chasms Caves; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlled${layer}Decorated" "$ref/decor$layer"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledCavernsDecoratedWet "$ref/decorWet"
for material in StoneMix StoneMix12 SandstoneSubsurface; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlled$material" "$ref/sub$material"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledReadOnly "$ref/readOnly"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledUndergroundBiome "$ref/undergroundBiome"
for version in 12 15 17 Region; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlledLegacyLights$version" "$ref/light$version"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledMaterialLights "$ref/lightMaterials"
for version in '' 17; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlledDripstone$version" "$ref/dripstone$version"
done
for version in '' Mixed17 Lit; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ExportReference.java "controlledLush$version" "$ref/lush$version"
done
build/terrain_parity "$ref/tiles"
build/export_parity "$ref/exports/Controlled Flat" "$ref/exports26/Controlled Flat" \
  "$ref/ores/Controlled Flat" "$ref/caverns/Controlled Flat" "$ref/chasms/Controlled Flat" \
  "$ref/exports205/Controlled Flat" "$ref/exports19/Controlled Flat" "$ref/exports18/Controlled Flat" \
  "$ref/exports17/Controlled Flat" "$ref/exports15/Controlled Flat" "$ref/exports12/Controlled Flat" \
  "$ref/exportsRegion/Controlled Flat" "$ref/skylight/Controlled Flat" "$ref/lava-light/Controlled Flat" \
  "$ref/tunnels/Controlled Flat" "$ref/ceiling/Controlled Flat" \
  "$ref/frost/Controlled Flat" "$ref/frozen-lake/Controlled Flat" "$ref/tile-selection/Controlled Flat" \
  "$ref/borderWater/Controlled Flat" "$ref/borderLava/Controlled Flat" \
  "$ref/borderVoid/Controlled Flat" "$ref/borderBarrier/Controlled Flat" \
  "$ref/endlessWater/Controlled Flat" "$ref/endlessLava/Controlled Flat" "$ref/endlessVoid/Controlled Flat" \
  "$ref/endlessBarrier/Controlled Flat" "$ref/endlessBarrier26/Controlled Flat" "$ref/endlessLava17/Controlled Flat" \
  "$ref/endlessWater15/Controlled Flat" "$ref/endlessVoid12/Controlled Flat" "$ref/endlessVoidRegion/Controlled Flat" \
  "$ref/decorCaverns/Controlled Flat" "$ref/decorChasms/Controlled Flat" "$ref/decorCaves/Controlled Flat" \
  "$ref/decorWet/Controlled Flat" "$ref/subStoneMix/Controlled Flat" "$ref/subStoneMix12/Controlled Flat" \
  "$ref/subSandstoneSubsurface/Controlled Flat" "$ref/readOnly/Controlled Flat" "$ref/undergroundBiome/Controlled Flat" \
  "$ref/light12/Controlled Flat" "$ref/light15/Controlled Flat" "$ref/light17/Controlled Flat" "$ref/lightRegion/Controlled Flat" "$ref/lightMaterials/Controlled Flat" \
  "$ref/dripstone/Controlled Flat" "$ref/dripstone17/Controlled Flat" \
  "$ref/lush/Controlled Flat" "$ref/lushMixed17/Controlled Flat" "$ref/lushLit/Controlled Flat"
build/height_map_parity "$ref/heightmaps"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java flat "$ref/reference.world"
build/worldpainter_checks --create-reference-world "$ref/native.world" "$ref/reference.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java layers "$ref/reference-layers.world"
build/worldpainter_checks --add-java-layers "$ref/reference.world" "$ref/native-layers.world" "$ref/reference-layers.world"
build/worldpainter_checks --create-complex-world "$ref/multidimensional.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java read "$ref/multidimensional.world" complex
for factory in noise alpine; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ProjectReference.java factory-resize "$factory" "$ref/$factory-source.world" "$ref/$factory-java.world"
  build/worldpainter_checks --edit-java-tiles "$ref/$factory-source.world" "$ref/$factory-native.world" \
    expand-noise "$ref/$factory-java.world"
done
for factory in flat noise; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ProjectReference.java authored-factory "$factory" \
    "$ref/authored-$factory-java.world" "$ref/authored-$factory-java-resized.world"
  build/worldpainter_checks --authored-java-factory "$factory" \
    "$ref/authored-$factory-native.world" "$ref/authored-$factory-native-resized.world" \
    "$ref/authored-$factory-java.world" "$ref/authored-$factory-java-resized.world"
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ProjectReference.java check-authored-factory \
    "$ref/authored-$factory-native.world" "$ref/authored-$factory-native-resized.world"
done
```

Seven terrain fixtures compare fixed-point elevations, water levels, terrain IDs, and relevant layer data. They include a Master dimension filling exterior terrain and a missing detail chunk. Thirteen brush and selection fixtures cover 12 shapes, raise and lower, smoothing and flattening, erosion, water and lava fills, the sponge, water and lava river strokes, connected paint fills, mountain, both pyramids, painting and erasing layers, filtered height edits, and copying overlapping selections. They include negative coordinates, pressure, and multiple ticks. Fifty-one controlled Minecraft exports compare all files in each save. The fixtures cover all nine format targets, resource settings, subsurface materials, underground biomes, all three cave carving layers, cave mushrooms and glow lichen including waterlogged lichen and block light, scheduled lava ticks, skylight and lava light in McRegion and legacy Anvil, lighting through custom stairs and waterlogged blocks, dripstone, lush cave plants, cave biomes, and glow berry light, an inverted ceiling, Frost, selected tiles, read-only chunks, and finite and endless dimension borders. The fixtures fix the clock. The lava tick fixture fixes Java's fluid random seed. Lush cave fixtures seed Java's separate plant generator with the terrain seed, which the native exporter uses for reproducible dripleaf orientation and glow berries. The border fixtures disable fluid scheduling. Stone Mix uses a deterministic native sequence for its transition near Y=0, where Java shares a random generator between export regions.

Eight height-map export fixtures compare the complete PNG or TIFF bytes, including missing tiles, negative tile coordinates, hidden chunks, and a legacy project with a different build-height baseline. Two height-map import fixtures compare raw heights, water, terrain IDs, and void flags after PNG or 32-bit TIFF import. The official portable distribution's TIFF writer throws when asked to write 32-bit floating-point pixels. The native editor currently offers the integer sample formats for export.

Resize fixtures compare the complete `.world` bytes against WorldPainter 2.27.1. They cover adding and replacing flat tiles, extending scaled noise terrain with beaches and lava, and extending an alpine terrain composed from multiple noise maps. The alpine fixture fixes the Java random seed for Frost feathering. Two authored factory fixtures compare complete flat and noise files before and after direct expansion. Java loads the native-authored files and generates matching tiles from their saved factory settings. Java also reopens fixtures for partial crops, restored columns, and an added Nether dimension. Those checks include the original annotation layer on the retained Overworld tile.

Three custom-terrain Minecraft exports match WorldPainter 2.27.1 file for file across Minecraft 1.21.11 and 1.12. The reference covers oriented logs, terrain-relative layers, sloped and varied subsurface layers, and blob mixtures. The `custom_terrain_parity` test also checks the random-noise fixture, where the Java reference uses a fixed random seed.

Two custom terrain authoring fixtures compare complete Java projects before and after editing. They cover material and block-state data for all four mix modes, removal of an unused mix, stable identities, painted tiles, and changes to the subsurface material and layer anchors.

Five standalone preset fixtures match the complete Java files. They cover all four mix modes and a Java biome ID outside the native palette. The older `Dirt_Grass_Sand_Gravel.terrain` fixture also matches the result of reopening and saving it in WorldPainter 2.27.1.

The `ground_cover_parity` test compares complete Minecraft 1.21.11 and 1.12 saves with their Java references. The fixtures cover buried and raised materials, overlapping layers, three edge shapes, material anchors, smooth snow, noise variation, disabled layers, and a span across a tile and region boundary. A separate comparison checks the Java project bytes after painting one 3×3 area and erasing another.

The `ground_cover_authoring_parity` test compares Java project bytes before and after renaming and recolouring a painted layer, changing its thickness, removing another painted layer, and adding a new one.

Two `.layer` preset fixtures compare the complete files with Java WorldPainter and check that native workspaces retain the imported definitions. The patterned fixture contains a layered material, a transparent paint pattern, an icon, and an unset palette.

Two Underground Pockets `.layer` fixtures compare the complete files with Java WorldPainter. One uses terrain and the other carries a material mix with a transparent paint pattern and an embedded icon. The desktop test imports both layer types together and undoes the batch in one step.

The `underground_pockets_parity` test compares controlled Minecraft 1.21.11 and 1.12 saves and the edited Java project bytes. The fixtures cover layered ore mixes, variable paint intensity, gravel deposits at full frequency, disabled exports, and painting a previously unpainted tile. The terrain-based gravel fixture replaces every block within its range at the selected intensity. Java uses an object identity hash to seed terrain-based pockets below full frequency. That value is absent from the source `.world`, so the native exporter derives a reproducible seed from the terrain name.

The `underground_pockets_authoring_parity` test compares Java project bytes for newly created mixed-material and terrain-based pockets, then compares a copy with a changed deposit, a removed deposit, and a new deposit.

The `custom_layer_export_order` test compares a Java Minecraft 1.21.11 save where indexed Ground Cover and Underground Pockets run before Resources and a second deposit runs afterward.

The `annotations_parity` test compares wool exports for all 15 colours in Minecraft 1.21.11 and 1.12. It also compares Java project bytes for newly painted annotations and for a project with paint, erasing, and font setting edits.

The `selection_new_tiles_parity` test compares the full Java project after copying terrain and annotations to a newly generated tile. The fixture leaves a whole tile ungenerated between the source and destination and checks undo and redo of the paste. The `selection_blending_parity` test compares the full Java project across an overlapping, multi-tile selection with a cutout. The test seeds Java’s random generator with the world seed, which the native editor uses for reproducible material, biome, and other discrete changes.

The desktop test covers text placement, cancellation, rotation, undo, and annotation persistence after a Java project is reopened. Newly placed text uses Qt's installed fonts and glyph rasterizer. Imported Java projects already contain the painted pixels.

```sh
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledCustomNoise "$ref/custom-noise"
build/worldpainter_checks --check-custom-terrain "$ref/custom-noise/Controlled Flat.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java authored-materials "$ref/mixes-java.world" "$ref/mixes-java-edited.world" "$ref/presets-java"
build/worldpainter_checks --author-custom-terrain "$ref/mixes-native.world" "$ref/mixes-native-edited.world" \
  "$ref/mixes-java.world" "$ref/mixes-java-edited.world"
for preset in "$ref"/presets-java/*.terrain; do
  build/worldpainter_checks --roundtrip-terrain-preset "$preset" "$ref/native-${preset##*/}" "$preset"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledGroundCover "$ref/ground-cover" "$ref/ground-cover-java.world"
build/worldpainter_checks --export-ground-cover "$ref/ground-cover/Controlled Flat.world" \
  "$ref/ground-cover-minecraft" 1.21 "$ref/ground-cover-native.world"
cmp "$ref/ground-cover-java.world" "$ref/ground-cover-native.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java authored-ground-cover "$ref/authored-cover-java.world" "$ref/edited-cover-java.world"
build/worldpainter_checks --author-ground-cover "$ref/authored-cover-native.world" "$ref/edited-cover-native.world"
cmp "$ref/authored-cover-java.world" "$ref/authored-cover-native.world"
cmp "$ref/edited-cover-java.world" "$ref/edited-cover-native.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java ground-cover-presets "$ref/ground-cover-presets"
for preset in "$ref"/ground-cover-presets/*.layer; do
  build/worldpainter_checks --roundtrip-ground-cover-preset "$preset"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java underground-pockets-presets "$ref/pocket-presets"
for preset in "$ref"/pocket-presets/*.layer; do
  build/worldpainter_checks --roundtrip-underground-pockets-preset "$preset"
done
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledPockets "$ref/pockets" "$ref/pockets-java.world"
build/worldpainter_checks --export-underground-pockets "$ref/pockets/Controlled Flat.world" \
  "$ref/pockets-minecraft" 1.21 "$ref/pockets-native.world"
cmp "$ref/pockets-java.world" "$ref/pockets-native.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java authored-underground-pockets "$ref/authored-pockets-java.world" "$ref/edited-pockets-java.world"
build/worldpainter_checks --author-underground-pockets "$ref/authored-pockets-native.world" "$ref/edited-pockets-native.world"
cmp "$ref/authored-pockets-java.world" "$ref/authored-pockets-native.world"
cmp "$ref/edited-pockets-java.world" "$ref/edited-pockets-native.world"
```

The `dripstone_projects` test saves, edits, and removes patch settings in Java projects. To reopen the same files in Java WorldPainter, run:

```sh
build/worldpainter_checks --edit-dripstone-projects tests/fixtures/dripstone.world \
  "$ref/dripstone-authored.world" "$ref/dripstone-edited.world" "$ref/dripstone-cleared.world"
for mode in authored edited cleared; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ProjectReference.java check-dripstone-project "$ref/dripstone-$mode.world" "$mode"
done
```

The `lush_cave_projects` test also checks that editing a lush patch preserves the existing dripstone settings. To verify the authored and edited files in Java WorldPainter, run:

```sh
build/worldpainter_checks --edit-lush-cave-projects tests/fixtures/lush-caves-1.17.world \
  "$ref/lush-authored.world" "$ref/lush-edited.world"
for mode in authored edited; do
  java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
    reference/ProjectReference.java check-lush-cave-project "$ref/lush-$mode.world" "$mode"
done
```

The `combined_layer_paint` test covers painting, erasing, undo, redo, selection copying, and project saves. Java WorldPainter can independently apply the same edits and compare every layer value in the saved projects.

```sh
fixture=tests/fixtures/combined-layers.world
build/worldpainter_checks --paint-combined-layers "$fixture" "$ref/combined.wpnative" "$ref/combined-native.world"
java -Djava.awt.headless=true -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java paint-combined-layers "$fixture" "$ref/combined-java.world"
java -Djava.awt.headless=true -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java check-combined-layer-paint "$ref/combined-java.world" "$ref/combined-native.world"
```

The `combined_layer_apply` test runs **Apply** on the outer Combined Layer with a fixed random seed, then checks undo and redo. To compare it with Java, seed Java's shared random generator the same way and compare every column:

```sh
build/worldpainter_checks --apply-combined-layer "$fixture" "$ref/applied-native.world" "Reference combined outer" 4242
java --add-opens java.base/java.lang=ALL-UNNAMED -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java apply-combined "$fixture" "$ref/applied-java.world" "Reference combined outer" 4242
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java compare-tiles "$ref/applied-java.world" "$ref/applied-native.world"
```

### Plants layers

Imported Java Plants layers open in the editor, paint with the **Layer** brush and through MCP `terrain_stamp` with a `layerId`, and survive `.wpnative` saves and Java `.world` copies. Minecraft export places them like WorldPainter's plant exporter: the same plant picks per tile, growth stages, foundation rules, farmland, floating lily pads and water-height trimming, followed by the plant rules of Java's post processor. `src/object_render.cpp` holds the shared object placement rules. `src/data/plants.inc` is generated from `reference/PlantsReference.java`.

The `plants_export_1_21_11` and `plants_export_1_12` tests export `tests/fixtures/plants-*.world` and compare the region file with the digest of Java's output. Java's shared plant and fluid random generators are seeded the same way in both exporters. Plants that pick a random facing only match when that seed is fixed. To regenerate the Java side, run the following, then compare `r.0.0.mca` with the native export:

```sh
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledPlants "$ref/plants"
build/worldpainter_checks --plants-export "$ref/plants/Controlled Flat.world" 12111 "$ref/plants-native" \
  "$ref/plants/Controlled Flat/region/r.0.0.mca"
build/worldpainter_checks --plants-edit tests/fixtures/plants-1.21.11.world "$ref/plants-edited.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java check-plants-edit "$ref/plants-edited.world"
```

`plants_export_native_edit` exports `tests/fixtures/plants-native-edit.world`, which the native editor wrote after painting, changing a plant's occurrence and creating a new Plants layer (`--plants-edit`). Java WorldPainter exports the same project to identical bytes with `reference/ExportReference.java plants-copy <project> <folder>`.

**Edit → Plants** creates, edits and removes Plants layers: plants with their occurrence and growth range, whether to keep to blocks that support them, and farmland under crops. The same dialog imports and exports `.layer` presets. The `plants_preset_meadow` and `plants_preset_anywhere` tests compare the native presets byte for byte with the files Java writes, read them back, import them with undo, and author, edit and remove a layer. Java reads native presets with `reference/ProjectReference.java check-plants-preset <preset>`.

The Plants fixture uses dirt so that its plants are not mixed with the Grass terrain's own surface plants.

### Terrain surface plants

Like WorldPainter's chunk factory, the exporter places the Grass terrain's flowers, grass, ferns, tall grass and large ferns on land, its seagrass, tall seagrass and kelp under water (Minecraft 1.13 and later), the Beaches terrain's seagrass and kelp under water, and sugar cane on Grass and Beaches columns at the water's edge. It uses the same noise seeds, per-column random numbers and plant growth as Java. `src/surface_objects.cpp` holds these rules. The Beaches terrain now uses Java's mix of clay, sand, gravel and grass and its beach biome. Java's post processor runs on every export: covered grass, mycelium and dirt paths become dirt, covered nylium becomes netherrack, the `snowy` property follows the block above, snow on ice, snow or air and floating fire are removed, unsupported plants are cleared, and water and lava above very insubstantial blocks (such as snow blocks) fall down. Minecraft 1.12 and McRegion exports turn uncontained still water and lava into flowing blocks like Java's fluids pass, and Minecraft 1.15 and later store the uncontained fluids as liquid ticks.

The `surface_objects_1_21_11` and `surface_objects_1_12` tests export `tests/fixtures/surface-objects-*.world` (Grass land with ponds and canals, deep and shallow water, Beaches, and lava-flooded Grass) and compare the region file with the digest of Java's output. Kelp draws its top age from Java's shared plant random generator, so it only matches when both exporters seed it the same way. Generate the Java side with Java 17, whose `HashMap` copies give the key order of the existing fixtures' fluid ticks:

```sh
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledSurface "$ref/surface"
build/worldpainter_checks --export-region "$ref/surface/Controlled Flat.world" 12111 "$ref/surface-native" \
  "$ref/surface/Controlled Flat/region/r.0.0.mca"
```

Use `controlledSurface12` and `112` for Minecraft 1.12. Ceiling dimensions do not get surface plants yet.

### Built-in terrains

The palette has every built-in terrain of WorldPainter 2.27.1, 66 in all, with Java's names, default biomes and blocks (`src/data/terrains.inc`, generated by `reference/TerrainsReference.java`). The noise-based terrains (Rock, Snow on Rock, Netherlike, Resources, Mesa, Bare Beaches and Dirt Path) use Java's noise seeds and thresholds, and any of them can be the subsurface material. Desert and Red Desert grow cacti, dead shrubs and sugar cane, Mesa grows dead shrubs, Netherlike burns in patches and Snow on Rock is covered in snow. Automatic biomes use each terrain's default biome, including the new mushroom fields biome. Native projects that use the added terrains or biome are saved as format version 26.

The `terrains_1_21_11`, `terrains_1_17`, `terrains_1_15` and `terrains_1_12` tests export `tests/fixtures/terrains-*.world` (every terrain in 16 by 16 patches with dry and submerged strips, frost on some patches and a Rock subsurface; the older formats leave out the terrains added for Minecraft 1.16 and later) and compare the region file with Java's. Generate the Java side with Java 17:

```sh
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ExportReference.java controlledTerrains "$ref/terrains"
build/worldpainter_checks --export-region "$ref/terrains/Controlled Flat.world" 12111 "$ref/terrains-native" \
  "$ref/terrains/Controlled Flat/region/r.0.0.mca"
```

Use `controlledTerrains17`, `controlledTerrains15` or `controlledTerrains12` with `117`, `115` or `112` for the older formats. `terrains_roundtrip` checks that the project imports without conversion and keeps every terrain through `.wpnative` and a natively written `.world`; Java reads that file back with `reference/ProjectReference.java check-terrains <fixture> <native.world>`.

The `combined_layer_preset` test exports the outer Combined Layer as a `.layer` preset and compares it byte for byte with the file Java WorldPainter writes. The preset carries its nested Combined Layer, Ground Cover, Underground Pockets and custom terrain. The test then imports it into a new project and checks undo. Java reads the native preset with `reference/ProjectReference.java check-combined-preset <preset> <fixture>`.

The `combined_layer_authoring` test creates and edits nested Combined Layers, including a custom terrain, and checks all resulting Minecraft save files against Java WorldPainter.

### Tree layers

The built-in Deciduous, Pine, Swamp and Jungle layers (DeciduousForest, PineForest, SwampLand and Jungle) are intensity layers from 0 to 15. They import from Java projects without conversion, save to `.wpnative` (format 28) and to Java `.world` files, paint with the Layer brush, fill and selection copies, appear in MCP by name (the old name "Trees" selects Deciduous), and choose the automatic biome like `Dimension.getAutoBiome`. **Edit → Tree layers** edits each layer's TreeLayerSettings (minimum intensity, tree chance, water depth, intensity cap and mushrooms); new and edited Java projects keep them. Projects saved before format 28 load the old native Trees layer as Deciduous at intensity 8.

`src/trees.cpp` ports `TreesExporter`, `SwampLandExporter` and the tree types (oak, birch, pine, swamp, jungle and bush trees, mushrooms, vines, cocoa and lily pads) with Java's seeds and block property order; `reference/TreesReference.java` dumps the blocks. The `trees_export_1_21_11` and `trees_export_1_12` tests compare the regions of `tests/fixtures/trees-*.world` (from `ExportReference.java controlledTrees` and `controlledTrees12`) with Java's digests; the bench map also contains every tree layer, so `bench_parity` and `bench_parity_full` cover them with caves, lighting and leaf distances. `tree_settings` round-trips paint and settings through native, new Java and edited Java projects; `ProjectReference.java check-tree-settings <world> [x z ...]` prints what Java reads. Like Java, leaves become persistent only when the export skips leaf distances.

### Custom annotation layers

**Edit → Custom annotations** creates and edits CustomAnnotationLayer layers: one-bit notes with a name, description and colour that never export. They import from and save to Java projects (including new ones) and `.wpnative`, and paint like any custom layer. The `custom_annotations` test uses `tests/fixtures/custom-annotations.world` (`ProjectReference.java custom-annotations`); `check-custom-annotations` prints what Java reads back.

### Pencil and Spray Paint

Painting materials, biomes, one-bit layers and annotations follows WorldPainter's Spray Paint: columns above 95% strength always change, others with a chance equal to their strength, drawn from a random generator in Java's order. **Pencil** in the brush panel (or `pencil` in MCP `terrain_stamp`) switches to the Pencil: columns change where the full brush strength exceeds 75%, radius 0 paints single columns, and dragging (or `toX`/`toZ` in MCP) draws straight lines with `DimensionPainter.drawLine`. `terrain_parity` compares both against `pencil-spray.bin` from `BrushReference.java`, with Java's `Math.random()` seeded like `Document::setPaintSeed`.

### Rotate and shift

**Edit → Rotate dimension** and **Shift dimension** apply WorldPainter's coordinate transforms to every column, layer and the spawn point; shifts move whole tiles like Java. `worldpainter_checks --transform` saves a Java copy that `ProjectReference.java transform` and `compare-tiles` confirm column by column for all three rotations and both shift directions. Overlay images move but do not rotate, as in Java.

**Edit → Scale dimension** ports Dimension.transform with a scaling transform through WorldPainter's ScalingHelper: elevation and continuous layers (Frost, Void, Lava, Resources, caves, tree layers, Read Only, Ground Cover, Plants, Underground Pockets, Custom Objects and Combined Layers) use the same bicubic interpolation, float rounding and clamping; terrain, water, biomes and annotations take the nearest column; chunks with no source columns keep the factory terrain under NotPresent, and the spawn point and overlays scale. `worldpainter_checks --scale <in.world> <out.world> <percent>` saves a Java copy; `ProjectReference.java scale` and `compare-tiles` confirmed it column by column at 200, 150, 50 and 33 percent on `trees-1.21.11.world` and `combined-layers.world`. Like Java, new tiles come from the tile factory wrapped in a scaled TransformingHeightMap, and the dimension keeps that factory: later tiles, the `.wpnative` (format 30) and the Java `.world` copy all use it. Rotating and shifting wrap the factory the same way (CoordinateTransform's rotations and Translation). The `factory_scale_150`, `factory_scale_33` and `factory_rotate_270` tests scale or rotate `factory-maps-source.world`, save a Java copy, add a column of tiles with the saved factory, and compare every column with Java's result (`ProjectReference.java scale`/`transform`, then `extend-west`). Java also extends the native copies identically. The Java copy differs from Java's own file by a few bytes in the wrapper's fields, not in the terrain.

**Edit → Change height** ports World → Change height (ChangeHeightDialog, WorldUtils.resizeWorld and changePlatform). The dialog offers WorldPainter's platforms with their lowest build levels (0 down to -2032 from Minecraft 1.18) and build heights (256 up to 2032 from 1.17), preselected like ChangeHeightDialog.setPlatform, plus the height scale and shift. Every dimension of the project changes in one undoable step: Tile.setMinMaxHeight keeps the absolute elevations, applies the HeightTransform and clamps elevations and water levels to the new limits (the Nether and End stay within 0 and 256). A custom cave or ceiling dimension moves its ceiling with the lowest level; other dimensions take the new build height as ceiling. **Adjust layer heights and Superflat settings** applies ResourcesExporterSettings.setMinMaxHeight (maximum levels at the old top move to the new top, the others are transformed), ResourcesExporterSettings.setPlatform (copper, ancient debris and emerald stop occurring on platforms older than their Minecraft version), the Superflat block renames between the pre-1.13 and later platforms, and resizeDimension's Superflat rule (a lower minimum adds deepslate above the bedrock, a higher one thins the layers from the bottom).

Build limits other than a platform's standard ones are kept per dimension (`World::maxHeight`, `.wpnative` format 34), read from and written to Java projects (Dimension and World2 minHeight and maxheight), and the target platform (World2.platform) is kept in workspaces (format 5) and written into new Java projects; Platform.readResolve finds the platform by its id. Edited Java copies refuse changed build limits or a changed platform: save a new Java project instead. Brushes, fills, pyramids and imports use the dimension's limits. The exporter writes the sections, height maps, spawn and `MapHeight` within them and, like JavaLevel.save, writes `datapacks/worldpainter.zip` with JavaPlatformProvider.createWorldPainterDataPack's dimension type when the Overworld's limits differ from -64 and 320 (`src/data/datapack_templates.inc`, generated by `reference/BuildLimitsReference.java datapack`). Explicit limits export to Minecraft 1.18 and later only; older targets are refused with a message.

`reference/BuildLimitsReference.java` builds `tests/fixtures/limits-base.world` (a 1.21.11 project) and resizes it with Java's WorldUtils.resizeWorld (and changePlatform): `limits-tall` (-128 to 512), `limits-tallx` (-256 to 1024, 150 % plus 40), `limits-short` (0 to 256, 50 % minus 20, retargeted to 1.18) and `limits-legacy` (retargeted to Minecraft 1.2–1.12). The `change_limits_*` tests run the native Change height on the base project and compare every column, the limits, the platform and the resource settings with Java's project, check undo, redo, the workspace round trip, a new Java project (Java's `compare-tiles` also reads those back identically) and, at a build height above 320, that the Raise brush reaches it. `limits_export_*` export the Java-resized projects and match Java's region files byte for byte, and `limits_level_datapack` matches Java's `level.dat` and datapack entries for the -256 to 1024 project.

Explicit build limits also export to the older platforms WorldPainter allows them on: McRegion at any power of two from 32 to 2048 (with JavaLevel's `MapHeight` and the DynamicHeight `maxheight.txt` and HeightMod `Height.txt` files) and Minecraft 1.17 at heights up to 2032 (with `MapHeight` and a pack format 7 WorldPainter datapack); Minecraft 1.2 to 1.16 keep 0 to 256. `limits_export_117` matches Java's region byte for byte for `tests/fixtures/limits-117.world` (0 to 512), `limits_export_mcregion` matches Java chunk for chunk except Java's wall-clock LastUpdate for `limits-mcregion.world` (0 to 256), and `limits_level_117` and `limits_level_mcregion` match Java's `level.dat`, datapack and height files (without their date lines).

**Brush rotation** (the brush panel's Rotation slider, or `rotation` in MCP `terrain_stamp`) rotates the brush shape like WorldPainter's RotatedBrush: quarter turns are exact, other angles resample the 8-bit brush strengths bicubically into the rotated bounds. Java's resampling goes through Java2D's native AffineTransformOp, so arbitrary angles are close to Java's but not proven identical. **View distance** (with the render distance in chunks) and **Walking distance** (5 minutes, 1 day, day and night: 1280, 3328 and 5120 blocks) draw WorldPainter's circles around the pointer.

## World export options

The export dialog has the Overworld's Minecraft generator (Default, Large Biomes or Amplified, from the project's `Dimension.generator`), WorldPainter's game modes (Survival, Creative, Adventure, Hardcore), difficulty, commands, structures, starter chest and world border (centre, size, safe zone, warning distance and time, shrink target and time, damage per block). It starts from the options the project holds and stores the choices back in it, like WorldPainter's World2. Java projects bring their options with them; edited Java copies, new Java projects (**Save as Java WorldPainter project**) and native workspaces (format 3) keep them. MCP's `minecraft_export` uses them too. Data packs listed in a Java project (`World2.dataPacks`) are copied into the save's `datapacks` folder like `JavaWorldExporter.copyDataPacks`, skipping missing files; workspaces, edited Java copies and new Java projects keep the list (an empty list is stored as null, as WorldPainter's export dialog does). The `data_packs` test reads `tests/fixtures/data-packs.world` (`ProjectReference.java data-packs`), exports a copy and checks the edited, cleared and new projects; `ProjectReference.java read-data-packs` reads them back in Java. Hardcore exports as survival with the hardcore flag, a hard and locked difficulty, and no commands, as `JavaWorldExporter` does; the `DifficultyLocked` key takes its place in the level's HashMap, resizing it where Java does (1.17).

- `export_options_LevelFlat*` and `export_options_LevelCustom*` cover the Overworld's other Minecraft generators. A Superflat project (`SuperflatGenerator`) writes its preset like `SuperflatPreset.toMinecraft1_12_2` (McRegion and 1.12: the `3;layers;biome;structures` string), `toMinecraft1_15_2` (1.15) and `toMinecraft1_18_0` (1.17 and later), with the biome names of `src/data/superflat_biomes.inc` (generated from Java). A custom generator (`CustomGenerator`) writes its name and settings tag; jnbt writes that tag under its own name, so the key in the level is the tag's name (here `settings`). Its Java references come from `ExportReference.java objects-copy` on the saved project, because a tag loaded from a project has the order `HashMap.readObject` gives it. Buffet and Customized worlds are refused at export, as WorldPainter refuses them, and so is a custom generator for 1.16 and 1.17 or one without a settings compound from 1.18. `generator_options` checks that edited Java copies and native workspaces keep these settings; the export dialog keeps a project's generator but only switches between Default, Large Biomes and Amplified, and new Java projects support only those three.
- **Dimension export settings** (WorldPainter's per-dimension `JavaExportSettings`, **Edit → Dimension export settings**): what the post processor does with floating sand, gravel, concrete powder (drop, support or leave floating), water and lava (drop or leave floating), whether water and lava get flow updates, sky and block light, leaf distances, persistent leaves and the removal of unsupported plants. They import from Java projects, save in `.wpnative` (format 30), edited Java copies and new Java projects, and Java reads them back (`ProjectReference.java check-export-settings <world>`). The export narrows its own steps by them: lighting runs when it is on and the dimension calculates either light, a channel the dimension skips keeps an unlit chunk's values (and in 1.12 the height map isn't updated), and leaves become persistent when the leaves step is off or the dimension asks for it. Like Java's post processor, grass under sand or gravel that drops onto it stays grass. The `export_settings_<A-E>_<12111|112>` tests export `tests/fixtures/export-settings-*.world` (from `ExportReference.java controlledExportSettings<A-E>[12]`: a floating object of sand, gravel, concrete powder, water, lava, leaves and unsupported plants over land and a lake, with defaults, dropping, supporting, no sky light and no block light) and compare the region with Java's export of the saved project (`objects-copy`, with `lit` for D and E). `export_settings_saves` round-trips the settings through native, edited and new Java projects. Removing floating leaves follows `BlockPropertiesCalculator.finalise`: after the region is lit with its leaves, leaves at distance 7 that are not persistent become air, and only their own sky and block light is recalculated from their neighbours (skylight receivers below them take their light from above again). Object fixups do the same around the object. `export_settings_<F|G>_<12111|112>` cover it with a log and a chain of decaying leaves (`tests/fixtures/objects/leaf-chain.bo2`), lit (F, `objects-copy … litleaves`) and unlit (G, `… leaves`); in 1.12 leaves have no distance, so nothing is removed, as in Java. A removed leaf's light is patched from the light of its own chunk's lighting volume, so two floating leaves on either side of a chunk border may see each other's unpatched light; Java patches them in order.
- `export_options_*` export `tests/fixtures/level/*.world` (from `ExportReference.java controlledLevel*`: adventure or hardcore, easy, cheats on, no structures and a moved, shrinking border; the `Large` and `Amplified` fixtures add the generator) and compare `level.dat` with Java's, uncompressed, for 1.21.11, 1.17, 1.15, 1.12 and McRegion.
- `world_options` edits the options of a Java project and of a new one and checks they survive the Java copy, the new Java project and a native workspace. Java reads both files back with the same values:

```sh
build/worldpainter_checks --world-options tests/fixtures/level/Level.world "$ref/edited.world" "$ref/new.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' reference/ProjectReference.java world-options "$ref/edited.world"
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' reference/ProjectReference.java world-options "$ref/new.world"
```

### Minecraft import parity

`import_map_*` export a fixture to a save (one also drops scattered chunks and a whole tile), import it, and compare a digest of every column with an import that `reference/ProjectReference.java import-map <save> <project.world> <mode>` and `compare-tiles` showed identical to Java's JavaMapImporter: heights, water, terrain, Frost, lava, Void, Read Only, NotPresent and biomes. The checked saves cover 1.21.11, 1.17, 1.15 and 1.12, and all four read-only modes. `worldpainter_checks --import-map <save> <mode> <out.world>` writes the native import as a Java project for that comparison. Biomes WorldPainter does not know import as custom biomes, like Java (see the biome notes above). The Populate layer and the Nether and End imports are covered by their own tests above.

### Native project format versions

`.wpnative` projects carry a format version. Two development branches each wrote their own format 30 and format 32, so the reader tells the layouts apart. Format 30 holds either tile factory transforms (scale, rotate and shift) or the dimension's export settings; format 32 holds either transforms followed by the format 31 block, or the format 31 block followed by custom biomes. The reader peeks at the eight bytes after the Custom Cave/Tunnel block: a transform count from 1 to 4096 followed by a finite scale of at least 1e-6 means transforms. The other layouts start with export float modes (at most 2), or with two flag bytes and a custom biome count followed by biome ids below 256; read as a scale, those are far below 1e-6. Early transform-only format 30 files also stored cells without tree intensities (17 bytes) or without annotations (16 bytes); the reader takes the cell size from the payload header. Format 31 adds the remaining biomes, the Populate layer, the dimension's populate flag and optional export settings. The writer picks the lowest version that holds the data: 30 for transforms alone, 31 for the format 31 block, 32 (the custom biomes layout) for custom biomes without transforms, and 33 for transforms followed by the custom biomes layout. `native_format_versions` writes and reads formats 30 to 33 and loads every older layout, including the shorter cells.

## Biome Studio

`src/biome_studio.{h,cpp}` holds the model and `src/biome_studio_dialog.{h,cpp}` the window. A studio biome is a Combined Layer with palette `Biome Studio` whose components are `<id>.cover` (Ground Cover), `<id>.plants` (Plants), the tree layers `Deciduous`, `Pine`, `Swamp` and `Jungle` (Combined Layers can now hold the forest layers, as in Java), and `<id>.objects` (Custom Objects). The ground is a custom terrain set as the Combined Layer's terrain. Densities are component weights (percent / 100); the object layer keeps its own density and grid. Combined Layer presets now also carry Custom Objects layers.

The `biome_studio` test saves every preset, checks they read back, edits with a single undo, loads objects from files, paints and applies a biome, writes a Java project and `.layer` presets and reads them back. To check that Java reads the files:

```sh
build/worldpainter_checks --studio-checks build/studio tests/fixtures/objects
java -Djava.awt.headless=true -Duser.home="$ref" -cp '/path/to/worldpainter/lib/*' \
  reference/ProjectReference.java check-studio build/studio/studio.world 10 build/studio/forest.layer build/studio/grove.layer
```

`mcp_connections` covers the MCP tools and `desktop_workflows` drives the window offscreen; set `WP_STUDIO_SCREENSHOT=<png>` to capture it.

## Remaining parity work

### Tile factories

Resizing, scaling, rotating and shifting an imported project create new tiles with the project's own HeightMapTileFactory. Every serialisable height map is ported, with Java's separate integer and float dispatch: Constant, Noise, NinePatch, Banded, Mandelbrot, Sum, Difference, Product, Minimising, Maximising, Displacement, Shelving, Slope, Bicubic and Transforming (BitmapHeightMap cannot be saved in a `.world`, since its image is not serialisable). Both SimpleTheme and FancyTheme apply: the fancy theme's temperature, humidity and forest maps, slope terrains, beaches, deserts, tree layers, Frost and its Mountain Snow Ground Cover. Java's RiverGenerator is unused in WorldPainter 2.27.1 (only referenced in commented-out code), so there is nothing to port for rivers.

- `factory_resize_maps` extends a project whose factory combines every height map type, and the `.world` matches Java's byte for byte; `factory_resize_maps_columns` also compares the columns.
- `factory_resize_fancy` extends a `TileFactoryFactory.createFancyTileFactory` project and matches Java column by column, including tree layers, Frost and the snow paint. The `.world` bytes differ because the native copy lists the Mountain Snow layer among the dimension's custom layers, where Java leaves it only in the theme.
- Fixtures: `java reference/ProjectReference.java factory-resize maps|fancy <source.world> <java.world>`.
- HotSpot's `Math.sin` is not always correctly rounded (`sin(-3π/2)` is exactly 1.0), which picks AffineTransform's exact quadrant path; the port pins Java's values for the three rotations WorldPainter uses.

Full exports of the benchmark maps (caves, resources, lighting and leaf distances, with objects crossing region borders) match Java byte for byte in 1.21.11 and 1.12; see `bench/README.md`. Light recalculated by object fixups follows MC118AnvilChunk, MC115AnvilChunk and MC12AnvilChunk; McRegion fixups do not recalculate light. custom object layers, and plant layers. The native editor uses a fixed random seed for feathered layers because the Java application's random state is external to the saved project. Historical Java projects can add dimensions after conversion to a modern `.world` in Java WorldPainter. Native Snow cover and Sand cover layers still require `.wpnative`. Cave floor export and secondary layer interactions on ceilings remain incomplete. Master export supports a combined 4096-block extent per axis and uses edge elevations when it cannot reconstruct a project's tile factory. Other gaps include merging into saves older than 1.18 and lighting after a merge, additional brush and paint modes, WorldPainter scripting and plugin migration, and native coverage for the full import and export settings. For 1.21.11 or 26.1, select **Use WorldPainter terrain-only encoding** in the export dialog to use the tested Minecraft codec. The other targets always use that codec.

### Custom Cave/Tunnel layers

**Edit → Custom Caves and Tunnels** (also **Caves and Tunnels…** in the layer panel) creates and edits WorldPainter's Custom Cave/Tunnel layers (TunnelLayer in cave mode): the floor and roof shape (fixed height, constant depth, inverted depth, or for the roof a fixed height above the floor) with their limits and noise variation, the edge width that rounds the walls, floor, wall and roof materials from the project's custom terrain, flooding with water or lava up to a level, removing water above the cave, the fill (cave air, air, light blocks or a custom terrain) and the cave biome. Imported Java projects keep their layers, including Plants, Ground Cover and Custom Objects layers applied on the floor. The **Layer** brush, fills, brush filters, the map overlay and MCP (`world_info` lists them, `terrain_stamp` takes a `layerId`) paint them, with undo. Native projects (format 29) keep them; Java copies save the paint of layers read from Java and refuse changed definitions; **Save as Java WorldPainter project** writes them; `.layer` presets import and export, from the Java form of a layer read from Java or from the native settings.

Export follows `TunnelLayerExporter` and `AbstractTunnelLayerExporter` in the CARVE stage between Chasms and Caves: `TunnelLayerHelper` floor and roof levels with their `NoiseHeightMap` offsets, ledges from `Dimension.getDistancesToEdge`, the wall material on the four neighbouring columns, flooding, the bottom block at the minimum height, the tunnel biome in 3D biome formats, and in the ADD_FEATURES stage floor layers: Ground Cover through `GroundCoverLayerExporter.apply` and Plants through `PlantLayerExporter.apply` with their intensity noise and level range, rendered against the tunnel floor (`TunnelFloorDimension`).

Tests:

- `tunnels_export_1_21_11` and `tunnels_export_1_12` export `tests/fixtures/tunnels-12111.world` and `tunnels-112.world` (three layers covering every floor and roof mode except floor dimensions, noise, ledges, all four materials, water and lava flooding, removed water, the four fill modes, a tunnel biome and a Plants floor layer, across a tile border) and compare the region with the digest of Java's export. The 1.21.11 run also paints, undoes and redoes, saves and rereads `.wpnative` and Java copies, edits a layer, and compares a preset written from the Java form and one written from the native settings with `tests/fixtures/tunnel-cave.layer` byte for byte.
- `tunnels_objects_export_1_21_11` and `tunnels_objects_export_1_12` add a Custom Objects layer (two bo2 objects with random rotation, mirroring, height variation and spawning in water) to the cave floor. Objects are placed like `Bo2LayerExporter.apply`, measuring terrain against the tunnel floor (`TunnelFloorDimension`), and objects that extend past the region become fixups that keep those floor heights. The fixtures come from `TunnelsReference.java objects-world`.
- `tunnels_roof_export_1_21_11` and `tunnels_roof_export_1_12` add roof layers to that cave: a slab Ground Cover with noise variation, the fungi Plants layer and the Custom Objects layer. They are applied upside down through an inverted view of the world (`InvertedWorld`: heights mirrored around `maxHeight + minHeight - 1` and blocks flipped by `Material.invert`, so bottom slabs become top slabs), measured against `TunnelRoofDimension`. Like Java, object fixups of roof layers are dropped. The fixtures come from `TunnelsReference.java roof-world`.
- `tunnels_floating_export_1_21_11` and `tunnels_floating_export_1_12` export two Floating Dimension layers (rounded and sheer island edges, a bottom at a depth below the island with noise and at a fixed height) built from their own floating dimensions, which import with the project. The islands follow `FloatingLayerExporter.render`: the floating dimension's subsurface and top layer from the layer's bottom level up, with the surface objects of its terrain (flowers and grass on Grass). Terrain.STONE_MIX shares one random generator across dimensions in Java and reseeds it whenever another dimension uses it, so the native exporter shares that state too. The fixtures come from `TunnelsReference.java floating-world`.
- `tunnels_cavefloor_export_1_21_11` and `tunnels_cavefloor_export_1_12` export a cave whose floor comes from a cave floor dimension (`TunnelLayerExporter.carve` with a floor dimension): the floor height, the flooding (water level and lava) and the 3D cave biome (explicit or automatic) come from that dimension column by column, and its top layer is laid where the carved cave leaves solid blocks. Like Java's `MC118AnvilChunk`, a section that has held two biomes keeps its biome data even when one biome remains. The fixtures come from `TunnelsReference.java cavefloor-world`.
- `ceiling_features_export_1_21_11` and `ceiling_features_export_1_12` export a ceiling dimension with a Plants layer and a Custom Objects layer. Like Java's second pass for ceilings, the ceiling's Plants, tree and Custom Objects layers run after the surface's through an inverted view of the world (heights mirrored around the ceiling height, blocks flipped), measured against the ceiling's own heights, and their object fixups are dropped. Caves, Custom Cave/Tunnel layers and Frost on a ceiling are refused with a message. The fixtures come from `TunnelsReference.java ceiling-world`.
- `floating_layers_export_*` and `cavefloor_layers_export_*` paint Plants, Custom Objects, a Deciduous forest and Frost on the floating and cave floor dimensions (`TunnelsReference.java floating-world|cavefloor-world <12111|112> <out.world> layers`). Like `AbstractTunnelLayerExporter.addFeatures`, those second pass layers run in the tunnel layer's place in the ADD_FEATURES stage, measured against the floor dimension, including the columns outside the cave or island (Java's exporters ignore its NotPresentBlock marks there). Objects that cross the region border become fixups that, as in Java, recheck against the exported dimension.
- `floating_biomes_export_1_21_11` and `floating_biomes_export_1_12` (`TunnelsReference.java floating-world <12111|112> <out.world> biomes`) apply island biomes above and below ground and give the fixed-height island a linear bottom edge. The biomes follow `FloatingLayerExporter.applyBiomes`, including its use of the chunk coordinates as world coordinates: the height, top layer depth and biome come from the floating dimension near the origin, while the quarts written are the column's own. They are written from Minecraft 1.15 (3D biomes). A fixed bottom height slopes up to the highest floor height of the layer's edge pixels within the wall depth (`Dimension.getEdgeHeights`).
- `floating_beyond_export_1_21_11` and `floating_beyond_export_1_12` (`TunnelsReference.java floating-world <12111|112> <out.world> beyond`) paint a Floating Dimension layer on a tile its floating dimension does not have. Like `TunnelLayer.updateFloorDimensionTiles`, which Java runs before exporting, the exporter creates the missing floor dimension tiles with that dimension's tile factory (the project's Java factory, or the native factory settings), and refuses with a message when it cannot reproduce the factory.
- `floating_cover_export_1_21_11` and `floating_cover_export_1_12` (`TunnelsReference.java floating-world <12111|112> <out.world> cover`) paint Ground Cover on both floating dimensions. Like `FloatingLayerExporter.render`, the floating dimension's first pass layers then cover the whole chunk, measured against the floating dimension's heights, where a solid block stands at that height.
- `cavefloor_cover_export_1_21_11` and `cavefloor_cover_export_1_12` (`TunnelsReference.java cavefloor-world <12111|112> <out.world> cover`) paint Ground Cover on a cave floor dimension. Like `TunnelLayerExporter.carve`, it renders over each chunk of the tunnel's tiles after the floor's top layer, measured against the floor dimension's heights, including inside the rock outside the cave.
- WorldPainter itself does not support Caves, Caverns, Chasms, Resources, Custom Cave/Tunnel layers and Underground Pockets on floor dimensions (`TunnelLayer.isLayerTypeSupportedForCaveFloorDimension`) and fails on Combined Layers there, so the exporter refuses those with a message.
- `ceiling_floors_export_1_21_11` and `ceiling_floors_export_1_12` (`TunnelsReference.java ceiling-floors-world <12111|112> <out.world>`) put a Custom Cave/Tunnel layer with a cave floor dimension and a Floating Dimension layer on a ceiling, with floor dimensions anchored to the ceiling and Plants, Custom Objects, a forest and Frost on those floors. The islands render in the ceiling's first pass, in the ceiling's own frame, before it is merged upside down; the cave and both floors' second pass layers run in the ceiling's inverted carve pass.
- `ceiling_biomes_export_1_21_11` and `ceiling_biomes_export_1_12` (`ceiling-floors-world <12111|112> <out.world> biomes`) turn on island biomes above and below ground on the ceiling's Floating Dimension layer. `AbstractWorldExporter.mergeCeilingChunk` copies the ceiling chunk's blocks, light, block entities and entities but not its biomes, so the region is identical to the one without biomes; the native merge likewise drops the ceiling's biomes.
- `ceiling_caves_export_1_21_11` and `ceiling_caves_export_1_12` export a thick ceiling with Caves, Caverns, Chasms, a Custom Cave/Tunnel layer and Frost (`TunnelsReference.java ceiling-caves-world`). Caverns and Chasms are carved with the ceiling's terrain; the ceiling's carve stage (Caves and their decorations, Custom Cave/Tunnel layers, cavern and chasm decorations) then runs on an inverted copy of the region (InvertedWorld: height `maxZ - y`, blocks flipped, 3D biome quarts mapped the way InvertedChunk maps them), after the surface's second pass. Frost runs after the ceiling's other layers through the inverted view. Caverns, Chasms and Caves measure the cave roof against the top layer depth only (`Dimension.getTopLayerDepth`), without the steep terrain cover; this also applies to surfaces that cover steep terrain.
- The fixtures come from `reference/TunnelsReference.java world <12111|112> <out.world>`; `export <in.world> <folder>` exports a project with caves on and lighting, leaves and resources off (run Java with `-Dorg.pepsoft.worldpainter.threads=1`); `preset` and `check-preset` write and read `.layer` presets.

Not covered: floor and roof layers other than Plants, Ground Cover and Custom Objects (refused too), new Java projects with a Custom Objects floor layer, stalactites and stalagmites (Java's exporter does not use them either), and Java copies of changed definitions. New Java projects write a material shared by several layers once and reference it afterwards, like Java's shared MixedMaterial instances.

### Custom Objects layers

**Edit → Custom Objects** creates and edits Custom Objects layers (WorldPainter's Bo2Layer): spacing, grid, random displacement, and objects loaded from `.bo2`, `.bo3`, `.schematic` (MCEdit), `.schem` (Sponge versions 1 to 3) and `.nbt` (Minecraft structure) files, with each object's attributes (frequency, offset, height mode and variation, rotation and mirroring, collision and underground modes, leaf decay, spawn rules, foundation extension, block connection and waterlogging). Imported Java projects keep their layers and the objects stored in them. The **Layer** brush, fills, brush filters, selection copies, Combined Layer components and MCP `terrain_stamp` with a `layerId` paint them with intensities 0 to 15. `.wpnative` saves keep the layers. Java `.world` copies and new Java projects save them too: changed, added and removed layers, with objects from bo2 files rebuilt like `Bo2Object.load` and objects read from Java kept in their Java form (with any changed name or attributes written over it). Objects loaded natively from bo3, schematic, schem or structure files can't be written to a Java project yet. `.layer` presets import, and layers read from Java export as presets. `objects_new_project`, `object_files_new_project` and `object_entities_new_project` write imported projects as new Java projects (Java's export of each gives the fixture's digest), and `objects_edited_definitions` changes a layer's settings and an object's attributes, adds a bo2 layer, saves a Java copy and exports it (Java's export of the copy gives the same digest).

Export follows `Bo2LayerExporter`: per-chunk seeds, density, grid and displacement, the weighted object pick, placement on land, under or on water and lava, random mirroring and rotation (with block orientation through Material.rotate and Material.mirror, and only the schemes a legacy format can store for 1.12), `isRoom` collision checks, `renderObject` with replace-with-air and leaf decay, block entities with WorldPainter's key order, and the parts of the post processor that apply to objects. Two Java quirks are reproduced: the connecting-block check compares block names by reference, so it never matches a material first created while reading a project against one WorldPainter created itself (`src/data/preexisting_materials.inc`, from `reference/MaterialsReference.java`), and legacy materials resolve like `Material.get`.

Tests (`object_checks`):

- `objects_export_*` and `object_files_export_*` export `tests/fixtures/objects-*.world` and `object-files-*.world` and compare the region with the digest of Java's export of the same project loaded from disk (`ExportReference.java objects-copy`). The fixtures come from `ExportReference.java controlledObjects`, `controlledObjects12`, `controlledObjectFiles` and `controlledObjectFiles12`; the object files from `reference/ObjectsReference.java`.
- `objects_loaded_*` and `object_files_loaded_*` replace the stored objects by the same files loaded natively and compare with Java's export of its freshly loaded objects.
- `object_files_load*` compare natively loaded files with the objects Java stored.
- `objects_native_edit` paints, erases, undoes and filters a layer, saves `.wpnative` and a Java copy, and exports; Java's export of the native-edited copy has the same digest.
- `objects_preset_forest` compares a preset byte for byte with Java's; `objects_preset_structures` checks the round trip (Java shares one string differently in that preset, so its bytes differ while Java reads it).

- `object_entities_export_*` and `object_entities_loaded_*` cover entities in objects: an MCEdit schematic (`menagerie.schematic`: an armour stand, an item frame and a painting, placed with random rotation and mirroring) and a Minecraft structure (`camp.nbt`, never rotated, 1.13 and later), from `reference/ObjectsReference.java <folder> entities` and `ExportReference.java controlledObjectEntities` and `controlledObjectEntities12`. Placement follows `WPObjectExporter.renderObject`: the relative position, the height check, a new UUID per entity (`setUUID`, which also changes the object's own map when it is not rotated or mirrored), then a clone with its `Pos` (and `TileX`/`TileY`/`TileZ`) set; rotated and mirrored objects use `Entity.rotate` and `Entity.mirror`. Minecraft 1.18 and later store them in `entities/` region files (MC118AnvilChunk's ENTITIES data), older formats in the chunk's `Entities` list. Java draws the UUIDs from `UUID.randomUUID`; the reference pins its generator to a `java.util.Random` (`ExportReference.pinUuids`) and the native exporter uses the same one through `ExportSettings::entityUuidSeed`. Without a seed the native UUIDs are random. The region and entities files match Java byte for byte in 1.21.11 and 1.12.
- `object_tiles_export_*` and `object_tiles_loaded_*` cover bo3 `Block` lines that name an NBT file next to the object (`Bo3Object.loadTileEntity`): a chest with items. The fixtures come from `ExportReference.java controlledObjectRandom` and `controlledObjectRandom12` (objects `cache.bo3` and `shrine.bo3`, NBT file `loot.nbt`).
- `object_random_bo3` covers bo3 `RandomBlock` lines natively. WorldPainter 2.27.1 cannot load a bo3 file that has one: `Bo3BlockSpec` passes a null material to `Bo2BlockSpec`, which throws. The native loader keeps the alternatives and draws like `Bo3BlockSpec.getMaterial`: on every read, each alternative in order with its chance, the last one when none is picked, from one shared generator (`ExportSettings::objectSeed` seeds it; `objects-copy` seeds Java's the same way). Like `Bo3BlockSpec.getTileEntities`, every alternative's tile entity is placed whichever block is picked. Saving such an object to a Java project is not possible.

Not covered: Java `.world` or preset output for layers created natively.


Natively loaded bo3 objects without block entity files or RandomBlock lines are written to `.layer` presets and new Java projects as Bo3Object graphs (schema prototype `bo3Object` from `shrine.bo3`). Like `Bo3Object.load`, `BlockCheck` lines count as blocks. `objects_preset_native_bo3` reads the preset back natively; `ProjectReference.java compare-object-preset <preset> tests/fixtures/objects` checks every object against Java's own load of the file after a Java save and reload (deserialized materials resolve to their canonical legacy form in Java too). Natively loaded MCEdit schematics, Sponge schems (versions 1 to 3) and structure (`.nbt`) files, and bo3 blocks with block entity files, are written too: `Schematic` keeps the whole root as its tag plus its arrays, sizes and offsets; `Schem` keeps its root without the palette, block data and entity tags, a `Material[]` palette and an `int[]` of indexes; `Structure` keeps its root without palette, blocks and entities, a `HashMap<Point3i, Material>` of blocks and Guava `ImmutableList`s of entities and block entities; a bo3 block's `tileEntity` holds its block entity. Every NBT tag becomes its `org.jnbt` class (a `ListTag` keeps its element class), and entities and block entities become the `Entity`, `Painting`, `Villager`, `Player`, `TileEntity`, `Chest` or `Sign` class `Entity.fromNBT` and `TileEntity.fromNBT` pick (schema prototypes `schematicObject`, `schemObject`, `structureObject`, `bo3TileObject`, `nbtTags` and `nbtItemKinds`, from the test object files). Materials with several properties now use Guava's `ImmutableMap` form; the single-property `ImmutableBiMap` form made Java refuse materials with two equal property values. `objects_preset_native_files` writes a preset and a new Java project with one object of each kind and reads both back; `ProjectReference.java compare-object-preset` on the preset and on the project (which also checks the paint) finds all eight objects identical to Java's own load of each file. bo3 files with `RandomBlock` lines stay refused: `Bo3BlockSpec.RandomBlock` is not Serializable, so WorldPainter can't save them either.