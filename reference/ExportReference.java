import java.awt.Color;
import java.awt.Point;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileInputStream;
import java.io.ObjectOutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Date;
import java.util.Map;
import java.util.UUID;
import java.util.Set;
import java.util.List;
import java.util.zip.GZIPInputStream;
import java.util.zip.GZIPOutputStream;
import java.nio.ByteBuffer;
import java.io.RandomAccessFile;
import org.pepsoft.minecraft.JavaLevel;
import org.pepsoft.minecraft.Material;
import org.pepsoft.minecraft.MC118AnvilChunk;
import org.pepsoft.minecraft.RegionFile;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.MixedMaterial;
import org.pepsoft.worldpainter.NoiseSettings;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.WPContext;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.JavaWorldExporter;
import org.pepsoft.worldpainter.exporting.WorldExportSettings;
import org.pepsoft.worldpainter.layers.Resources;
import org.pepsoft.worldpainter.layers.Annotations;
import org.pepsoft.worldpainter.layers.Caverns;
import org.pepsoft.worldpainter.layers.Caves;
import org.pepsoft.worldpainter.layers.Chasms;
import org.pepsoft.worldpainter.layers.CombinedLayer;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.layers.PineForest;
import org.pepsoft.worldpainter.layers.DeciduousForest;
import org.pepsoft.worldpainter.layers.FloodWithLava;
import org.pepsoft.worldpainter.layers.ReadOnly;
import org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer;
import org.pepsoft.worldpainter.layers.pockets.UndergroundPocketsLayer;
import org.pepsoft.worldpainter.layers.exporters.AbstractCavesExporter.CaveDecorationSettings;
import org.pepsoft.worldpainter.layers.exporters.AnnotationsExporter.AnnotationsSettings;
import org.pepsoft.worldpainter.layers.exporters.CavernsExporter.CavernsSettings;
import org.pepsoft.worldpainter.layers.exporters.CavesExporter.CavesSettings;
import org.pepsoft.worldpainter.layers.exporters.ChasmsExporter.ChasmsSettings;
import org.pepsoft.worldpainter.layers.exporters.ResourcesExporter.ResourcesExporterSettings;
import org.pepsoft.worldpainter.plugins.PlatformManager;
import org.pepsoft.worldpainter.plugins.WPPluginManager;
import org.pepsoft.worldpainter.platforms.JavaExportSettings;
import org.pepsoft.worldpainter.themes.SimpleTheme;

/** Export a fixed one-tile world with the upstream engine, or verify a native export with its Java reader. */
public final class ExportReference {
    private static final long FIXED_TIME = 1700000000000L;

    private static void seedCombinedRandom(long seed) throws Exception {
        final var holder = Class.forName("java.lang.Math$RandomNumberGeneratorHolder");
        final var rng = holder.getDeclaredField("randomNumberGenerator");
        rng.setAccessible(true);
        ((java.util.Random) rng.get(null)).setSeed(seed);
    }

    private static void fixTimestamp(byte[] nbt, String tag) {
        final byte[] name = tag.getBytes(java.nio.charset.StandardCharsets.US_ASCII);
        final byte[] marker = ByteBuffer.allocate(3 + name.length).put((byte) 4).putShort((short) name.length).put(name).array();
        for (int i = 0; i <= nbt.length - marker.length - 8; i++) {
            if (java.util.Arrays.equals(nbt, i, i + marker.length, marker, 0, marker.length)) {
                ByteBuffer.wrap(nbt).putLong(i + marker.length, FIXED_TIME);
                return;
            }
        }
        throw new IllegalStateException(tag + " was not written");
    }

    // UUID.randomUUID draws from UUID.Holder.numberGenerator; replace it with a java.util.Random filling the bytes, so
    // the UUIDs of entities placed from objects are reproducible. The native exporter uses the same generator.
    private static void pinUuids(long seed) throws Exception {
        // A fresh Configuration draws a UUID of its own; create it first, as an installed WorldPainter has one.
        if (org.pepsoft.worldpainter.Configuration.getInstance() == null) {
            org.pepsoft.worldpainter.Configuration.setInstance(new org.pepsoft.worldpainter.Configuration());
        }
        final var unsafeField = sun.misc.Unsafe.class.getDeclaredField("theUnsafe");
        unsafeField.setAccessible(true);
        final var unsafe = (sun.misc.Unsafe) unsafeField.get(null);
        final var holder = Class.forName("java.util.UUID$Holder", true, null);
        final var field = holder.getDeclaredField("numberGenerator");
        final var random = new java.util.Random(seed);
        unsafe.putObject(unsafe.staticFieldBase(field), unsafe.staticFieldOffset(field), new java.security.SecureRandom() {
            @Override public void nextBytes(byte[] bytes) { random.nextBytes(bytes); }
        });
    }

    private static void normalizeClock(Path world) throws Exception {
        final Path path = world.resolve("level.dat");
        final byte[] level;
        try (var in = new GZIPInputStream(Files.newInputStream(path))) { level = in.readAllBytes(); }
        fixTimestamp(level, "LastPlayed");
        try (var out = new GZIPOutputStream(Files.newOutputStream(path))) { out.write(level); }
        Files.write(world.resolve("session.lock"), ByteBuffer.allocate(8).putLong(FIXED_TIME).array());
        try (var files = Files.walk(world)) {
            for (var region : files.filter(entry -> entry.toString().matches(".*\\.mc[ar]$")).toList()) {
                normalizeRegion(region);
            }
        }
    }

    private static void normalizeRegion(Path region) throws Exception {
        if (region.toString().endsWith(".mcr")) {
            final Path normalized = region.resolveSibling(region.getFileName() + ".normalized");
            final var chunks = new RegionFile(region.toFile(), true);
            final var rewritten = new RegionFile(normalized.toFile());
            try {
                for (int x = 0; x < 32; x++) {
                    for (int z = 0; z < 32; z++) {
                        final byte[] data;
                        try (var in = chunks.getChunkDataInputStream(x, z)) {
                            if (in == null) { continue; }
                            data = in.readAllBytes();
                        }
                        fixTimestamp(data, "LastUpdate");
                        try (var out = rewritten.getChunkDataOutputStream(x, z)) { out.write(data); }
                    }
                }
            } finally {
                try { chunks.close(); } finally { rewritten.close(); }
            }
            Files.move(normalized, region, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        }
        try (var file = new RandomAccessFile(region.toFile(), "rw")) {
            for (int slot = 0; slot < 1024; slot++) {
                file.seek(4L * slot);
                if (file.readInt() != 0) {
                    file.seek(4096 + 4L * slot);
                    file.writeInt((int) (FIXED_TIME / 1000));
                }
            }
        }
    }
    public static void main(String[] args) throws Exception {
        final var platform = args[0].startsWith("controlledExportSettings") ? (args[0].endsWith("12") ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11) : switch (args[0]) {
            case "controlled26" -> DefaultPlugin.JAVA_ANVIL_26_1;
            case "controlledRegion", "controlledLegacyLightsRegion" -> DefaultPlugin.JAVA_MCREGION;
            case "controlled12", "controlledLegacyLights12" -> DefaultPlugin.JAVA_ANVIL;
            case "controlled15", "controlledLegacyLights15", "controlledTerrains15" -> DefaultPlugin.JAVA_ANVIL_1_15;
            case "controlledBiomes17" -> DefaultPlugin.JAVA_ANVIL_1_17;
            case "controlledPopulate12", "controlledNetherEnd12" -> DefaultPlugin.JAVA_ANVIL;
            case "controlledPopulateRegion" -> DefaultPlugin.JAVA_MCREGION;
            case "controlledBiomes12", "controlledCustomBiomes12" -> DefaultPlugin.JAVA_ANVIL;
            case "controlledTerrains17", "controlledLevel17", "controlledLevelHardcore17" -> DefaultPlugin.JAVA_ANVIL_1_17;
            case "controlledLevel12", "controlledLevelHardcore12", "controlledLevelLarge12", "controlledLevelAmplified12",
                 "controlledLevelFlat12", "controlledLevelCustom12" -> DefaultPlugin.JAVA_ANVIL;
            case "controlledLevelFlat15", "controlledLevelCustom15" -> DefaultPlugin.JAVA_ANVIL_1_15;
            case "controlledLevelFlat17" -> DefaultPlugin.JAVA_ANVIL_1_17;
            case "controlledLevelFlatRegion", "controlledLevelCustomRegion" -> DefaultPlugin.JAVA_MCREGION;
            case "controlledLevelLarge17", "controlledLevelAmplified17" -> DefaultPlugin.JAVA_ANVIL_1_17;
            case "controlledLevelLarge15", "controlledLevelAmplified15" -> DefaultPlugin.JAVA_ANVIL_1_15;
            case "controlledLevel15", "controlledLevelHardcore15" -> DefaultPlugin.JAVA_ANVIL_1_15;
            case "controlledLevelRegion", "controlledLevelHardcoreRegion" -> DefaultPlugin.JAVA_MCREGION;
            case "controlled17", "controlledLegacyLights17", "controlledDripstone17", "controlledLushMixed17" -> DefaultPlugin.JAVA_ANVIL_1_17;
            case "controlled18" -> DefaultPlugin.JAVA_ANVIL_1_18;
            case "controlled19" -> DefaultPlugin.JAVA_ANVIL_1_19;
            case "controlled205" -> DefaultPlugin.JAVA_ANVIL_1_20_5;
            case "controlledEndlessBarrier26" -> DefaultPlugin.JAVA_ANVIL_26_1;
            case "controlledEndlessLava17" -> DefaultPlugin.JAVA_ANVIL_1_17;
            case "controlledEndlessWater15" -> DefaultPlugin.JAVA_ANVIL_1_15;
            case "controlledEndlessVoid12" -> DefaultPlugin.JAVA_ANVIL;
            case "controlledEndlessVoidRegion" -> DefaultPlugin.JAVA_MCREGION;
            case "controlledStoneMix12", "controlledCustom12", "controlledGroundCover12", "controlledPockets12", "controlledAnnotations12", "controlledPlants12", "controlledObjects12", "controlledObjectFiles12", "controlledObjectRandom12", "controlledObjectEntities12", "controlledSurface12", "controlledTerrains12", "controlledTrees12" -> DefaultPlugin.JAVA_ANVIL;
            default -> DefaultPlugin.JAVA_ANVIL_1_21_11;
        };
        Configuration.setInstance(new Configuration());
        WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), WPContext.INSTANCE);
        if (args[0].equals("combined-copy")) {
            final var io = new WorldIO();
            try (var source = new FileInputStream(args[1])) { io.load(source); }
            final var world = io.getWorld();
            for (int i = 0; i < Terrain.CUSTOM_TERRAIN_COUNT; i++) { Terrain.setCustomMaterial(i, world.getMixedMaterial(i)); }
            final var folder = Files.createDirectories(Path.of(args[2])).toFile();
            seedCombinedRandom(world.getDimension(Dimension.Anchor.NORMAL_DETAIL).getSeed());
            final var flags = new WorldExportSettings(null, null, Set.of(WorldExportSettings.Step.CAVES,
                    WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES));
            new JavaWorldExporter(world, flags).export(folder, world.getName(), null, null);
            normalizeClock(folder.toPath().resolve(world.getName()));
            return;
        }
        if (args[0].equals("plants-copy")) {
            final var io = new WorldIO();
            try (var source = new FileInputStream(args[1])) { io.load(source); }
            final var world = io.getWorld();
            final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
            plantRandom.setAccessible(true);
            ((java.util.Random) plantRandom.get(null)).setSeed(world.getDimension(Dimension.Anchor.NORMAL_DETAIL).getSeed());
            final var fluidRandom = MC118AnvilChunk.class.getDeclaredField("RANDOM");
            fluidRandom.setAccessible(true);
            ((java.util.Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
            final var folder = Files.createDirectories(Path.of(args[2])).toFile();
            new JavaWorldExporter(world, new WorldExportSettings(null, null, Set.of(WorldExportSettings.Step.CAVES,
                    WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES)))
                    .export(folder, world.getName(), null, null);
            normalizeClock(folder.toPath().resolve(world.getName()));
            return;
        }
        if (args[0].equals("objects-copy")) {
            // Export a Custom Objects project as loaded from disk, like the native exporter sees it.
            final var io = new WorldIO();
            try (var source = new FileInputStream(args[1])) { io.load(source); }
            final var world = io.getWorld();
            // bo3 RandomBlock lines draw from this shared generator on every read; the native exporter seeds its own the same.
            final var bo3Random = org.pepsoft.worldpainter.layers.bo2.Bo3BlockSpec.class.getDeclaredField("RANDOM");
            bo3Random.setAccessible(true);
            ((java.util.Random) bo3Random.get(null)).setSeed(FIXED_TIME);
            pinUuids(FIXED_TIME);
            final var fluidRandom = MC118AnvilChunk.class.getDeclaredField("RANDOM");
            fluidRandom.setAccessible(true);
            ((java.util.Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
            final var folder = Files.createDirectories(Path.of(args[2])).toFile();
            // An optional "lit" argument keeps the lighting step.
            final var copySkip = new java.util.HashSet<>(Set.of(WorldExportSettings.Step.CAVES,
                    WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES));
            if (args.length > 3 && args[3].contains("lit")) { copySkip.remove(WorldExportSettings.Step.LIGHTING); }
            // "leaves" keeps the leaves step (leaf distances and the removal of floating leaves).
            if (args.length > 3 && args[3].contains("leaves")) { copySkip.remove(WorldExportSettings.Step.LEAVES); }
            new JavaWorldExporter(world, new WorldExportSettings(null, null, copySkip))
                    .export(folder, world.getName(), null, null);
            normalizeClock(folder.toPath().resolve(world.getName()));
            return;
        }
        if (args[0].equals("pockets-copy")) {
            final var io = new WorldIO();
            io.load(new FileInputStream(args[1]));
            final var world = io.getWorld();
            final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
            final var gravel = surface.getCustomLayers().stream().filter(entry -> entry.getName().equals("Gravel deposit")).findFirst().orElseThrow();
            if (surface.getLayerValueAt(gravel, -112, 40) != 15 || surface.getLayerValueAt(gravel, 34, 48) != 0) {
                throw new IllegalStateException("The Java reader did not find the native Underground Pockets edits");
            }
            final var folder = Files.createDirectories(Path.of(args[2])).toFile();
            new JavaWorldExporter(world, new WorldExportSettings(null, null, Set.of(WorldExportSettings.Step.CAVES,
                    WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES))).export(folder, world.getName(), null, null);
            normalizeClock(folder.toPath().resolve(world.getName()));
            return;
        }
        if (args[0].equals("ground-cover-copy")) {
            final var io = new WorldIO();
            io.load(new FileInputStream(args[1]));
            final var world = io.getWorld();
            final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
            final var layer = surface.getCustomLayers().stream().filter(entry -> entry.getName().equals("Buried bands")).findFirst().orElseThrow();
            if (!surface.getBitLayerValueAt(layer, -112, 40) || surface.getBitLayerValueAt(layer, 12, 12)) {
                throw new IllegalStateException("The Java reader did not find the native Ground Cover edits");
            }
            exportGroundCoverCopy(world, new File(args[2]));
            return;
        }
        if (args[0].equals("read-world")) {
            final var io = new WorldIO();
            io.load(new FileInputStream(args[1]));
            final var world = io.getWorld();
            final var spawn = world.getSpawnPoint();
            final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
            if (surface.getTerrainAt(spawn.x, spawn.y) != Terrain.SAND) {
                throw new IllegalStateException("Expected the native edit to paint sand at the spawn point");
            }
            System.out.printf("Java read edited project '%s' and sand at %s.%n", world.getName(), spawn);
            return;
        }
        if (args[0].equals("read")) {
            final File folder = new File(args[1]);
            final var level = JavaLevel.load(new File(folder, "level.dat"));
            try (var chunks = PlatformManager.getInstance().getChunkStore(platform, folder, 0)) {
                final var chunk = chunks.getChunk(1, 1);
                if (chunk == null || !chunk.getMaterial(0, 66, 0).isNamed("minecraft:terracotta")) {
                    throw new IllegalStateException("Expected terracotta at 16,66,16");
                }
                System.out.printf("Java read level '%s', seed %d, and terracotta in chunk 1,1.%n",
                        level.getName(), level.getSeed());
            }
            return;
        }
        final boolean controlled = args[0].startsWith("controlled");
        final boolean combined = args[0].startsWith("controlledCombined");
        final boolean orderedPockets = args[0].equals("controlledPocketsOrder");
        final boolean mineral = args[0].equals("controlledOre") || orderedPockets;
        final boolean lush = args[0].startsWith("controlledLush");
        final boolean mixedCaves = args[0].equals("controlledLushMixed17");
        final boolean dripstone = mixedCaves || args[0].startsWith("controlledDripstone");
        final boolean cavePatches = lush || dripstone;
        final boolean cavern = args[0].startsWith("controlledCaverns") || cavePatches;
        final boolean chasm = args[0].startsWith("controlledChasms");
        final boolean tunnels = args[0].startsWith("controlledCaves");
        final boolean decorated = mixedCaves || args[0].contains("Decorated");
        final boolean wetDecorations = args[0].equals("controlledCavernsDecoratedWet");
        final boolean legacyLights = args[0].startsWith("controlledLegacyLights");
        final boolean materialLights = args[0].equals("controlledMaterialLights");
        final boolean lightLushCaves = args[0].equals("controlledLushLit");
        final boolean lighting = args[0].startsWith("controlledExportSettingsD") || args[0].startsWith("controlledExportSettingsE") || wetDecorations || legacyLights || materialLights || lightLushCaves || args[0].equals("controlledLights") || args[0].equals("controlledLightsCave");
        final boolean lightCave = args[0].equals("controlledLightsCave");
        final File folder = Files.createDirectories(Path.of(args[1])).toFile();
        final boolean legacy = platform == DefaultPlugin.JAVA_MCREGION || platform == DefaultPlugin.JAVA_ANVIL
                || platform == DefaultPlugin.JAVA_ANVIL_1_15 || platform == DefaultPlugin.JAVA_ANVIL_1_17;
        final int minHeight = legacy ? 0 : -64;
        final int maxHeight = platform == DefaultPlugin.JAVA_MCREGION ? 128 : legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE,
                minHeight, maxHeight, 58, controlled ? minHeight : 62, false, false);
        if (controlled) { factory.setTheme(SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight)); }
        final var world = new World2(platform, 123L, factory);
        world.setName(controlled ? "Controlled Flat" : "Reference Flat");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(args[0].startsWith("controlledStoneMix") ? Terrain.STONE_MIX
                : args[0].equals("controlledSandstoneSubsurface") ? Terrain.SANDSTONE : Terrain.STONE);
        surface.setTopLayerMinDepth(3);
        surface.setTopLayerVariation(0);
        if (args[0].equals("controlledUndergroundBiome")) { surface.setUndergroundBiome(175); }
        final var tile = factory.createTile(0, 0);
        surface.addTile(tile);
        if (combined) {
            final var second = factory.createTile(1, 0);
            surface.addTile(second);
            final var resourceSettings = (ResourcesExporterSettings) surface.getLayerSettings(Resources.INSTANCE);
            for (var material : resourceSettings.getMaterials()) { resourceSettings.setChance(material, 0); }
            final var cover = new GroundCoverLayer("Loose gravel", MixedMaterial.create("Gravel", Material.GRAVEL), Color.GRAY);
            final var clay = MixedMaterial.create("Clay", Material.CLAY);
            final var materialId = MixedMaterial.class.getDeclaredField("id");
            materialId.setAccessible(true);
            materialId.set(clay, UUID.fromString("231ffd2a-e088-4134-a199-fa6ecbb76ac8"));
            final var pockets = new UndergroundPocketsLayer("Clay seams", clay, null, 450, -42, 52, 130, Color.BLUE);
            final var outer = new CombinedLayer("Badlands mix", "Surface and subsurface", Color.ORANGE);
            final var inner = new CombinedLayer("Cold gravel", "Nested layers", Color.CYAN);
            final var disabled = new CombinedLayer("Preview only", "", Color.MAGENTA);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(outer, "Reference combined outer");
            id.set(inner, "Reference combined inner");
            id.set(disabled, "Reference combined disabled");
            id.set(cover, "Reference combined gravel");
            id.set(pockets, "Reference combined clay");
            outer.setTerrain(Terrain.SANDSTONE);
            outer.setBiome(37);
            outer.setLayers(new java.util.ArrayList<>(List.of(Frost.INSTANCE, inner, pockets, ReadOnly.INSTANCE)));
            outer.setFactors(new java.util.HashMap<>(Map.of(Frost.INSTANCE, 0.6f, inner, 0.7f, pockets, 0.8f, ReadOnly.INSTANCE, 0.2f)));
            inner.setTerrain(Terrain.GRASS);
            inner.setApplyTerrainAndBiomeOnExport(false);
            inner.setLayers(new java.util.ArrayList<>(List.of(cover, Frost.INSTANCE)));
            inner.setFactors(new java.util.HashMap<>(Map.of(cover, 0.38f, Frost.INSTANCE, 0.35f)));
            disabled.setTerrain(Terrain.DIRT);
            disabled.setExport(false);
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(outer, disabled)));
            for (var area : List.of(tile, second)) {
                for (int x = 14; x < 42; x++) {
                    for (int z = 18; z < 44; z++) {
                        area.setLayerValue(outer, x, z, 1 + (x * 3 + z * 7) % 15);
                    }
                }
            }
            tile.setLayerValue(disabled, 75, 75, 15);
            tile.setLayerValue(inner, 95, 92, 12);
            second.setLayerValue(inner, 60, 60, 1);
            second.setLayerValue(inner, 60, 60, 0);
        }
        if (legacyLights) {
            for (int z = 25; z < 44; z++) {
                for (int x = 26; x < 42; x++) {
                    tile.setHeight(x, z, 52);
                    tile.setWaterLevel(x, z, 61);
                }
            }
            for (int z = 27; z < 41; z++) {
                for (int x = 60; x < 68; x++) {
                    tile.setHeight(x, z, 54);
                    tile.setWaterLevel(x, z, 59);
                    tile.setBitLayerValue(FloodWithLava.INSTANCE, x, z, true);
                }
            }
            for (int z = 66; z < 87; z++) {
                for (int x = 72; x < 96; x++) { tile.setHeight(x, z, 86); }
            }
        }
        if (materialLights) {
            final var stairProperties = new java.util.LinkedHashMap<String, String>();
            stairProperties.put("waterlogged", "false");
            stairProperties.put("half", "bottom");
            stairProperties.put("shape", "straight");
            stairProperties.put("facing", "east");
            final var stairs = Material.get("minecraft:oak_stairs", stairProperties);
            final var chains = Material.get("minecraft:chain", Map.of("axis", "y", "waterlogged", "true"));
            final var steps = new GroundCoverLayer("Steps", MixedMaterial.create("Steps", stairs), Color.ORANGE);
            final var lamps = new GroundCoverLayer("Torches", MixedMaterial.create("Torches", Material.get("minecraft:torch")), Color.YELLOW);
            final var submerged = new GroundCoverLayer("Chains", MixedMaterial.create("Chains", chains), Color.GRAY);
            surface.setCustomLayers(List.of(steps, lamps, submerged));
            for (int z = 7; z < 11; z++) {
                for (int x = 24; x < 42; x++) { tile.setBitLayerValue(steps, x, z, true); }
            }
            tile.setBitLayerValue(lamps, 31, 23, true);
            for (int z = 43; z < 52; z++) {
                for (int x = 46; x < 55; x++) {
                    tile.setHeight(x, z, 53);
                    tile.setWaterLevel(x, z, 56);
                    if (x != 46 && x != 54) { tile.setBitLayerValue(submerged, x, z, true); }
                }
            }
        }
        if (args[0].startsWith("controlledAnnotations")) {
            final var annotations = new AnnotationsSettings();
            annotations.setExport(true);
            surface.setLayerSettings(Annotations.INSTANCE, annotations);
            for (int z = 4; z < 44; z++) {
                for (int x = 4; x < 84; x++) {
                    tile.setHeight(x, z, 57 + (x * 3 + z) % 12 * 0.125f);
                    if ((x + z) % 6 != 0) { tile.setLayerValue(Annotations.INSTANCE, x, z, (x + z) % 15 + 1); }
                }
            }
        }
        if (args[0].startsWith("controlledPockets")) {
            if (!mineral) { surface.setLayerSettings(Resources.INSTANCE, null); }
            final var west = factory.createTile(-1, 0);
            surface.addTile(west);
            final var bands = new MixedMaterial("Ore bands", new MixedMaterial.Row[]{
                    new MixedMaterial.Row(Material.get("minecraft:iron_ore"), 2, 1),
                    new MixedMaterial.Row(Material.get("minecraft:red_sandstone"), 3, 1)}, -1, null,
                    null, 0.125, -0.0625, true);
            final var id = MixedMaterial.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(bands, new UUID(0x456789abcd124000L, 0x8100000000000036L));
            final var ores = new UndergroundPocketsLayer("Banded ore", bands, null, 183, minHeight + 3, 49, 175, Color.ORANGE);
            final var gravel = new UndergroundPocketsLayer("Gravel deposit", null, Terrain.GRAVEL, 1000, 44, 58, 80, Color.GRAY);
            final var disabled = new UndergroundPocketsLayer("Disabled deposit", null, Terrain.SANDSTONE, 1000, 14, 29, 100, Color.BLUE);
            disabled.setExport(false);
            final var cover = new GroundCoverLayer("Buried sandstone", MixedMaterial.create("Sandstone cover", Material.SANDSTONE), Color.YELLOW);
            if (orderedPockets) {
                gravel.setExportIndex(3);
                cover.setExportIndex(2);
                cover.setThickness(-26);
                surface.setCustomLayers(List.of(ores, gravel, disabled, cover));
            } else {
                surface.setCustomLayers(List.of(ores, gravel, disabled));
            }
            for (int z = 0; z < 104; z++) {
                for (int x = -24; x < 111; x++) {
                    final var target = x < 0 ? west : tile;
                    final int local = x & 127;
                    target.setHeight(local, z, 46 + Math.floorMod(x * 3 + z, 12) * 1.125f);
                    if (x >= -20 && x < 58 && z >= 4 && z < 80) {
                        target.setLayerValue(ores, local, z, Math.floorMod(x + z, 14) + 1);
                    }
                    if (x >= 20 && x < 83 && z >= 36 && z < 91) { target.setLayerValue(gravel, local, z, 15); }
                    if (x >= 82 && x < 106 && z >= 41 && z < 94) { target.setLayerValue(disabled, local, z, 15); }
                    if (orderedPockets && x >= 18 && x < 50 && z >= 30 && z < 48) { target.setBitLayerValue(cover, local, z, true); }
                }
            }
        }
        if (args[0].startsWith("controlledGroundCover")) {
            final var west = factory.createTile(-1, 0);
            surface.addTile(west);
            final var bands = new MixedMaterial("Bands", new MixedMaterial.Row[]{
                    new MixedMaterial.Row(Material.get("minecraft:sandstone"), 2, 1),
                    new MixedMaterial.Row(Material.get("minecraft:bricks"), 3, 1)}, -1, null,
                    null, 0, 0, true);
            final var buried = new GroundCoverLayer("Buried bands", bands, Color.ORANGE);
            buried.setThickness(-8);
            buried.setLayerAnchor(GroundCoverLayer.LayerAnchor.TERRAIN);
            buried.setEdgeShape(GroundCoverLayer.EdgeShape.LINEAR);
            buried.setEdgeWidth(6);
            buried.setExportIndex(2);
            final var raised = new GroundCoverLayer("Raised bands", bands, Color.RED);
            raised.setThickness(7);
            raised.setLayerAnchor(GroundCoverLayer.LayerAnchor.TOP_OF_LAYER);
            raised.setEdgeShape(GroundCoverLayer.EdgeShape.SMOOTH);
            raised.setEdgeWidth(5);
            raised.setExportIndex(1);
            final var snow = new GroundCoverLayer("Snowdrift", new MixedMaterial("Snow", new MixedMaterial.Row(Material.SNOW_EIGHT_LAYERS,
                    1, 1), -1, null), Color.WHITE);
            snow.setThickness(4);
            snow.setEdgeShape(GroundCoverLayer.EdgeShape.ROUNDED);
            snow.setEdgeWidth(8);
            final var variation = new NoiseSettings();
            variation.setRange(3);
            variation.setRoughness(2);
            variation.setScale(0.85f);
            snow.setNoiseSettings(variation);
            snow.setOpacity(0.45f);
            final var disabled = new GroundCoverLayer("Disabled cover", bands, Color.BLUE);
            disabled.setThickness(6);
            disabled.setExport(false);
            surface.setCustomLayers(List.of(buried, raised, snow, disabled));
            for (int z = 0; z < 104; z++) {
                for (int x = -24; x < 111; x++) {
                    final var target = x < 0 ? west : tile;
                    final int local = x & 127;
                    target.setHeight(local, z, 57 + Math.floorMod(x * 3 + z, 12) * 0.125f);
                    if (x >= 4 && x < 58 && z >= 4 && z < 51) { target.setBitLayerValue(buried, local, z, true); }
                    if (x >= -20 && x < 43 && z >= 19 && z < 71 && ((x + 19) * (x + 19) + (z - 40) * (z - 40) > 64)) {
                        target.setBitLayerValue(raised, local, z, true);
                    }
                    if (x >= 44 && x < 102 && z >= 31 && z < 97) { target.setBitLayerValue(snow, local, z, true); }
                    if (x >= 108 && x < 111 && z >= 7 && z < 31) { target.setBitLayerValue(disabled, local, z, true); }
                }
            }
        }
        if (args[0].startsWith("controlledCustom")) {
            final var variation = new NoiseSettings();
            variation.setRange(3);
            variation.setRoughness(2);
            variation.setScale(0.85f);
            final var definitions = new MixedMaterial[]{
                    new MixedMaterial("Cross grain", new MixedMaterial.Row(Material.get("minecraft:oak_log", "axis", "x"), 1, 1),
                            2, 0x7d5533),
                    new MixedMaterial("Clay bands", new MixedMaterial.Row[]{
                            new MixedMaterial.Row(Material.get("minecraft:orange_terracotta"), 2, 1),
                            new MixedMaterial.Row(Material.get("minecraft:birch_planks"), 3, 1)}, -1, null,
                            null, 0, 0, false),
                    new MixedMaterial("Stone blend", new MixedMaterial.Row[]{
                            new MixedMaterial.Row(Material.get("minecraft:polished_granite"), 300, 0.875f),
                            new MixedMaterial.Row(Material.get("minecraft:polished_diorite"), 250, 1.125f),
                            new MixedMaterial.Row(Material.STONE, 450, 1)}, -1, null, 1.25f),
                    new MixedMaterial("Buried seams", new MixedMaterial.Row[]{
                            new MixedMaterial.Row(Material.get("minecraft:polished_andesite"), 4, 1),
                            new MixedMaterial.Row(Material.get("minecraft:red_sandstone"), 3, 1)}, -1, null,
                            variation, 0.0625, -0.03125, true)
            };
            for (int i = 0; i < definitions.length; i++) {
                world.setMixedMaterial(i, definitions[i]);
                Terrain.setCustomMaterial(i, definitions[i]);
            }
            final boolean noise = args[0].equals("controlledCustomNoise");
            if (noise) {
                final var mixed = new MixedMaterial("Grain", new MixedMaterial.Row[]{
                        new MixedMaterial.Row(Material.get("minecraft:blue_terracotta"), 250, 1),
                        new MixedMaterial.Row(Material.get("minecraft:white_terracotta"), 750, 1)}, -1, null);
                final var random = MixedMaterial.class.getDeclaredField("random");
                random.setAccessible(true);
                ((java.util.Random) random.get(mixed)).setSeed(123);
                world.setMixedMaterial(4, mixed);
                Terrain.setCustomMaterial(4, mixed);
            }
            surface.setTopLayerAnchor(Dimension.LayerAnchor.TERRAIN);
            surface.setSubsurfaceLayerAnchor(Dimension.LayerAnchor.TERRAIN);
            surface.setSubsurfaceMaterial(Terrain.CUSTOM_4);
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    if (x < 32) { tile.setTerrain(x, z, Terrain.CUSTOM_1); }
                    else if (x < 64) { tile.setTerrain(x, z, Terrain.CUSTOM_2); }
                    else if (x < 96) { tile.setTerrain(x, z, Terrain.CUSTOM_3); }
                    else if (noise) { tile.setTerrain(x, z, Terrain.CUSTOM_5); }
                    if (x >= 32 && x < 96) { tile.setHeight(x, z, 57 + (x * 3 + z) % 12 * 0.125f); }
                }
            }
        }
        if (args[0].equals("controlledReadOnly")) {
            tile.setBitLayerValue(ReadOnly.INSTANCE, 16, 16, true);
            tile.setBitLayerValue(ReadOnly.INSTANCE, 112, 80, true);
        }
        final var border = switch (args[0]) {
            case "controlledWaterBorder" -> Dimension.Border.WATER;
            case "controlledLavaBorder" -> Dimension.Border.LAVA;
            case "controlledVoidBorder" -> Dimension.Border.VOID;
            case "controlledBarrierBorder" -> Dimension.Border.BARRIER;
            case "controlledEndlessWater", "controlledEndlessWater15" -> Dimension.Border.ENDLESS_WATER;
            case "controlledEndlessLava", "controlledEndlessLava17" -> Dimension.Border.ENDLESS_LAVA;
            case "controlledEndlessVoid", "controlledEndlessVoid12", "controlledEndlessVoidRegion" -> Dimension.Border.ENDLESS_VOID;
            case "controlledEndlessBarrier", "controlledEndlessBarrier26" -> Dimension.Border.ENDLESS_BARRIER;
            default -> null;
        };
        if (border != null) {
            surface.setBorder(border);
            surface.setBorderLevel(53);
            surface.setBorderSize(1);
            if (border == Dimension.Border.WATER) { surface.setWallType(Dimension.WallType.BEDROCK); }
            if (border == Dimension.Border.BARRIER || border == Dimension.Border.ENDLESS_BARRIER) {
                surface.setRoofType(Dimension.WallType.BEDROCK);
            }
            final var drop = JavaExportSettings.FloatMode.DROP;
            final var floating = JavaExportSettings.FloatMode.LEAVE_FLOATING;
            surface.setExportSettings(new JavaExportSettings(drop, drop, floating, floating, floating,
                    false, false, false, false, false, false, false, true));
        }
        if (mineral) {
            final var settings = (ResourcesExporterSettings) surface.getLayerSettings(Resources.INSTANCE);
            final var map = ResourcesExporterSettings.class.getDeclaredField("settings");
            map.setAccessible(true);
            final var configurations = (java.util.Map<?, ?>) map.get(settings);
            for (var material : settings.getMaterials()) {
                final int chance = orderedPockets ? (material.name.equals("minecraft:iron_ore") ? 1000 : 0) : switch (material.name) {
                    case "minecraft:iron_ore" -> 34;
                    case "minecraft:diamond_ore" -> 7;
                    case "minecraft:coal_ore" -> 18;
                    case "minecraft:gravel" -> 65;
                    default -> 0;
                };
                settings.setChance(material, chance);
                final Object deposit = configurations.get(material);
                final var salt = deposit.getClass().getDeclaredField("seedOffset");
                salt.setAccessible(true);
                salt.setLong(deposit, material.name.hashCode());
            }
            for (int x = 26; x < 42; x++) {
                for (int z = 29; z < 44; z++) { tile.setLayerValue(Resources.INSTANCE, x, z, 15); }
            }
        }
        if (cavern || lightCave) {
            final var settings = new CavernsSettings();
            settings.setMinimumLevel(cavePatches && legacy ? 5 : -58);
            settings.setMaximumLevel(49);
            settings.setCavernsEverywhereLevel(cavePatches ? 10 : 6);
            if (lightCave) {
                settings.setFloodWithLava(true);
                settings.setWaterLevel(-30);
                settings.setSurfaceBreaking(true);
            }
            if (wetDecorations) {
                settings.setWaterLevel(-30);
                final var drop = JavaExportSettings.FloatMode.DROP;
                final var floating = JavaExportSettings.FloatMode.LEAVE_FLOATING;
                surface.setExportSettings(new JavaExportSettings(drop, drop, floating, floating, floating,
                        false, false, true, true, false, false, false, true));
            }
            final var caveDecorations = new CaveDecorationSettings(decorated, decorated, lush, dripstone);
            if (cavePatches) {
                settings.setWaterLevel(legacy ? 18 : -30);
                final var enabledField = CaveDecorationSettings.class.getDeclaredField("enabledDecorations");
                enabledField.setAccessible(true);
                @SuppressWarnings("unchecked")
                final var enabled = (Map<CaveDecorationSettings.Decoration, int[]>) enabledField.get(caveDecorations);
                final var noiseField = CaveDecorationSettings.class.getDeclaredField("noiseSettingsMap");
                noiseField.setAccessible(true);
                @SuppressWarnings("unchecked")
                final var noise = (Map<CaveDecorationSettings.Decoration, NoiseSettings>) noiseField.get(caveDecorations);
                if (dripstone) {
                    enabled.put(CaveDecorationSettings.Decoration.DRIPSTONE_CAVE_PATCHES, legacy ? new int[]{7, 44} : new int[]{-38, 35});
                    noise.put(CaveDecorationSettings.Decoration.DRIPSTONE_CAVE_PATCHES, new NoiseSettings(11L, 650, 0, 2.25f));
                }
                if (lush) {
                    enabled.put(CaveDecorationSettings.Decoration.LUSH_CAVE_PATCHES, legacy ? new int[]{12, 39} : new int[]{-36, 42});
                    noise.put(CaveDecorationSettings.Decoration.LUSH_CAVE_PATCHES, new NoiseSettings(13L, 625, 1, 2.0f));
                    final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
                    plantRandom.setAccessible(true);
                    ((java.util.Random) plantRandom.get(null)).setSeed(surface.getSeed());
                }
                final var drop = JavaExportSettings.FloatMode.DROP;
                final var floating = JavaExportSettings.FloatMode.LEAVE_FLOATING;
                surface.setExportSettings(new JavaExportSettings(drop, drop, floating, floating, floating,
                        false, false, lightLushCaves, lightLushCaves, false, false, false, true));
            }
            settings.setCaveDecorationSettings(caveDecorations);
            surface.setLayerSettings(Caverns.INSTANCE, settings);
            for (int x = 26; x < 42; x++) {
                for (int z = 29; z < 44; z++) { tile.setLayerValue(Caverns.INSTANCE, x, z, 15); }
            }
        }
        if (chasm) {
            final var settings = new ChasmsSettings();
            settings.setMinimumLevel(-58);
            settings.setMaximumLevel(49);
            settings.setChasmsEverywhereLevel(6);
            settings.setCaveDecorationSettings(new CaveDecorationSettings(decorated, decorated, false, false));
            surface.setLayerSettings(Chasms.INSTANCE, settings);
            for (int x = 26; x < 42; x++) {
                for (int z = 29; z < 44; z++) { tile.setLayerValue(Chasms.INSTANCE, x, z, 15); }
            }
        }
        if (tunnels) {
            final var settings = new CavesSettings();
            settings.setMinimumLevel(-58);
            settings.setMaximumLevel(49);
            settings.setCavesEverywhereLevel(2);
            settings.setSurfaceBreaking(false);
            settings.setCaveDecorationSettings(new CaveDecorationSettings(decorated, decorated, false, false));
            surface.setLayerSettings(Caves.INSTANCE, settings);
            for (int x = 26; x < 42; x++) {
                for (int z = 29; z < 44; z++) { tile.setLayerValue(Caves.INSTANCE, x, z, 15); }
            }
        }
        if (args[0].startsWith("controlledNetherEnd")) {
            // A Nether and an End on uneven terrain, each with a few chunks left out, so an import also creates factory terrain.
            for (final var anchor : new Dimension.Anchor[]{Dimension.Anchor.NETHER_DETAIL, Dimension.Anchor.END_DETAIL}) {
                final boolean nether = anchor == Dimension.Anchor.NETHER_DETAIL;
                final var dimFactory = TileFactoryFactory.createFlatTileFactory(123L, nether ? Terrain.NETHERRACK : Terrain.END_STONE,
                        0, 256, nether ? 45 : 40, nether ? 31 : 0, nether, false);
                final var dim = new Dimension(world, nether ? "Nether" : "End", 123L, dimFactory, anchor);
                final var dimTile = dimFactory.createTile(0, 0);
                for (int z = 0; z < 128; z++) {
                    for (int x = 0; x < 128; x++) {
                        dimTile.setHeight(x, z, (nether ? 40 : 35) + ((x * 7 + z * 3) % 23) * 0.5f);
                        if ((x / 16 + z / 16) % 5 == 0) { dimTile.setTerrain(x, z, nether ? Terrain.SOUL_SAND : Terrain.OBSIDIAN); }
                    }
                }
                for (int chunk = 0; chunk < 64; chunk += 9) {
                    dimTile.setBitLayerValue(org.pepsoft.worldpainter.layers.NotPresent.INSTANCE, (chunk % 8) * 16, (chunk / 8) * 16, true);
                }
                dim.addTile(dimTile);
                world.addDimension(dim);
            }
        }
        if (args[0].equals("dimensions")) {
            final var netherFactory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.NETHERRACK,
                    0, 256, 45, 31, true, false);
            final var nether = new Dimension(world, "Nether", 123L, netherFactory, Dimension.Anchor.NETHER_DETAIL);
            nether.addTile(netherFactory.createTile(-1, 0));
            world.addDimension(nether);
        }
        if (args[0].equals("controlledCeiling")) {
            final var roofFactory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE,
                    -64, 320, -47, -64, false, false);
            roofFactory.setTheme(SimpleTheme.createSingleTerrain(Terrain.STONE, -64, 320, -64));
            final var roof = new Dimension(world, "Overworld Ceiling", 123L, roofFactory, Dimension.Anchor.NORMAL_DETAIL_CEILING);
            roof.setSubsurfaceMaterial(Terrain.STONE);
            roof.setTopLayerMinDepth(3);
            roof.setTopLayerVariation(0);
            roof.setCeilingHeight(281);
            roof.addTile(roofFactory.createTile(0, 0));
            world.addDimension(roof);
        }
        if (args[0].startsWith("controlledPlants")) {
            final boolean modern = !legacy;
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var meadow = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Meadow", "Grass and flowers", Color.GREEN);
            final var shore = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Shore", "Desert and water plants", Color.YELLOW);
            final var farm = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Farm", "Crops", Color.ORANGE);
            final var wild = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Anywhere", "Ignores block rules", Color.MAGENTA);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(meadow, "Reference plants meadow");
            id.set(shore, "Reference plants shore");
            id.set(farm, "Reference plants farm");
            id.set(wild, "Reference plants anywhere");
            shore.setExportIndex(1);
            wild.setOnlyOnValidBlocks(false);
            farm.setGenerateFarmland(true);
            plant(meadow, 0, 40, 1, 1);
            plant(meadow, 1, 10, 1, 1);
            plant(meadow, 5, 5, 1, 1);
            plant(meadow, 6, 5, 1, 1);
            plant(meadow, 15, 3, 1, 1);
            plant(meadow, 19, 3, 1, 1);
            plant(shore, 32, 6, 1, 3);
            plant(shore, 33, 8, 2, 4);
            plant(shore, 4, 4, 1, 1);
            plant(shore, 34, 5, 1, 1);
            plant(farm, 27, 6, 1, 8);
            plant(farm, 28, 4, 3, 8);
            plant(wild, 25, 3, 1, 1);
            plant(wild, 0, 5, 1, 1);
            if (modern) {
                plant(meadow, 55, 2, 1, 4);
                plant(meadow, 80, 2, 1, 4);
                plant(meadow, 89, 1, 1, 4);
                plant(shore, 48, 6, 3, 12);
                plant(shore, 49, 6, 1, 1);
                plant(shore, 50, 3, 1, 1);
                plant(shore, 51, 3, 1, 4);
                plant(shore, 67, 2, 2, 5);
                plant(farm, 30, 2, 1, 8);
                plant(farm, 35, 3, 1, 4);
                plant(wild, 56, 2, 3, 9);
                plant(wild, 70, 2, 1, 1);
                plant(wild, 72, 2, 2, 5);
                plant(wild, 76, 2, 2, 6);
                plant(wild, 36, 2, 1, 4);
            }
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(meadow, shore, farm, wild)));
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    if (z < 64 && x < 40) {
                        tile.setTerrain(x, z, Terrain.DIRT);
                        tile.setHeight(x, z, 58 + (x * 3 + z) % 5 * 0.25f);
                        if ((x + z) % 3 != 0) { tile.setBitLayerValue(meadow, x, z, true); }
                    } else if (z < 64 && x < 84) {
                        final boolean wet = (x >= 44 && x < 48 || x >= 72 && x < 83) && z >= 1 && z < 63;
                        tile.setTerrain(x, z, wet && x >= 72 ? Terrain.GRAVEL : Terrain.SAND);
                        tile.setHeight(x, z, wet ? (x >= 72 ? 49 + z % 4 : 55) : 58);
                        tile.setWaterLevel(x, z, wet ? 58 : minHeight);
                        tile.setBitLayerValue(shore, x, z, (x * 7 + z * 5) % 4 != 0);
                    } else if (z >= 64 && x < 64) {
                        tile.setTerrain(x, z, x < 8 ? Terrain.PERMADIRT : Terrain.DIRT);
                        tile.setHeight(x, z, 60);
                        if ((x / 2 + z) % 2 == 0) { tile.setBitLayerValue(farm, x, z, true); }
                    } else if (z >= 64) {
                        tile.setTerrain(x, z, (x + z) % 2 == 0 ? Terrain.STONE : Terrain.DIRT);
                        tile.setHeight(x, z, 62);
                        if ((x + 2 * z) % 3 == 0) { tile.setBitLayerValue(wild, x, z, true); }
                        if (x % 9 == 0) { tile.setBitLayerValue(meadow, x, z, true); }
                    }
                }
            }
            final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
            plantRandom.setAccessible(true);
            ((java.util.Random) plantRandom.get(null)).setSeed(surface.getSeed());
        }
        if (args[0].startsWith("controlledObjects")) {
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            final var candelabra = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(objects.resolve("candelabra.bo2").toFile());
            final var holly = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(objects.resolve("holly.bo2").toFile());
            final var cedar = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(objects.resolve("cedar.bo2").toFile());
            final var palm = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(objects.resolve("piassaba.bo2").toFile());
            final var lantern = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(objects.resolve("candelabra.bo2").toFile());
            for (final var object : List.of(candelabra, holly, cedar, palm, lantern)) {
                object.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null);
            }
            lantern.setName("Floating candelabra");
            holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FREQUENCY, 50);
            holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_LEAF_DECAY_MODE, org.pepsoft.worldpainter.objects.WPObject.LEAF_DECAY_OFF);
            holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_MIRRORING_ONLY, true);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_COLLISION_MODE, org.pepsoft.worldpainter.objects.WPObject.COLLISION_MODE_ALL);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_EXTEND_FOUNDATION, true);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_VERTICAL_OFFSET, -1);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_Y_VARIATION, 3);
            cedar.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_LEAF_DECAY_MODE, org.pepsoft.worldpainter.objects.WPObject.LEAF_DECAY_ON);
            palm.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_SPAWN_IN_WATER, true);
            palm.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            palm.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION_ONLY, true);
            palm.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_UNDERGROUND_MODE, org.pepsoft.worldpainter.objects.WPObject.COLLISION_MODE_SOLID);
            lantern.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_HEIGHT_MODE, org.pepsoft.worldpainter.objects.WPObject.HEIGHT_MODE_FIXED);
            lantern.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_VERTICAL_OFFSET, 75);
            lantern.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_NEEDS_FOUNDATION, false);
            lantern.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_REPLACE_WITH_AIR_MATERIAL, Material.get(81, 0));
            lantern.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FREQUENCY, 30);
            final var forest = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Forest", new java.util.ArrayList<>(List.of(candelabra, holly, cedar))),
                    "Custom Forest objects", Color.GREEN.darker());
            final var grove = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Grove", new java.util.ArrayList<>(List.of(palm, lantern))),
                    "Custom Grove objects", Color.CYAN);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(forest, "Reference objects forest");
            id.set(grove, "Reference objects grove");
            forest.setDensity(6);
            grove.setDensity(4);
            grove.setGridX(3);
            grove.setGridY(2);
            grove.setRandomDisplacement(3);
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(forest, grove)));
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    final boolean wet = x >= 72 && x < 116 && z >= 20 && z < 108;
                    tile.setTerrain(x, z, wet ? Terrain.SAND : Terrain.DIRT);
                    tile.setHeight(x, z, wet ? 52 + (x + z) % 3 : 58 + (x * 3 + z) % 5 * 0.25f);
                    tile.setWaterLevel(x, z, wet ? 58 : minHeight);
                    if (x < 20 || x >= 108 || z < 20 || z >= 108) { continue; }
                    if (x < 68) { tile.setLayerValue(forest, x, z, 1 + (x * 5 + z * 3) % 15); }
                    if (x >= 60) { tile.setLayerValue(grove, x, z, 6 + (x + 2 * z) % 10); }
                }
            }
        }
        if (args[0].startsWith("controlledExportSettings")) {
            // Floating sand, gravel, concrete powder, water and lava, unsupported plants and leaves from a floating object,
            // over a lake and dry land, with the dimension's JavaExportSettings chosen by the variant letter.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            // F and G remove floating leaves: their object is a log with a long chain of decaying leaves.
            final boolean leafChain = args[0].startsWith("controlledExportSettingsF") || args[0].startsWith("controlledExportSettingsG");
            final var floater = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(objects.resolve(leafChain ? "leaf-chain.bo2" : "floater.bo2").toFile());
            floater.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null);
            floater.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_HEIGHT_MODE, org.pepsoft.worldpainter.objects.WPObject.HEIGHT_MODE_FIXED);
            floater.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_VERTICAL_OFFSET, 75);
            floater.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_NEEDS_FOUNDATION, false);
            floater.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            final var layer = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Floaters", new java.util.ArrayList<>(List.of(floater))),
                    "Floating test objects", Color.ORANGE);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(layer, "Reference export settings floaters");
            layer.setDensity(12);
            layer.setGridX(16);
            layer.setGridY(16);
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(layer)));
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    final boolean wet = x >= 64;
                    tile.setTerrain(x, z, wet ? Terrain.SAND : Terrain.GRASS);
                    tile.setHeight(x, z, wet ? 54 : 60 + (x + z) % 3);
                    tile.setWaterLevel(x, z, wet ? 58 : minHeight);
                    if (x >= 8 && x < 120 && z >= 8 && z < 120) { tile.setLayerValue(layer, x, z, 15); }
                }
            }
            final String variant = args[0].substring("controlledExportSettings".length(), "controlledExportSettings".length() + 1);
            final var D = org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.DROP;
            final var S = org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.SUPPORT;
            final var L = org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.LEAVE_FLOATING;
            surface.setExportSettings(switch (variant) {
                // waterMode, lavaMode, sandMode, gravelMode, cementMode, flowWater, flowLava, sky, block, leafDistance,
                // removeFloatingLeaves, makeAllLeavesPersistent, removePlants
                case "A" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings();
                case "B" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings(L, L, D, D, D, false, true, true, true, true, false, true, false);
                case "C" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings(D, D, S, S, S, true, false, true, true, true, false, false, true);
                case "D" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings(D, D, L, L, L, true, true, false, true, true, false, false, true);
                case "E" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings(D, D, L, L, L, true, true, true, false, false, false, false, true);
                // Floating leaves removed, with both lights, and without light.
                case "F" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings(D, D, L, L, L, true, true, true, true, true, true, false, true);
                case "G" -> new org.pepsoft.worldpainter.platforms.JavaExportSettings(D, D, L, L, L, true, true, false, false, true, true, false, true);
                default -> throw new IllegalArgumentException(variant);
            });
        }
        if (args[0].startsWith("controlledLevel")) {
            // The World2 export options that end up in level.dat: game type, difficulty, cheats, structures and the
            // world border.
            world.setCreateGoodiesChest(false);
            world.setDifficulty(1);
            world.setAllowCheats(true);
            world.setMapFeatures(false);
            if (args[0].startsWith("controlledLevelHardcore")) { world.setGameType(org.pepsoft.worldpainter.GameType.HARDCORE); }
            else if (args[0].startsWith("controlledLevelLarge")) {
                surface.setGenerator(new org.pepsoft.minecraft.SeededGenerator(org.pepsoft.worldpainter.Generator.LARGE_BIOMES, surface.getMinecraftSeed()));
            } else if (args[0].startsWith("controlledLevelAmplified")) {
                surface.setGenerator(new org.pepsoft.minecraft.SeededGenerator(org.pepsoft.worldpainter.Generator.AMPLIFIED, surface.getMinecraftSeed()));
            } else if (args[0].startsWith("controlledLevelFlat")) {
                // A Superflat preset with a legacy biome ID, one structure with attributes, features and lakes.
                final var preset = org.pepsoft.minecraft.SuperflatPreset.builder(4, org.pepsoft.minecraft.SuperflatPreset.Structure.VILLAGE)
                        .addLayer("minecraft:bedrock", 1).addLayer("minecraft:stone", 3).addLayer("minecraft:grass_block", 1).build();
                final var structures = new java.util.HashMap<org.pepsoft.minecraft.SuperflatPreset.Structure, Map<String, String>>();
                structures.put(org.pepsoft.minecraft.SuperflatPreset.Structure.VILLAGE, new java.util.HashMap<>(Map.of("distance", "9", "size", "2")));
                preset.setStructures(structures);
                preset.setFeatures(true);
                preset.setLakes(true);
                surface.setGenerator(new org.pepsoft.minecraft.SuperflatGenerator(preset));
            } else if (args[0].startsWith("controlledLevelCustom")) {
                // A generator WorldPainter knows only by name, with settings for the level.
                final var biomeSource = new org.jnbt.CompoundTag("biome_source", new java.util.HashMap<>(Map.of(
                        "type", new org.jnbt.StringTag("type", "minecraft:fixed"), "biome", new org.jnbt.StringTag("biome", "minecraft:desert"))));
                surface.setGenerator(new org.pepsoft.minecraft.CustomGenerator("modded_noise", new org.jnbt.CompoundTag("settings", new java.util.HashMap<>(Map.of(
                        "type", new org.jnbt.StringTag("type", "minecraft:noise"), "settings", new org.jnbt.StringTag("settings", "minecraft:caves"),
                        "biome_source", biomeSource)))));
            }
            else { world.setGameType(org.pepsoft.worldpainter.GameType.ADVENTURE); }
            final var worldBorder = world.getBorderSettings();
            worldBorder.setCentreX(100);
            worldBorder.setCentreY(-50);
            worldBorder.setSize(2000);
            worldBorder.setSafeZone(7);
            worldBorder.setWarningBlocks(9);
            worldBorder.setWarningTime(20);
            worldBorder.setSizeLerpTarget(1000);
            worldBorder.setSizeLerpTime(30000);
            worldBorder.setDamagePerBlock(0.5f);
        }
        if (args[0].startsWith("controlledObjectRandom")) {
            // bo3 objects with tile entities read from NBT files next to them. (WorldPainter 2.27.1 cannot load bo3 files
            // with RandomBlock lines: Bo3BlockSpec passes a null material to Bo2BlockSpec, which throws.)
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            final var list = new java.util.ArrayList<org.pepsoft.worldpainter.objects.WPObject>();
            list.add(org.pepsoft.worldpainter.layers.bo2.Bo3Object.load(objects.resolve("cache.bo3").toFile()));
            list.add(org.pepsoft.worldpainter.layers.bo2.Bo3Object.load(objects.resolve("shrine.bo3").toFile()));
            for (final var object : list) { object.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null); }
            final var layer = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Altars", list), "Custom Altars objects", Color.MAGENTA);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(layer, "Reference objects altars");
            layer.setDensity(4);
            layer.setGridX(3);
            layer.setGridY(3);
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(layer)));
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setTerrain(x, z, Terrain.DIRT);
                    tile.setHeight(x, z, 60 + (x * 3 + z) % 3 * 0.25f);
                    if (x >= 12 && x < 116 && z >= 12 && z < 116) { tile.setLayerValue(layer, x, z, 9 + (x + z * 5) % 7); }
                }
            }
        }
        if (args[0].startsWith("controlledObjectEntities")) {
            // Objects with entities: a schematic (random rotation and mirroring) and, from 1.13, a structure that is never
            // rotated, so its entities keep their own map when WorldPainter gives them a UUID.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            final var list = new java.util.ArrayList<org.pepsoft.worldpainter.objects.WPObject>();
            list.add(org.pepsoft.worldpainter.layers.bo2.Schematic.load(objects.resolve("menagerie.schematic").toFile()));
            list.get(0).setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, true);
            if (!legacy) {
                list.add(org.pepsoft.worldpainter.layers.bo2.Structure.load(objects.resolve("camp.nbt").toFile()));
                list.get(1).setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            }
            for (final var object : list) { object.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null); }
            final var layer = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Menagerie", list), "Custom Menagerie objects", Color.PINK);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(layer, "Reference objects entities");
            layer.setDensity(3);
            layer.setGridX(4);
            layer.setGridY(4);
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(layer)));
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setTerrain(x, z, Terrain.DIRT);
                    tile.setHeight(x, z, 59 + (x * 5 + z) % 3 * 0.25f);
                    if (x >= 10 && x < 118 && z >= 10 && z < 118) { tile.setLayerValue(layer, x, z, 7 + (x + z * 3) % 9); }
                }
            }
            pinUuids(FIXED_TIME);
        }
        if (args[0].startsWith("controlledObjectFiles")) {
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            final var list = new java.util.ArrayList<org.pepsoft.worldpainter.objects.WPObject>();
            list.add(org.pepsoft.worldpainter.layers.bo2.Schematic.load(objects.resolve("tower.schematic").toFile()));
            list.add(org.pepsoft.worldpainter.layers.bo2.Bo3Object.load(objects.resolve("shrine.bo3").toFile()));
            if (!legacy) {
                list.add(org.pepsoft.worldpainter.layers.bo2.Schem.load(objects.resolve("porch.schem").toFile()));
                list.add(org.pepsoft.worldpainter.layers.bo2.Structure.load(objects.resolve("ruin.nbt").toFile()));
            }
            for (final var object : list) {
                object.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null);
                object.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, true);
            }
            list.get(0).setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_CONNECT_BLOCKS, true);
            final var layer = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Structures", list), "Custom Structures objects", Color.ORANGE);
            final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
            id.setAccessible(true);
            id.set(layer, "Reference objects structures");
            layer.setDensity(3);
            layer.setGridX(4);
            layer.setGridY(4);
            surface.setCustomLayers(new java.util.ArrayList<>(List.of(layer)));
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setTerrain(x, z, Terrain.DIRT);
                    tile.setHeight(x, z, 58 + (x + z) % 4 * 0.25f);
                    if (x >= 20 && x < 108 && z >= 20 && z < 108) { tile.setLayerValue(layer, x, z, 8 + (x * 3 + z) % 8); }
                }
            }
        }
        if (args[0].startsWith("controlledSurface")) {
            // Terrain surface objects: flowers, grass and ferns on Grass, sugar cane at the water's edge, seagrass and
            // kelp under water on Grass and Beaches, nothing under lava.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    if (z < 64 && x < 64) {
                        final boolean pond = x >= 18 && x < 42 && z >= 18 && z < 44;
                        tile.setTerrain(x, z, Terrain.GRASS);
                        tile.setHeight(x, z, pond ? 50 + (x + z) % 11 : 62 + ((x * 3 + z) % 4) * 0.125f);
                        tile.setWaterLevel(x, z, pond ? 62 : minHeight);
                    } else if (z < 64) {
                        tile.setTerrain(x, z, Terrain.GRASS);
                        tile.setHeight(x, z, 28 + (x * 5 + z * 3) % 33);
                        tile.setWaterLevel(x, z, 62);
                    } else if (x < 64) {
                        final boolean wet = x >= 24;
                        tile.setTerrain(x, z, Terrain.BEACHES);
                        tile.setHeight(x, z, wet ? 40 + (x * 3 + z) % 21 : 63);
                        tile.setWaterLevel(x, z, wet ? 62 : minHeight);
                    } else {
                        final boolean lava = x >= 96;
                        tile.setTerrain(x, z, Terrain.GRASS);
                        tile.setHeight(x, z, lava ? 50 : 61 - (x + z) % 2);
                        tile.setWaterLevel(x, z, 62);
                        if (lava) { tile.setBitLayerValue(FloodWithLava.INSTANCE, x, z, true); }
                    }
                }
            }
            // A second tile of meadow crossed by canals, for flowers and sugar cane.
            final var meadow = factory.createTile(1, 0);
            surface.addTile(meadow);
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    final boolean canal = x % 9 == 4 || z % 11 == 5;
                    meadow.setTerrain(x, z, Terrain.GRASS);
                    meadow.setHeight(x, z, canal ? 59 : 62);
                    meadow.setWaterLevel(x, z, canal ? 62 : minHeight);
                }
            }
            final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
            plantRandom.setAccessible(true);
            ((java.util.Random) plantRandom.get(null)).setSeed(surface.getSeed());
        }
        if (args[0].startsWith("controlledPopulate")) {
            // The Populate layer on a checkerboard of chunks; the McRegion variant sets the dimension's populate flag.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setTerrain(x, z, Terrain.GRASS);
                    tile.setHeight(x, z, 60);
                }
            }
            for (int chunk = 0; chunk < 64; chunk++) {
                if ((chunk + chunk / 8) % 3 == 0) { tile.setBitLayerValue(org.pepsoft.worldpainter.layers.Populate.INSTANCE, (chunk % 8) * 16, (chunk / 8) * 16, true); }
            }
            if (args[0].equals("controlledPopulateRegion")) { surface.setPopulate(true); }
        }
        if (args[0].startsWith("controlledBiomes")) {
            // Every biome the platform's biome scheme knows, painted in 6x6 squares so 3D quarts mix at the square edges.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var scheme = org.pepsoft.worldpainter.util.BiomeUtils.getBiomeScheme(platform);
            final var ids = new java.util.ArrayList<Integer>();
            for (int id = 0; id < Math.min(256, scheme.getBiomeCount()); id++) { if (scheme.isBiomePresent(id)) { ids.add(id); } }
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setTerrain(x, z, Terrain.GRASS);
                    tile.setHeight(x, z, 60 + (x + z) % 3);
                    final int cell = (z / 6) * 22 + x / 6;
                    tile.setLayerValue(org.pepsoft.worldpainter.layers.Biome.INSTANCE, x, z, cell % 7 == 6 ? 255 : ids.get(cell % ids.size()));
                }
            }
        }
        if (args[0].startsWith("controlledCustomBiomes")) {
            // Two custom biomes (Dimension.customBiomes) between WorldPainter biomes: named palettes write their names,
            // numbered formats their ids.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            surface.setCustomBiomes(java.util.List.of(new org.pepsoft.worldpainter.biomeschemes.CustomBiome("modded:glow_marsh", 200),
                    new org.pepsoft.worldpainter.biomeschemes.CustomBiome("other:dunes", 201)));
            final int[] ids = {200, 1, 201, 255, 200, 6};
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setTerrain(x, z, Terrain.GRASS);
                    tile.setHeight(x, z, 60 + (x + z) % 3);
                    tile.setLayerValue(org.pepsoft.worldpainter.layers.Biome.INSTANCE, x, z, ids[((z / 7) * 5 + x / 9) % ids.length]);
                }
            }
        }
        if (args[0].startsWith("controlledTrees")) {
            // The built-in tree layers on land, on slopes and near water: Deciduous (with Frost on part of it), Pine with
            // its own settings, Swamp with lily pads on shallow water and Jungle with big trees, cocoa and vines.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final var pineSettings = new org.pepsoft.worldpainter.layers.exporters.TreesExporter.TreeLayerSettings<>(PineForest.INSTANCE);
            pineSettings.setTreeChance(400);
            pineSettings.setMushroomIncidence(6);
            surface.setLayerSettings(PineForest.INSTANCE, pineSettings);
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    if (z < 64 && x < 64) {
                        // Deciduous forest on a slope rising to the east, frosted in the north.
                        tile.setTerrain(x, z, (x + z) % 7 == 0 ? Terrain.DIRT : Terrain.GRASS);
                        tile.setHeight(x, z, 60 + x / 4 + ((x * 3 + z) % 4) * 0.25f);
                        tile.setLayerValue(DeciduousForest.INSTANCE, x, z, 1 + (x * 5 + z * 3) % 15);
                        if (z < 20) { tile.setBitLayerValue(Frost.INSTANCE, x, z, true); }
                    } else if (z < 64) {
                        // Pine forest falling to a lake on the east side.
                        final boolean lake = x >= 108;
                        tile.setTerrain(x, z, Terrain.GRASS);
                        tile.setHeight(x, z, lake ? 55 : 76 - (x - 64) / 3);
                        tile.setWaterLevel(x, z, lake || x >= 100 ? 62 : minHeight);
                        tile.setLayerValue(PineForest.INSTANCE, x, z, 4 + (x + z * 2) % 12);
                    } else if (x < 64) {
                        // Swamp: dry land, wet land and shallow water up to two blocks deep.
                        final int depth = (x / 8 + z / 8) % 4 - 1;
                        tile.setTerrain(x, z, Terrain.GRASS);
                        tile.setHeight(x, z, 61 - Math.max(depth, 0));
                        tile.setWaterLevel(x, z, depth >= 0 ? 61 : minHeight);
                        tile.setLayerValue(org.pepsoft.worldpainter.layers.SwampLand.INSTANCE, x, z, 6 + (x + z) % 10);
                    } else {
                        // Jungle at full strength, with a river through it.
                        final boolean river = x >= 92 && x < 96;
                        tile.setTerrain(x, z, Terrain.GRASS);
                        tile.setHeight(x, z, river ? 57 : 62);
                        tile.setWaterLevel(x, z, river ? 61 : minHeight);
                        tile.setLayerValue(org.pepsoft.worldpainter.layers.Jungle.INSTANCE, x, z, x < 80 ? 15 : 9 + (x * z) % 7);
                    }
                }
            }
            final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
            plantRandom.setAccessible(true);
            ((java.util.Random) plantRandom.get(null)).setSeed(surface.getSeed());
        }
        if (args[0].startsWith("controlledTerrains")) {
            // Every built-in terrain in 16 by 16 patches over two tiles: dry land at varied heights with a submerged
            // strip, frost on a few patches, and a Rock subsurface. Modern-only terrains are left out of the 1.12 map.
            surface.setLayerSettings(Resources.INSTANCE, null);
            world.setCreateGoodiesChest(false);
            final boolean legacyTerrains = !args[0].equals("controlledTerrains");
            final var terrains = new java.util.ArrayList<Terrain>();
            for (Terrain terrain : Terrain.values()) {
                if (terrain.isCustom()) { continue; }
                if (legacyTerrains && terrain.ordinal() >= 150) { continue; }
                terrains.add(terrain);
            }
            surface.setSubsurfaceMaterial(Terrain.ROCK);
            final var second = factory.createTile(1, 0);
            surface.addTile(second);
            for (int i = 0; i < terrains.size(); i++) {
                final var target = i < 64 ? tile : second;
                final int patchX = (i % 64) % 8 * 16, patchZ = (i % 64) / 8 * 16;
                for (int z = 0; z < 16; z++) {
                    for (int x = 0; x < 16; x++) {
                        final int tx = patchX + x, tz = patchZ + z;
                        target.setTerrain(tx, tz, terrains.get(i));
                        final boolean wet = z >= 12;
                        target.setHeight(tx, tz, wet ? 56 + (x % 3) : 62 + ((x * 3 + z * 5) % 9) * 0.375f);
                        target.setWaterLevel(tx, tz, wet ? 60 : minHeight);
                        if (i % 7 == 3 && z < 4) { target.setBitLayerValue(Frost.INSTANCE, tx, tz, true); }
                    }
                }
            }
            final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
            plantRandom.setAccessible(true);
            ((java.util.Random) plantRandom.get(null)).setSeed(surface.getSeed());
        }
        if (args[0].equals("controlledFrost")) {
            for (int z = 22; z < 104; z++) {
                for (int x = 20; x < 97; x++) {
                    tile.setHeight(x, z, 58 + ((x * 7 + z * 3) % 8) * 0.125f);
                    if ((x + z) % 11 != 0) { tile.setBitLayerValue(Frost.INSTANCE, x, z, true); }
                }
            }
        }
        if (args[0].equals("controlledFrozenLake")) {
            for (int z = 22; z < 79; z++) {
                for (int x = 14; x < 56; x++) {
                    if (x < 16 || x >= 54 || z < 24 || z >= 77) {
                        tile.setHeight(x, z, 67);
                    } else {
                        tile.setHeight(x, z, x < 33 ? 58 : 61);
                        tile.setWaterLevel(x, z, 64);
                        if (z < 63) { tile.setBitLayerValue(Frost.INSTANCE, x, z, true); }
                    }
                }
            }
        }
        final boolean selected = args[0].equals("controlledSelection") || args[0].equals("controlledCombinedSelected");
        if (selected && !combined) { surface.addTile(factory.createTile(1, 0)); }
        final var project = new File(folder, world.getName() + ".world");
        if (args[0].startsWith("controlledGroundCover") && args.length == 3) {
            writeGroundCoverProjects(world, project, new File(args[2]));
            return;
        }
        if (args[0].startsWith("controlledPockets") && args.length == 3) {
            final var metadata = projectMetadata(world);
            writeProject(world, project, metadata);
            final var gravel = surface.getCustomLayers().stream().filter(entry -> entry.getName().equals("Gravel deposit")).findFirst().orElseThrow();
            for (int dz = -1; dz <= 1; dz++) {
                for (int dx = -1; dx <= 1; dx++) {
                    surface.setLayerValueAt(gravel, -112 + dx, 40 + dz, 15);
                    surface.setLayerValueAt(gravel, 34 + dx, 48 + dz, 0);
                }
            }
            writeProject(world, new File(args[2]), metadata);
            return;
        }
        if (args[0].startsWith("controlledAnnotations") && args.length == 3) {
            final var metadata = projectMetadata(world);
            writeProject(world, project, metadata);
            for (int dz = -1; dz <= 1; dz++) {
                for (int dx = -1; dx <= 1; dx++) {
                    tile.setLayerValue(Annotations.INSTANCE, 91 + dx, 55 + dz, 14);
                    tile.setLayerValue(Annotations.INSTANCE, 11 + dx, 12 + dz, 0);
                }
            }
            final var annotations = (AnnotationsSettings) surface.getLayerSettings(Annotations.INSTANCE);
            annotations.setDefaultFont("Serif");
            annotations.setDefaultSize(24);
            writeProject(world, new File(args[2]), metadata);
            return;
        }
        new WorldIO(world).save(new FileOutputStream(project));
        if (args[0].equals("dimensions")) { return; }
        final var skip = new java.util.HashSet<>(Set.of(WorldExportSettings.Step.CAVES,
                WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES));
        if (!mineral && !combined && !args[0].startsWith("controlledPockets")) { skip.add(WorldExportSettings.Step.RESOURCES); }
        if (cavern || chasm || tunnels || lightCave) { skip.remove(WorldExportSettings.Step.CAVES); }
        if (lighting) { skip.remove(WorldExportSettings.Step.LIGHTING); }
        if (lightCave || args[0].startsWith("controlledPlants") || args[0].startsWith("controlledSurface") || args[0].startsWith("controlledTrees") ||
                args[0].startsWith("controlledTerrains") || args[0].startsWith("controlledExportSettings") || args[0].startsWith("controlledBiomes") ||
                args[0].startsWith("controlledCustomBiomes")) {
            for (final Class<?> chunkClass : java.util.List.<Class<?>>of(MC118AnvilChunk.class, org.pepsoft.minecraft.MC115AnvilChunk.class)) {
                final var fluidRandom = chunkClass.getDeclaredField("RANDOM");
                fluidRandom.setAccessible(true);
                ((java.util.Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
            }
        }
        if (combined) { seedCombinedRandom(surface.getSeed()); }
        final var flags = selected ? new WorldExportSettings(Set.of(0), Set.of(new Point(1, 0)), skip)
                : controlled ? new WorldExportSettings(null, null, skip) : WorldExportSettings.EXPORT_EVERYTHING;
        new JavaWorldExporter(world, flags).export(folder, world.getName(), null, null);
        if (controlled) { normalizeClock(folder.toPath().resolve(world.getName())); }
    }

    private static void plant(org.pepsoft.worldpainter.layers.plants.PlantLayer layer, int index, int occurrence, int from, int to) throws Exception {
        final var setting = new org.pepsoft.worldpainter.layers.plants.PlantLayer.PlantSettings();
        final var occurrenceField = setting.getClass().getDeclaredField("occurrence");
        occurrenceField.setAccessible(true);
        occurrenceField.setShort(setting, (short) occurrence);
        for (final var entry : Map.of("growthFrom", from, "growthTo", to).entrySet()) {
            final var field = setting.getClass().getDeclaredField(entry.getKey());
            field.setAccessible(true);
            field.setInt(setting, entry.getValue());
        }
        layer.setSettings(index, setting);
    }

    private static void exportGroundCoverCopy(World2 world, File folder) throws Exception {
        Files.createDirectories(folder.toPath());
        final var skip = Set.of(WorldExportSettings.Step.CAVES, WorldExportSettings.Step.LIGHTING,
                WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES);
        new JavaWorldExporter(world, new WorldExportSettings(null, null, skip)).export(folder, world.getName(), null, null);
        normalizeClock(folder.toPath().resolve(world.getName()));
    }

    private static void writeGroundCoverProjects(World2 world, File source, File edited) throws Exception {
        final var metadata = projectMetadata(world);
        writeProject(world, source, metadata);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var layer = surface.getCustomLayers().stream().filter(entry -> entry.getName().equals("Buried bands")).findFirst().orElseThrow();
        for (int dz = -1; dz <= 1; dz++) {
            for (int dx = -1; dx <= 1; dx++) {
                surface.setBitLayerValueAt(layer, -112 + dx, 40 + dz, true);
                surface.setBitLayerValueAt(layer, 12 + dx, 12 + dz, false);
            }
        }
        writeProject(world, edited, metadata);
    }

    @SuppressWarnings("unchecked")
    private static Map<String, Object> projectMetadata(World2 world) throws Exception {
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        return metadata;
    }

    private static void writeProject(World2 world, File file, Map<String, Object> metadata) throws Exception {
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }
}
