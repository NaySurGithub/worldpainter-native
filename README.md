# WorldPainter Native

**A fast, modern C++ rewrite of [WorldPainter](https://www.worldpainter.net), the map editor for Minecraft Java Edition.**

Paint terrain, then export a playable Minecraft world. No Java runtime is needed.

- **Same worlds as the original.** The 53 export test cases produce Minecraft saves identical to WorldPainter 2.27.1, byte for byte.
- **Opens your existing projects.** Read and write WorldPainter `.world` files, `.terrain` presets and `.layer` presets, including Combined Layers.
- **A cleaner editor.** A dark Qt 6 interface with a live 3D preview, pressure brushes and one-step undo.
- **AI-ready with MCP.** Connect to any MCP server, or let Claude and other MCP hosts paint and export worlds.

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
| 🏔️ **Sculpt** | Raise, lower, smooth and flatten terrain, and carve rivers |
| 🎨 **Paint** | Materials, biomes, custom terrain mixes, Ground Cover, Plants, Underground Pockets, Combined Layers, annotations |
| 🕳️ **Underground** | Caverns, chasms, caves, ores, lush and dripstone caves |
| ✂️ **Select** | Copy areas with edge blending and fill connected regions |
| 🖼️ **Reference images** | Trace over imported images |
| 🌍 **Export** | Overworld, Nether and End, in nine Minecraft formats from McRegion to 1.21 |
| 📥 **Import** | Existing Minecraft saves and height maps |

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

The host can then inspect the map, paint with brushes, use undo and redo, save the project, and export to Minecraft. To connect to other MCP servers from inside the editor, click **MCP** in the header.

## Status

This is a work in progress. These features are not ported yet:

- creating and editing Custom Objects layers is saved in `.wpnative`; Java `.world` copies keep only the paint of Custom Objects layers that came from Java
- random flowers and tall grass on the Grass terrain at export
- Java scripts and plugins

[docs/REFERENCE.md](docs/REFERENCE.md) has every feature in detail and how the byte-for-byte checks against Java WorldPainter work.

## License

GPL-3.0, like the original WorldPainter by pepsoft.org. See [LICENSE](LICENSE).
