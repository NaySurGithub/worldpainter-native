# WorldPainter Native

**A faster, modern C++ rewrite of [WorldPainter](https://www.worldpainter.net), the map editor for Minecraft Java Edition.**

Paint terrain, then export a playable Minecraft world. No Java runtime is needed.

- **Same worlds as the original.** The 53 export test cases produce Minecraft saves identical to WorldPainter 2.27.1, byte for byte.
- **Opens your existing projects.** Read and write WorldPainter `.world` files, `.terrain` presets and `.layer` presets, including Combined Layers.
- **A cleaner editor.** A dark Qt 6 interface with a live 3D preview, pressure brushes and one-step undo.
- **AI-ready with MCP.** Connect to any MCP server, or let Claude and other MCP hosts paint and export worlds.

![The editor](docs/images/editor.png)

## Quick start

macOS with Homebrew:

```sh
brew install qtbase libtiff cmake ninja
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix qtbase)"
cmake --build build
open build/WorldPainterNative.app
```

On Linux or Windows, use the same commands and point `CMAKE_PREFIX_PATH` at your Qt installation. You need a C++20 compiler, Qt 6.5 or later, zlib, and libtiff 4.5 or later. Only macOS arm64 has been tested.

Run the tests with `ctest --test-dir build --output-on-failure`.

## What you can do

| | |
|---|---|
| 🏔️ **Sculpt** | Raise, lower, smooth and flatten terrain, carve rivers, and rotate or shift a dimension |
| 🎨 **Paint** | Spray Paint or Pencil: materials, biomes, custom terrain mixes, Ground Cover, Plants, Underground Pockets, Combined Layers, annotations and custom annotation layers |
| 🌲 **Forests** | WorldPainter's Deciduous, Pine, Swamp and Jungle tree layers, with their settings |
| 🕳️ **Underground** | Caverns, chasms, caves, ores, lush and dripstone caves, custom caves and tunnels, and floating islands |
| ✂️ **Select** | Copy areas with edge blending and fill connected regions |
| 🖼️ **Reference images** | Trace over imported images |
| 🌍 **Export** | Overworld, Nether and End, in nine Minecraft formats from McRegion to 1.21 |
| 📥 **Import** | Existing Minecraft saves and height maps |
| 🔀 **Merge** | Your edits into an existing save, from Beta to 1.21, with every option of WorldPainter's Merge dialog |
| 🧪 **Biome Studio** | Make your own biomes in one window: ground blocks, cover, plants, trees and your builds, with a live preview |
| 🏛️ **Place objects** | Stamp a schematic, schem, nbt, bo2 or bo3 build by hand: a ghost follows the pointer, R turns it, M mirrors it, the wheel raises it |

## Beyond the original

These are not in Java WorldPainter:

- **Place builds by hand.** **Edit → Place object…** (O). Each click is one undoable edit; placed builds export block for block where you put them, even across region borders. They live in `.wpnative` projects (a Java `.world` copy cannot hold them, and the app says so before saving one).
- **One block picker everywhere.** Every place you choose a block opens the same searchable list of all Minecraft blocks with their colours. Type a few letters, press Enter.
- **History panel.** **View → History panel** (Ctrl+Shift+H) lists every edit; click one to go back or forward to it.
- **Crash recovery.** Unsaved work is copied aside every 90 seconds; after a crash the app offers to recover it.
- **Welcome screen** with your recent projects, and **?** for a list of every keyboard shortcut.
- **Whole maps from a sentence over MCP.** `generate_terrain` turns "a small snowy mountain range with pine forests and beaches, seed 7" into terrain painted with Biome Studio biomes by height, slope and water; `paint_biome_rules` does the same on an existing map.

![The welcome screen](docs/images/welcome.png)

## Biome Studio

**Edit → Biome Studio…** (or the **Biome Studio…** button in the layer panel) puts everything a custom biome needs in one window.

![The Biome Studio](docs/images/biome-studio.png)

- **Start from a preset** (forest, pine taiga, desert, beach, snowy mountain, swamp, jungle, mesa, mushroom island, flower meadow), or from scratch.
- **Ground and cover:** pick blocks from a searchable list with their map colours and give each a share.
- **Plants and trees:** choose plants with their shares and how dense they grow, and how dense each of WorldPainter's forests is.
- **Your builds:** drop `.schematic`, `.schem`, `.nbt`, `.bo2` or `.bo3` files into the window. Drag the 3D preview to turn a build, and set its chance, placement (land, under water, on the water), random turning and mirroring.
- **Live preview:** a patch of the biome redraws as you change it.
- **Paint it right away:** a saved biome appears in the Layer brush like any layer. Saving is one undoable step.
- **Share it:** export a biome as a `.layer` file and import it in another project. Java WorldPainter imports the same file.

A biome is saved as a standard WorldPainter Combined Layer made of a custom terrain, a Ground Cover, a Plants layer, the forest layers and a Custom Objects layer, so Java WorldPainter opens, edits and exports it. AI hosts can do all of this over MCP with `studio_presets`, `studio_list`, `studio_save` (a JSON description) and `studio_remove`.

## Use it with AI (MCP)

Let an MCP host such as Claude edit a project:

```json
{
  "mcpServers": {
    "worldpainter": {
      "command": "/path/to/WorldPainterNative.app/Contents/MacOS/WorldPainterNative",
      "args": ["--mcp", "--project", "/path/to/map.world", "--export", "/path/to/output-save"]
    }
  }
}
```

The host can then inspect the map, paint with brushes, use undo and redo, save the project, and export to Minecraft. It can also generate a whole map from a description (`generate_terrain`, `paint_biome_rules`) and place builds (`object_place`, `object_list`, `object_remove`). To connect to other MCP servers from inside the editor, click **MCP** in the header.

## Performance

Measured against WorldPainter 2.27.1 on the same `.world` files, both exporting to Minecraft 1.21.11 with caves, resources,
lighting and leaf distances. Hardware: Apple M4 (Mac16,12, 10 cores, 16 GB). Java runs on OpenJDK 17 with its default heap
and its default thread count (10 threads for the large map, 1 for the small one, which is a single region). Times are
medians of 3 runs and exclude process start.

| | Native | Java 2.27.1 | |
|---|---|---|---|
| Export, 512 × 512 map | 2.1 s | 11.7 s | 5.7× faster |
| Export, 2048 × 2048 map | 26.5 s | 62.6 s | 2.4× faster |
| Peak memory, 2048 × 2048 export | 1.65 GB | 3.89 GB | 2.4× less |
| Open the 2048 × 2048 `.world` | 0.065 s | 0.113 s | 1.7× faster |
| Save it as `.world` | 0.08 s | 1.30 s | 16× faster |
| Launch to first window | about 0.5 s | about 1.0 s (splash) | |

The maps are built by [bench/](bench/README.md): hills with six terrains, water, caves, a Plants layer and a Custom Objects
layer. Caveats:

- **Byte identity:** with caves, resources, lighting and leaf distances, both maps export byte for byte the same as Java run on
  one thread. `bench_parity_full` checks the small map on every test run; the large map was compared by hand. Without
  those steps, `bench_parity` checks the same. Two more maps cross region borders with Frost and objects, in 1.21.11 and 1.12
  (`bench_parity_frost`, `bench_parity_frost_1_12`).
- Java on several threads shares random generators between regions in an unpredictable order, so its own output changes from
  run to run; the native exporter always produces the single-threaded Java result.
- Saving a `.world` patches the original file instead of writing the whole world again, which favours the native side.
- Launch times are approximate and were not measured again: Java shows a splash screen first, and the native time is to its
  main window.
- Runs of the large export vary by a few seconds (25 to 33 s natively, 54 to 64 s for Java).

## Status

This is a work in progress. These features are not ported yet:

- bo3 objects with `RandomBlock` lines save only in `.wpnative` (WorldPainter itself can't save them in a Java project)
- floor and roof layers of Custom Cave/Tunnel layers other than Plants, Ground Cover and Custom Objects
- build limits other than the standard ones for Minecraft 1.17 and earlier exports (Java allows 1.17 heights up to 2032 and McRegion heights from 32 to 2048)
- Java scripts and plugins

[docs/REFERENCE.md](docs/REFERENCE.md) has every feature in detail and how the byte-for-byte checks against Java WorldPainter work.

## License

GPL-3.0, like the original WorldPainter by pepsoft.org. See [LICENSE](LICENSE).
