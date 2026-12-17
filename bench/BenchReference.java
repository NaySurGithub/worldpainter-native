import java.awt.Color;
import java.awt.Point;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.ObjectOutputStream;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Map;
import java.util.Random;
import java.util.Set;
import java.util.UUID;
import java.util.zip.GZIPInputStream;
import java.util.zip.GZIPOutputStream;
import org.pepsoft.minecraft.MC118AnvilChunk;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.WPContext;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.JavaWorldExporter;
import org.pepsoft.worldpainter.exporting.WorldExportSettings;
import org.pepsoft.worldpainter.layers.Bo2Layer;
import org.pepsoft.worldpainter.layers.Caverns;
import org.pepsoft.worldpainter.layers.DeciduousForest;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.layers.Caves;
import org.pepsoft.worldpainter.layers.Layer;
import org.pepsoft.worldpainter.layers.bo2.Bo2Object;
import org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube;
import org.pepsoft.worldpainter.layers.plants.PlantLayer;
import org.pepsoft.worldpainter.layers.plants.Plants;
import org.pepsoft.worldpainter.objects.WPObject;
import org.pepsoft.worldpainter.plugins.WPPluginManager;

/**
 * Benchmark harness for Java WorldPainter 2.27.1.
 *   build <tiles> <out.world>                  a tiles×tiles (128-block tiles) hills map with mixed terrain, water,
 *                                              caverns, caves, resources, tree layers, a Plants layer and a Custom Objects layer
 *                                              (-Dbench.platform=1.12 for Minecraft 1.12, -Dbench.frost=true for a Frost cross)
 *   export <world> <outDir> <full|fullparity|parity>      load + export to Minecraft 1.21.11; prints load and export seconds
 *   opensave <world> <out.world>               load + save; prints load and save seconds
 */
public final class BenchReference {
    private static final long FIXED_TIME = 1700000000000L;
    private static final long SEED = 4242L;

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), WPContext.INSTANCE);
        switch (args[0]) {
            case "build" -> build(Integer.parseInt(args[1]), args[2]);
            case "export" -> export(args[1], args[2], args[3]);
            case "opensave" -> openSave(args[1], args[2]);
            default -> throw new IllegalArgumentException(args[0]);
        }
    }

    private static World2 load(String path) throws Exception {
        final var io = new WorldIO();
        try (var in = new FileInputStream(path)) { io.load(in); }
        return io.getWorld();
    }

    private static void openSave(String source, String target) throws Exception {
        final long start = System.nanoTime();
        final var world = load(source);
        final long loaded = System.nanoTime();
        try (var out = new FileOutputStream(target)) { new WorldIO(world).save(out); }
        final long saved = System.nanoTime();
        System.out.printf(java.util.Locale.ROOT, "load %.3f save %.3f%n", (loaded - start) / 1e9, (saved - loaded) / 1e9);
    }

    private static void export(String source, String folder, String mode) throws Exception {
        final boolean parity = mode.equals("parity"), fixed = parity || mode.equals("fullparity");
        final long start = System.nanoTime();
        final var world = load(source);
        final long loaded = System.nanoTime();
        // Same fixed seeds as the parity fixtures, so a byte comparison with the native export is possible.
        final var plantRandom = Plants.class.getDeclaredField("RANDOM");
        plantRandom.setAccessible(true);
        ((Random) plantRandom.get(null)).setSeed(world.getDimension(Dimension.Anchor.NORMAL_DETAIL).getSeed());
        final var fluidRandom = MC118AnvilChunk.class.getDeclaredField("RANDOM");
        fluidRandom.setAccessible(true);
        ((Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
        final Set<WorldExportSettings.Step> skip = parity ? Set.of(WorldExportSettings.Step.CAVES, WorldExportSettings.Step.LIGHTING,
                WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES) : Set.of();
        final var output = Files.createDirectories(Path.of(folder)).toFile();
        new JavaWorldExporter(world, new WorldExportSettings(null, null, skip)).export(output, world.getName(), null, null);
        final long exported = System.nanoTime();
        System.out.printf(java.util.Locale.ROOT, "load %.3f export %.3f%n", (loaded - start) / 1e9, (exported - loaded) / 1e9);
        if (fixed) { normalizeClock(output.toPath().resolve(world.getName())); }
    }

    private static void build(int tiles, String path) throws Exception {
        // -Dbench.platform=1.12 builds a Minecraft 1.12 map; -Dbench.frost=true paints Frost across the region borders.
        final boolean legacy = "1.12".equals(System.getProperty("bench.platform"));
        final boolean frost = Boolean.getBoolean("bench.frost");
        final var factory = legacy ? TileFactoryFactory.createNoiseTileFactory(SEED, Terrain.GRASS, 0, 256, 58, 62, false, true, 20f, 1.0)
                                   : TileFactoryFactory.createNoiseTileFactory(SEED, Terrain.GRASS, -64, 320, 58, 62, false, true, 20f, 1.0);
        final var world = new World2(legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11, SEED, factory);
        world.setName("Bench " + tiles * 128);
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        final var id = Dimension.class.getDeclaredField("id");
        id.setAccessible(true);
        id.set(surface, new UUID(0x4242424242424242L, 0x8000000000004242L));
        for (int tz = 0; tz < tiles; tz++) {
            for (int tx = 0; tx < tiles; tx++) { surface.addTile(factory.createTile(tx, tz)); }
        }

        final var layerId = Layer.class.getDeclaredField("id");
        layerId.setAccessible(true);
        final var meadow = new PlantLayer("Meadow", "Grass and flowers", Color.GREEN);
        layerId.set(meadow, "Bench plants meadow");
        plant(meadow, 0, 40, 1, 1);
        plant(meadow, 1, 10, 1, 1);
        plant(meadow, 5, 5, 1, 1);
        final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
        final var trees = new ArrayList<WPObject>();
        for (var name : List.of("cedar.bo2", "holly.bo2", "candelabra.bo2")) {
            final var object = Bo2Object.load(objects.resolve(name).toFile());
            object.setAttribute(WPObject.ATTRIBUTE_FILE, null);
            trees.add(object);
        }
        final var forest = new Bo2Layer(new Bo2ObjectTube("Forest", trees), "Bench forest", Color.GREEN.darker());
        layerId.set(forest, "Bench objects forest");
        forest.setDensity(8);
        surface.setCustomLayers(new ArrayList<>(List.of(meadow, forest)));

        final Terrain[] mix = {Terrain.GRASS, Terrain.PODZOL, Terrain.DESERT, Terrain.ROCK, Terrain.MESA, Terrain.SNOW};
        final int size = tiles * 128;
        for (int z = 0; z < size; z++) {
            for (int x = 0; x < size; x++) {
                final int cell = ((x >> 6) * 7 + (z >> 6) * 13) % mix.length;
                if (mix[cell] != Terrain.GRASS) { surface.setTerrainAt(x, z, mix[cell]); }
                if (((x >> 5) + (z >> 5)) % 5 == 0) { surface.setLayerValueAt(Caverns.INSTANCE, x, z, 8); }
                if (((x >> 5) * 3 + (z >> 5)) % 7 == 0) { surface.setLayerValueAt(Caves.INSTANCE, x, z, 10); }
                if (frost && ((x >= 448 && x < 576) || (z >= 448 && z < 576))) { surface.setBitLayerValueAt(Frost.INSTANCE, x, z, true); }
                if (mix[cell] == Terrain.GRASS) {
                    if (((x >> 4) + (z >> 4)) % 3 == 0) { surface.setBitLayerValueAt(meadow, x, z, true); }
                    else if (((x >> 4) * 5 + (z >> 4)) % 4 == 0) { surface.setLayerValueAt(forest, x, z, 6); }
                    else if (!frost) {
                        // The built-in tree layers: deciduous, jungle and swamp patches on Grass.
                        final int patch = ((x >> 5) * 11 + (z >> 5) * 5) % 6;
                        if (patch < 3) { surface.setLayerValueAt(DeciduousForest.INSTANCE, x, z, 4 + patch * 4); }
                        else if (patch == 3) { surface.setLayerValueAt(org.pepsoft.worldpainter.layers.Jungle.INSTANCE, x, z, 12); }
                        else if (patch == 4) { surface.setLayerValueAt(org.pepsoft.worldpainter.layers.SwampLand.INSTANCE, x, z, 10); }
                    }
                } else if (!frost && (mix[cell] == Terrain.PODZOL || mix[cell] == Terrain.SNOW)) {
                    surface.setLayerValueAt(org.pepsoft.worldpainter.layers.PineForest.INSTANCE, x, z, mix[cell] == Terrain.PODZOL ? 9 : 5);
                }
            }
        }
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(path)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    private static void plant(PlantLayer layer, int index, int occurrence, int from, int to) throws Exception {
        final var setting = new PlantLayer.PlantSettings();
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

    private static void fixTimestamp(byte[] nbt, String tag) {
        final byte[] name = tag.getBytes(java.nio.charset.StandardCharsets.US_ASCII);
        final byte[] marker = ByteBuffer.allocate(3 + name.length).put((byte) 4).putShort((short) name.length).put(name).array();
        for (int i = 0; i <= nbt.length - marker.length - 8; i++) {
            if (java.util.Arrays.equals(nbt, i, i + marker.length, marker, 0, marker.length)) {
                ByteBuffer.wrap(nbt).putLong(i + marker.length, FIXED_TIME);
                return;
            }
        }
    }

    private static void normalizeClock(Path world) throws Exception {
        final Path path = world.resolve("level.dat");
        final byte[] level;
        try (var in = new GZIPInputStream(Files.newInputStream(path))) { level = in.readAllBytes(); }
        fixTimestamp(level, "LastPlayed");
        try (var out = new GZIPOutputStream(Files.newOutputStream(path))) { out.write(level); }
        Files.write(world.resolve("session.lock"), ByteBuffer.allocate(8).putLong(FIXED_TIME).array());
        try (var files = Files.walk(world)) {
            for (var region : files.filter(entry -> entry.toString().endsWith(".mca")).toList()) {
                try (var file = new java.io.RandomAccessFile(region.toFile(), "rw")) {
                    for (int slot = 0; slot < 1024; slot++) {
                        file.seek(4L * slot);
                        if (file.readInt() != 0) {
                            file.seek(4096 + 4L * slot);
                            file.writeInt((int) (FIXED_TIME / 1000));
                        }
                    }
                }
            }
        }
    }
}
