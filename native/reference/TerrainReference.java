import java.io.BufferedOutputStream;
import java.io.DataOutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import org.pepsoft.worldpainter.HeightMapTileFactory;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.Tile;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.layers.FloodWithLava;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.themes.SimpleTheme;

/** Runs only as a test oracle with the official WorldPainter distribution. */
public final class TerrainReference {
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
        System.out.printf("Terrain ordinals: %d %d %d%n", Terrain.BEACHES.ordinal(),
                Terrain.PERMADIRT.ordinal(), Terrain.STONE_MIX.ordinal());
    }
}
