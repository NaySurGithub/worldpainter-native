import java.awt.Color;
import java.awt.Point;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.ObjectInputStream;
import java.io.ObjectOutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.zip.GZIPInputStream;
import java.util.zip.GZIPOutputStream;
import org.pepsoft.minecraft.Material;
import org.pepsoft.minecraft.MC118AnvilChunk;
import org.pepsoft.minecraft.RegionFile;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.DefaultPlugin;
import org.pepsoft.worldpainter.Dimension;
import org.pepsoft.worldpainter.MixedMaterial;
import org.pepsoft.worldpainter.NoiseSettings;
import org.pepsoft.worldpainter.Terrain;
import org.pepsoft.worldpainter.Tile;
import org.pepsoft.worldpainter.TileFactoryFactory;
import org.pepsoft.worldpainter.WPContext;
import org.pepsoft.worldpainter.World2;
import org.pepsoft.worldpainter.WorldIO;
import org.pepsoft.worldpainter.exporting.JavaWorldExporter;
import org.pepsoft.worldpainter.exporting.WorldExportSettings;
import org.pepsoft.worldpainter.layers.CustomLayer;
import org.pepsoft.worldpainter.layers.Layer;
import org.pepsoft.worldpainter.layers.Resources;
import org.pepsoft.worldpainter.layers.Caves;
import org.pepsoft.worldpainter.layers.Caverns;
import org.pepsoft.worldpainter.layers.Chasms;
import org.pepsoft.worldpainter.layers.Frost;
import org.pepsoft.worldpainter.layers.tunnel.TunnelLayer;
import org.pepsoft.worldpainter.plugins.WPPluginManager;
import org.pepsoft.worldpainter.themes.SimpleTheme;

/**
 * Tunnel layer (Custom Cave/Tunnel) fixtures for the native port.
 *
 * world  <12111|112> <out.world>      build the fixture project
 * export <in.world> <folder>           export a project with caves on and lighting, leaves and resources off
 * preset <in.world> <layer id> <out>   write one layer as a .layer preset
 * check-preset <preset> <in.world>     read a preset written natively and compare it with the project's layer
 */
public final class TunnelsReference {
    private static final long FIXED_TIME = 1700000000000L;

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), WPContext.INSTANCE);
        switch (args[0]) {
            case "world" -> build(args[1].equals("112"), new File(args[2]), false, false);
            case "objects-world" -> build(args[1].equals("112"), new File(args[2]), true, false);
            case "ceiling-world" -> buildCeiling(args[1].equals("112"), new File(args[2]));
            case "ceiling-floors-world" -> buildCeilingFloors(args[1].equals("112"), new File(args[2]), args.length > 3 && args[3].equals("biomes"));
            case "ceiling-caves-world" -> buildCeilingCaves(args[1].equals("112"), new File(args[2]), args.length < 4 || !args[3].equals("tunnels-only"));
            case "cavefloor-world" -> buildCaveFloor(args[1].equals("112"), new File(args[2]), args.length > 3 && args[3].equals("layers"),
                    args.length > 3 && args[3].equals("cover"));
            case "floating-world" -> buildFloating(args[1].equals("112"), new File(args[2]), args.length > 3 && args[3].equals("layers"),
                    args.length > 3 && args[3].equals("biomes"), args.length > 3 && args[3].equals("beyond"), args.length > 3 && args[3].equals("cover"));
            case "roof-world" -> build(args[1].equals("112"), new File(args[2]), true, true);
            case "export" -> export(load(args[1]), new File(args[2]));
            case "preset" -> {
                final var layer = find(load(args[1]).getDimension(Dimension.Anchor.NORMAL_DETAIL), args[2]);
                try (var out = new ObjectOutputStream(new GZIPOutputStream(Files.newOutputStream(Path.of(args[3]))))) {
                    out.writeObject(layer);
                }
            }
            case "check-preset" -> {
                final TunnelLayer layer;
                try (var in = new ObjectInputStream(new GZIPInputStream(Files.newInputStream(Path.of(args[1]))))) {
                    layer = (TunnelLayer) in.readObject();
                }
                final var expected = find(load(args[2]).getDimension(Dimension.Anchor.NORMAL_DETAIL), layer.getId());
                if (!layer.getName().equals(expected.getName()) || layer.getFloorMode() != expected.getFloorMode()
                        || layer.getRoofMode() != expected.getRoofMode() || layer.getFloorLevel() != expected.getFloorLevel()
                        || layer.getRoofLevel() != expected.getRoofLevel() || layer.getFloodLevel() != expected.getFloodLevel()
                        || layer.getFillMode() != expected.getFillMode()) {
                    throw new IllegalStateException("The native preset differs from " + expected.getName());
                }
                System.out.println("Java read tunnel layer " + layer.getName());
            }
            default -> throw new IllegalArgumentException(args[0]);
        }
    }

    private static TunnelLayer find(Dimension dimension, String id) {
        for (CustomLayer layer : dimension.getCustomLayers()) {
            if (layer.getId().equals(id)) { return (TunnelLayer) layer; }
        }
        throw new IllegalArgumentException(id);
    }

    private static World2 load(String path) throws Exception {
        final var io = new WorldIO();
        try (var source = new FileInputStream(path)) { io.load(source); }
        return io.getWorld();
    }

    private static MixedMaterial material(String name, String uuid, Material... materials) throws Exception {
        final MixedMaterial result;
        if (materials.length == 1) {
            result = MixedMaterial.create(name, materials[0]);
        } else {
            final var rows = new MixedMaterial.Row[materials.length];
            for (int i = 0; i < materials.length; i++) { rows[i] = new MixedMaterial.Row(materials[i], 100 * (i + 1), 1.0f); }
            result = new MixedMaterial(name, rows, -1, null, 1.0f); // Blobs: Java seeds them, unlike Noise
        }
        final var id = MixedMaterial.class.getDeclaredField("id");
        id.setAccessible(true);
        id.set(result, UUID.fromString(uuid));
        return result;
    }

    private static TunnelLayer layer(String id, String name, Color colour) throws Exception {
        final var layer = new TunnelLayer(name, TunnelLayer.LayerMode.CAVE, colour, DefaultPlugin.JAVA_ANVIL_1_21_11);
        final var field = Layer.class.getDeclaredField("id");
        field.setAccessible(true);
        field.set(layer, id);
        return layer;
    }

    private static void build(boolean legacy, File file, boolean objects, boolean roofLayers) throws Exception {
        final var platform = legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11;
        final int minHeight = legacy ? 0 : -64, maxHeight = legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE, minHeight, maxHeight, 58, minHeight, false, false);
        factory.setTheme(SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight));
        final var world = new World2(platform, 123L, factory);
        world.setName("Controlled Tunnels");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setTopLayerMinDepth(3);
        surface.setTopLayerVariation(0);
        surface.setLayerSettings(Resources.INSTANCE, null);
        final Tile tile = factory.createTile(0, 0), second = factory.createTile(1, 0);
        surface.addTile(tile);
        surface.addTile(second);
        for (Tile area : List.of(tile, second)) {
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) {
                    area.setHeight(x, z, 52 + (x * 7 + z * 3 + area.getX() * 11) % 13);
                    area.setTerrain(x, z, (x / 16 + z / 16) % 3 == 0 ? Terrain.DIRT : Terrain.STONE);
                }
            }
        }
        for (int x = 70; x < 105; x++) {
            for (int z = 72; z < 100; z++) {
                tile.setHeight(x, z, 48);
                tile.setWaterLevel(x, z, 61);
            }
        }

        final var gravel = material("Tunnel gravel", "11111111-2222-4333-8444-555555555501", Material.GRAVEL);
        final var cobble = material("Tunnel walls", "11111111-2222-4333-8444-555555555502", Material.COBBLESTONE, Material.MOSSY_COBBLESTONE);
        final var roof = material("Tunnel roof", "11111111-2222-4333-8444-555555555503", Material.ANDESITE);
        final var glass = material("Tunnel fill", "11111111-2222-4333-8444-555555555504", Material.AIR, Material.GLASS);

        final var cave = layer("Reference tunnel cave", "Cave", Color.ORANGE);
        cave.setFloorMode(TunnelLayer.Mode.FIXED_HEIGHT);
        cave.setFloorLevel(20);
        cave.setRoofMode(TunnelLayer.Mode.FIXED_HEIGHT_ABOVE_FLOOR);
        cave.setRoofLevel(10);
        cave.setFloorWallDepth(4);
        cave.setRoofWallDepth(3);
        cave.setFloorNoise(new NoiseSettings(5L, 4, 2, 1.5f));
        cave.setRoofNoise(new NoiseSettings(7L, 3, 1, 1.0f));
        cave.setFloorMaterial(material("Tunnel soil", "11111111-2222-4333-8444-555555555505", Material.GRASS_BLOCK));
        cave.setWallMaterial(cobble);
        cave.setRoofMaterial(roof);
        cave.setFloodLevel(18);
        if (!legacy) { cave.setTunnelBiome(175); }
        final var fungi = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Cave fungi", "Mushrooms and grass", Color.RED);
        final var plantId = Layer.class.getDeclaredField("id");
        plantId.setAccessible(true);
        plantId.set(fungi, "Reference tunnel fungi");
        fungi.setOnlyOnValidBlocks(false);
        plant(fungi, 25, 5, 1, 1);
        plant(fungi, 26, 5, 1, 1);
        plant(fungi, 0, 3, 1, 1);
        final var floorSettings = new TunnelLayer.LayerSettings(minHeight, maxHeight - 1);
        floorSettings.setLayer(fungi);
        floorSettings.setIntensity(40);
        floorSettings.setVariation(new NoiseSettings(3L, 20, 1, 1.0f));
        if (objects) {
            // Custom Objects on the cave floor (Bo2LayerExporter.apply measured against the tunnel floor).
            final var folder = java.nio.file.Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
            final var holly = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(folder.resolve("holly.bo2").toFile());
            final var candelabra = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(folder.resolve("candelabra.bo2").toFile());
            for (final var object : List.of(holly, candelabra)) {
                object.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null);
            }
            holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, true);
            candelabra.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, false);
            candelabra.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_MIRRORING_ONLY, true);
            candelabra.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_Y_VARIATION, 2);
            candelabra.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_SPAWN_IN_WATER, true);
            final var grove = new org.pepsoft.worldpainter.layers.Bo2Layer(
                    new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Cave grove", new ArrayList<>(List.of(holly, candelabra))),
                    "Cave grove objects", Color.GREEN);
            plantId.set(grove, "Reference tunnel grove");
            grove.setDensity(1);
            final var objectSettings = new TunnelLayer.LayerSettings(minHeight, maxHeight - 1);
            objectSettings.setLayer(grove);
            objectSettings.setIntensity(80);
            cave.setFloorLayers(new ArrayList<>(List.of(floorSettings, objectSettings)));
            if (roofLayers) {
                // Roof layers are applied upside down: hanging fungi, a slab ceiling cover (inverted to top slabs) and
                // upside down objects.
                final var slabs = new org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer("Ceiling slabs",
                        material("Tunnel slabs", "11111111-2222-4333-8444-555555555508",
                                legacy ? Material.get(44, 0) : Material.get("minecraft:stone_slab", "type", "bottom", "waterlogged", "false")), Color.LIGHT_GRAY);
                plantId.set(slabs, "Reference tunnel slabs");
                slabs.setThickness(1);
                final var roofFungi = new TunnelLayer.LayerSettings(minHeight, maxHeight - 1);
                roofFungi.setLayer(fungi);
                roofFungi.setIntensity(50);
                final var roofSlabs = new TunnelLayer.LayerSettings(minHeight, maxHeight - 1);
                roofSlabs.setLayer(slabs);
                roofSlabs.setIntensity(70);
                roofSlabs.setVariation(new NoiseSettings(13L, 30, 1, 1.0f));
                final var roofObjects = new TunnelLayer.LayerSettings(minHeight, maxHeight - 1);
                roofObjects.setLayer(grove);
                roofObjects.setIntensity(90);
                cave.setRoofLayers(new ArrayList<>(List.of(roofSlabs, roofFungi, roofObjects)));
            }
        } else {
            cave.setFloorLayers(new ArrayList<>(List.of(floorSettings)));
        }

        final var lava = layer("Reference tunnel lava", "Lava tube", Color.RED);
        lava.setFloorMode(TunnelLayer.Mode.CONSTANT_DEPTH);
        lava.setFloorLevel(25);
        lava.setFloorMin(5);
        lava.setRoofMode(TunnelLayer.Mode.CONSTANT_DEPTH);
        lava.setRoofLevel(8);
        lava.setFloorWallDepth(2);
        lava.setRoofWallDepth(2);
        lava.setFloodLevel(30);
        lava.setFloodWithLava(true);
        lava.setRemoveWater(true);
        lava.setWallMaterial(cobble);
        lava.setFillMode(legacy ? TunnelLayer.FillMode.AIR : TunnelLayer.FillMode.LIGHT);

        final var inverted = layer("Reference tunnel inverted", "Inverted", Color.CYAN);
        inverted.setFloorMode(TunnelLayer.Mode.INVERTED_DEPTH);
        inverted.setFloorLevel(30);
        inverted.setFloorMin(10);
        inverted.setFloorMax(40);
        inverted.setRoofMode(TunnelLayer.Mode.FIXED_HEIGHT);
        inverted.setRoofLevel(45);
        inverted.setRoofNoise(new NoiseSettings(9L, 6, 3, 2.0f));
        inverted.setFloorWallDepth(0);
        inverted.setRoofWallDepth(5);
        inverted.setFillMode(TunnelLayer.FillMode.MIXED_MATERIAL);
        inverted.setFillMaterial(glass);
        inverted.setRoofMaterial(gravel);
        final var moss = new org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer("Cave moss",
                material("Tunnel moss", "11111111-2222-4333-8444-555555555506", legacy ? Material.MOSSY_COBBLESTONE : Material.get("minecraft:moss_block")), Color.GREEN);
        final var clay = new org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer("Buried clay",
                material("Tunnel clay", "11111111-2222-4333-8444-555555555507", Material.CLAY), Color.GRAY);
        plantId.set(moss, "Reference tunnel moss");
        plantId.set(clay, "Reference tunnel clay");
        moss.setThickness(2);
        moss.setNoiseSettings(new NoiseSettings(11L, 2, 1, 1.0f));
        clay.setThickness(-2);
        final var mossSettings = new TunnelLayer.LayerSettings(minHeight, maxHeight - 1);
        mossSettings.setLayer(moss);
        mossSettings.setIntensity(60);
        final var claySettings = new TunnelLayer.LayerSettings(minHeight, 30);
        claySettings.setLayer(clay);
        inverted.setFloorLayers(new ArrayList<>(List.of(mossSettings, claySettings)));

        surface.setCustomLayers(new ArrayList<>(List.of(cave, lava, inverted)));
        for (int x = 10; x < 60; x++) {
            for (int z = 10; z < 50; z++) { tile.setBitLayerValue(cave, x, z, true); }
        }
        for (int x = 78; x < 103; x++) {
            for (int z = 18; z < 43; z++) {
                if ((x - 90) * (x - 90) + (z - 30) * (z - 30) <= 144) { tile.setBitLayerValue(cave, x, z, true); }
            }
        }
        for (int x = 20; x < 110; x++) {
            for (int z = 70; z < 116; z++) { tile.setBitLayerValue(lava, x, z, true); }
        }
        for (Tile area : List.of(tile, second)) {
            for (int x = 0; x < 128; x++) {
                for (int z = 52; z < 63; z++) {
                    if (area == second && x > 40) { continue; }
                    area.setBitLayerValue(inverted, x, z, true);
                }
            }
        }
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    // A ceiling dimension with Plants and Custom Objects layers, exported upside down through Java's InvertedWorld.
    private static void buildCeiling(boolean legacy, File file) throws Exception {
        final var platform = legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11;
        final int minHeight = legacy ? 0 : -64, maxHeight = legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE, minHeight, maxHeight, 58, minHeight, false, false);
        factory.setTheme(org.pepsoft.worldpainter.themes.SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight));
        final var world = new World2(platform, 123L, factory);
        world.setName("Controlled Tunnels");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setLayerSettings(Resources.INSTANCE, null);
        surface.addTile(factory.createTile(0, 0));
        final var roofFactory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.GRASS, minHeight, maxHeight, minHeight + 17, minHeight, false, false);
        final var roof = new Dimension(world, "Overworld Ceiling", 123L, roofFactory, Dimension.Anchor.NORMAL_DETAIL_CEILING);
        roof.setSubsurfaceMaterial(Terrain.STONE);
        roof.setTopLayerMinDepth(3);
        roof.setTopLayerVariation(0);
        roof.setLayerSettings(Resources.INSTANCE, null);
        roof.setCeilingHeight(legacy ? 230 : 281);
        final Tile roofTile = roofFactory.createTile(0, 0);
        roof.addTile(roofTile);
        final var plantId = Layer.class.getDeclaredField("id");
        plantId.setAccessible(true);
        final var fungi = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Ceiling fungi", "Mushrooms and grass", Color.RED);
        plantId.set(fungi, "Reference ceiling fungi");
        fungi.setOnlyOnValidBlocks(false);
        plant(fungi, 25, 5, 1, 1);
        plant(fungi, 26, 5, 1, 1);
        plant(fungi, 0, 3, 1, 1);
        final var folder = java.nio.file.Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
        final var holly = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(folder.resolve("holly.bo2").toFile());
        holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null);
        holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, true);
        final var grove = new org.pepsoft.worldpainter.layers.Bo2Layer(
                new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Ceiling grove", new ArrayList<>(List.of(holly))), "Ceiling grove objects", Color.GREEN);
        plantId.set(grove, "Reference ceiling grove");
        grove.setDensity(4);
        roof.setCustomLayers(new ArrayList<>(List.of(fungi, grove)));
        for (int x = 0; x < 128; x++) {
            for (int z = 0; z < 128; z++) {
                roofTile.setHeight(x, z, minHeight + 17 + (x * 5 + z * 3) % 7);
                if (x >= 16 && x < 112 && z >= 16 && z < 112) {
                    if ((x + z) % 3 != 0) { roofTile.setBitLayerValue(fungi, x, z, true); }
                    if (x < 64) { roofTile.setLayerValue(grove, x, z, 6 + (x + z) % 10); }
                }
            }
        }
        world.addDimension(roof);
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    // A thick ceiling dimension with Caves, Caverns, Chasms, a Custom Cave/Tunnel layer and Frost, all carved and applied
    // upside down through Java's InvertedWorld.
    private static void buildCeilingCaves(boolean legacy, File file, boolean caverns) throws Exception {
        final var platform = legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11;
        final int minHeight = legacy ? 0 : -64, maxHeight = legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE, minHeight, maxHeight, 58, minHeight, false, false);
        factory.setTheme(org.pepsoft.worldpainter.themes.SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight));
        final var world = new World2(platform, 123L, factory);
        world.setName("Controlled Tunnels");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setLayerSettings(Resources.INSTANCE, null);
        surface.addTile(factory.createTile(0, 0));
        final var roofFactory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.GRASS, minHeight, maxHeight, minHeight + 50, minHeight, false, false);
        final var roof = new Dimension(world, "Overworld Ceiling", 123L, roofFactory, Dimension.Anchor.NORMAL_DETAIL_CEILING);
        roof.setSubsurfaceMaterial(Terrain.STONE);
        roof.setTopLayerMinDepth(3);
        roof.setTopLayerVariation(0);
        roof.setLayerSettings(Resources.INSTANCE, null);
        roof.setCeilingHeight(legacy ? 230 : 281);
        final Tile roofTile = roofFactory.createTile(0, 0);
        roof.addTile(roofTile);
        final var cave = layer("Reference ceiling tunnel", "Ceiling tunnel", Color.ORANGE);
        cave.setFloorMode(TunnelLayer.Mode.CONSTANT_DEPTH);
        cave.setFloorLevel(14);
        cave.setRoofMode(TunnelLayer.Mode.CONSTANT_DEPTH);
        cave.setRoofLevel(6);
        cave.setFloorWallDepth(2);
        cave.setRoofWallDepth(2);
        cave.setFloorNoise(new NoiseSettings(5L, 3, 2, 1.5f));
        cave.setWallMaterial(material("Ceiling walls", "11111111-2222-4333-8444-555555555511", Material.COBBLESTONE, Material.MOSSY_COBBLESTONE));
        cave.setFloodLevel(legacy ? 190 : 240);
        roof.setCustomLayers(new ArrayList<>(List.of(cave)));
        for (int x = 0; x < 128; x++) {
            for (int z = 0; z < 128; z++) {
                roofTile.setHeight(x, z, minHeight + 45 + (x * 5 + z * 3) % 9);
                roofTile.setLayerValue(Caves.INSTANCE, x, z, x < 64 ? 15 : 6);
                if (caverns && z >= 64) { roofTile.setLayerValue(Caverns.INSTANCE, x, z, 4 + (x + z) % 9); }
                if (caverns && x >= 90 && z < 40) { roofTile.setLayerValue(Chasms.INSTANCE, x, z, 12); }
                if ((x + 2 * z) % 5 != 0) { roofTile.setBitLayerValue(Frost.INSTANCE, x, z, true); }
                if (x >= 20 && x < 70 && z >= 20 && z < 50) { roofTile.setBitLayerValue(cave, x, z, true); }
            }
        }
        world.addDimension(roof);
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    // A thick ceiling with a Custom Cave/Tunnel layer whose floor comes from a cave floor dimension and a Floating
    // Dimension layer, both anchored to the ceiling, with Plants, Custom Objects, Frost and Ground Cover on their floors.
    private static void buildCeilingFloors(boolean legacy, File file, boolean biomes) throws Exception {
        final var platform = legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11;
        final int minHeight = legacy ? 0 : -64, maxHeight = legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE, minHeight, maxHeight, 58, minHeight, false, false);
        factory.setTheme(org.pepsoft.worldpainter.themes.SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight));
        final var world = new World2(platform, 123L, factory);
        world.setName("Controlled Tunnels");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setLayerSettings(Resources.INSTANCE, null);
        surface.addTile(factory.createTile(0, 0));
        final var roofFactory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.GRASS, minHeight, maxHeight, minHeight + 50, minHeight, false, false);
        final var roof = new Dimension(world, "Overworld Ceiling", 123L, roofFactory, Dimension.Anchor.NORMAL_DETAIL_CEILING);
        roof.setSubsurfaceMaterial(Terrain.STONE);
        roof.setTopLayerMinDepth(3);
        roof.setTopLayerVariation(0);
        roof.setLayerSettings(Resources.INSTANCE, null);
        roof.setCeilingHeight(legacy ? 230 : 281);
        final Tile roofTile = roofFactory.createTile(0, 0);
        roof.addTile(roofTile);
        for (int x = 0; x < 128; x++) {
            for (int z = 0; z < 128; z++) { roofTile.setHeight(x, z, minHeight + 45 + (x * 5 + z * 3) % 9); }
        }
        world.addDimension(roof);
        final var cave = layer("Reference ceiling floored", "Ceiling floored cave", Color.ORANGE);
        cave.setFloorMode(TunnelLayer.Mode.CUSTOM_DIMENSION);
        cave.setRoofMode(TunnelLayer.Mode.FIXED_HEIGHT_ABOVE_FLOOR);
        cave.setRoofLevel(9);
        cave.setFloorWallDepth(3);
        cave.setRoofWallDepth(3);
        final var caveFloorFactory = TileFactoryFactory.createNoiseTileFactory(124L, Terrain.GRASS, minHeight, maxHeight, minHeight + 30, minHeight + 4, false, false, 4, 1.0f);
        final var caveFloor = new Dimension(world, null, 124L, caveFloorFactory, new Dimension.Anchor(0, Dimension.Role.CAVE_FLOOR, true, 0));
        caveFloor.setLayerSettings(Resources.INSTANCE, null);
        world.addDimension(caveFloor);
        cave.setFloorDimensionId(0);
        final var island = new TunnelLayer("Ceiling islands", TunnelLayer.LayerMode.FLOATING, Color.CYAN, platform);
        final var islandId = Layer.class.getDeclaredField("id");
        islandId.setAccessible(true);
        islandId.set(island, "Reference ceiling islands");
        island.setFloorMode(TunnelLayer.Mode.CUSTOM_DIMENSION);
        island.setRoofMode(TunnelLayer.Mode.FIXED_HEIGHT_ABOVE_FLOOR);
        island.setRoofLevel(12);
        island.setRoofWallDepth(5);
        island.setBottomEdgeShape(TunnelLayer.EdgeShape.ROUNDED);
        if (biomes) {
            // AbstractWorldExporter.mergeCeilingChunk does not copy the ceiling chunk's biomes, so these do not reach
            // the export.
            island.setApplyBiomesAboveGround(true);
            island.setApplyBiomesBelowGround(true);
            island.setBiomeHeightAboveGround(10);
        }
        final var islandFactory = TileFactoryFactory.createNoiseTileFactory(125L, Terrain.GRASS, minHeight, maxHeight, 20, 30, false, false, 8, 1.0f);
        final var islandFloor = new Dimension(world, null, 125L, islandFactory, new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, true, 1));
        islandFloor.setLayerSettings(Resources.INSTANCE, null);
        world.addDimension(islandFloor);
        island.setFloorDimensionId(1);
        roof.setCustomLayers(new ArrayList<>(List.of(cave, island)));
        for (int x = 0; x < 128; x++) {
            for (int z = 0; z < 128; z++) {
                if (x >= 10 && x < 60 && z >= 10 && z < 110) { roofTile.setBitLayerValue(cave, x, z, true); }
                if ((x - 95) * (x - 95) + (z - 64) * (z - 64) <= 700) { roofTile.setBitLayerValue(island, x, z, true); }
            }
        }
        cave.updateFloorDimension(roof, "Ceiling cave Floor");
        island.updateFloorDimension(roof, "Ceiling islands Floor");
        paintFloorLayers(caveFloor, "cave");
        paintFloorLayers(islandFloor, "island");
        if (biomes) {
            for (Tile area : islandFloor.getTiles()) {
                for (int x = 0; x < 128; x++) {
                    for (int z = 0; z < 128; z++) { area.setLayerValue(org.pepsoft.worldpainter.layers.Biome.INSTANCE, x, z, (x / 4 + z / 4) % 2 == 0 ? 4 : 1); }
                }
            }
            islandFloor.setUndergroundBiome(legacy ? 3 : 174);
        }
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    // A Custom Cave/Tunnel layer with a floor dimension: the cave floor, its flooding and its biome come from that
    // dimension, and its top layer is laid where the cave has room.
    private static void buildCaveFloor(boolean legacy, File file, boolean floorLayers, boolean cover) throws Exception {
        final var platform = legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11;
        final int minHeight = legacy ? 0 : -64, maxHeight = legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE, minHeight, maxHeight, 58, minHeight, false, false);
        factory.setTheme(org.pepsoft.worldpainter.themes.SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight));
        final var world = new World2(platform, 123L, factory);
        world.setName("Controlled Tunnels");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setSubsurfaceMaterial(Terrain.STONE);
        surface.setLayerSettings(Resources.INSTANCE, null);
        final Tile tile = factory.createTile(0, 0), second = factory.createTile(1, 0);
        surface.addTile(tile);
        surface.addTile(second);
        for (Tile area : List.of(tile, second)) {
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) { area.setHeight(x, z, 60 + (x * 7 + z * 3 + area.getX() * 11) % 9); }
            }
        }
        final var cave = layer("Reference tunnel floored", "Floored cave", Color.ORANGE);
        cave.setFloorMode(TunnelLayer.Mode.CUSTOM_DIMENSION);
        cave.setRoofMode(TunnelLayer.Mode.FIXED_HEIGHT_ABOVE_FLOOR);
        cave.setRoofLevel(12);
        cave.setFloorWallDepth(3);
        cave.setRoofWallDepth(4);
        cave.setWallMaterial(material("Tunnel walls", "11111111-2222-4333-8444-555555555502", Material.COBBLESTONE, Material.MOSSY_COBBLESTONE));
        if (!legacy) { cave.setTunnelBiome(175); }
        final int id = 0;
        final long seed = surface.getSeed() + id;
        final var floorFactory = TileFactoryFactory.createNoiseTileFactory(seed, Terrain.GRASS, minHeight, maxHeight, 20, 23, false, false, 6, 1.0f);
        final var floor = new Dimension(world, null, seed, floorFactory, new Dimension.Anchor(0, Dimension.Role.CAVE_FLOOR, false, id));
        floor.setLayerSettings(Resources.INSTANCE, null);
        world.addDimension(floor);
        cave.setFloorDimensionId(id);
        surface.setCustomLayers(new ArrayList<>(List.of(cave)));
        for (Tile area : List.of(tile, second)) {
            for (int x = 6; x < 122; x++) {
                for (int z = 10; z < 100; z++) {
                    if (area == second && x > 60) { continue; }
                    if ((x / 20 + z / 20) % 4 == 3) { continue; }
                    area.setBitLayerValue(cave, x, z, true);
                }
            }
        }
        cave.updateFloorDimension(surface, "Floored cave Floor");
        if (floorLayers) { paintFloorLayers(floor, "cave"); }
        if (cover) { paintFloorCover(floor, legacy, "island"); }
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    // A Floating Dimension layer: grass islands with flowers above the surface, built from their own dimension.
    private static void buildFloating(boolean legacy, File file, boolean floorLayers, boolean biomes, boolean beyond, boolean cover) throws Exception {
        final var platform = legacy ? DefaultPlugin.JAVA_ANVIL : DefaultPlugin.JAVA_ANVIL_1_21_11;
        final int minHeight = legacy ? 0 : -64, maxHeight = legacy ? 256 : 320;
        final var factory = TileFactoryFactory.createFlatTileFactory(123L, Terrain.STONE, minHeight, maxHeight, 58, minHeight, false, false);
        factory.setTheme(org.pepsoft.worldpainter.themes.SimpleTheme.createSingleTerrain(Terrain.STONE, minHeight, maxHeight, minHeight));
        final var world = new World2(platform, 123L, factory);
        world.setName("Controlled Tunnels");
        world.setSpawnPoint(new Point(64, 64));
        world.setMapFeatures(false);
        world.setCreateGoodiesChest(false);
        final var surface = world.getDimension(Dimension.Anchor.NORMAL_DETAIL);
        surface.setLayerSettings(Resources.INSTANCE, null);
        final Tile tile = factory.createTile(0, 0), second = factory.createTile(1, 0);
        surface.addTile(tile);
        surface.addTile(second);
        for (Tile area : List.of(tile, second)) {
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) { area.setHeight(x, z, 52 + (x * 7 + z * 3 + area.getX() * 11) % 13); }
            }
        }
        final List<TunnelLayer> layers = new ArrayList<>();
        for (int i = 0; i < 2; i++) {
            final var layer = new TunnelLayer(i == 0 ? "Islands" : "Sheer islands", TunnelLayer.LayerMode.FLOATING, i == 0 ? Color.MAGENTA : Color.PINK, platform);
            final var field = Layer.class.getDeclaredField("id");
            field.setAccessible(true);
            field.set(layer, i == 0 ? "Reference floating islands" : "Reference floating sheer");
            layer.setFloorMode(TunnelLayer.Mode.CUSTOM_DIMENSION);
            layer.setRoofMode(i == 0 ? TunnelLayer.Mode.FIXED_HEIGHT_ABOVE_FLOOR : TunnelLayer.Mode.FIXED_HEIGHT);
            layer.setRoofLevel(i == 0 ? 14 : 96);
            layer.setRoofWallDepth(6);
            layer.setBottomEdgeShape(i == 0 ? TunnelLayer.EdgeShape.ROUNDED : biomes ? TunnelLayer.EdgeShape.LINEAR : TunnelLayer.EdgeShape.SHEER);
            if (biomes && i == 0) {
                layer.setApplyBiomesAboveGround(true);
                layer.setApplyBiomesBelowGround(true);
                layer.setBiomeHeightAboveGround(10);
            } else if (biomes) {
                layer.setApplyBiomesBelowGround(true);
            }
            if (i == 0) { layer.setRoofNoise(new NoiseSettings(17L, 4, 2, 1.0f)); }
            final int id = i;
            final long seed = surface.getSeed() + 1 + id;
            final var floorFactory = TileFactoryFactory.createNoiseTileFactory(seed, Terrain.GRASS, minHeight, maxHeight, i == 0 ? 110 : 104, 60, false, false, 8, 1.0f);
            final var floor = new Dimension(world, null, seed, floorFactory,
                    new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, id));
            floor.setLayerSettings(Resources.INSTANCE, null);
            world.addDimension(floor);
            layer.setFloorDimensionId(id);
            layers.add(layer);
        }
        surface.setCustomLayers(new ArrayList<>(layers));
        for (int x = 8; x < 120; x++) {
            for (int z = 8; z < 70; z++) {
                if ((x - 64) * (x - 64) / 3 + (z - 38) * (z - 38) <= 900) { tile.setBitLayerValue(layers.get(0), x, z, true); }
            }
        }
        for (Tile area : List.of(tile, second)) {
            for (int x = 0; x < 128; x++) {
                for (int z = 84; z < 118; z++) {
                    if (area == second && x > 50) { continue; }
                    area.setBitLayerValue(layers.get(1), x, z, true);
                }
            }
        }
        for (TunnelLayer layer : layers) { layer.updateFloorDimension(surface, layer.getName() + " Floor"); }
        if (cover) {
            paintFloorCover(world.getDimension(new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, 0)), legacy, "island");
            paintFloorCover(world.getDimension(new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, 1)), legacy, "sheer");
        }
        if (beyond) {
            // A surface tile added after the floating dimension was made: Java creates the island's floor tile at export.
            final Tile third = factory.createTile(0, 1);
            surface.addTile(third);
            for (int x = 20; x < 100; x++) {
                for (int z = 0; z < 40; z++) { third.setBitLayerValue(layers.get(0), x, z, true); }
            }
        }
        if (biomes) {
            // Explicit biomes on the first island's dimension, including the chunk at the origin that Java's biome
            // pass reads; the second keeps automatic biomes with an underground biome.
            final var first = world.getDimension(new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, 0));
            for (Tile area : first.getTiles()) {
                for (int x = 0; x < 128; x++) {
                    for (int z = 0; z < 128; z++) {
                        area.setLayerValue(org.pepsoft.worldpainter.layers.Biome.INSTANCE, x, z, (x / 4 + z / 4) % 3 == 0 ? 4 : (x + z) % 7 == 0 ? 255 : 1);
                    }
                }
            }
            world.getDimension(new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, 1)).setUndergroundBiome(legacy ? 3 : 174);
        }
        if (floorLayers) {
            paintFloorLayers(world.getDimension(new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, 0)), "island");
            paintFloorLayers(world.getDimension(new Dimension.Anchor(0, Dimension.Role.FLOATING_FLOOR, false, 1)), "sheer");
        }
        final var method = WorldIO.class.getDeclaredMethod("getMetadata");
        method.setAccessible(true);
        @SuppressWarnings("unchecked")
        final var metadata = (Map<String, Object>) method.invoke(new WorldIO(world));
        metadata.put(World2.METADATA_KEY_TIMESTAMP, new Date(FIXED_TIME));
        try (var out = new ObjectOutputStream(new GZIPOutputStream(new FileOutputStream(file)))) {
            out.writeObject(metadata);
            out.writeObject(world);
        }
    }

    // Ground Cover on a floor dimension: a tapered moss layer and buried clay, painted over parts of its tiles.
    private static void paintFloorCover(Dimension floor, boolean legacy, String name) throws Exception {
        final var plantId = Layer.class.getDeclaredField("id");
        plantId.setAccessible(true);
        final var moss = new org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer("Floor moss " + name,
                material("Floor moss " + name, name.equals("island") ? "11111111-2222-4333-8444-555555555521" : "11111111-2222-4333-8444-555555555522",
                        legacy ? Material.MOSSY_COBBLESTONE : Material.get("minecraft:moss_block")), Color.GREEN);
        plantId.set(moss, "Reference floor moss " + name);
        moss.setThickness(3);
        moss.setEdgeShape(org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer.EdgeShape.ROUNDED);
        moss.setEdgeWidth(3);
        final var clay = new org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer("Floor clay " + name,
                material("Floor clay " + name, name.equals("island") ? "11111111-2222-4333-8444-555555555523" : "11111111-2222-4333-8444-555555555524", Material.CLAY), Color.GRAY);
        plantId.set(clay, "Reference floor clay " + name);
        clay.setThickness(-2);
        floor.setCustomLayers(new ArrayList<>(List.of(moss, clay)));
        for (Tile tile : floor.getTiles()) {
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) {
                    if (x >= 30 && x < 90 && z >= 20 && z < 110) { tile.setBitLayerValue(moss, x, z, true); }
                    if ((x / 8 + z / 8) % 2 == 0) { tile.setBitLayerValue(clay, x, z, true); }
                }
            }
        }
    }

    // Second pass layers on a floor dimension: Plants, Custom Objects, a forest and Frost, painted over its tiles.
    private static void paintFloorLayers(Dimension floor, String name) throws Exception {
        final var plantId = Layer.class.getDeclaredField("id");
        plantId.setAccessible(true);
        final var flowers = new org.pepsoft.worldpainter.layers.plants.PlantLayer("Floor flowers " + name, "Flowers and grass", Color.YELLOW);
        plantId.set(flowers, "Reference floor flowers " + name);
        flowers.setOnlyOnValidBlocks(false);
        plant(flowers, 25, 5, 1, 1);
        plant(flowers, 0, 3, 1, 1);
        final var folder = java.nio.file.Path.of(System.getProperty("wp.objects", "tests/fixtures/objects"));
        final var holly = org.pepsoft.worldpainter.layers.bo2.Bo2Object.load(folder.resolve("holly.bo2").toFile());
        holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_FILE, null);
        holly.setAttribute(org.pepsoft.worldpainter.objects.WPObject.ATTRIBUTE_RANDOM_ROTATION, true);
        final var grove = new org.pepsoft.worldpainter.layers.Bo2Layer(
                new org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube("Floor grove " + name, new ArrayList<>(List.of(holly))), "Floor grove objects", Color.GREEN);
        plantId.set(grove, "Reference floor grove " + name);
        grove.setDensity(4);
        floor.setCustomLayers(new ArrayList<>(List.of(flowers, grove)));
        for (Tile tile : floor.getTiles()) {
            for (int x = 0; x < 128; x++) {
                for (int z = 0; z < 128; z++) {
                    if ((x + z) % 3 != 0) { tile.setBitLayerValue(flowers, x, z, true); }
                    if (x < 64) { tile.setLayerValue(grove, x, z, 6 + (x + z) % 10); }
                    else if (z < 64) { tile.setLayerValue(org.pepsoft.worldpainter.layers.DeciduousForest.INSTANCE, x, z, 9); }
                    if ((x + 2 * z) % 5 == 0) { tile.setBitLayerValue(Frost.INSTANCE, x, z, true); }
                }
            }
        }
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

    private static void export(World2 world, File folder) throws Exception {
        Files.createDirectories(folder.toPath());
        final var skip = Set.of(WorldExportSettings.Step.LIGHTING, WorldExportSettings.Step.LEAVES, WorldExportSettings.Step.RESOURCES);
        for (final Class<?> chunkClass : List.<Class<?>>of(MC118AnvilChunk.class, org.pepsoft.minecraft.MC115AnvilChunk.class)) {
            final var fluidRandom = chunkClass.getDeclaredField("RANDOM");
            fluidRandom.setAccessible(true);
            ((java.util.Random) fluidRandom.get(null)).setSeed(FIXED_TIME);
        }
        new JavaWorldExporter(world, new WorldExportSettings(null, null, skip)).export(folder, world.getName(), null, null);
        normalizeClock(folder.toPath().resolve(world.getName()));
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
