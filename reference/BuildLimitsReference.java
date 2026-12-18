import java.awt.Point;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.ObjectOutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Date;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.zip.GZIPInputStream;
import java.util.zip.GZIPOutputStream;
import java.util.zip.ZipInputStream;
import org.pepsoft.minecraft.MC118AnvilChunk;
import org.pepsoft.minecraft.SuperflatPreset;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.HeightTransform;
import org.pepsoft.worldpainter.Platform;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.Tile;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.WPContext;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.JavaWorldExporter;
import org.pepsoft.worldpainter.exporting.WorldExportSettings;
import org.pepsoft.worldpainter.layers.Resources;
import org.pepsoft.worldpainter.platforms.JavaPlatformProvider;
import org.pepsoft.worldpainter.plugins.PlatformManager;
import org.pepsoft.worldpainter.plugins.WPPluginManager;
import org.pepsoft.worldpainter.themes.SimpleTheme;
import org.pepsoft.worldpainter.util.WorldUtils;

/**
 * Build limit fixtures (Change height: WorldUtils.resizeWorld and ChangeHeightDialog.changePlatform).
 *
 * world <platform id> <out.world>                                   a two-tile hilly project at the platform's standard limits
 * resize <in.world> <out.world> <min> <max> <percent> <shift> <adjust 0|1> [platform id]
 *                                                                   retarget (like changePlatform) and resize, then save
 * export <in.world> <folder>                                        export with caves, lighting, leaves and resources off
 * datapack <platform id> <min> <max>                                print the worldpainter.zip datapack entries
 */
public final class BuildLimitsReference {
    private static final long FIXED_TIME = 1700000000000L;

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), WPContext.INSTANCE);
        switch (args[0]) {
            case "world" -> build(platform(args[1]), args[2]);
            case "resize" -> {
                final var world = load(args[1]);
                final boolean adjust = args[7].equals("1");
                if (args.length > 8) { changePlatform(world, platform(args[8]), adjust); }
                final int percent = Integer.parseInt(args[5]), shift = Integer.parseInt(args[6]);
                final HeightTransform transform = HeightTransform.get(percent, shift);
                WorldUtils.resizeWorld(world, transform, Integer.parseInt(args[3]), Integer.parseInt(args[4]), adjust, null);
                write(args[2], world);
            }
            case "export" -> {
                final var world = load(args[1]);
                final var folder = Files.createDirectories(Path.of(args[2])).toFile();
                final var fluidRandom = MC118AnvilChunk.class.getDeclaredField("RANDOM");
                fluidRandom.setAccessible(true);
                ((java.util.Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
                // MC115AnvilChunk (Minecraft 1.15 to 1.17) keeps its own liquid tick random.
                final var fluidRandom115 = org.pepsoft.minecraft.MC115AnvilChunk.class.getDeclaredField("RANDOM");
                fluidRandom115.setAccessible(true);
                ((java.util.Random) fluidRandom115.get(null)).setSeed(FIXED_TIME);
                // Kelp and other plants draw from this shared generator; the native exporter seeds its own the same.
                final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
                plantRandom.setAccessible(true);
                ((java.util.Random) plantRandom.get(null)).setSeed(world.getDimension(Dimension.Anchor.NORMAL_DETAIL).getSeed());
                new JavaWorldExporter(world, new WorldExportSettings(null, null, Set.of(WorldExportSettings.Step.CAVES,
                        WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES)))
                        .export(folder, world.getName(), null, null);
                normalizeClock(folder.toPath().resolve(world.getName()));
            }
            case "datapack" -> {
                final var platform = platform(args[1]);
                final var provider = (JavaPlatformProvider) PlatformManager.getInstance().getPlatformProvider(platform);
                final var out = new java.io.ByteArrayOutputStream();
                provider.createWorldPainterDataPack(platform, Integer.parseInt(args[2]), Integer.parseInt(args[3])).write(out);
                try (var zip = new ZipInputStream(new java.io.ByteArrayInputStream(out.toByteArray()))) {
                    for (var entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                        System.out.println("== " + entry.getName());
                        System.out.print(new String(zip.readAllBytes(), java.nio.charset.StandardCharsets.UTF_8));
                        System.out.println();
                    }
                }
            }
            default -> throw new IllegalArgumentException(args[0]);
        }
    }

    private static Platform platform(String id) {
        return PlatformManager.getInstance().getAllPlatforms().stream().filter(platform -> platform.id.equals(id)).findFirst().orElseThrow();
    }

    private static void build(Platform platform, String path) throws Exception {
        final int minHeight = platform.minHeights.length > 1 ? -64 : platform.minHeights[0], maxHeight = platform.standardMaxHeight;
        final var factory = TileFactoryFactory.createFlatTileFactory(321L, Terrain.GRASS, minHeight, maxHeight, 60, 62, false, false);
        factory.setTheme(SimpleTheme.createSingleTerrain(Terrain.GRASS, minHeight, maxHeight, 62));
        final var world = new World2(platform, 321L, factory);
        world.setName("Controlled Limits");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setTopLayerMinDepth(3);
        surface.setTopLayerVariation(0);
        final Tile tile = factory.createTile(0, 0), second = factory.createTile(1, 0);
        surface.addTile(tile);
        surface.addTile(second);
        for (Tile area : new Tile[] {tile, second}) {
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) {
                    // Heights from near the bottom to near the top of the standard range, with fractional steps.
                    final float height = minHeight + 2 + ((x * 37 + z * 11 + area.getX() * 53) % ((maxHeight - minHeight - 6) * 4)) / 4f;
                    area.setHeight(x, z, height);
                    area.setTerrain(x, z, (x / 16 + z / 16) % 3 == 0 ? Terrain.STONE : (x / 8) % 2 == 0 ? Terrain.SAND : Terrain.GRASS);
                    area.setWaterLevel(x, z, height < 62 ? 62 : minHeight);
                }
            }
        }
        write(path, world);
    }

    // ChangeHeightDialog.changePlatform.
    private static void changePlatform(World2 world, Platform newPlatform, boolean transformLayers) {
        final Platform oldPlatform = world.getPlatform();
        if (newPlatform == oldPlatform) { return; }
        world.setPlatform(newPlatform);
        if (transformLayers) {
            for (Dimension dim : world.getDimensions()) {
                if (dim.getGenerator() instanceof org.pepsoft.minecraft.SuperflatGenerator generator && generator.getSettings() != null) {
                    final boolean wasLegacy = oldPlatform == DefaultPlugin.JAVA_MCREGION || oldPlatform == DefaultPlugin.JAVA_ANVIL;
                    final boolean isLegacy = newPlatform == DefaultPlugin.JAVA_MCREGION || newPlatform == DefaultPlugin.JAVA_ANVIL;
                    for (SuperflatPreset.Layer layer : generator.getSettings().getLayers()) {
                        if (wasLegacy && !isLegacy) {
                            if (layer.getMaterialName().equals("minecraft:grass")) { layer.setMaterialName("minecraft:grass_block"); }
                            else if (layer.getMaterialName().equals("minecraft:snow_layer")) { layer.setMaterialName("minecraft:snow"); }
                        } else if (!wasLegacy && isLegacy) {
                            if (layer.getMaterialName().equals("minecraft:grass_block")) { layer.setMaterialName("minecraft:grass"); }
                            else if (layer.getMaterialName().equals("minecraft:snow")) { layer.setMaterialName("minecraft:snow_layer"); }
                        }
                    }
                }
                dim.getAllLayerSettings().forEach((layer, settings) -> settings.setPlatform(newPlatform));
            }
        }
    }

    private static World2 load(String path) throws Exception {
        final var io = new WorldIO();
        try (var source = new FileInputStream(path)) { io.load(source); }
        return io.getWorld();
    }

    @SuppressWarnings("unchecked")
    private static void write(String path, World2 world) throws Exception {
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(path)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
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

    private static void normalizeClock(Path world) throws Exception {
        final Path path = world.resolve("level.dat");
        final byte[] level;
        try (var in = new GZIPInputStream(Files.newInputStream(path))) { level = in.readAllBytes(); }
        fixTimestamp(level, "LastPlayed");
        try (var out = new GZIPOutputStream(Files.newOutputStream(path))) { out.write(level); }
        Files.write(world.resolve("session.lock"), ByteBuffer.allocate(8).putLong(FIXED_TIME).array());
        try (var files = Files.walk(world)) {
            for (var region : files.filter(entry -> entry.toString().endsWith(".mca")).toList()) {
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
        }
    }
}
