import java.io.BufferedOutputStream;
import java.io.DataOutputStream;
import java.io.FileOutputStream;
import java.awt.Color;
import java.nio.file.Files;
import java.nio.file.Path;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.MixedMaterial;
import org.pepsoft.minecraft.Material;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.WorldPainter;
import org.pepsoft.worldpainter.biomeschemes.CustomBiomeManager;
import org.pepsoft.worldpainter.brushes.SymmetricBrush;
import org.pepsoft.worldpainter.colourschemes.HardcodedColourScheme;
import org.pepsoft.worldpainter.operations.Height;
import org.pepsoft.worldpainter.operations.Smooth;
import org.pepsoft.worldpainter.operations.Flatten;
import org.pepsoft.worldpainter.operations.Sponge;
import org.pepsoft.worldpainter.operations.Flood;
import org.pepsoft.worldpainter.operations.RiverPaint;
import org.pepsoft.worldpainter.operations.Erode;
import org.pepsoft.worldpainter.operations.RaiseMountain;
import org.pepsoft.worldpainter.operations.RaisePyramid;
import org.pepsoft.worldpainter.operations.RaiseRotatedPyramid;
import org.pepsoft.worldpainter.operations.TerrainShapingOptions;
import org.pepsoft.worldpainter.layers.FloodWithLava;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.layers.Caverns;
import org.pepsoft.worldpainter.layers.Chasms;
import org.pepsoft.worldpainter.layers.Resources;
import org.pepsoft.worldpainter.layers.Layer;
import org.pepsoft.worldpainter.layers.Biome;
import org.pepsoft.worldpainter.layers.Annotations;
import org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer;
import org.pepsoft.worldpainter.layers.pockets.UndergroundPocketsLayer;
import org.pepsoft.worldpainter.painting.NibbleLayerPaint;
import org.pepsoft.worldpainter.painting.DimensionPainter;
import org.pepsoft.worldpainter.painting.DiscreteLayerPaint;
import org.pepsoft.worldpainter.painting.TerrainPaint;
import org.pepsoft.worldpainter.panels.DefaultFilter;
import org.pepsoft.worldpainter.BrushControl;
import org.pepsoft.worldpainter.MapDragControl;
import org.pepsoft.worldpainter.selection.SelectionHelper;
import org.pepsoft.worldpainter.selection.SelectionBlock;
import org.pepsoft.worldpainter.selection.SelectionChunk;

/** Invoke the real upstream Height operation with a scripted sequence of mouse and tablet ticks. */
public final class BrushReference {
    public static void main(String[] args) throws Exception {
        final var config = new Configuration();
        Configuration.setInstance(config);
        final var factory = TileFactoryFactory.createFlatTileFactory(-567L, Terrain.GRASS,
                -64, 320, 68, 62, false, false);
        final var world = new World2(DefaultPlugin.JAVA_ANVIL_1_21_11, -567L, factory);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var tile = factory.createTile(-1, 0);
        surface.addTile(tile);
        final var view = new WorldPainter(surface, new HardcodedColourScheme(), new CustomBiomeManager()) {
            @Override public BrushControl getBrushControl() { return null; }
            @Override public MapDragControl getMapDragControl() { return null; }
        };
        final var operation = new Height(view);
        final var tick = Height.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        tick.setAccessible(true);
        final var soft = SymmetricBrush.COSINE_CIRCLE.clone();
        operation.setBrush(soft);
        operation.setRadius(17);
        operation.setLevel(0.55f);
        tick.invoke(operation, -68, 51, false, true, 1.0f);
        tick.invoke(operation, -64, 55, false, false, 0.6f);
        tick.invoke(operation, -60, 53, false, false, 1.0f);
        final var hard = SymmetricBrush.CONSTANT_CIRCLE.clone();
        operation.setBrush(hard);
        operation.setRadius(11);
        operation.setLevel(0.73f);
        tick.invoke(operation, -66, 59, true, true, 1.0f);
        final var square = SymmetricBrush.CONSTANT_SQUARE.clone();
        operation.setBrush(square);
        operation.setRadius(23);
        operation.setLevel(0.95f);
        tick.invoke(operation, -120, 4, true, true, 0.54f);
        final Path directory = Files.createDirectories(Path.of(args[0]));
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("height-brush.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeInt(tile.getRawHeight(x, z));
                }
            }
        }

        final var smooth = new Smooth(view);
        smooth.setBrush(SymmetricBrush.COSINE_CIRCLE.clone());
        smooth.setRadius(21);
        smooth.setLevel(0.82f);
        final var smoothTick = Smooth.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        smoothTick.setAccessible(true);
        smoothTick.invoke(smooth, -111, 7, false, true, 0.87f);
        smoothTick.invoke(smooth, -67, 55, false, false, 1.0f);
        final var flatten = new Flatten(view);
        flatten.setBrush(SymmetricBrush.COSINE_CIRCLE.clone());
        flatten.setRadius(14);
        flatten.setLevel(0.73f);
        final var flattenTick = Flatten.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        flattenTick.setAccessible(true);
        flattenTick.invoke(flatten, -62, 54, false, true, 1.0f);
        flattenTick.invoke(flatten, -59, 57, false, false, 0.62f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("smooth-flatten.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) { out.writeInt(tile.getRawHeight(x, z)); }
            }
        }

        final var erosion = new Erode(view);
        erosion.setBrush(SymmetricBrush.COSINE_CIRCLE.clone());
        erosion.setRadius(16);
        erosion.setLevel(0.82f);
        final var random = Erode.class.getDeclaredField("random");
        random.setAccessible(true);
        ((java.util.Random) random.get(erosion)).setSeed(-567L);
        final var erosionTick = Erode.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        erosionTick.setAccessible(true);
        erosionTick.invoke(erosion, -64, 53, false, true, 1.0f);
        erosionTick.invoke(erosion, -120, 10, true, false, 0.6f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("erosion.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) { out.writeInt(tile.getRawHeight(x, z)); }
            }
        }

        for (int x = 25; x < 40; x++) {
            for (int z = 75; z < 90; z++) { tile.setHeight(x, z, 60); }
        }
        final var flood = new Flood(view, false);
        final var floodTick = Flood.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        floodTick.setAccessible(true);
        floodTick.invoke(flood, -97, 81, false, true, 1.0f);
        floodTick.invoke(flood, -97, 81, false, true, 1.0f);
        final var lava = new Flood(view, true);
        floodTick.invoke(lava, -96, 81, false, true, 1.0f);
        floodTick.invoke(lava, -96, 81, true, true, 1.0f);
        final var sponge = new Sponge(view);
        sponge.setBrush(SymmetricBrush.COSINE_CIRCLE.clone());
        sponge.setRadius(9);
        sponge.setLevel(0.54f);
        final var spongeTick = Sponge.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        spongeTick.setAccessible(true);
        spongeTick.invoke(sponge, -97, 82, false, true, 1.0f);
        spongeTick.invoke(sponge, -92, 82, true, false, 1.0f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("fluid-brushes.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeShort(tile.getWaterLevel(x, z));
                    out.writeBoolean(tile.getBitLayerValue(FloodWithLava.INSTANCE, x, z));
                }
            }
        }

        for (int x = 0; x < 128; x++) {
            for (int z = 0; z < 128; z++) {
                tile.setHeight(x, z, 68 + (x % 9 - z % 11) * 0.125f);
                tile.setTerrain(x, z, Terrain.GRASS);
            }
        }
        final SymmetricBrush[] shapes = {SymmetricBrush.COSINE_CIRCLE, SymmetricBrush.CONSTANT_CIRCLE,
            SymmetricBrush.CONSTANT_SQUARE, SymmetricBrush.LINEAR_CIRCLE, SymmetricBrush.LINEAR_SQUARE,
            SymmetricBrush.COSINE_SQUARE, SymmetricBrush.PLATEAU_CIRCLE, SymmetricBrush.PLATEAU_SQUARE,
            SymmetricBrush.SPIKE_CIRCLE, SymmetricBrush.SPIKE_SQUARE, SymmetricBrush.DOME_CIRCLE, SymmetricBrush.DOME_SQUARE};
        for (int i = 0; i < shapes.length; i++) {
            operation.setBrush(shapes[i].clone());
            operation.setRadius(14 + i % 4);
            operation.setLevel((40 + 4 * i) / 100f);
            tick.invoke(operation, -112 + (i % 4) * 24, 22 + (i / 4) * 33, i % 2 == 1, true, 0.83f);
        }
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("brush-shapes.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) { out.writeInt(tile.getRawHeight(x, z)); }
            }
        }
        final var mountain = new RaiseMountain(view);
        mountain.setBrush(SymmetricBrush.PLATEAU_CIRCLE.clone());
        mountain.setRadius(31);
        mountain.setLevel(0.94f);
        final var options = RaiseMountain.class.getDeclaredField("options");
        options.setAccessible(true);
        ((TerrainShapingOptions<?>) options.get(mountain)).setApplyTheme(false);
        final var mountainTick = RaiseMountain.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        mountainTick.setAccessible(true);
        mountainTick.invoke(mountain, -72, 58, false, true, 1.0f);
        mountainTick.invoke(mountain, -73, 60, false, false, 1.0f);
        mountainTick.invoke(mountain, -85, 59, true, false, 0.64f);
        final var pyramid = new RaisePyramid(view);
        final var pyramidTick = RaisePyramid.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        pyramidTick.setAccessible(true);
        for (int i = 0; i < 7; i++) { pyramidTick.invoke(pyramid, -71, 57, false, i == 0, 1.0f); }
        final var rotated = new RaiseRotatedPyramid(view);
        final var rotatedTick = RaiseRotatedPyramid.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        rotatedTick.setAccessible(true);
        for (int i = 0; i < 12; i++) { rotatedTick.invoke(rotated, -82, 61, false, i == 0, 1.0f); }
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("mountain-pyramids.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeInt(tile.getRawHeight(x, z));
                    out.writeByte(tile.getTerrain(x, z).ordinal());
                }
            }
        }
        surface.addTile(factory.createTile(0, 0));
        final Layer[] painted = {Resources.INSTANCE, Caverns.INSTANCE, Chasms.INSTANCE};
        for (int i = 0; i < painted.length; i++) {
            final var paint = new NibbleLayerPaint(painted[i]);
            final var brush = shapes[2 * i].clone();
            brush.setRadius(25);
            brush.setLevel((72 + i * 7) / 100f);
            paint.setBrush(brush);
            paint.apply(surface, -36, 45, 0.81f);
            paint.apply(surface, -5, 58, 1.0f);
            brush.setLevel(0.35f);
            paint.apply(surface, -7, 59, 0.71f);
            brush.setRadius(12);
            paint.remove(surface, -32, 46, 0.72f);
            paint.remove(surface, 2, 57, 0.96f);
        }
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("painted-layers.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = -128; x < 128; x++) {
                    for (final var layer : painted) { out.writeByte(surface.getLayerValueAt(layer, x, z)); }
                }
            }
        }
        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                tile.setHeight(x, z, 67 + (x * 7 % 25 - z * 11 % 21) * 0.5f);
                tile.setTerrain(x, z, (x / 7 + z / 5) % 3 == 0 ? Terrain.SAND : Terrain.GRASS);
                tile.setBitLayerValue(Frost.INSTANCE, x, z, (x + z) % 11 == 0);
            }
        }
        operation.setBrush(SymmetricBrush.COSINE_CIRCLE.clone());
        operation.setRadius(22);
        operation.setLevel(0.82f);
        operation.setFilter(DefaultFilter.buildForDimension(surface).betweenLevels(63, 72).feather()
                .slopeIsAbove(28).onlyOn(Terrain.GRASS).exceptOn(Frost.INSTANCE).build());
        tick.invoke(operation, -63, 56, false, true, 0.89f);
        operation.setBrush(SymmetricBrush.CONSTANT_SQUARE.clone());
        operation.setRadius(17);
        operation.setLevel(0.41f);
        operation.setFilter(DefaultFilter.buildForDimension(surface).betweenLevels(70, 65).slopeIsBelow(38).build());
        tick.invoke(operation, -64, 46, true, true, 1.0f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("filtered-height.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) { out.writeInt(tile.getRawHeight(x, z)); }
            }
        }
        final var cover = new GroundCoverLayer("Filter cover", MixedMaterial.create("Gravel", Material.GRAVEL), Color.GRAY);
        final var pockets = new UndergroundPocketsLayer("Filter pockets", null, Terrain.STONE, 100, -35, 40, 100, Color.ORANGE);
        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                tile.setHeight(x, z, 68 + (x % 9 - z % 11) * 0.125f);
                tile.setBitLayerValue(cover, x, z, (x ^ z) % 3 != 0);
                tile.setLayerValue(pockets, x, z, (x + 2 * z) % 7 == 0 ? 1 + x % 15 : 0);
                tile.setLayerValue(Annotations.INSTANCE, x, z, (x * 3 + z) % 11 == 0 ? 14 : 0);
            }
        }
        operation.setBrush(SymmetricBrush.CONSTANT_SQUARE.clone());
        operation.setRadius(16);
        operation.setLevel(0.82f);
        operation.setFilter(DefaultFilter.buildForDimension(surface).betweenLevels(-64, 319).slopeIsAbove(-1)
                .onlyOn(cover).exceptOn(pockets).build());
        tick.invoke(operation, -68, 51, false, true, 0.89f);
        operation.setLevel(0.61f);
        operation.setFilter(DefaultFilter.buildForDimension(surface).betweenLevels(-64, 319).slopeIsAbove(-1)
                .onlyOn(pockets).exceptOn(Annotations.INSTANCE).build());
        tick.invoke(operation, -62, 55, true, true, 0.73f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("custom-filtered-height.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) { out.writeInt(tile.getRawHeight(x, z)); }
            }
        }
        tile.clearLayerData(cover);
        tile.clearLayerData(pockets);
        tile.clearLayerData(Annotations.INSTANCE);
        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) { tile.setHeight(x, z, 68); }
        }
        final var selection = new SelectionHelper(surface);
        selection.addToSelection(new java.awt.Rectangle(-86, 28, 45, 45));
        selection.removeFromSelection(new java.awt.geom.Arc2D.Float(-66, 43, 17, 17, 0, 360, java.awt.geom.Arc2D.CHORD));
        world.setSpawnPoint(new java.awt.Point(-64, 64));
        new WorldIO(world).save(new FileOutputStream(directory.resolve("selected-terrain.world").toFile()));
        operation.setBrush(SymmetricBrush.CONSTANT_SQUARE.clone());
        operation.setRadius(24);
        operation.setLevel(0.7f);
        operation.setFilter(DefaultFilter.buildForDimension(surface).inSelection()
                .betweenLevels(-64, 319).slopeIsAbove(-1).build());
        tick.invoke(operation, -65, 50, false, true, 1.0f);
        operation.setFilter(DefaultFilter.buildForDimension(surface).outsideSelection()
                .betweenLevels(-64, 319).slopeIsAbove(-1).build());
        tick.invoke(operation, -65, 50, true, true, 1.0f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("selected-terrain.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeBoolean(tile.getBitLayerValue(SelectionBlock.INSTANCE, x, z)
                            || tile.getBitLayerValue(SelectionChunk.INSTANCE, x, z));
                    out.writeInt(tile.getRawHeight(x, z));
                }
            }
        }
        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                tile.setTerrain(x, z, (x + z) % 4 == 0 ? Terrain.SANDSTONE : Terrain.GRASS);
                tile.setWaterLevel(x, z, 63 + (x * 3 + z) % 9);
                tile.setBitLayerValue(FloodWithLava.INSTANCE, x, z, (x + z * 3) % 13 == 0);
                tile.setBitLayerValue(Frost.INSTANCE, x, z, (x + z) % 11 == 0);
                tile.setLayerValue(Resources.INSTANCE, x, z, (x * 7 + z * 5) % 16);
                tile.setLayerValue(Biome.INSTANCE, x, z, (x + z) % 8 == 0 ? 4 : 255);
            }
        }
        selection.setOptions(new org.pepsoft.worldpainter.selection.SelectionOptions());
        selection.copySelection(-77, 35, null);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("copied-selection.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeInt(tile.getRawHeight(x, z));
                    out.writeByte(tile.getTerrain(x, z).ordinal());
                    out.writeShort(tile.getWaterLevel(x, z));
                    out.writeBoolean(tile.getBitLayerValue(FloodWithLava.INSTANCE, x, z));
                    out.writeBoolean(tile.getBitLayerValue(Frost.INSTANCE, x, z));
                    out.writeByte(tile.getLayerValue(Resources.INSTANCE, x, z));
                    out.writeByte(tile.getLayerValue(Biome.INSTANCE, x, z));
                }
            }
        }

        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                tile.setHeight(x, z, 73 + (x % 13 - z % 11) * 0.125f);
                tile.setWaterLevel(x, z, 62);
                tile.setBitLayerValue(FloodWithLava.INSTANCE, x, z, false);
                tile.setTerrain(x, z, Terrain.GRASS);
            }
        }
        tile.setHeight(31, 40, 56);
        tile.setWaterLevel(31, 40, 68);
        tile.setHeight(84, 85, 49);
        tile.setWaterLevel(84, 85, 70);
        tile.setBitLayerValue(FloodWithLava.INSTANCE, 84, 85, true);
        tile.setHeight(58, 48, 65);
        final var river = new RiverPaint(view);
        final var riverTick = RiverPaint.class.getDeclaredMethod("tick", int.class, int.class, boolean.class,
                boolean.class, float.class);
        riverTick.setAccessible(true);
        river.setBrush(SymmetricBrush.COSINE_CIRCLE.clone());
        river.setRadius(14);
        river.setLevel(0.55f);
        riverTick.invoke(river, -97, 40, false, true, 1.0f);
        riverTick.invoke(river, -89, 44, false, false, 0.63f);
        riverTick.invoke(river, -80, 48, false, false, 1.0f);
        river.setBrush(SymmetricBrush.LINEAR_SQUARE.clone());
        river.setRadius(11);
        riverTick.invoke(river, -44, 85, false, true, 1.0f);
        riverTick.invoke(river, -38, 84, false, false, 1.0f);
        riverTick.invoke(river, -114, 111, false, true, 1.0f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("river-brush.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeInt(tile.getRawHeight(x, z));
                    out.writeShort(tile.getWaterLevel(x, z));
                    out.writeByte(tile.getTerrain(x, z).ordinal());
                    out.writeBoolean(tile.getBitLayerValue(FloodWithLava.INSTANCE, x, z));
                }
            }
        }

        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                tile.setHeight(x, z, 74);
                tile.setTerrain(x, z, Terrain.STONE);
                tile.setLayerValue(Resources.INSTANCE, x, z, 15);
                tile.setLayerValue(Biome.INSTANCE, x, z, 255);
                tile.setLayerValue(Annotations.INSTANCE, x, z, 0);
            }
        }
        for (int z = 18; z < 36; z++) {
            for (int x = 12; x < 31; x++) {
                tile.setTerrain(x, z, x == 20 && z == 24 ? Terrain.STONE : Terrain.GRASS);
            }
        }
        for (int z = 45; z < 53; z++) {
            for (int x = 45; x < 57; x++) { tile.setLayerValue(Biome.INSTANCE, x, z, 37); }
        }
        for (int z = 31; z < 39; z++) {
            for (int x = 70; x < 83; x++) { tile.setLayerValue(Resources.INSTANCE, x, z, (x + z) % 12); }
        }
        for (int z = 62; z < 69; z++) {
            for (int x = 50; x < 71; x++) { tile.setLayerValue(Annotations.INSTANCE, x, z, 4); }
        }
        for (int z = 80; z < 90; z++) {
            for (int x = 30; x < 43; x++) { tile.setHeight(x, z, (x + z) % 4 == 0 ? 57 : 58); }
        }
        tile.setHeight(35, 83, 59);
        final var painter = new DimensionPainter();
        painter.setPaint(new TerrainPaint(Terrain.SANDSTONE));
        painter.fill(surface, -104, 27, null);
        painter.setPaint(new DiscreteLayerPaint(Biome.INSTANCE, 2));
        painter.fill(surface, -78, 48, null);
        final var resourcePaint = new NibbleLayerPaint(Resources.INSTANCE);
        final var fillBrush = SymmetricBrush.COSINE_CIRCLE.clone();
        fillBrush.setLevel(0.6f);
        resourcePaint.setBrush(fillBrush);
        painter.setPaint(resourcePaint);
        painter.fill(surface, -55, 35, null);
        painter.setPaint(new DiscreteLayerPaint(Annotations.INSTANCE, 14));
        painter.fill(surface, -68, 64, null);
        painter.fill(surface, -96, 83, DimensionPainter.AdditionalFillAction.APPLY_THEME, null);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("paint-fill.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeInt(tile.getRawHeight(x, z));
                    out.writeByte(tile.getTerrain(x, z).ordinal());
                    out.writeByte(tile.getLayerValue(Biome.INSTANCE, x, z));
                    out.writeByte(tile.getLayerValue(Resources.INSTANCE, x, z));
                    out.writeByte(tile.getLayerValue(Annotations.INSTANCE, x, z));
                }
            }
        }

        // The Pencil (no dither, full strength, points and lines) and Spray Paint (dithered with Math.random).
        for (int z = 0; z < 128; z++) {
            for (int x = 0; x < 128; x++) {
                tile.setHeight(x, z, 66);
                tile.setTerrain(x, z, Terrain.GRASS);
                tile.setLayerValue(Biome.INSTANCE, x, z, 255);
                tile.setLayerValue(Annotations.INSTANCE, x, z, 0);
                tile.setBitLayerValue(org.pepsoft.worldpainter.layers.Frost.INSTANCE, x, z, false);
            }
        }
        final var mathRandom = Class.forName("java.lang.Math$RandomNumberGeneratorHolder").getDeclaredField("randomNumberGenerator");
        mathRandom.setAccessible(true);
        ((java.util.Random) mathRandom.get(null)).setSeed(4711L);
        final var pencil = new DimensionPainter();
        final var sine = SymmetricBrush.COSINE_CIRCLE.clone();
        sine.setRadius(6);
        sine.setLevel(0.7f);
        final var sand = new TerrainPaint(Terrain.SANDSTONE);
        sand.setDither(false);
        sand.setBrush(sine);
        pencil.setPaint(sand);
        pencil.drawPoint(surface, -100, 20);
        pencil.drawLine(surface, -100, 20, -80, 34);
        final var frost = new org.pepsoft.worldpainter.painting.BitLayerPaint(org.pepsoft.worldpainter.layers.Frost.INSTANCE);
        frost.setDither(false);
        final var frostBrush = SymmetricBrush.LINEAR_SQUARE.clone();
        frostBrush.setRadius(3);
        frost.setBrush(frostBrush);
        pencil.setPaint(frost);
        pencil.drawLine(surface, -110, 50, -70, 57);
        final var dot = SymmetricBrush.CONSTANT_CIRCLE.clone();
        dot.setRadius(0);
        final var biome = new DiscreteLayerPaint(Biome.INSTANCE, 2);
        biome.setDither(false);
        biome.setBrush(dot);
        pencil.setPaint(biome);
        pencil.drawLine(surface, -20, 5, -10, 30);
        pencil.setPaint(sand);
        pencil.setUndo(true);
        pencil.drawPoint(surface, -90, 27);
        pencil.setUndo(false);
        final var spray = new DimensionPainter();
        final var wide = SymmetricBrush.LINEAR_CIRCLE.clone();
        wide.setRadius(10);
        wide.setLevel(0.6f);
        final var gravel = new TerrainPaint(Terrain.GRAVEL);
        gravel.setDither(true);
        gravel.setBrush(wide);
        spray.setPaint(gravel);
        spray.drawPoint(surface, -60, 90, 0.8f);
        spray.drawPoint(surface, -55, 94, 1.0f);
        final var sprayFrost = new org.pepsoft.worldpainter.painting.BitLayerPaint(org.pepsoft.worldpainter.layers.Frost.INSTANCE);
        sprayFrost.setDither(true);
        final var half = SymmetricBrush.COSINE_CIRCLE.clone();
        half.setRadius(9);
        half.setLevel(0.5f);
        sprayFrost.setBrush(half);
        spray.setPaint(sprayFrost);
        spray.drawPoint(surface, -30, 100, 1.0f);
        spray.drawPoint(surface, -26, 104, 0.9f);
        spray.setUndo(true);
        spray.drawPoint(surface, -30, 100, 0.7f);
        spray.setUndo(false);
        final var desert = new DiscreteLayerPaint(Biome.INSTANCE, 6);
        desert.setDither(true);
        desert.setBrush(wide);
        spray.setPaint(desert);
        spray.drawPoint(surface, -50, 110, 1.0f);
        final var notes = new DiscreteLayerPaint(Annotations.INSTANCE, 9);
        notes.setDither(true);
        notes.setBrush(half);
        spray.setPaint(notes);
        spray.drawPoint(surface, -100, 110, 1.0f);
        try (var out = new DataOutputStream(new BufferedOutputStream(Files.newOutputStream(directory.resolve("pencil-spray.bin"))))) {
            for (int z = 0; z < 128; z++) {
                for (int x = 0; x < 128; x++) {
                    out.writeByte(tile.getTerrain(x, z).ordinal());
                    out.writeByte(tile.getLayerValue(Biome.INSTANCE, x, z));
                    out.writeByte(tile.getLayerValue(Annotations.INSTANCE, x, z));
                    out.writeBoolean(tile.getBitLayerValue(org.pepsoft.worldpainter.layers.Frost.INSTANCE, x, z));
                }
            }
        }
    }
}
