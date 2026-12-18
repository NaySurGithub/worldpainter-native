import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;
import java.io.RandomAccessFile;
import java.util.Set;
import java.util.UUID;
import java.util.zip.GZIPInputStream;
import java.util.zip.GZIPOutputStream;
import org.pepsoft.minecraft.MC118AnvilChunk;
import org.pepsoft.minecraft.MC115AnvilChunk;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.WPContext;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.JavaWorldExporter;
import org.pepsoft.worldpainter.exporting.WorldExportSettings;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.merging.JavaWorldMerger;
import org.pepsoft.worldpainter.plugins.WPPluginManager;

// Reference data for merging a WorldPainter project into an existing Minecraft save (JavaWorldMerger).
//   edit <in.world> <out.world>                 raise, lower, repaint and frost parts of the surface
//   export <in.world> <dir>                     export with the controlled settings (the "existing" save)
//   merge <project.world> <save dir> <variant>  merge into the save in place; variant is one of
//                                               default, replace, blocks, clear, underground
// Exports and merges skip caves, lighting, leaf distances and resources, and pin the clock, like the other harnesses.
public class MergeReference {
    private static final long FIXED_TIME = 1700000000000L;
    private static String[] legacyIds = {"Chest", "Sign"};
    private static final Set<WorldExportSettings.Step> SKIPPED = Set.of(WorldExportSettings.Step.CAVES,
            WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES);
    // Variants ending in "-lit" keep lighting and leaf distances.
    private static final Set<WorldExportSettings.Step> SKIPPED_LIT = Set.of(WorldExportSettings.Step.CAVES,
            WorldExportSettings.Step.RESOURCES);

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), WPContext.INSTANCE);
        if (args[0].equals("inject-block-entities")) {
            // inject-block-entities <save> <x> <y> <z>: add a chest block entity at x, y, z (not a chest) and a second
            // sign entity on top of an existing position, to exercise MCNamedBlocksChunk.normalise.
            // Optional fifth and sixth arguments name the two ids for a Beta save (default Chest and Sign).
            legacyIds = args.length > 6 ? new String[]{args[5], args[6]} : new String[]{"Chest", "Sign"};
            injectBlockEntities(new File(args[1]), Integer.parseInt(args[2]), Integer.parseInt(args[3]), Integer.parseInt(args[4]));
            return;
        }
        final World2 world = load(args[1]);
        final var fluidRandom = MC118AnvilChunk.class.getDeclaredField("RANDOM");
        fluidRandom.setAccessible(true);
        ((java.util.Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
        // MC115AnvilChunk (Minecraft 1.15 to 1.17) keeps its own liquid tick random.
        final var fluidRandom115 = MC115AnvilChunk.class.getDeclaredField("RANDOM");
        fluidRandom115.setAccessible(true);
        ((java.util.Random) fluidRandom115.get(null)).setSeed(FIXED_TIME);
        final var plantRandom = org.pepsoft.worldpainter.layers.plants.Plants.class.getDeclaredField("RANDOM");
        plantRandom.setAccessible(true);
        ((java.util.Random) plantRandom.get(null)).setSeed(world.getDimension(Dimension.Anchor.NORMAL_DETAIL).getSeed());
        switch (args[0]) {
            case "edit" -> {
                final Dimension surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                for (int x = 20; x < 44; x++) {
                    for (int z = 20; z < 44; z++) {
                        surface.setHeightAt(x, z, surface.getHeightAt(x, z) + 9);
                    }
                }
                for (int x = 70; x < 90; x++) {
                    for (int z = 60; z < 84; z++) {
                        surface.setHeightAt(x, z, surface.getHeightAt(x, z) - 7);
                        surface.setTerrainAt(x, z, Terrain.SAND);
                    }
                }
                for (int x = 100; x < 120; x++) {
                    for (int z = 10; z < 30; z++) {
                        surface.setBitLayerValueAt(Frost.INSTANCE, x, z, true);
                    }
                }
                for (int x = 5; x < 9; x++) {
                    for (int z = 100; z < 104; z++) {
                        surface.setBitLayerValueAt(org.pepsoft.worldpainter.layers.Void.INSTANCE, x, z, true);
                    }
                }
                try (var out = new FileOutputStream(args[2])) { new WorldIO(world).save(out); }
            }
            case "edit-master" -> {
                // edit-master <in.world> <out.world>: for TerrainReference's Master fixture, raise part of the detail tile
                // and of the Master tile it falls back to.
                final Dimension surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                for (int x = -2030; x < -2000; x++) {
                    for (int z = 140; z < 170; z++) {
                        surface.setHeightAt(x, z, surface.getHeightAt(x, z) + 9);
                        surface.setTerrainAt(x, z, Terrain.SAND);
                    }
                }
                final Dimension master = world.getDimension(Dimension.Anchor.NORMAL_MASTER);
                for (int x = -100; x < -60; x++) {
                    for (int z = 30; z < 60; z++) {
                        master.setHeightAt(x, z, master.getHeightAt(x, z) + 5);
                    }
                }
                try (var out = new FileOutputStream(args[2])) { new WorldIO(world).save(out); }
            }
            case "shift" -> {
                // shift <in.world> <out.world> <east>: moves the whole world east, like the Shift world dialog.
                world.transform(new org.pepsoft.worldpainter.Translation(Integer.parseInt(args[3]), 0), null);
                try (var out = new FileOutputStream(args[2])) { new WorldIO(world).save(out); }
            }
            case "export" -> {
                final var folder = Files.createDirectories(Path.of(args[2])).toFile();
                new JavaWorldExporter(world, new WorldExportSettings(null, null, SKIPPED)).export(folder, world.getName(), null, null);
                normalizeClock(folder.toPath().resolve(world.getName()));
            }
            case "merge" -> {
                final File save = new File(args[2]);
                final File backup = new File(save.getParentFile(), save.getName() + ".backup");
                final boolean lit = args[3].endsWith("-lit");
                final String variant = lit ? args[3].substring(0, args[3].length() - 4) : args[3];
                final var merger = new JavaWorldMerger(world, new WorldExportSettings(null, null, lit ? SKIPPED_LIT : SKIPPED), save, world.getPlatform());
                switch (variant) {
                    case "default" -> {
                        merger.setMergeBlocksAboveGround(true);
                        merger.setMergeBlocksUnderground(true);
                        merger.setMergeBiomesAboveGround(true);
                    }
                    case "replace" -> merger.setReplaceChunks(true);
                    case "blocks" -> {
                        // For platforms without biomes (Minecraft Beta).
                        merger.setMergeBlocksAboveGround(true);
                        merger.setMergeBlocksUnderground(true);
                    }
                    case "clear" -> {
                        merger.setMergeBlocksAboveGround(true);
                        merger.setMergeBiomesAboveGround(true);
                        merger.setMergeBiomesUnderground(true);
                        merger.setClearTrees(true);
                        merger.setClearVegetation(true);
                        merger.setClearManMadeAboveGround(true);
                        merger.setClearManMadeBelowGround(true);
                        merger.setClearResources(true);
                        merger.setFillCaves(true);
                        merger.setSurfaceMergeDepth(3);
                    }
                    case "underground" -> {
                        merger.setMergeBlocksUnderground(true);
                        merger.setMergeBiomesUnderground(true);
                    }
                    default -> throw new IllegalArgumentException(args[3]);
                }
                merger.performSanityChecks();
                merger.merge(backup, null);
                if (merger.getWarnings() != null) { System.out.println("Warnings: " + merger.getWarnings()); }
                normalizeClock(save.toPath());
            }
            default -> throw new IllegalArgumentException(args[0]);
        }
    }

    private static void injectBlockEntities(File save, int x, int y, int z) throws Exception {
        final var beta = new File(save, "region/r." + (x >> 9) + "." + (z >> 9) + ".mcr");
        if (beta.isFile()) {
            injectLegacyBlockEntities(beta, x, y, z);
            return;
        }
        final var regionFile = new File(save, "region/r." + (x >> 9) + "." + (z >> 9) + ".mca");
        try (var region = new org.pepsoft.minecraft.RegionFile(regionFile)) {
            final int chunkX = (x >> 4) & 31, chunkZ = (z >> 4) & 31;
            final org.jnbt.CompoundTag root;
            try (var in = new org.jnbt.NBTInputStream(region.getChunkDataInputStream(chunkX, chunkZ))) { root = (org.jnbt.CompoundTag) in.readTag(); }
            final var entities = new java.util.ArrayList<org.jnbt.CompoundTag>();
            final var list = (org.jnbt.ListTag<org.jnbt.CompoundTag>) root.getTag("block_entities");
            if (list != null) { entities.addAll(list.getValue()); }
            for (int i = 0; i < 2; i++) {
                final var tags = new java.util.HashMap<String, org.jnbt.Tag>();
                tags.put("id", new org.jnbt.StringTag("id", i == 0 ? "minecraft:chest" : "minecraft:sign"));
                tags.put("x", new org.jnbt.IntTag("x", x));
                tags.put("y", new org.jnbt.IntTag("y", y + i * 0));
                tags.put("z", new org.jnbt.IntTag("z", z));
                tags.put("keepPacked", new org.jnbt.ByteTag("keepPacked", (byte) 0));
                entities.add(new org.jnbt.CompoundTag("", tags));
            }
            root.setTag("block_entities", new org.jnbt.ListTag<>("block_entities", org.jnbt.CompoundTag.class, entities));
            try (var out = new org.jnbt.NBTOutputStream(region.getChunkDataOutputStream(chunkX, chunkZ))) { out.writeTag(root); }
        }
    }

    // The same for a Beta (McRegion) save: the tile entities sit under Level with Beta's ids.
    private static void injectLegacyBlockEntities(File regionFile, int x, int y, int z) throws Exception {
        try (var region = new org.pepsoft.minecraft.RegionFile(regionFile)) {
            final int chunkX = (x >> 4) & 31, chunkZ = (z >> 4) & 31;
            final org.jnbt.CompoundTag root;
            try (var in = new org.jnbt.NBTInputStream(region.getChunkDataInputStream(chunkX, chunkZ))) { root = (org.jnbt.CompoundTag) in.readTag(); }
            final var level = (org.jnbt.CompoundTag) root.getTag("Level");
            final var entities = new java.util.ArrayList<org.jnbt.CompoundTag>();
            final var list = (org.jnbt.ListTag<org.jnbt.CompoundTag>) level.getTag("TileEntities");
            if (list != null) { entities.addAll(list.getValue()); }
            for (int i = 0; i < 2; i++) {
                final var tags = new java.util.HashMap<String, org.jnbt.Tag>();
                tags.put("id", new org.jnbt.StringTag("id", legacyIds[i]));
                tags.put("x", new org.jnbt.IntTag("x", x));
                tags.put("y", new org.jnbt.IntTag("y", y));
                tags.put("z", new org.jnbt.IntTag("z", z));
                entities.add(new org.jnbt.CompoundTag("", tags));
            }
            level.setTag("TileEntities", new org.jnbt.ListTag<>("TileEntities", org.jnbt.CompoundTag.class, entities));
            try (var out = new org.jnbt.NBTOutputStream(region.getChunkDataOutputStream(chunkX, chunkZ))) { out.writeTag(root); }
        }
    }

    private static World2 load(String path) throws Exception {
        final var io = new WorldIO();
        try (var in = new FileInputStream(path)) { io.load(in); }
        return io.getWorld();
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
