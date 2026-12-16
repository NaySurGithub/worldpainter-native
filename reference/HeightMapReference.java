import java.awt.image.BufferedImage;
import java.io.DataOutputStream;
import java.io.BufferedOutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import javax.imageio.ImageIO;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.HeightMapExporter;
import org.pepsoft.worldpainter.heightMaps.BitmapHeightMap;
import org.pepsoft.worldpainter.heightMaps.TransformingHeightMap;
import org.pepsoft.worldpainter.importing.HeightMapImporter;
import org.pepsoft.worldpainter.layers.NotPresent;
import org.pepsoft.worldpainter.layers.Void;
import org.pepsoft.worldpainter.themes.SimpleTheme;

import static org.pepsoft.worldpainter.exporting.HeightMapExporter.Format.*;

/** Runs only as a test oracle with the official WorldPainter distribution. */
public final class HeightMapReference {
    private static void write(Dimension dimension, HeightMapExporter.Format format, Path file) {
        if (!new HeightMapExporter(dimension, format).exportToFile(file.toFile())) {
            throw new IllegalStateException("No writer for " + file);
        }
    }

    private static void importMap(Path image, Path output, int offsetX, int offsetY,
                                  double imageHigh, int worldLow, int worldHigh, boolean voidBelow) throws Exception {
        final var platform = DefaultPlugin.JAVA_ANVIL_1_21_11;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.GRASS, -64, 320, 58, 62, false, false);
        factory.setTheme(SimpleTheme.createSingleTerrain(Terrain.GRASS, -64, 320, 62));
        final var world = new World2(platform, 123L, factory);
        final var dimension = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var bitmap = BitmapHeightMap.build().withImage(ImageIO.read(image.toFile())).withFile(image.toFile()).now();
        final var importer = new HeightMapImporter();
        importer.setPlatform(platform);
        importer.setTileFactory(factory);
        importer.setHeightMap(TransformingHeightMap.build().withHeightMap(bitmap).withOffset(offsetX, offsetY).now());
        importer.setImageFile(image.toFile());
        importer.setMinHeight(-64);
        importer.setMaxHeight(320);
        importer.setImageLowLevel(0);
        importer.setImageHighLevel(imageHigh);
        importer.setWorldLowLevel(worldLow);
        importer.setWorldHighLevel(worldHigh);
        importer.setWorldWaterLevel(62);
        importer.setVoidBelow(voidBelow);
        importer.setVoidBelowLevel(11);
        importer.importToDimension(dimension, true, null);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(output)))) {
            out.writeInt(dimension.getLowestX() * 128);
            out.writeInt(dimension.getLowestY() * 128);
            out.writeInt(dimension.getWidth() * 128);
            out.writeInt(dimension.getHeight() * 128);
            for (int z = dimension.getLowestY() * 128; z < (dimension.getHighestY() + 1) * 128; z++) {
                for (int x = dimension.getLowestX() * 128; x < (dimension.getHighestX() + 1) * 128; x++) {
                    final var tile = dimension.getTile(x >> 7, z >> 7);
                    out.writeInt(tile.getRawHeight(x & 127, z & 127));
                    out.writeShort(tile.getWaterLevel(x & 127, z & 127));
                    out.writeByte(tile.getTerrain(x & 127, z & 127).ordinal());
                    out.writeBoolean(tile.getBitLayerValue(Void.INSTANCE, x & 127, z & 127));
                }
            }
        }
    }

    public static void main(String[] args) throws Exception {
        final Path directory = Files.createDirectories(Path.of(args[0]));
        Configuration.setInstance(new Configuration());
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

        final Path small = directory.resolve("import-pixels.png");
        final var image = new BufferedImage(135, 103, BufferedImage.TYPE_BYTE_GRAY);
        for (int z = 0; z < image.getHeight(); z++) {
            for (int x = 0; x < image.getWidth(); x++) {
                image.getRaster().setSample(x, z, 0, (x * 7 + z * 11 + x * z % 47) & 255);
            }
        }
        ImageIO.write(image, "png", small.toFile());
        importMap(small, directory.resolve("import-png.bin"), -17, -83, 255, 0, 255, true);
        importMap(directory.resolve("integer-high-32.tiff"), directory.resolve("import-tiff.bin"), -16, 11,
                (319 + 64) * 256, -64, 319, false);
    }
}
