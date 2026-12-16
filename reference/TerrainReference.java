import java.awt.Point;
import java.io.BufferedOutputStream;
import java.io.DataOutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import org.pepsoft.worldpainter.HeightMapTileFactory;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Overlay;
import org.pepsoft.worldpainter.exporting.FlatteningDimension;
import org.pepsoft.worldpainter.ScaledDimension;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.Tile;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.layers.FloodWithLava;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.layers.NotPresent;
import org.pepsoft.worldpainter.layers.Resources;
import org.pepsoft.worldpainter.themes.SimpleTheme;

/** Runs only as a test oracle with the official WorldPainter distribution. */
public final class TerrainReference {
    private static void writeMaster(Path directory) throws Exception {
        Configuration.setInstance(new Configuration());
        final var detailFactory = TileFactoryFactory.createFlatTileFactory(-567L, Terrain.GRASS, -64, 320, 88, 62, false, false);
        final var masterFactory = TileFactoryFactory.createFlatTileFactory(-567L, Terrain.GRASS, -64, 320, 63, 60, false, false);
        final var project = new World2(DefaultPlugin.JAVA_ANVIL_1_21_11, -567L, detailFactory);
        final var detail = project.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var detailTile = detailFactory.createTile(-16, 1);
        detailTile.setBitLayerValue(NotPresent.INSTANCE, 0, 0, true);
        detail.addTile(detailTile);
        project.setName("Master Fixture");
        project.setSpawnPoint(new Point(-1984, 192));
        final var master = new Dimension(project, "Overworld Master", -567L, masterFactory, Dimension.Anchor.NORMAL_MASTER);
        master.setScale(16);
        final var masterTile = masterFactory.createTile(-1, 0);
        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                masterTile.setHeight(x, z, 63 + (x * 7 % 33 - z * 11 % 31) * 0.375f);
                masterTile.setTerrain(x, z, (x + z) % 4 == 0 ? Terrain.BEACHES : Terrain.GRASS);
                masterTile.setWaterLevel(x, z, 60 + (x + z) % 3);
                masterTile.setLayerValue(Resources.INSTANCE, x, z, (x * z + z) % 16);
            }
        }
        master.addTile(masterTile);
        final var referenceImage = new Overlay(directory.resolve("master-reference.png").toFile());
        referenceImage.setScale(1.25f);
        referenceImage.setTransparency(0.625f);
        referenceImage.setOffsetX(-112);
        referenceImage.setOffsetY(28);
        master.addOverlay(referenceImage);
        master.setOverlaysEnabled(true);
        project.addDimension(master);
        final var combined = new FlatteningDimension(detail, new ScaledDimension(master, 16));
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("master-terrain.bin"))))) {
            for (int z = 128; z < 256; z++) {
                for (int x = -2048; x < -1792; x++) {
                    final Tile tile = combined.getTile(x >> 7, z >> 7);
                    out.writeInt(tile.getRawHeight(x & 127, z & 127));
                    out.writeShort(tile.getWaterLevel(x & 127, z & 127));
                    out.writeByte(tile.getTerrain(x & 127, z & 127).ordinal());
                    out.writeByte(tile.getLayerValue(Resources.INSTANCE, x & 127, z & 127));
                }
            }
        }
        try (var out = Files.newOutputStream(directory.resolve("master-terrain.world"))) { new WorldIO(project).save(out); }
    }

    private static void writeTile(Path directory, String name, HeightMapTileFactory factory, int x, int z)
            throws Exception {
        final Tile tile = factory.createTile(x, z);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve(name))))) {
            for (int localZ = 0; localZ < 128; localZ++) {
                for (int localX = 0; localX < 128; localX++) {
                    out.writeInt(tile.getRawHeight(localX, localZ));
                    out.writeShort(tile.getWaterLevel(localX, localZ));
                    out.writeByte(tile.getTerrain(localX, localZ).ordinal());
                    out.writeBoolean(tile.getBitLayerValue(FloodWithLava.INSTANCE, localX, localZ));
                    out.writeBoolean(tile.getBitLayerValue(Frost.INSTANCE, localX, localZ));
                }
            }
        }
    }

    public static void main(String[] args) throws Exception {
        final Path directory = Files.createDirectories(Path.of(args[0]));
        writeTile(directory, "flat.bin", TileFactoryFactory.createFlatTileFactory(123L, Terrain.GRASS,
                -64, 320, 58, 62, false, true), 0, 0);
        writeTile(directory, "beach.bin", TileFactoryFactory.createFlatTileFactory(-453L, Terrain.GRASS,
                -64, 320, 61, 62, true, true), -1, 0);
        writeTile(directory, "noise.bin", TileFactoryFactory.createNoiseTileFactory(82763L, Terrain.GRASS,
                -64, 320, 58, 62, false, true, 20.0f, 1.0), -3, 5);
        writeTile(directory, "noise-scaled.bin", TileFactoryFactory.createNoiseTileFactory(-193476234L, Terrain.GRASS,
                -64, 320, 51, 60, false, true, 46.25f, 0.875), 2, -2);
        final var random = SimpleTheme.class.getDeclaredField("random");
        random.setAccessible(true);
        ((java.util.Random) random.get(null)).setSeed(156L);
        writeTile(directory, "alpine.bin", TileFactoryFactory.createNoiseTileFactory(12598L, Terrain.GRASS,
                -64, 320, 206, 62, false, false, 32.0f, 0.75), 3, 0);
        writeTile(directory, "slopes.bin", TileFactoryFactory.createNoiseTileFactory(-654560L, Terrain.GRASS,
                -64, 320, 129, 62, false, false, 45.0f, 0.9), -1, -3);
        writeMaster(directory);
        System.out.printf("Terrain ordinals: %d %d %d%n", Terrain.BEACHES.ordinal(),
                Terrain.PERMADIRT.ordinal(), Terrain.STONE_MIX.ordinal());
    }
}
