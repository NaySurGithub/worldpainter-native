import java.nio.file.Files;
import java.nio.file.Path;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.HeightMapExporter;
import org.pepsoft.worldpainter.layers.NotPresent;

import static org.pepsoft.worldpainter.exporting.HeightMapExporter.Format.*;

/** Runs only as a test oracle with the official WorldPainter distribution. */
public final class HeightMapReference {
    private static void write(Dimension dimension, HeightMapExporter.Format format, Path file) {
        if (!new HeightMapExporter(dimension, format).exportToFile(file.toFile())) {
            throw new IllegalStateException("No writer for " + file);
        }
    }

    public static void main(String[] args) throws Exception {
        final Path directory = Files.createDirectories(Path.of(args[0]));
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE,
                -64, 320, 58, 62, false, false);
        final var world = new World2(DefaultPlugin.JAVA_ANVIL_1_21_11, 123L, factory);
        final var dimension = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        for (int tileX : new int[]{-1, 1}) {
            final var tile = factory.createTile(tileX, 2);
            dimension.addTile(tile);
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    tile.setRawHeight(x, z, (x * 341 + z * 201 + (x * z % 127) * 47 + (tileX + 1) * 233) % 62593);
                }
            }
        }
        write(dimension, INTEGER_LOW_RESOLUTION, directory.resolve("integer-low-8.png"));
        write(dimension, INTEGER_LOW_RESOLUTION, directory.resolve("integer-low-8.tiff"));
        write(dimension, INTEGER_HIGH_RESOLUTION, directory.resolve("integer-high-16.png"));
        write(dimension, INTEGER_HIGH_RESOLUTION, directory.resolve("integer-high-16.tiff"));
        dimension.getTileForEditing(-1, 2).setRawHeight(0, 0, (301 + 64) * 256 + 255);
        write(dimension, INTEGER_LOW_RESOLUTION, directory.resolve("integer-low-16.png"));
        write(dimension, INTEGER_LOW_RESOLUTION, directory.resolve("integer-low-16.tiff"));
        write(dimension, INTEGER_HIGH_RESOLUTION, directory.resolve("integer-high-32.tiff"));

        final var oldFactory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE,
                0, 256, 58, 62, false, false);
        final var oldWorld = new World2(DefaultPlugin.JAVA_ANVIL_1_17, 123L, oldFactory);
        final var oldDimension = oldWorld.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var oldTile = oldFactory.createTile(-1, -2);
        oldDimension.addTile(oldTile);
        oldTile.setRawHeight(0, 0, 42428);
        oldTile.setBitLayerValue(NotPresent.INSTANCE, 0, 0, true);
        try (var file = Files.newOutputStream(directory.resolve("legacy-heightmap.world"))) {
            new WorldIO(oldWorld).save(file);
        }
        write(oldDimension, INTEGER_HIGH_RESOLUTION, directory.resolve("legacy-heightmap.png"));
    }
}
