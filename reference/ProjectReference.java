import java.awt.Color;
import java.awt.Point;
import java.awt.image.BufferedImage;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.ObjectOutputStream;
import java.io.ObjectInputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.BitSet;
import java.util.Date;
import java.util.HashMap;
import java.util.Map;
import java.util.Random;
import java.util.UUID;
import java.util.zip.GZIPOutputStream;
import java.util.zip.GZIPInputStream;
import org.pepsoft.minecraft.Direction;
import org.pepsoft.minecraft.Material;
import org.pepsoft.minecraft.SeededGenerator;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.Generator;
import org.pepsoft.worldpainter.HeightMapTileFactory;
import org.pepsoft.worldpainter.MixedMaterial;
import org.pepsoft.worldpainter.MixedMaterialManager;
import org.pepsoft.worldpainter.NoiseSettings;
import org.pepsoft.worldpainter.Overlay;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.brushes.SymmetricBrush;
import org.pepsoft.worldpainter.heightMaps.ConstantHeightMap;
import org.pepsoft.worldpainter.heightMaps.MaximisingHeightMap;
import org.pepsoft.worldpainter.heightMaps.NoiseHeightMap;
import org.pepsoft.worldpainter.heightMaps.ProductHeightMap;
import org.pepsoft.worldpainter.heightMaps.SumHeightMap;
import org.pepsoft.worldpainter.layers.Annotations;
import org.pepsoft.worldpainter.layers.Biome;
import org.pepsoft.worldpainter.layers.Caverns;
import org.pepsoft.worldpainter.layers.Caves;
import org.pepsoft.worldpainter.layers.Chasms;
import org.pepsoft.worldpainter.layers.CombinedLayer;
import org.pepsoft.worldpainter.layers.DeciduousForest;
import org.pepsoft.worldpainter.layers.FloodWithLava;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.layers.NotPresent;
import org.pepsoft.worldpainter.layers.NotPresentBlock;
import org.pepsoft.worldpainter.layers.ReadOnly;
import org.pepsoft.worldpainter.layers.Resources;
import org.pepsoft.worldpainter.layers.Void;
import org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer;
import org.pepsoft.worldpainter.layers.pockets.UndergroundPocketsLayer;
import org.pepsoft.worldpainter.layers.exporters.AbstractCavesExporter.CaveDecorationSettings;
import org.pepsoft.worldpainter.layers.exporters.AnnotationsExporter.AnnotationsSettings;
import org.pepsoft.worldpainter.layers.exporters.CavernsExporter.CavernsSettings;
import org.pepsoft.worldpainter.layers.exporters.CavesExporter.CavesSettings;
import org.pepsoft.worldpainter.layers.exporters.ChasmsExporter.ChasmsSettings;
import org.pepsoft.worldpainter.layers.exporters.FrostExporter.FrostSettings;
import org.pepsoft.worldpainter.painting.NibbleLayerPaint;
import org.pepsoft.worldpainter.selection.SelectionBlock;
import org.pepsoft.worldpainter.selection.SelectionHelper;
import org.pepsoft.worldpainter.selection.SelectionOptions;
import org.pepsoft.worldpainter.themes.SimpleTheme;

/** Generate the native Java serialization schema and compare output with WorldPainter itself. */
public final class ProjectReference {
    private static final long SEED = 123;
    private static final long TIME = 1700000000000L;

    private static World2 flatWorld(String name) throws Exception {
        final var factory = TileFactoryFactory.createFlatTileFactory(SEED, Terrain.STONE, -64, 320, 58, 62, false, false);
        factory.setTheme(SimpleTheme.createSingleTerrain(Terrain.STONE, -64, 320, 62));
        return factoryWorld(name, factory);
    }

    private static World2 factoryWorld(String name, HeightMapTileFactory factory) throws Exception {
        return factoryWorld(name, factory, SEED);
    }

    private static World2 factoryWorld(String name, HeightMapTileFactory factory, long minecraftSeed) throws Exception {
        final var world = new World2(DefaultPlugin.JAVA_ANVIL_1_21_11, minecraftSeed, factory);
        world.setName(name);
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setTopLayerVariation(0);
        surface.addTile(factory.createTile(0, 0));
        final var id = Dimension.class.getDeclaredField("id");
        id.setAccessible(true);
        final var identity = new Random(minecraftSeed ^ Integer.toUnsignedLong(name.hashCode()));
        id.set(surface, new UUID((identity.nextLong() & 0xffffffffffff0fffL) | 0x4000L,
                (identity.nextLong() & 0x3fffffffffffffffL) | 0x8000000000000000L));
        return world;
    }

    private static void writeAuthoredFactory(String kind, String source, String resized) throws Exception {
        final boolean flat = kind.equals("flat");
        if (!flat && !kind.equals("noise")) { throw new IllegalArgumentException(kind); }
        final long seed = flat ? 99746213L : -193476233L;
        final var factory = flat
                ? TileFactoryFactory.createFlatTileFactory(seed, Terrain.SAND, -64, 320, 267, 36, false, false)
                : TileFactoryFactory.createNoiseTileFactory(seed, Terrain.GRASS, -64, 320, 54, 62, true, true, 18.75f, 0.825);
        final var world = factoryWorld("Authored " + kind + " factory", factory, seed);
        final var dimension = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        dimension.setLayerSettings(Resources.INSTANCE, null);
        write(source, world, null);
        dimension.addTile(dimension.getTileFactory().createTile(-1, 0));
        write(resized, world, null);
    }

    private static void authorMaterials(String original, String edited, String presets) throws Exception {
        final var world = flatWorld("Created in C++ 🌍");
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setLayerSettings(Resources.INSTANCE, null);
        final var variation = new NoiseSettings();
        variation.setSeed(27);
        variation.setRange(3);
        variation.setRoughness(2);
        variation.setScale(0.875f);
        final var mixes = new MixedMaterial[]{
                new MixedMaterial("Oak rail", new MixedMaterial.Row(Material.get("minecraft:oak_log", "axis", "x"), 3, 1),
                        2, 0x997755),
                new MixedMaterial("Silt layers", new MixedMaterial.Row[]{
                        new MixedMaterial.Row(Material.STONE, 4, 1),
                        new MixedMaterial.Row(Material.get("minecraft:orange_terracotta"), 2, 1)}, -1, null,
                        variation, 0.125, -0.0625, true),
                new MixedMaterial("Stony veins", new MixedMaterial.Row[]{
                        new MixedMaterial.Row(Material.STONE, 8, 1), new MixedMaterial.Row(Material.GRAVEL, 2, 0.75f)},
                        -1, null, 1.25f),
                new MixedMaterial("Loose fill", new MixedMaterial.Row[]{
                        new MixedMaterial.Row(Material.DIRT, 7, 1), new MixedMaterial.Row(Material.GRAVEL, 3, 1)}, -1, null)
        };
        final var id = MixedMaterial.class.getDeclaredField("id");
        id.setAccessible(true);
        for (int i = 0; i < mixes.length; i++) {
            id.set(mixes[i], new UUID(0x456789abcd124000L, 0x8100000000000000L + i));
            world.setMixedMaterial(i, mixes[i]);
        }
        if (presets != null) {
            final var folder = Files.createDirectories(Path.of(presets));
            for (int i = 0; i < mixes.length; i++) {
                writeMaterialPreset(mixes[i], folder.resolve("mix-" + i + ".terrain").toString());
            }
            final var unusedBiome = new MixedMaterial("Highland grass",
                    new MixedMaterial.Row(Material.get("minecraft:grass_block", "snowy", false), 3, 1), 200, null);
            id.set(unusedBiome, new UUID(0x456789abcd124000L, 0x8100000000000010L));
            writeMaterialPreset(unusedBiome, folder.resolve("biome-id.terrain").toString());
        }
        surface.setSubsurfaceMaterial(Terrain.CUSTOM_2);
        surface.setTopLayerAnchor(Dimension.LayerAnchor.TERRAIN);
        surface.setSubsurfaceLayerAnchor(Dimension.LayerAnchor.TERRAIN);
        surface.getTile(0, 0).setTerrain(12, 14, Terrain.CUSTOM_1);
        write(original, world, null);

        final var replacement = MixedMaterial.create("Pressed sand", Material.SANDSTONE);
        id.set(replacement, new UUID(0x456789abcd124000L, 0x8100000000000005L));
        world.setMixedMaterial(5, replacement);
        world.setMixedMaterial(3, null);
        final var name = MixedMaterial.class.getDeclaredField("name");
        name.setAccessible(true);
        name.set(mixes[0], "Weathered oak");
        surface.setSubsurfaceMaterial(Terrain.CUSTOM_6);
        surface.setTopLayerAnchor(Dimension.LayerAnchor.BEDROCK);
        surface.getTile(0, 0).setTerrain(13, 14, Terrain.CUSTOM_6);
        write(edited, world, null);
    }

    private static MixedMaterial loadMaterialPreset(String source) throws Exception {
        MixedMaterialManager.getInstance().clear();
        try (var in = new ObjectInputStream(new GZIPInputStream(new FileInputStream(source)))) {
            return (MixedMaterial) in.readObject();
        }
    }

    private static void writeMaterialPreset(MixedMaterial material, String output) throws Exception {
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(output)))) {
            out.writeObject(material);
        }
    }

    private static void authorGroundCover(String original, String edited) throws Exception {
        final var world = flatWorld("Created in C++ 🌍");
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setLayerSettings(Resources.INSTANCE, null);
        final var layerId = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
        layerId.setAccessible(true);
        final var mixId = MixedMaterial.class.getDeclaredField("id");
        mixId.setAccessible(true);
        final var variation = new NoiseSettings();
        variation.setSeed(27);
        variation.setRange(3);
        variation.setRoughness(2);
        variation.setScale(0.875f);
        final var gravel = MixedMaterial.create("Gravel mix", Material.GRAVEL);
        mixId.set(gravel, new UUID(0x456789abcd124000L, 0x8100000000000011L));
        final var river = new GroundCoverLayer("River gravel", gravel, new Color(0x80483b));
        layerId.set(river, "river-gravel.1");
        river.setThickness(5);
        river.setEdgeWidth(6);
        river.setEdgeShape(GroundCoverLayer.EdgeShape.LINEAR);
        river.setNoiseSettings(variation);
        river.setOpacity(0.625f);
        river.setExportIndex(31);
        river.setPalette("Rivers");

        final var snowMix = MixedMaterial.create("Snow", Material.SNOW_EIGHT_LAYERS);
        mixId.set(snowMix, new UUID(0x456789abcd124000L, 0x8100000000000012L));
        final var snow = new GroundCoverLayer("Snow trim", snowMix, Color.WHITE);
        layerId.set(snow, "snow-trim.2");
        snow.setThickness(2);
        surface.setCustomLayers(java.util.List.of(river, snow));
        for (int z = 13; z <= 15; z++) {
            for (int x = 11; x <= 13; x++) { surface.setBitLayerValueAt(river, x, z, true); }
        }
        surface.setBitLayerValueAt(snow, 52, 33, true);
        write(original, world, null);

        river.setName("Shallow gravel");
        river.setThickness(-3);
        river.setPaint(new Color(0x4c715f));
        final var clayMix = MixedMaterial.create("Clay mix", Material.CLAY);
        mixId.set(clayMix, new UUID(0x456789abcd124000L, 0x8100000000000013L));
        final var clay = new GroundCoverLayer("Clay bed", clayMix, new Color(0xd0a675));
        layerId.set(clay, "clay-bed.3");
        clay.setThickness(-5);
        surface.getTile(0, 0).clearLayerData(snow);
        surface.setCustomLayers(java.util.List.of(river, clay));
        for (int z = 73; z <= 75; z++) {
            for (int x = 71; x <= 73; x++) { surface.setBitLayerValueAt(clay, x, z, true); }
        }
        write(edited, world, null);
    }

    private static void groundCoverPresets(String folder) throws Exception {
        final var path = Files.createDirectories(Path.of(folder));
        final var layerId = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
        layerId.setAccessible(true);
        final var mixId = MixedMaterial.class.getDeclaredField("id");
        mixId.setAccessible(true);
        final var gravel = MixedMaterial.create("Gravel mix", Material.GRAVEL);
        mixId.set(gravel, new UUID(0x456789abcd124000L, 0x8100000000000011L));
        final var plain = new GroundCoverLayer("River gravel", gravel, new Color(0x80483b));
        layerId.set(plain, "river-gravel.1");
        plain.setThickness(5);
        plain.setPalette("Rivers");
        plain.setBiome(7);
        plain.setPaletteIndex(2);
        plain.setExportIndex(31);
        plain.setOpacity(0.625f);
        writeGroundCoverPreset(plain, path.resolve("river.layer"));

        final var bands = new MixedMaterial("Bands", new MixedMaterial.Row[]{
                new MixedMaterial.Row(Material.get("minecraft:orange_terracotta"), 2, 1),
                new MixedMaterial.Row(Material.get("minecraft:birch_planks"), 3, 1)}, -1, null,
                null, 0, 0, true);
        mixId.set(bands, new UUID(0x456789abcd124000L, 0x8100000000000014L));
        final var pattern = new BufferedImage(4, 4, BufferedImage.TYPE_INT_ARGB);
        pattern.setRGB(1, 1, 0x7f4c715f);
        pattern.setRGB(2, 2, 0xffd0a675);
        final var patterned = new GroundCoverLayer("Patterned bands", bands, pattern);
        layerId.set(patterned, "patterned-bands.2");
        patterned.setEdgeShape(GroundCoverLayer.EdgeShape.ROUNDED);
        patterned.setEdgeWidth(6);
        patterned.setLayerAnchor(GroundCoverLayer.LayerAnchor.TOP_OF_LAYER);
        patterned.setThickness(-7);
        patterned.setPalette(null);
        patterned.setHide(true);
        patterned.setExport(false);
        patterned.getIcon();
        writeGroundCoverPreset(patterned, path.resolve("patterned.layer"));
    }

    private static void authorUndergroundPockets(String original, String edited) throws Exception {
        final var world = flatWorld("Created in C++ 🌍");
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setLayerSettings(Resources.INSTANCE, null);
        final var tile = surface.getTile(0, 0);
        final var layerId = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
        layerId.setAccessible(true);
        final var mixId = MixedMaterial.class.getDeclaredField("id");
        mixId.setAccessible(true);
        final var mix = MixedMaterial.create("Iron ore", Material.IRON_ORE);
        mixId.set(mix, new UUID(0x456789abcd124000L, 0x8100000000000015L));
        final var iron = new UndergroundPocketsLayer("Iron seams", mix, null, 220, -36, 40, 90, new Color(0x80483b));
        layerId.set(iron, "iron-seams.2");
        final var gravel = new UndergroundPocketsLayer("Gravel deposit", null, Terrain.GRAVEL, 1000, -40, 20, 100, new Color(0x7f7f7f));
        layerId.set(gravel, "gravel-deposit.1");
        surface.setCustomLayers(java.util.List.of(gravel, iron));
        for (int z = 13; z <= 15; z++) {
            for (int x = 11; x <= 13; x++) { surface.setLayerValueAt(iron, x, z, 15); }
        }
        surface.setLayerValueAt(gravel, 34, 52, 4);
        write(original, world, null);

        iron.setName("Deep iron seams");
        iron.setFrequency(280);
        iron.setMinLevel(-60);
        iron.setPaint(new Color(0x4c715f));
        final var clay = new UndergroundPocketsLayer("Clay bed", null, Terrain.SANDSTONE, 1000, -45, 50, 100, new Color(0xd0a675));
        layerId.set(clay, "clay-bed.3");
        tile.clearLayerData(gravel);
        surface.setCustomLayers(java.util.List.of(iron, clay));
        for (int z = 73; z <= 75; z++) {
            for (int x = 71; x <= 73; x++) { surface.setLayerValueAt(clay, x, z, 15); }
        }
        write(edited, world, null);
    }

    private static void writeGroundCoverPreset(GroundCoverLayer layer, Path path) throws Exception {
        try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(path)))) {
            out.writeObject(layer);
        }
    }

    private static void undergroundPocketsPresets(String folder) throws Exception {
        final var path = Files.createDirectories(Path.of(folder));
        final var layerId = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
        layerId.setAccessible(true);
        final var mixId = MixedMaterial.class.getDeclaredField("id");
        mixId.setAccessible(true);
        final var plain = new UndergroundPocketsLayer("Gravel pocket", null, Terrain.GRAVEL, 175, -36, 20, 130, new Color(0x80483b));
        layerId.set(plain, "gravel-pocket.1");
        plain.setPalette("Deposits");
        plain.setPaletteIndex(2);
        plain.setExportIndex(31);
        plain.setOpacity(0.625f);
        final var deposit = MixedMaterial.create("Iron ore", Material.IRON_ORE);
        mixId.set(deposit, new UUID(0x456789abcd124000L, 0x8100000000000017L));
        final var pattern = new BufferedImage(4, 4, BufferedImage.TYPE_INT_ARGB);
        pattern.setRGB(1, 1, 0x7f4c715f);
        pattern.setRGB(2, 2, 0xffd0a675);
        final var ore = new UndergroundPocketsLayer("Shallow ore", deposit, null, 220, -60, 58, 112, pattern);
        layerId.set(ore, "shallow-ore.2");
        ore.setPalette(null);
        ore.setBiome(7);
        ore.getIcon();
        try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(path.resolve("gravel.layer"))))) {
            out.writeObject(plain);
        }
        try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(path.resolve("ore.layer"))))) {
            out.writeObject(ore);
        }
    }

    private static void checkMaterialPreset(String source, String candidate) throws Exception {
        final var reference = loadMaterialPreset(source);
        final var actual = loadMaterialPreset(candidate);
        if (!java.util.Objects.equals(reference.getId(), actual.getId()) ||
                !java.util.Objects.equals(reference.getName(), actual.getName()) ||
                !java.util.Objects.equals(reference.getColour(), actual.getColour()) ||
                !java.util.Objects.equals(reference.getVariation(), actual.getVariation()) ||
                reference.getMode() != actual.getMode() || reference.getBiome() != actual.getBiome() ||
                reference.getLayerXSlope() != actual.getLayerXSlope() || reference.getLayerYSlope() != actual.getLayerYSlope() ||
                reference.getScale() != actual.getScale() || reference.isRepeat() != actual.isRepeat() ||
                !java.util.Arrays.equals(reference.getRows(), actual.getRows())) {
            throw new IllegalStateException("WorldPainter read different material settings from the two presets");
        }
    }

    private static void checkAuthoredFactory(String source, String resized) throws Exception {
        final var original = load(source).getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var expected = original.getTileFactory().createTile(-1, 0);
        final var actual = load(resized).getDimension(Dimension.Anchor.NORMAL_DETAIL).getTile(-1, 0);
        for (int x = 0; x < 128; x++) {
            for (int z = 0; z < 128; z++) {
                if (actual.getRawHeight(x, z) != expected.getRawHeight(x, z) ||
                        actual.getWaterLevel(x, z) != expected.getWaterLevel(x, z) ||
                        actual.getTerrain(x, z) != expected.getTerrain(x, z) ||
                        actual.getBitLayerValue(FloodWithLava.INSTANCE, x, z) != expected.getBitLayerValue(FloodWithLava.INSTANCE, x, z) ||
                        actual.getBitLayerValue(Frost.INSTANCE, x, z) != expected.getBitLayerValue(Frost.INSTANCE, x, z)) {
                    throw new IllegalStateException("The tile generated by the reopened Java factory differs at " + x + ", " + z);
                }
            }
        }
    }

    private static World2 load(String path) throws Exception {
        final var io = new WorldIO();
        try (var in = new FileInputStream(path)) { io.load(in); }
        return io.getWorld();
    }

    private static CombinedLayer combinedLayer(Dimension dimension, String id) {
        return (CombinedLayer) dimension.getCustomLayers().stream().filter(layer -> layer.getId().equals(id)).findFirst().orElseThrow();
    }

    private static void paintCombinedLayers(String source, String output) throws Exception {
        final var world = load(source);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var brush = SymmetricBrush.CONSTANT_SQUARE.clone();
        brush.setRadius(2);
        brush.setLevel(0.5f);
        final var outer = new NibbleLayerPaint(combinedLayer(surface, "Reference combined outer"));
        outer.setBrush(brush);
        outer.apply(surface, 14, 18, 1);
        outer.remove(surface, 18, 25, 0.8f);
        brush.setLevel(0.37f);
        outer.apply(surface, 127, 52, 1);
        final var soft = SymmetricBrush.COSINE_CIRCLE.clone();
        soft.setRadius(5);
        soft.setLevel(0.6f);
        outer.setBrush(soft);
        outer.apply(surface, 63, 76, 1);
        final var disabled = new NibbleLayerPaint(combinedLayer(surface, "Reference combined disabled"));
        disabled.setBrush(brush);
        brush.setLevel(0.8f);
        disabled.apply(surface, 156, 81, 1);
        final var selection = new SelectionHelper(surface);
        selection.addToSelection(new java.awt.Rectangle(94, 91, 3, 3));
        final var options = new SelectionOptions();
        options.setCopyHeights(false);
        options.setCopyTerrain(false);
        options.setCopyFluids(false);
        options.setCopyBiomes(false);
        options.setRemoveExistingLayers(false);
        selection.setOptions(options);
        selection.copySelection(142, 95, null);
        write(output, world, null);
    }

    private static void checkCombinedLayerPaint(String expected, String edited) throws Exception {
        final var reference = load(expected).getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var nativeEdit = load(edited).getDimension(Dimension.Anchor.NORMAL_DETAIL);
        for (String id : new String[]{"Reference combined outer", "Reference combined inner", "Reference combined disabled"}) {
            final var referenceOuter = combinedLayer(reference, "Reference combined outer");
            final var editedOuter = combinedLayer(nativeEdit, "Reference combined outer");
            final var a = id.endsWith("inner") ? (CombinedLayer) referenceOuter.getLayers().get(1) : combinedLayer(reference, id);
            final var b = id.endsWith("inner") ? (CombinedLayer) editedOuter.getLayers().get(1) : combinedLayer(nativeEdit, id);
            if (!a.getId().equals(b.getId()) || a.getTerrain() != b.getTerrain() || a.getBiome() != b.getBiome() ||
                    a.isExport() != b.isExport() || a.isApplyTerrainAndBiomeOnExport() != b.isApplyTerrainAndBiomeOnExport() ||
                    !a.getLayers().equals(b.getLayers()) || !a.getFactors().equals(b.getFactors())) {
                throw new IllegalStateException("Combined Layer configuration differs for " + id);
            }
            for (var tile : reference.getTiles()) {
                final var other = nativeEdit.getTile(tile.getX(), tile.getY());
                if (other == null || tile.hasLayer(a) != other.hasLayer(b)) {
                    throw new IllegalStateException("Combined Layer buffer presence differs for " + id);
                }
                for (int x = 0; x < 128; x++) {
                    for (int z = 0; z < 128; z++) {
                        if (tile.getLayerValue(a, x, z) != other.getLayerValue(b, x, z)) {
                            throw new IllegalStateException("Combined Layer intensity differs for " + id + " at " +
                                    (tile.getX() * 128 + x) + ", " + (tile.getY() * 128 + z));
                        }
                    }
                }
            }
        }
        System.out.println("Java reopened both projects and verified the Combined Layer settings and every painted column.");
    }

    private static void checkAuthoredCombined(String path, boolean edited) throws Exception {
        final var world = load(path);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var outer = combinedLayer(surface, "native-combined-mix");
        final var inner = combinedLayer(surface, "native-combined-nested");
        final var embedded = CombinedLayer.class.getDeclaredField("customTerrainMaterial");
        embedded.setAccessible(true);
        if (!outer.getName().equals(edited ? "Clay ridges" : "Terracotta hills") || outer.getTerrain() != Terrain.CUSTOM_1 ||
                outer.getBiome() != 37 || !outer.getPalette().equals("Landscapes") || world.getMixedMaterial(0) == null ||
                !world.getMixedMaterial(0).getName().equals("Clay cap") || !world.getMixedMaterial(0).equals(embedded.get(outer)) ||
                surface.getLayerValueAt(outer, 21, 22) != 15 ||
                !inner.getLayers().get(0).equals(Frost.INSTANCE) || inner.getFactors().get(Frost.INSTANCE) != 0.7f ||
                inner.getOpacity() != 0.6f || outer.getLayers().get(edited ? 2 : 0) != inner ||
                outer.getFactors().get(inner) != (edited ? 0.5f : 0.75f)) {
            throw new IllegalStateException("Java did not recover the authored Combined Layer settings");
        }
        if (edited) {
            final var extra = combinedLayer(surface, "native-combined-extra");
            if (outer.getLayers().get(1) != extra || extra.getBiome() != 12 || outer.getFactors().get(extra) != 0.8f ||
                    surface.getCustomLayers().stream().anyMatch(layer -> layer.getId().equals("native-combined-discard"))) {
                throw new IllegalStateException("Java did not recover the edited Combined Layer references");
            }
        } else {
            final var discard = combinedLayer(surface, "native-combined-discard");
            if (discard.isExport() || surface.getLayerValueAt(discard, 21, 22) != 15) {
                throw new IllegalStateException("Java did not recover the disabled layer's paint");
            }
        }
        System.out.println("Java verified the custom terrain, nested Combined Layer settings, and saved paint.");
    }

    private static void editAuthoredCombined(String source, String output) throws Exception {
        final var world = load(source);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        final var outer = combinedLayer(surface, "native-combined-mix");
        final var inner = combinedLayer(surface, "native-combined-nested");
        final var discard = combinedLayer(surface, "native-combined-discard");
        final var deposit = outer.getLayers().get(1);
        final var extra = new CombinedLayer("Cold slopes", null, new Color(0xa68362));
        extra.setPalette(null);
        final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
        id.setAccessible(true);
        id.set(extra, "native-combined-extra");
        extra.setBiome(12);
        extra.setLayers(new ArrayList<>(java.util.List.of(Frost.INSTANCE)));
        extra.setFactors(new HashMap<>(Map.of(Frost.INSTANCE, 1.4f)));
        outer.setName("Clay ridges");
        outer.setLayers(new ArrayList<>(java.util.List.of(deposit, extra, inner)));
        outer.setFactors(new HashMap<>(Map.of(deposit, 0.65f, extra, 0.8f, inner, 0.5f)));
        final var layers = new ArrayList<>(surface.getCustomLayers());
        layers.remove(discard);
        layers.add(extra);
        surface.setCustomLayers(layers);
        for (var tile : surface.getTiles()) { tile.clearLayerData(discard); }
        write(output, world, null);
    }

    private static void writeFactoryResize(String kind, String source, String resized) throws Exception {
        final int min = -64, max = 320;
        final HeightMapTileFactory factory;
        if (kind.equals("noise")) {
            factory = TileFactoryFactory.createNoiseTileFactory(-193476234L, Terrain.GRASS,
                    min, max, 51, 60, true, true, 46.25f, 0.875);
        } else if (kind.equals("alpine")) {
            final var ridges = new SumHeightMap(new ConstantHeightMap(233.375),
                    new NoiseHeightMap(43.125, 0.72, 3, 818153L));
            final var hills = new SumHeightMap(new ConstantHeightMap(197.375),
                    new ProductHeightMap(new ConstantHeightMap(1.75), new NoiseHeightMap(30.25, 0.625, 2, -93265L)));
            factory = new HeightMapTileFactory(-5246732L, new MaximisingHeightMap(ridges, hills),
                    min, max, false, SimpleTheme.createDefault(Terrain.GRASS, min, max, 86, true, false));
        } else if (kind.equals("maps")) {
            // Every serialisable height map type, composed the way the height map editor allows.
            final var rotated = org.pepsoft.worldpainter.heightMaps.TransformingHeightMap.build()
                    .withHeightMap(new NoiseHeightMap(70.0, 0.8, 2, 4411L)).withScale(1.5f).withOffset(37, -19).withRotation(0.3f).now();
            final var shelved = new org.pepsoft.worldpainter.heightMaps.ShelvingHeightMap(rotated);
            final var bands = new org.pepsoft.worldpainter.heightMaps.BandedHeightMap(23, 9.5, 41, 2.25, true);
            final var straight = new org.pepsoft.worldpainter.heightMaps.BandedHeightMap(17, 4.0, 13, 0.5, false);
            final var slope = new org.pepsoft.worldpainter.heightMaps.SlopeHeightMap(new NoiseHeightMap(30.0, 0.5, 1, 99L), 1.5f);
            final var bicubic = new org.pepsoft.worldpainter.heightMaps.BicubicHeightMap(
                    org.pepsoft.worldpainter.heightMaps.TransformingHeightMap.build().withHeightMap(new NoiseHeightMap(40.0, 0.3, 1, 7L)).withOffset(5, 3).now());
            final var mandelbrot = org.pepsoft.worldpainter.heightMaps.TransformingHeightMap.build()
                    .withHeightMap(new org.pepsoft.worldpainter.heightMaps.MandelbrotHeightMap()).withScale(90.0f).withOffset(-150, -40).now();
            final var island = new org.pepsoft.worldpainter.heightMaps.NinePatchHeightMap(40, 30, 60, 25.0);
            final var displaced = new org.pepsoft.worldpainter.heightMaps.DisplacementHeightMap(island,
                    new NoiseHeightMap((float) (Math.PI * 2), 2.5, 1, 31L), new NoiseHeightMap(12f, 2.5, 1, 32L));
            org.pepsoft.worldpainter.HeightMap map = new SumHeightMap(new ConstantHeightMap(40), shelved);
            map = new SumHeightMap(map, new ProductHeightMap(bands, new ConstantHeightMap(1.5)));
            map = new MaximisingHeightMap(map, new SumHeightMap(new ConstantHeightMap(52), straight));
            map = new org.pepsoft.worldpainter.heightMaps.MinimisingHeightMap(map, new SumHeightMap(new ConstantHeightMap(150), slope));
            map = new org.pepsoft.worldpainter.heightMaps.DifferenceHeightMap(map, new ProductHeightMap(new ConstantHeightMap(0.05), mandelbrot));
            map = new SumHeightMap(map, new SumHeightMap(displaced, new ProductHeightMap(new ConstantHeightMap(0.25), bicubic)));
            factory = new HeightMapTileFactory(-77123L, map, min, max, false, SimpleTheme.createDefault(Terrain.GRASS, min, max, 62, true, true));
        } else if (kind.equals("fancy")) {
            factory = TileFactoryFactory.createFancyTileFactory(-193476234L, Terrain.GRASS, min, max, 58, 62, false, 20f, 1.0);
        } else {
            throw new IllegalArgumentException(kind);
        }
        final var randomField = SimpleTheme.class.getDeclaredField("random");
        randomField.setAccessible(true);
        final var random = (Random) randomField.get(null);
        random.setSeed(0);
        final var world = factoryWorld("Original Java factory " + kind, factory);
        final var dimension = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        dimension.setLayerSettings(Resources.INSTANCE, null);
        if (kind.equals("fancy")) {
            // Like WorldFactory.createFancyWorld, which configures the theme's two slope terrains.
            world.setMixedMaterial(0, new MixedMaterial("Dirt/Gravel", new MixedMaterial.Row[] {new MixedMaterial.Row(Material.DIRT, 750, 1.0f),
                    new MixedMaterial.Row(Material.GRAVEL, 250, 1.0f)}, 1, null, 1.0f));
            world.setMixedMaterial(1, new MixedMaterial("Stone/Gravel", new MixedMaterial.Row[] {new MixedMaterial.Row(Material.STONE, 750, 1.0f),
                    new MixedMaterial.Row(Material.GRAVEL, 250, 1.0f)}, 1, null, 1.0f));
        }
        write(source, world, null);
        random.setSeed(0);
        final var added = dimension.getTileFactory().createTile(-1, 0);
        if (kind.equals("alpine")) {
            int featheredSnow = 0, featheredBare = 0;
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) {
                    final int height = added.getIntHeight(x, z);
                    if (height >= 244 && height < 248) {
                        if (added.getBitLayerValue(Frost.INSTANCE, x, z)) { featheredSnow++; }
                        else { featheredBare++; }
                    }
                }
            }
            if (featheredSnow == 0 || featheredBare == 0) {
                throw new IllegalStateException("The alpine tile did not exercise both outcomes in the Frost feather");
            }
        }
        dimension.addTile(added);
        write(resized, world, null);
    }

    @SuppressWarnings("unchecked")
    private static void write(String path, World2 world, Map<String, Object> schema) throws Exception {
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(path)))) {
            out.writeObject(metadata);
            out.writeObject(world);
            if (schema != null) { out.writeObject(schema); }
        }
    }

    private static Map<String, Object> schema() {
        final var types = new HashMap<String, Object>();
        final var emptyBits = new BitSet(128 * 128);
        emptyBits.set(63);
        types.put("bitBuffer", emptyBits);
        final var shortFactory = TileFactoryFactory.createFlatTileFactory(SEED, Terrain.STONE, 0, 256, 58, 62, false, false);
        types.put("shortFactory", shortFactory);
        types.put("shortTile", shortFactory.createTile(0, 0));
        types.put("noiseFactory", TileFactoryFactory.createNoiseTileFactory(SEED, Terrain.GRASS, -64, 320, 58, 62, false, true, 20, 1));
        // The TransformingHeightMaps that scaling, rotating and shifting a dimension wrap around its tile factory.
        types.put("transformingHeightMap", org.pepsoft.worldpainter.heightMaps.TransformingHeightMap.build()
                .withHeightMap(new ConstantHeightMap(1)).withScale(2.0f).withRotation(0.5f).now());
        types.put("translatedHeightMap", org.pepsoft.worldpainter.heightMaps.TransformingHeightMap.build()
                .withHeightMap(new ConstantHeightMap(1)).withOffset(128, 256).now());
        types.put("layerKeys", new org.pepsoft.worldpainter.layers.Layer[]{Annotations.INSTANCE, Biome.INSTANCE, Caverns.INSTANCE, Caves.INSTANCE, Chasms.INSTANCE,
                DeciduousForest.INSTANCE, FloodWithLava.INSTANCE, Frost.INSTANCE, NotPresent.INSTANCE, NotPresentBlock.INSTANCE,
                ReadOnly.INSTANCE, Resources.INSTANCE, SelectionBlock.INSTANCE, Void.INSTANCE,
                org.pepsoft.worldpainter.layers.PineForest.INSTANCE, org.pepsoft.worldpainter.layers.SwampLand.INSTANCE,
                org.pepsoft.worldpainter.layers.Jungle.INSTANCE, org.pepsoft.worldpainter.layers.Populate.INSTANCE});
        types.put("cavernsSettings", new CavernsSettings());
        types.put("chasmsSettings", new ChasmsSettings());
        types.put("cavesSettings", new CavesSettings());
        types.put("frostSettings", new FrostSettings());
        types.put("customAnnotationLayer", new org.pepsoft.worldpainter.layers.CustomAnnotationLayer("Schema annotation", "", java.awt.Color.YELLOW));
        types.put("treeLayerSettings", new org.pepsoft.worldpainter.layers.exporters.TreesExporter.TreeLayerSettings<>(DeciduousForest.INSTANCE));
        types.put("annotationSettings", new AnnotationsSettings());
        types.put("javaExportSettings", new org.pepsoft.worldpainter.platforms.JavaExportSettings(
                org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.DROP, org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.SUPPORT,
                org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.LEAVE_FLOATING, org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.DROP,
                org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.DROP, true, true, true, true, true, false, false, true));
        types.put("floatModes", org.pepsoft.worldpainter.platforms.JavaExportSettings.FloatMode.values());
        try {
            // A Custom Objects layer with a bo2 object and one attribute of every value type the native writer uses.
            final var bo2 = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(
                    Path.of(System.getProperty("wp.objects", "tests/fixtures/objects")).resolve("candelabra.bo2").toFile());
            bo2.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, new File("candelabra.bo2"));
            bo2.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FREQUENCY, 50);
            bo2.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            bo2.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_OFFSET, new javax.vecmath.Point3i(1, 2, 3));
            bo2.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_REPLACE_WITH_AIR_MATERIAL, org.pepsoft.minecraft.Material.get(81, 0));
            final var bo2Layer = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Schema objects", new java.util.ArrayList<>(List.of(bo2))),
                    "Schema objects", java.awt.Color.GREEN);
            types.put("bo2Layer", bo2Layer);
            // A bo3 object without block entities or random blocks: the Bo3Object and Bo3BlockSpec classes.
            types.put("bo3Object", org.pepsoft.worldpainter.layers.bo2.Bo3Object.load(
                    Path.of(System.getProperty("wp.objects", "tests/fixtures/objects")).resolve("shrine.bo3").toFile()));
            // The other object classes the native writer builds, loaded from the test object files: a bo3 block with a
            // tile entity, an MCEdit schematic with entities, a Sponge schem and a structure with entities.
            final var objects = Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            types.put("bo3TileObject", org.pepsoft.worldpainter.layers.bo2.Bo3Object.load(objects.resolve("cache.bo3").toFile()));
            types.put("schematicObject", org.pepsoft.worldpainter.layers.bo2.Schematic.load(objects.resolve("menagerie.schematic").toFile()));
            types.put("schemObject", org.pepsoft.worldpainter.layers.bo2.Schem.load(objects.resolve("porch.schem").toFile()));
            types.put("structureObject", org.pepsoft.worldpainter.layers.bo2.Structure.load(objects.resolve("camp.nbt").toFile()));
            // Every jnbt tag class, and a list of each element type for the ListTag element classes.
            final var tags = new java.util.LinkedHashMap<String, org.jnbt.Tag>();
            tags.put("byte", new org.jnbt.ByteTag("byte", (byte) 1));
            tags.put("short", new org.jnbt.ShortTag("short", (short) 2));
            tags.put("int", new org.jnbt.IntTag("int", 3));
            tags.put("long", new org.jnbt.LongTag("long", 4L));
            tags.put("float", new org.jnbt.FloatTag("float", 5f));
            tags.put("double", new org.jnbt.DoubleTag("double", 6.0));
            tags.put("bytes", new org.jnbt.ByteArrayTag("bytes", new byte[]{7}));
            tags.put("string", new org.jnbt.StringTag("string", "eight"));
            tags.put("ints", new org.jnbt.IntArrayTag("ints", new int[]{9}));
            tags.put("longs", new org.jnbt.LongArrayTag("longs", new long[]{10L}));
            tags.put("compound", new org.jnbt.CompoundTag("compound", new java.util.HashMap<>(Map.of("int", new org.jnbt.IntTag("int", 11)))));
            final java.util.List<org.jnbt.Tag> elements = new java.util.ArrayList<>(tags.values());
            for (final var element : elements) {
                @SuppressWarnings({"unchecked", "rawtypes"})
                final var list = new org.jnbt.ListTag("list" + element.getClass().getSimpleName(), element.getClass(), new java.util.ArrayList<>(List.of(element)));
                tags.put(list.getName(), list);
            }
            @SuppressWarnings({"unchecked", "rawtypes"})
            final var lists = new org.jnbt.ListTag("listListTag", org.jnbt.ListTag.class, new java.util.ArrayList<>(List.of(tags.get("listIntTag"))));
            tags.put(lists.getName(), lists);
            tags.put("listEndTag", new org.jnbt.ListTag<>("listEndTag", org.jnbt.EndTag.class, new java.util.ArrayList<>()));
            types.put("nbtTags", new org.jnbt.CompoundTag("tags", new java.util.HashMap<>(tags)));
            // The Entity and TileEntity classes Entity.fromNBT and TileEntity.fromNBT pick by id.
            final var kinds = new java.util.ArrayList<Object>();
            for (final String id : new String[]{"minecraft:pig", "Painting", "Villager", "Player"}) {
                final var tag = new java.util.HashMap<String, org.jnbt.Tag>();
                tag.put("id", new org.jnbt.StringTag("id", id));
                kinds.add(org.pepsoft.minecraft.Entity.fromNBT(new org.jnbt.CompoundTag("", tag), new double[]{0.5, 0, 0.5}));
            }
            for (final String id : new String[]{"minecraft:barrel", "minecraft:chest", "minecraft:sign"}) {
                final var tag = new java.util.HashMap<String, org.jnbt.Tag>();
                tag.put("id", new org.jnbt.StringTag("id", id));
                kinds.add(org.pepsoft.minecraft.TileEntity.fromNBT(new org.jnbt.CompoundTag("", tag)));
            }
            types.put("nbtItemKinds", kinds);
            // A material with several properties: Guava's ImmutableMap form (one property gives an ImmutableBiMap).
            types.put("multiPropertyMaterial", org.pepsoft.minecraft.Material.get("minecraft:oak_fence",
                    Map.of("north", "false", "south", "false", "east", "true", "west", "false", "waterlogged", "false")));
        } catch (java.io.IOException e) {
            throw new java.io.UncheckedIOException(e);
        }
        types.put("decorationSettings", new CaveDecorationSettings());
        types.put("dripstoneSettings", new CaveDecorationSettings(false, false, false, true));
        types.put("lushCaveSettings", new CaveDecorationSettings(false, false, true, false));
        types.put("decorationRange", new int[]{0, 0});
        types.put("integer", Integer.valueOf(175));
        types.put("float", Float.valueOf(1));
        types.put("terrain", Terrain.values());
        types.put("borders", Dimension.Border.values());
        types.put("walls", Dimension.WallType.values());
        types.put("roles", Dimension.Role.values());
        types.put("layerAnchors", Dimension.LayerAnchor.values());
        types.put("materialModes", MixedMaterial.Mode.values());
        final var grain = Material.get("minecraft:oak_log", "axis", "x");
        types.put("customMaterial", new MixedMaterial("Schema mix", new MixedMaterial.Row[]{
                new MixedMaterial.Row(grain, 2, 1), new MixedMaterial.Row(Material.STONE, 3, 1)
        }, -1, 0x654321, new NoiseSettings(), 0, 0, false));
        types.put("groundCover", new GroundCoverLayer("Schema cover", (MixedMaterial) types.get("customMaterial"), Color.ORANGE));
        types.put("groundCoverEdges", GroundCoverLayer.EdgeShape.values());
        types.put("groundCoverAnchors", GroundCoverLayer.LayerAnchor.values());
        types.put("undergroundPockets", new UndergroundPocketsLayer("Schema deposit", (MixedMaterial) types.get("customMaterial"),
                null, 100, -32, 24, 100, Color.ORANGE));
        types.put("combinedLayer", new CombinedLayer("Schema combined layer", "A combined layer", Color.ORANGE));
        try {
            final var plants = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Schema plants", "A plant layer", Color.GREEN);
            final var setting = new org.pepsoft.worldpainter.layers.plants.PlantLayer.PlantSettings();
            for (final var name : new String[]{"occurrence", "growthFrom", "growthTo"}) {
                final var field = setting.getClass().getDeclaredField(name);
                field.setAccessible(true);
                if (name.equals("occurrence")) { field.setShort(setting, (short) 1); } else { field.setInt(setting, 1); }
            }
            plants.setSettings(0, setting);
            types.put("plantLayer", plants);
            final var tunnel = new org.pepsoft.worldpainter.layers.tunnel.TunnelLayer("Schema tunnel",
                    org.pepsoft.worldpainter.layers.tunnel.TunnelLayer.LayerMode.CAVE, Color.ORANGE, DefaultPlugin.JAVA_ANVIL_1_21_11);
            tunnel.setFloorNoise(new NoiseSettings(1L, 1, 1, 1.0f));
            tunnel.setRoofNoise(new NoiseSettings(2L, 1, 1, 1.0f));
            tunnel.setWallNoise(new NoiseSettings(3L, 1, 1, 1.0f));
            tunnel.setFloorMaterial((MixedMaterial) types.get("customMaterial"));
            tunnel.setWallMaterial((MixedMaterial) types.get("customMaterial"));
            tunnel.setRoofMaterial((MixedMaterial) types.get("customMaterial"));
            tunnel.setFillMaterial((MixedMaterial) types.get("customMaterial"));
            tunnel.setTunnelBiome(175);
            final var floorSetting = new org.pepsoft.worldpainter.layers.tunnel.TunnelLayer.LayerSettings(0, 1);
            floorSetting.setLayer(plants);
            floorSetting.setVariation(new NoiseSettings(4L, 1, 1, 1.0f));
            tunnel.setFloorLayers(new ArrayList<>(List.of(floorSetting)));
            tunnel.setRoofLayers(new ArrayList<>());
            types.put("tunnelLayer", tunnel);
            types.put("tunnelModes", org.pepsoft.worldpainter.layers.tunnel.TunnelLayer.Mode.values());
            types.put("tunnelFills", org.pepsoft.worldpainter.layers.tunnel.TunnelLayer.FillMode.values());
            types.put("tunnelLayerModes", org.pepsoft.worldpainter.layers.tunnel.TunnelLayer.LayerMode.values());
            types.put("tunnelEdges", org.pepsoft.worldpainter.layers.tunnel.TunnelLayer.EdgeShape.values());
        } catch (ReflectiveOperationException e) {
            throw new RuntimeException(e);
        }
        types.put("generators", Generator.values());
        types.put("netherGenerator", new SeededGenerator(Generator.NETHER, SEED));
        types.put("endGenerator", new SeededGenerator(Generator.END, SEED));
        types.put("directions", Direction.values());
        types.put("overlay", new Overlay(new File("reference.png")));
        types.put("overlays", new ArrayList<>());
        types.put("customBiome", new org.pepsoft.worldpainter.biomeschemes.CustomBiome("schema:biome", 200));
        types.put("materials", new Material[]{Material.DIRT, Material.GRAVEL, Material.GOLD_ORE, Material.IRON_ORE, Material.COAL,
            Material.LAPIS_LAZULI_ORE, Material.DIAMOND_ORE, Material.REDSTONE_ORE, Material.STATIONARY_WATER, Material.STATIONARY_LAVA,
            Material.EMERALD_ORE, Material.get("minecraft:copper_ore"), Material.get("minecraft:nether_quartz_ore"),
            Material.get("minecraft:ancient_debris"), Material.get("minecraft:nether_gold_ore")});
        return types;
    }

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        switch (args[0]) {
            case "schema" -> {
                final var world = flatWorld("WorldPainter Native schema");
                write(args[1], world, schema());
            }
            case "flat" -> {
                final var world = flatWorld("Created in C++ 🌍");
                world.getDimension(Dimension.Anchor.NORMAL_DETAIL).setLayerSettings(Resources.INSTANCE, null);
                write(args[1], world, null);
            }
            case "factory-resize" -> writeFactoryResize(args[1], args[2], args[3]);
            case "authored-factory" -> writeAuthoredFactory(args[1], args[2], args[3]);
            case "check-authored-factory" -> checkAuthoredFactory(args[1], args[2]);
            case "authored-materials" -> authorMaterials(args[1], args[2], args.length > 3 ? args[3] : null);
            case "authored-ground-cover" -> authorGroundCover(args[1], args[2]);
            case "authored-underground-pockets" -> authorUndergroundPockets(args[1], args[2]);
            case "paint-combined-layers" -> paintCombinedLayers(args[1], args[2]);
            case "check-combined-layer-paint" -> checkCombinedLayerPaint(args[1], args[2]);
            case "data-packs" -> {
                // A project with data packs: relative File paths as given, one of them missing.
                final var world = flatWorld("Data packs");
                world.getDimension(Dimension.Anchor.NORMAL_DETAIL).setLayerSettings(Resources.INSTANCE, null);
                final var packs = new ArrayList<File>();
                for (int i = 2; i < args.length; i++) { packs.add(new File(args[i])); }
                world.setDataPacks(packs);
                write(args[1], world, null);
            }
            case "read-data-packs" -> {
                final var packs = load(args[1]).getDataPacks();
                System.out.println(packs == null ? "none" : packs.stream().map(File::getName).collect(java.util.stream.Collectors.joining(" ")));
            }
            case "world-options" -> {
                // Print a project's export options the way the native checks compare them.
                final var world = load(args[1]);
                final var border = world.getBorderSettings();
                System.out.println(world.getGameType() + " " + world.getDifficulty() + " " + world.isAllowCheats() + " " + world.isMapFeatures() + " "
                        + world.isCreateGoodiesChest() + " " + border.getCentreX() + " " + border.getCentreY() + " " + border.getSize() + " "
                        + border.getSafeZone() + " " + border.getWarningBlocks() + " " + border.getWarningTime() + " " + border.getSizeLerpTarget() + " "
                        + border.getSizeLerpTime() + " " + border.getDamagePerBlock() + " "
                        + world.getDimension(Dimension.Anchor.NORMAL_DETAIL).getGenerator().getType());
            }
            case "layer-preset" -> {
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var layer = surface.getCustomLayers().stream().filter(entry -> entry.getId().equals(args[2])).findFirst().orElseThrow();
                try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(Path.of(args[3]))))) {
                    out.writeObject(layer);
                }
            }
            case "check-plants-preset" -> {
                final org.pepsoft.worldpainter.layers.plants.PlantLayer layer;
                try (var in = new java.io.ObjectInputStream(new java.util.zip.GZIPInputStream(Files.newInputStream(Path.of(args[1]))))) {
                    layer = (org.pepsoft.worldpainter.layers.plants.PlantLayer) in.readObject();
                }
                System.out.println("Java read " + layer.getName() + " with " + layer.getConfiguredPlants().size() + " plants, farmland "
                        + layer.isGenerateFarmland() + ", valid blocks only " + layer.isOnlyOnValidBlocks());
            }
            case "check-plants-edit" -> {
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var meadow = (org.pepsoft.worldpainter.layers.plants.PlantLayer) surface.getCustomLayers().stream()
                        .filter(layer -> layer.getId().equals("Reference plants meadow")).findFirst().orElseThrow();
                final var fern = meadow.getSettings(2);
                final var occurrence = fern.getClass().getDeclaredField("occurrence");
                occurrence.setAccessible(true);
                if (!surface.getBitLayerValueAt(meadow, 100, 20) || !surface.getBitLayerValueAt(meadow, 99, 19)
                        || occurrence.getShort(fern) != 7 || meadow.getConfiguredPlants().size() != 10) {
                    throw new IllegalStateException("Java did not read the native Plants edits");
                }
                final var authored = (org.pepsoft.worldpainter.layers.plants.PlantLayer) surface.getCustomLayers().stream()
                        .filter(layer -> layer.getId().equals("Authored crops.1")).findFirst().orElseThrow();
                if (!surface.getBitLayerValueAt(authored, 20, 100) || authored.getConfiguredPlants().size() != 1
                        || !authored.getName().equals("Authored crops")) {
                    throw new IllegalStateException("Java did not read the native-authored Plants layer");
                }
                System.out.println("Java read the native Plants edits");
            }
            case "objects-preset" -> {
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var layer = surface.getCustomLayers().stream().filter(l -> l.getId().equals(args[2])).findFirst().orElseThrow();
                try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(Path.of(args[3]))))) {
                    out.writeObject(layer);
                }
            }
            case "check-objects-preset" -> {
                final org.pepsoft.worldpainter.layers.Bo2Layer layer;
                try (var in = new java.io.ObjectInputStream(new java.util.zip.GZIPInputStream(Files.newInputStream(Path.of(args[1]))))) {
                    layer = (org.pepsoft.worldpainter.layers.Bo2Layer) in.readObject();
                }
                System.out.println("Java read " + layer.getName() + " with " + layer.getObjectProvider().getAllObjects().size() + " objects");
            }
            case "check-terrains" -> {
                final var expected = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var actual = load(args[2]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var seen = new java.util.HashSet<Terrain>();
                for (final var tile : expected.getTiles()) {
                    final var other = actual.getTile(tile.getX(), tile.getY());
                    for (int x = 0; x < 128; x++) {
                        for (int z = 0; z < 128; z++) {
                            if (other.getTerrain(x, z) != tile.getTerrain(x, z)) { throw new IllegalStateException("Terrain differs at " + x + "," + z); }
                            seen.add(tile.getTerrain(x, z));
                        }
                    }
                }
                if (actual.getSubsurfaceMaterial() != expected.getSubsurfaceMaterial()) { throw new IllegalStateException("Subsurface differs"); }
                System.out.println("Java read " + seen.size() + " terrains and subsurface " + actual.getSubsurfaceMaterial());
            }
            case "check-studio" -> {
                // Every Biome Studio layer in a native-written project and preset reads back in Java with its parts.
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                int count = 0;
                for (final var custom : surface.getCustomLayers()) {
                    if (!(custom instanceof CombinedLayer combined) || !"Biome Studio".equals(combined.getPalette())) { continue; }
                    count++;
                    final var parts = new java.util.ArrayList<String>();
                    for (final var part : combined.getLayers()) {
                        parts.add(part.getClass().getSimpleName() + ":" + part.getName() + "@" + combined.getFactors().get(part));
                    }
                    System.out.println(combined.getName() + " terrain=" + combined.getTerrain() + " biome=" + combined.getBiome() + " " + parts);
                    if (combined.getTerrain() != null && combined.getTerrain().isCustom() && combined.getTerrain().getCustomTerrainIndex() < 0) {
                        throw new IllegalStateException("Broken terrain in " + combined.getName());
                    }
                }
                if (count < Integer.parseInt(args[2])) { throw new IllegalStateException("Only " + count + " studio layers"); }
                for (int i = 3; i < args.length; i++) {
                    try (var in = new java.io.ObjectInputStream(new java.util.zip.GZIPInputStream(Files.newInputStream(Path.of(args[i]))))) {
                        final var layer = (CombinedLayer) in.readObject();
                        System.out.println("preset " + layer.getName() + " " + layer.getLayers().size() + " parts");
                    }
                }
            }
            case "combined-preset" -> {
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(Path.of(args[3]))))) {
                    out.writeObject(combinedLayer(surface, args[2]));
                }
            }
            case "custom-annotations" -> {
                // A flat project with a CustomAnnotationLayer painted in a square.
                final var world = flatWorld("Created in C++ 🌍");
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var notes = new org.pepsoft.worldpainter.layers.CustomAnnotationLayer("Survey notes", "Where to build", new java.awt.Color(0x33aa77));
                final var id = org.pepsoft.worldpainter.layers.Layer.class.getDeclaredField("id");
                id.setAccessible(true);
                id.set(notes, "Reference notes");
                surface.setCustomLayers(new java.util.ArrayList<>(java.util.List.of(notes)));
                for (int z = 10; z < 20; z++) {
                    for (int x = 30; x < 45; x++) { surface.setBitLayerValueAt(notes, x, z, true); }
                }
                write(args[1], world, null);
            }
            case "check-custom-annotations" -> {
                // Prints every CustomAnnotationLayer with its colour and the number of painted columns.
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                for (final var layer : surface.getCustomLayers()) {
                    if (!(layer instanceof org.pepsoft.worldpainter.layers.CustomAnnotationLayer)) { continue; }
                    int painted = 0;
                    for (final var tile : surface.getTiles()) {
                        for (int x = 0; x < 128; x++) {
                            for (int z = 0; z < 128; z++) { if (tile.getBitLayerValue(layer, x, z)) { painted++; } }
                        }
                    }
                    final var colour = org.pepsoft.worldpainter.layers.CustomLayer.class.getDeclaredField("colour");
                    colour.setAccessible(true);
                    System.out.println(layer.getId() + " '" + layer.getName() + "' '" + layer.getDescription() + "' colour="
                            + Integer.toHexString(colour.getInt(layer)) + " export=" + ((org.pepsoft.worldpainter.layers.CustomLayer) layer).isExport() + " painted=" + painted);
                }
            }
            case "change-height" -> {
                // World → Change height with unchanged limits: scale heights by args[3] percent, then shift by args[4].
                final var world = load(args[1]);
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                org.pepsoft.worldpainter.util.WorldUtils.resizeDimension(surface, surface.getMinHeight(), surface.getMaxHeight(),
                        org.pepsoft.worldpainter.HeightTransform.get(Integer.parseInt(args[3]), Integer.parseInt(args[4])), false, null);
                write(args[2], world, null);
            }
            case "extend-west" -> {
                // Adds a column of tiles west of the surface with the dimension's own tile factory, then saves.
                final var world = load(args[1]);
                final var dimension = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final int west = dimension.getLowestX() - 1;
                for (int y = dimension.getLowestY(); y <= dimension.getHighestY(); y++) {
                    dimension.addTile(dimension.getTileFactory().createTile(west, y));
                }
                write(args[2], world, null);
            }
            case "scale" -> {
                // Scales the surface by args[3] percent, as World → Scale does, then saves the project.
                final var world = load(args[1]);
                world.transform(Dimension.Anchor.NORMAL_DETAIL,
                        org.pepsoft.worldpainter.CoordinateTransform.getScalingInstance(Integer.parseInt(args[3]) / 100f), null);
                System.out.println("spawn " + world.getSpawnPoint().x + "," + world.getSpawnPoint().y);
                write(args[2], world, null);
            }
            case "transform" -> {
                // Rotates the surface clockwise by args[3] degrees, then shifts it by args[4], args[5] blocks.
                final var world = load(args[1]);
                final var anchor = Dimension.Anchor.NORMAL_DETAIL;
                final int degrees = Integer.parseInt(args[3]);
                if (degrees != 0) {
                    world.transform(anchor, degrees == 90 ? org.pepsoft.worldpainter.CoordinateTransform.ROTATE_CLOCKWISE_90_DEGREES
                            : degrees == 180 ? org.pepsoft.worldpainter.CoordinateTransform.ROTATE_180_DEGREES
                            : org.pepsoft.worldpainter.CoordinateTransform.ROTATE_CLOCKWISE_270_DEGREES, null);
                }
                final int dx = Integer.parseInt(args[4]), dy = Integer.parseInt(args[5]);
                if (dx != 0 || dy != 0) { world.transform(anchor, new org.pepsoft.worldpainter.Translation(dx, dy), null); }
                System.out.println("spawn " + world.getSpawnPoint().x + "," + world.getSpawnPoint().y);
                write(args[2], world, null);
            }
            case "check-tree-settings" -> {
                // Prints the tree layer settings and the paint at the given columns, as Java reads them.
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                for (var layer : new org.pepsoft.worldpainter.layers.Layer[]{DeciduousForest.INSTANCE, org.pepsoft.worldpainter.layers.PineForest.INSTANCE,
                        org.pepsoft.worldpainter.layers.SwampLand.INSTANCE, org.pepsoft.worldpainter.layers.Jungle.INSTANCE}) {
                    final var settings = (org.pepsoft.worldpainter.layers.exporters.TreesExporter.TreeLayerSettings<?>) surface.getLayerSettings(layer);
                    System.out.print(layer.getName() + (settings == null ? " defaults" : " min=" + settings.getMinimumLevel() + " chance=" + settings.getTreeChance()
                            + " water=" + settings.getMaxWaterDepth() + " incidence=" + settings.getMushroomIncidence() + " cap=" + settings.getLayerStrengthCap()
                            + " mushrooms=" + settings.getMushroomChance()));
                    for (int i = 2; i + 1 < args.length; i += 2) {
                        System.out.print(" " + args[i] + "," + args[i + 1] + "=" + surface.getLayerValueAt(layer, Integer.parseInt(args[i]), Integer.parseInt(args[i + 1])));
                    }
                    System.out.println();
                }
            }
            case "check-combined-preset" -> {
                final CombinedLayer layer;
                try (var in = new java.io.ObjectInputStream(new java.util.zip.GZIPInputStream(Files.newInputStream(Path.of(args[1]))))) {
                    layer = (CombinedLayer) in.readObject();
                }
                final var expected = combinedLayer(load(args[2]).getDimension(Dimension.Anchor.NORMAL_DETAIL), layer.getId());
                if (!layer.getName().equals(expected.getName()) || !layer.getLayers().equals(expected.getLayers())
                        || layer.getBiome() != expected.getBiome() || layer.getTerrain() != expected.getTerrain()) {
                    throw new IllegalStateException("The native Combined Layer preset differs from " + expected.getName());
                }
                for (final var component : layer.getLayers()) {
                    if (!layer.getFactors().get(component).equals(expected.getFactors().get(component))) { throw new IllegalStateException("Weight differs for " + component); }
                }
                System.out.println("Java read " + layer.getName() + " with " + layer.getLayers().size() + " components");
            }
            case "check-object-preset" -> {
                // Prints what Java reads from a Custom Objects .layer preset.
                final org.pepsoft.worldpainter.layers.Bo2Layer layer;
                try (var in = new java.io.ObjectInputStream(new java.util.zip.GZIPInputStream(Files.newInputStream(Path.of(args[1]))))) {
                    layer = (org.pepsoft.worldpainter.layers.Bo2Layer) in.readObject();
                }
                System.out.println(layer.getName() + " density " + layer.getDensity() + " grid " + layer.getGridX() + "x" + layer.getGridY()
                        + " displacement " + layer.getRandomDisplacement());
                final var provider = layer.getObjectProvider();
                for (final var object : provider.getAllObjects()) {
                    int blocks = 0;
                    final var size = object.getDimensions();
                    for (int x = 0; x < size.x; x++) { for (int y = 0; y < size.y; y++) { for (int z = 0; z < size.z; z++) {
                        if (object.getMask(x, y, z)) { blocks++; }
                    } } }
                    System.out.println("  " + object.getName() + " " + size + " blocks " + blocks + " attributes " + new java.util.TreeMap<>(object.getAttributes()));
                }
            }
            case "compare-object-preset" -> {
                // Compares every object of a native Custom Objects preset with Java's own load of the file it names:
                // dimensions, offset, every block's material and the attributes other than the file.
                // A .world names a project: its first Custom Objects layer, which must also have paint.
                final org.pepsoft.worldpainter.layers.Bo2Layer layer;
                if (args[1].endsWith(".world")) {
                    final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                    layer = surface.getCustomLayers().stream().filter(org.pepsoft.worldpainter.layers.Bo2Layer.class::isInstance)
                            .map(org.pepsoft.worldpainter.layers.Bo2Layer.class::cast).findFirst().orElseThrow();
                    if (surface.getLayerValueAt(layer, 20, 30) != 15) { throw new IllegalStateException("The project lost the layer's paint"); }
                } else {
                    try (var in = new java.io.ObjectInputStream(new java.util.zip.GZIPInputStream(Files.newInputStream(Path.of(args[1]))))) {
                        layer = (org.pepsoft.worldpainter.layers.Bo2Layer) in.readObject();
                    }
                }
                int checked = 0;
                for (final var object : layer.getObjectProvider().getAllObjects()) {
                    final var file = Path.of(args[2]).resolve(object.getAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE).getName()).toFile();
                    final var name = file.getName().toLowerCase();
                    final org.pepsoft.worldpainter.objects.WPObject loaded = name.endsWith(".bo3") ? org.pepsoft.worldpainter.layers.bo2.Bo3Object.load(file)
                            : name.endsWith(".schematic") ? org.pepsoft.worldpainter.layers.bo2.Schematic.load(file)
                            : name.endsWith(".schem") ? org.pepsoft.worldpainter.layers.bo2.Schem.load(file)
                            : name.endsWith(".nbt") ? org.pepsoft.worldpainter.layers.bo2.Structure.load(file)
                            : org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(file);
                    // Java's own save and reload of the object: deserialized materials resolve to their canonical form.
                    final var buffer = new java.io.ByteArrayOutputStream();
                    try (var out = new java.io.ObjectOutputStream(buffer)) { out.writeObject(loaded); }
                    final org.pepsoft.worldpainter.objects.WPObject expected;
                    try (var in = new java.io.ObjectInputStream(new java.io.ByteArrayInputStream(buffer.toByteArray()))) {
                        expected = (org.pepsoft.worldpainter.objects.WPObject) in.readObject();
                    }
                    if (!object.getDimensions().equals(expected.getDimensions()) || !object.getOffset().equals(expected.getOffset())
                            || !object.getName().equals(expected.getName()) || object.getClass() != expected.getClass()) {
                        throw new IllegalStateException(object.getName() + " differs: " + object.getDimensions() + "/" + expected.getDimensions() + " " + object.getOffset() + "/" + expected.getOffset() + " " + object.getName() + "/" + expected.getName() + " " + object.getClass() + "/" + expected.getClass());
                    }
                    final var size = object.getDimensions();
                    for (int x = 0; x < size.x; x++) { for (int y = 0; y < size.y; y++) { for (int z = 0; z < size.z; z++) {
                        if (object.getMask(x, y, z) != expected.getMask(x, y, z)
                                || (object.getMask(x, y, z) && !object.getMaterial(x, y, z).equals(expected.getMaterial(x, y, z)))) {
                            throw new IllegalStateException(object.getName() + " differs at " + x + "," + y + "," + z + ": " + (object.getMask(x, y, z) ? object.getMaterial(x, y, z).blockType + ":" + object.getMaterial(x, y, z).data + " " + object.getMaterial(x, y, z).identity : null) + " / " + (expected.getMask(x, y, z) ? expected.getMaterial(x, y, z).blockType + ":" + expected.getMaterial(x, y, z).data + " " + expected.getMaterial(x, y, z).identity : null));
                        }
                    } } }
                    final var a = new java.util.TreeMap<>(object.getAttributes() == null ? Map.of() : object.getAttributes());
                    a.remove(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE.key);
                    final var b = new java.util.TreeMap<>(expected.getAttributes() == null ? Map.of() : expected.getAttributes());
                    b.remove(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE.key);
                    if (!a.equals(b)) { throw new IllegalStateException(object.getName() + " attributes " + a + " != " + b); }
                    final var entities = object.getEntities() == null ? 0 : object.getEntities().size();
                    final var expectedEntities = expected.getEntities() == null ? 0 : expected.getEntities().size();
                    final var tiles = object.getTileEntities() == null ? 0 : object.getTileEntities().size();
                    final var expectedTiles = expected.getTileEntities() == null ? 0 : expected.getTileEntities().size();
                    if (entities != expectedEntities || tiles != expectedTiles) { throw new IllegalStateException(object.getName() + " entity counts differ"); }
                    checked++;
                }
                System.out.println("identical objects: " + checked);
            }
            case "check-export-settings" -> {
                // Prints the JavaExportSettings Java reads from a project, or null.
                final var settings = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL).getExportSettings();
                if (settings instanceof org.pepsoft.worldpainter.platforms.JavaExportSettings java) {
                    System.out.println(java.getWaterMode() + " " + java.getLavaMode() + " " + java.getSandMode() + " " + java.getGravelMode() + " "
                            + java.getCementMode() + " " + java.isFlowWater() + " " + java.isFlowLava() + " " + java.isCalculateSkyLight() + " "
                            + java.isCalculateBlockLight() + " " + java.isCalculateLeafDistance() + " " + java.isRemoveFloatingLeaves() + " "
                            + java.isMakeAllLeavesPersistent() + " " + java.isRemovePlants());
                } else {
                    System.out.println(settings);
                }
            }
            case "apply-combined" -> {
                final var world = load(args[1]);
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var holder = Class.forName("java.lang.Math$RandomNumberGeneratorHolder").getDeclaredField("randomNumberGenerator");
                holder.setAccessible(true);
                ((Random) holder.get(null)).setSeed(Long.parseLong(args[4]));
                combinedLayer(surface, args[3]).apply(surface);
                write(args[2], world, null);
            }
            case "import-map" -> {
                // MapImportDialog.importWorld: the noise tile factory from the save's build limits, then JavaMapImporter.
                final var dir = new java.io.File(args[1]);
                org.pepsoft.worldpainter.plugins.WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), org.pepsoft.worldpainter.WPContext.INSTANCE);
                final var info = org.pepsoft.worldpainter.plugins.PlatformManager.getInstance().identifyMap(dir);
                final var levelDat = org.pepsoft.minecraft.JavaLevel.load(new java.io.File(dir, "level.dat"));
                final int minHeight = levelDat.getMinHeight(), maxHeight = levelDat.getMaxHeight();
                final int waterLevel = levelDat.getVersion() == org.pepsoft.minecraft.Constants.VERSION_MCREGION ? maxHeight / 2 - 2 : 62;
                final var tileFactory = TileFactoryFactory.createNoiseTileFactory(0, Terrain.GRASS, minHeight, maxHeight, waterLevel - 4, waterLevel, false, true, 20, 1.0);
                final var dims = new java.util.HashSet<Integer>();
                dims.add(org.pepsoft.worldpainter.Constants.DIM_NORMAL);
                if (args.length > 4 && args[4].contains("nether")) { dims.add(org.pepsoft.worldpainter.Constants.DIM_NETHER); }
                if (args.length > 4 && args[4].contains("end")) { dims.add(org.pepsoft.worldpainter.Constants.DIM_END); }
                final var importer = new org.pepsoft.worldpainter.importing.JavaMapImporter(info.platform, tileFactory, new java.io.File(dir, "level.dat"),
                        null, org.pepsoft.worldpainter.importing.MapImporter.ReadOnlyOption.valueOf(args[3]), dims);
                final var world = importer.doImport(null);
                if (importer.getWarnings() != null) { System.out.println("warnings: " + importer.getWarnings()); }
                write(args[2], world, null);
            }
            case "compare-tiles" -> {
                final var anchor = args.length > 3 && args[3].equals("nether") ? Dimension.Anchor.NETHER_DETAIL
                        : args.length > 3 && args[3].equals("end") ? Dimension.Anchor.END_DETAIL : Dimension.Anchor.NORMAL_DETAIL;
                final var a = load(args[1]).getDimension(anchor);
                final var b = load(args[2]).getDimension(anchor);
                int differences = 0;
                if (a.getTileCount() != b.getTileCount()) { System.out.println("tile count " + a.getTileCount() + "/" + b.getTileCount()); differences++; }
                if (a.getMinHeight() != b.getMinHeight() || a.getMaxHeight() != b.getMaxHeight()) {
                    System.out.println("build limits " + a.getMinHeight() + ".." + a.getMaxHeight() + "/" + b.getMinHeight() + ".." + b.getMaxHeight());
                    differences++;
                }
                final java.util.function.Function<Dimension, String> customBiomes = dimension -> dimension.getCustomBiomes() == null ? "[]"
                        : dimension.getCustomBiomes().stream().map(biome -> biome.getId() + "=" + biome.getName()).toList().toString();
                if (!customBiomes.apply(a).equals(customBiomes.apply(b))) {
                    System.out.println("custom biomes " + customBiomes.apply(a) + "/" + customBiomes.apply(b));
                    differences++;
                }
                for (final var tile : a.getTiles()) {
                    final var other = b.getTile(tile.getX(), tile.getY());
                    if (other == null) { System.out.println("missing tile " + tile.getX() + "," + tile.getY()); differences++; continue; }
                    final var layers = new java.util.TreeMap<String, org.pepsoft.worldpainter.layers.Layer>();
                    for (final var layer : tile.getLayers()) { layers.put(layer.getId(), layer); }
                    for (final var layer : other.getLayers()) { layers.put(layer.getId(), layer); }
                    for (int x = 0; x < 128; x++) {
                        for (int z = 0; z < 128; z++) {
                            final java.util.List<String> diff = new java.util.ArrayList<>();
                            if (tile.getTerrain(x, z) != other.getTerrain(x, z)) { diff.add("terrain " + tile.getTerrain(x, z) + "/" + other.getTerrain(x, z)); }
                            if (tile.getWaterLevel(x, z) != other.getWaterLevel(x, z)) { diff.add("water " + tile.getWaterLevel(x, z) + "/" + other.getWaterLevel(x, z)); }
                            // Projects with different build limits store heights from different bases: compare the elevations then.
                            if (a.getMinHeight() == b.getMinHeight() ? tile.getRawHeight(x, z) != other.getRawHeight(x, z)
                                                                     : tile.getHeight(x, z) != other.getHeight(x, z)) {
                                diff.add("height " + tile.getHeight(x, z) + "/" + other.getHeight(x, z));
                            }
                            for (final var layer : layers.values()) {
                                final var left = layer.getDataSize().maxValue == 1 ? (tile.getBitLayerValue(layer, x, z) ? 1 : 0) : tile.getLayerValue(layer, x, z);
                                final var otherLayer = other.getLayers().stream().filter(l -> l.getId().equals(layer.getId())).findFirst().orElse(layer);
                                final var right = layer.getDataSize().maxValue == 1 ? (other.getBitLayerValue(otherLayer, x, z) ? 1 : 0) : other.getLayerValue(otherLayer, x, z);
                                if (left != right) { diff.add(layer.getId() + " " + left + "/" + right); }
                            }
                            if (!diff.isEmpty() && differences++ < 20) { System.out.println((tile.getX() * 128 + x) + "," + (tile.getY() * 128 + z) + ": " + diff); }
                        }
                    }
                }
                System.out.println(differences == 0 ? "identical" : differences + " differing columns");
                if (differences != 0) { System.exit(1); }
            }
            case "check-authored-combined" -> checkAuthoredCombined(args[1], args[2].equals("edited"));
            case "edit-authored-combined" -> editAuthoredCombined(args[1], args[2]);
            case "authored-annotations" -> {
                final var world = flatWorld("Created in C++ 🌍");
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                surface.setLayerSettings(Resources.INSTANCE, null);
                final var annotations = new AnnotationsSettings();
                annotations.setExport(true);
                surface.setLayerSettings(Annotations.INSTANCE, annotations);
                for (int z = 13; z <= 15; z++) {
                    for (int x = 11; x <= 13; x++) { surface.setLayerValueAt(Annotations.INSTANCE, x, z, 14); }
                }
                write(args[1], world, null);
            }
            case "copy-selection-new-tiles" -> {
                final var world = flatWorld("Created in C++ 🌍");
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                surface.setLayerSettings(Resources.INSTANCE, null);
                final var tile = surface.getTile(0, 0);
                for (int z = 12; z < 22; z++) {
                    for (int x = 10; x < 20; x++) {
                        tile.setHeight(x, z, 70 + (x + z) % 12 * 0.125f);
                        tile.setTerrain(x, z, Terrain.SANDSTONE);
                        tile.setWaterLevel(x, z, 74);
                        tile.setLayerValue(Annotations.INSTANCE, x, z, 14);
                        tile.setLayerValue(Biome.INSTANCE, x, z, 37);
                        if ((x + z) % 2 == 0) { tile.setBitLayerValue(Frost.INSTANCE, x, z, true); }
                    }
                }
                final var selection = new SelectionHelper(surface);
                selection.addToSelection(new java.awt.Rectangle(10, 12, 10, 10));
                write(args[1], world, null);
                final var options = new SelectionOptions();
                options.setCreateNewTiles(true);
                options.setCopyAnnotations(true);
                selection.setOptions(options);
                selection.copySelection(260, 30, null);
                write(args[2], world, null);
            }
            case "blend-selection" -> {
                final var world = flatWorld("Created in C++ 🌍");
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                surface.setLayerSettings(Resources.INSTANCE, null);
                surface.addTile(surface.getTileFactory().createTile(1, 0));
                for (int z = 12; z < 94; z++) {
                    for (int x = 89; x < 166; x++) {
                        surface.setRawHeightAt(x, z, 30299 + (x * 53 + z * 137) % 19193);
                        surface.setWaterLevelAt(x, z, 61 + (x + z) % 17);
                        surface.setTerrainAt(x, z, (x + z) % 3 == 0 ? Terrain.SANDSTONE : Terrain.GRASS);
                        surface.setLayerValueAt(Annotations.INSTANCE, x, z, (x + z * 2) % 16);
                        surface.setLayerValueAt(Biome.INSTANCE, x, z, (x + z) % 10 == 0 ? 255 : (x + z) % 2 == 0 ? 37 : 2);
                        surface.setLayerValueAt(Resources.INSTANCE, x, z, (x + z) % 16);
                        surface.setLayerValueAt(Caverns.INSTANCE, x, z, (x * 5 + z) % 16);
                        surface.setBitLayerValueAt(Frost.INSTANCE, x, z, (x + z) % 4 == 0);
                        surface.setBitLayerValueAt(org.pepsoft.worldpainter.layers.Void.INSTANCE, x, z, (x + z) % 3 == 0);
                        surface.setBitLayerValueAt(FloodWithLava.INSTANCE, x, z, (x + z) % 5 == 0);
                    }
                }
                final var selection = new SelectionHelper(surface);
                selection.addToSelection(new java.awt.Rectangle(98, 18, 54, 57));
                selection.removeFromSelection(new java.awt.Rectangle(144, 18, 8, 8));
                write(args[1], world, null);
                final var options = new SelectionOptions();
                options.setDoBlending(true);
                options.setCopyAnnotations(true);
                selection.setOptions(options);
                final var random = SelectionHelper.class.getDeclaredField("RANDOM");
                random.setAccessible(true);
                ((Random) random.get(null)).setSeed(surface.getMinecraftSeed());
                selection.copySelection(108, 27, null);
                write(args[2], world, null);
            }
            case "check-dripstone-project" -> {
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var authored = args[2].equals("authored");
                final var cleared = args[2].equals("cleared");
                final var settings = authored
                        ? ((ChasmsSettings) surface.getLayerSettings(Chasms.INSTANCE)).getCaveDecorationSettings()
                        : ((CavernsSettings) surface.getLayerSettings(Caverns.INSTANCE)).getCaveDecorationSettings();
                final var key = CaveDecorationSettings.Decoration.DRIPSTONE_CAVE_PATCHES;
                if (cleared ? settings.isEnabled(key) : !settings.isEnabledAt(key, -30) || settings.isEnabledAt(key, 26)) {
                    throw new IllegalStateException("The saved dripstone elevations changed");
                }
                final var noiseField = CaveDecorationSettings.class.getDeclaredField("noiseSettingsMap");
                noiseField.setAccessible(true);
                final var noise = (NoiseSettings) ((Map<?, ?>) noiseField.get(settings)).get(key);
                if (cleared ? noise != null : noise == null || noise.getRange() != 750 || noise.getRoughness() != 2
                        || noise.getScale() != 1.75f || noise.getSeed() != 23) {
                    throw new IllegalStateException("The saved dripstone noise settings changed");
                }
                if (settings.isEnabled(CaveDecorationSettings.Decoration.GLOW_LICHEN) != authored
                        || settings.isEnabled(CaveDecorationSettings.Decoration.BROWN_MUSHROOM) != authored) {
                    throw new IllegalStateException("Other cave decorations changed during the dripstone edit");
                }
            }
            case "check-lush-cave-project" -> {
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final var authored = args[2].equals("authored");
                final var settings = authored
                        ? ((ChasmsSettings) surface.getLayerSettings(Chasms.INSTANCE)).getCaveDecorationSettings()
                        : ((CavernsSettings) surface.getLayerSettings(Caverns.INSTANCE)).getCaveDecorationSettings();
                final var key = CaveDecorationSettings.Decoration.LUSH_CAVE_PATCHES;
                if (!settings.isEnabledAt(key, -21) || settings.isEnabledAt(key, 32)
                        || settings.isEnabled(CaveDecorationSettings.Decoration.DRIPSTONE_CAVE_PATCHES) == authored) {
                    throw new IllegalStateException("The saved lush cave elevations or companion dripstone patch changed");
                }
                final var noiseField = CaveDecorationSettings.class.getDeclaredField("noiseSettingsMap");
                noiseField.setAccessible(true);
                final var noise = (NoiseSettings) ((Map<?, ?>) noiseField.get(settings)).get(key);
                if (noise == null || noise.getRange() != 725 || noise.getRoughness() != 3 || noise.getScale() != 1.5f || noise.getSeed() != 26) {
                    throw new IllegalStateException("The saved lush cave noise settings changed");
                }
                if (!settings.isEnabled(CaveDecorationSettings.Decoration.GLOW_LICHEN)
                        || !settings.isEnabled(CaveDecorationSettings.Decoration.BROWN_MUSHROOM)) {
                    throw new IllegalStateException("Other cave decorations changed during the lush cave edit");
                }
            }
            case "ground-cover-presets" -> groundCoverPresets(args[1]);
            case "underground-pockets-presets" -> undergroundPocketsPresets(args[1]);
            case "check-ground-cover-preset" -> {
                try (var in = new ObjectInputStream(new GZIPInputStream(new FileInputStream(args[1])))) {
                    final var layer = (GroundCoverLayer) in.readObject();
                    if (!layer.getName().equals(args[2])) { throw new IllegalStateException("The layer name changed"); }
                    if (layer.getName().equals("Patterned bands") && (!(layer.getPaint() instanceof BufferedImage pattern)
                            || pattern.getRGB(1, 1) != 0x7f4c715f || layer.getMaterial().getMode() != MixedMaterial.Mode.LAYERED)) {
                        throw new IllegalStateException("The layer texture or mix changed");
                    }
                }
            }
            case "check-underground-pockets-preset" -> {
                try (var in = new ObjectInputStream(new GZIPInputStream(new FileInputStream(args[1])))) {
                    final var layer = (UndergroundPocketsLayer) in.readObject();
                    if (!layer.getName().equals(args[2])) { throw new IllegalStateException("The layer name changed"); }
                    if (layer.getName().equals("Shallow ore") && (!(layer.getPaint() instanceof BufferedImage pattern)
                            || pattern.getRGB(1, 1) != 0x7f4c715f || layer.getMaterial().getSingleMaterial() != Material.IRON_ORE)) {
                        throw new IllegalStateException("The Underground Pockets texture or mix changed");
                    }
                }
            }
            case "rewrite-terrain-preset" -> writeMaterialPreset(loadMaterialPreset(args[1]), args[2]);
            case "check-terrain-preset" -> checkMaterialPreset(args[1], args[2]);
            case "layers" -> {
                final var world = flatWorld("Created in C++ 🌍");
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                surface.setLayerSettings(Resources.INSTANCE, null);
                final var tile = surface.getTile(0, 0);
                tile.setBitLayerValue(Frost.INSTANCE, 22, 38, true);
                tile.setBitLayerValue(FloodWithLava.INSTANCE, 9, 61, true);
                tile.setLayerValue(Resources.INSTANCE, 119, 87, 11);
                tile.setLayerValue(DeciduousForest.INSTANCE, 19, 52, 15);
                tile.setLayerValue(DeciduousForest.INSTANCE, 20, 52, 4);
                tile.setLayerValue(org.pepsoft.worldpainter.layers.PineForest.INSTANCE, 20, 52, 9);
                tile.setLayerValue(org.pepsoft.worldpainter.layers.SwampLand.INSTANCE, 21, 53, 12);
                tile.setLayerValue(org.pepsoft.worldpainter.layers.Jungle.INSTANCE, 22, 54, 6);
                tile.setLayerValue(Biome.INSTANCE, 64, 64, 37);
                write(args[1], world, null);
            }
            case "expand", "replace", "annotated" -> {
                final var world = flatWorld("Created in C++ 🌍");
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                surface.setLayerSettings(Resources.INSTANCE, null);
                if (args[0].equals("annotated")) {
                    surface.getTile(0, 0).setLayerValue(Annotations.INSTANCE, 22, 38, 6);
                } else {
                    surface.addTile(surface.getTileFactory().createTile(-1, 0));
                    if (args[0].equals("replace")) {
                        surface.removeTile(0, 0);
                        world.setSpawnPoint(new Point(-64, 64));
                    }
                }
                write(args[1], world, null);
            }
            case "check-populate" -> {
                // check-populate <project.world> <x> <z>: Dimension.isPopulate and the Populate layer at one column.
                final var surface = load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL);
                final int x = Integer.parseInt(args[2]), z = Integer.parseInt(args[3]);
                System.out.println("populate=" + surface.isPopulate() + " layer=" +
                        surface.getBitLayerValueAt(org.pepsoft.worldpainter.layers.Populate.INSTANCE, x, z));
            }
            case "read" -> {
                final var world = load(args[1]);
                final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
                System.out.printf("%s, spawn %s, %d dimensions, %d surface tiles%n", world.getName(), world.getSpawnPoint(),
                        world.getDimensions().size(), surface.getTiles().size());
                if (args.length > 2 && args[2].equals("complex")) {
                    final var nether = world.getDimension(Dimension.Anchor.NETHER_DETAIL);
                    final var ceiling = world.getDimension(Dimension.Anchor.NORMAL_DETAIL_CEILING);
                    if (!world.getName().equals("Painted Java project 🌲") || world.getDimensions().size() != 3 ||
                            !world.getSpawnPoint().equals(new Point(-64, 64)) || surface.getHeightAt(-68, 51) != 58.25f ||
                            surface.getWaterLevelAt(-68, 51) != 70 || surface.getTerrainAt(-68, 51) != Terrain.HARDENED_CLAY ||
                            surface.getLayerValueAt(Biome.INSTANCE, -68, 51) != 37 || surface.getUndergroundBiome() != 175 ||
                            surface.getLayerValueAt(Resources.INSTANCE, -68, 51) != 13 ||
                            !surface.getBitLayerValueAt(SelectionBlock.INSTANCE, -68, 51) ||
                            !surface.getBitLayerValueAt(ReadOnly.INSTANCE, 48, 32) ||
                            !surface.getBitLayerValueAt(NotPresentBlock.INSTANCE, -118, 9) ||
                            !surface.getBitLayerValueAt(NotPresent.INSTANCE, 112, 112) ||
                            nether.getTerrainAt(55, 60) != Terrain.NETHERRACK || ceiling.getCeilingHeight() != 257) {
                        throw new IllegalStateException("Java did not read the native multidimensional project as expected");
                    }
                } else if (args.length > 2 && args[2].equals("crop")) {
                    if (!surface.getBitLayerValueAt(NotPresentBlock.INSTANCE, 18, 3) ||
                            !surface.getBitLayerValueAt(Void.INSTANCE, 18, 3) ||
                            !surface.getBitLayerValueAt(NotPresent.INSTANCE, 5, 5) ||
                            surface.getBitLayerValueAt(NotPresentBlock.INSTANCE, 19, 3) ||
                            surface.getLayerValueAt(Annotations.INSTANCE, 22, 38) != 6) {
                        throw new IllegalStateException("Java did not read the crop masks and retained annotations as expected");
                    }
                } else if (args.length > 2 && args[2].equals("reopen")) {
                    if (surface.getBitLayerValueAt(NotPresent.INSTANCE, 5, 5) ||
                            surface.getBitLayerValueAt(NotPresentBlock.INSTANCE, 5, 5) ||
                            surface.getBitLayerValueAt(Void.INSTANCE, 5, 5) ||
                            !surface.getBitLayerValueAt(NotPresentBlock.INSTANCE, 5, 6) ||
                            surface.getHeightAt(5, 5) != 74.25f || surface.getTerrainAt(5, 5) != Terrain.SAND ||
                            surface.getLayerValueAt(Annotations.INSTANCE, 22, 38) != 6) {
                        throw new IllegalStateException("Java did not read the restored column and retained annotations as expected");
                    }
                } else if (args.length > 2 && args[2].equals("nether")) {
                    final var nether = world.getDimension(Dimension.Anchor.NETHER_DETAIL);
                    if (world.getDimensions().size() != 2 || nether.getWorld() != world ||
                            nether.getTerrainAt(55, 60) != Terrain.NETHERRACK ||
                            surface.getLayerValueAt(Annotations.INSTANCE, 22, 38) != 6) {
                        throw new IllegalStateException("Java did not read the added Nether and retained annotations as expected");
                    }
                } else if (args.length > 2) {
                    if (!world.getName().equals("Created in C++ 🌍") || surface.getHeightAt(64, 64) != 58
                            || surface.getWaterLevelAt(64, 64) != 62 || surface.getTerrainAt(64, 64) != Terrain.STONE) {
                        throw new IllegalStateException("Java did not read the native flat project as expected");
                    }
                }
            }
            default -> throw new IllegalArgumentException(args[0]);
        }
    }
}
