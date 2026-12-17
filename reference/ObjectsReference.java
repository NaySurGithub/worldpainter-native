import java.io.ByteArrayOutputStream;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.GZIPOutputStream;
import org.jnbt.ByteArrayTag;
import org.jnbt.ByteTag;
import org.jnbt.DoubleTag;
import org.jnbt.FloatTag;
import org.jnbt.IntArrayTag;
import org.jnbt.LongTag;
import org.jnbt.CompoundTag;
import org.jnbt.IntTag;
import org.jnbt.ListTag;
import org.jnbt.NBTOutputStream;
import org.jnbt.ShortTag;
import org.jnbt.StringTag;
import org.jnbt.Tag;

/** Writes small object files in every format WorldPainter's Custom Objects layer reads, for the native parity tests. */
public final class ObjectsReference {
    private static CompoundTag compound(String name, Tag... tags) {
        final Map<String, Tag> map = new LinkedHashMap<>();
        for (Tag tag : tags) { map.put(tag.getName(), tag); }
        return new CompoundTag(name, map);
    }

    private static void writeNbt(Path path, CompoundTag tag, boolean gzip) throws Exception {
        try (OutputStream file = Files.newOutputStream(path);
             OutputStream out = gzip ? new GZIPOutputStream(file) : file;
             NBTOutputStream nbt = new NBTOutputStream(out)) {
            nbt.writeTag(tag);
        }
    }

    // MCEdit schematic: 3 wide (x), 4 long (z), 3 high; index x + width * z + width * length * y.
    private static void schematic(Path path) throws Exception {
        final int width = 3, length = 4, height = 3;
        final byte[] blocks = new byte[width * length * height], data = new byte[blocks.length];
        final java.util.function.IntConsumer nothing = i -> {};
        for (int z = 0; z < length; z++) {
            for (int x = 0; x < width; x++) {
                final int ground = x + width * z;
                blocks[ground] = 4; // cobblestone
            }
        }
        final int[][] specs = {
                {0, 0, 1, 53, 0}, {2, 0, 1, 53, 2}, {1, 1, 1, 17, 4}, {1, 2, 1, 17, 8}, {0, 3, 1, 66, 1},
                {2, 3, 1, 85, 0}, {1, 0, 2, 54, 3}, {1, 3, 2, 50, 5}, {0, 1, 2, 18, 0}, {2, 2, 2, 161, 1}};
        for (int[] spec : specs) {
            final int index = spec[0] + width * spec[1] + width * length * spec[2];
            blocks[index] = (byte) spec[3];
            data[index] = (byte) spec[4];
        }
        final List<CompoundTag> tileEntities = new ArrayList<>();
        tileEntities.add(compound("", new StringTag("id", "Chest"), new IntTag("x", 1), new IntTag("y", 2), new IntTag("z", 0),
                new ListTag<>("Items", CompoundTag.class, new ArrayList<>())));
        writeNbt(path, compound("Schematic", new ShortTag("Width", (short) width), new ShortTag("Length", (short) length),
                new ShortTag("Height", (short) height), new StringTag("Materials", "Alpha"), new ByteArrayTag("Blocks", blocks),
                new ByteArrayTag("Data", data), new ListTag<>("Entities", CompoundTag.class, new ArrayList<>()),
                new ListTag<>("TileEntities", CompoundTag.class, tileEntities)), true);
    }

    private static void varInt(ByteArrayOutputStream out, int value) {
        while ((value & ~0x7f) != 0) { out.write((value & 0x7f) | 0x80); value >>>= 7; }
        out.write(value);
    }

    // Sponge schematic version 2: 4 wide (x), 3 long (z), 3 high.
    private static void schem(Path path) throws Exception {
        final String[] palette = {
                "minecraft:air", "minecraft:stone_bricks", "minecraft:oak_stairs[facing=east,half=bottom,shape=straight,waterlogged=false]",
                "minecraft:spruce_log[axis=x]", "minecraft:oak_fence[east=true,north=false,south=false,waterlogged=false,west=true]",
                "minecraft:oak_door[facing=north,half=lower,hinge=left,open=false,powered=false]",
                "minecraft:oak_door[facing=north,half=upper,hinge=left,open=false,powered=false]",
                "minecraft:rail[shape=north_east,waterlogged=false]", "minecraft:oak_sign[rotation=3,waterlogged=false]",
                "minecraft:barrel[facing=up,open=false]", "minecraft:birch_leaves[distance=7,persistent=false,waterlogged=false]",
                "minecraft:quartz_stairs[facing=north,half=top,shape=outer_left,waterlogged=false]"};
        final int width = 4, length = 3, height = 3;
        final int[] blocks = new int[width * length * height];
        for (int z = 0; z < length; z++) { for (int x = 0; x < width; x++) { blocks[x + z * width] = 1; } }
        final int[][] specs = {{0, 0, 1, 2}, {1, 0, 1, 3}, {2, 0, 1, 4}, {3, 0, 1, 4}, {0, 2, 1, 5}, {0, 2, 2, 6},
                {1, 1, 1, 7}, {2, 1, 1, 8}, {3, 2, 1, 9}, {1, 1, 2, 10}, {3, 1, 2, 11}};
        for (int[] spec : specs) { blocks[spec[0] + spec[1] * width + spec[2] * width * length] = spec[3]; }
        final ByteArrayOutputStream data = new ByteArrayOutputStream();
        for (int block : blocks) { varInt(data, block); }
        final Map<String, Tag> paletteMap = new LinkedHashMap<>();
        for (int i = 0; i < palette.length; i++) { paletteMap.put(palette[i], new IntTag(palette[i], i)); }
        final List<CompoundTag> blockEntities = new ArrayList<>();
        blockEntities.add(compound("", new StringTag("Id", "minecraft:barrel"), new IntArrayTag("Pos", new int[]{3, 1, 2}),
                new ListTag<>("Items", CompoundTag.class, new ArrayList<>())));
        writeNbt(path, compound("Schematic", new IntTag("Version", 2), new IntTag("DataVersion", 3700),
                new ShortTag("Width", (short) width), new ShortTag("Height", (short) height), new ShortTag("Length", (short) length),
                new IntArrayTag("Offset", new int[]{-1, 0, -1}), new IntTag("PaletteMax", palette.length),
                new CompoundTag("Palette", paletteMap), new ByteArrayTag("BlockData", data.toByteArray()),
                new ListTag<>("BlockEntities", CompoundTag.class, blockEntities)), true);
    }

    private static CompoundTag state(String name, String... properties) {
        if (properties.length == 0) { return compound("", new StringTag("Name", name)); }
        final Map<String, Tag> values = new LinkedHashMap<>();
        for (int i = 0; i < properties.length; i += 2) { values.put(properties[i], new StringTag(properties[i], properties[i + 1])); }
        return compound("", new StringTag("Name", name), new CompoundTag("Properties", values));
    }

    private static CompoundTag block(int x, int y, int z, int state) {
        final List<IntTag> pos = List.of(new IntTag("", x), new IntTag("", y), new IntTag("", z));
        return compound("", new ListTag<>("pos", IntTag.class, new ArrayList<>(pos)), new IntTag("state", state));
    }

    // Minecraft structure: 3 x 3 x 3 with explicit air.
    private static void structure(Path path) throws Exception {
        final List<CompoundTag> palette = List.of(state("minecraft:air"), state("minecraft:mossy_cobblestone"),
                state("minecraft:dark_oak_log", "axis", "z"), state("minecraft:lantern", "hanging", "false", "waterlogged", "false"),
                state("minecraft:stone_brick_stairs", "facing", "south", "half", "bottom", "shape", "inner_right", "waterlogged", "false"),
                state("minecraft:iron_bars", "east", "false", "north", "true", "south", "true", "waterlogged", "false", "west", "false"));
        final List<CompoundTag> blocks = new ArrayList<>();
        for (int x = 0; x < 3; x++) {
            for (int z = 0; z < 3; z++) {
                blocks.add(block(x, 0, z, 1));
                blocks.add(block(x, 2, z, 0));
            }
        }
        blocks.add(block(1, 1, 1, 2));
        blocks.add(block(0, 1, 0, 3));
        blocks.add(block(2, 1, 0, 4));
        blocks.add(block(0, 1, 2, 5));
        blocks.add(block(2, 1, 2, 0));
        final List<IntTag> size = List.of(new IntTag("", 3), new IntTag("", 3), new IntTag("", 3));
        writeNbt(path, compound("", new IntTag("DataVersion", 3700), new ListTag<>("size", IntTag.class, new ArrayList<>(size)),
                new ListTag<>("palette", CompoundTag.class, new ArrayList<>(palette)), new ListTag<>("blocks", CompoundTag.class, blocks),
                new ListTag<>("entities", CompoundTag.class, new ArrayList<>())), true);
    }

    private static void bo3(Path path) throws Exception {
        final StringBuilder text = new StringBuilder("# A small shrine\nAuthor: WorldPainter Native tests\nRotateRandomly: true\n");
        for (int x = -1; x <= 1; x++) {
            for (int z = -1; z <= 1; z++) { text.append("Block(").append(x).append(",0,").append(z).append(",SANDSTONE)\n"); }
        }
        text.append("Block(0,1,0,LOG:1)\nBlock(0,2,0,LEAVES:5)\nBlock(-1,1,-1,WOOD_STAIRS:2)\nBlock(1,1,1,53:1)\nBlock(1,1,-1,FENCE)\n");
        text.append("BlockCheck(0,-1,0,GRASS)\n");
        Files.writeString(path, text.toString());
    }

    private static ListTag<DoubleTag> doubles(String name, double... values) {
        final List<DoubleTag> list = new ArrayList<>();
        for (double value : values) { list.add(new DoubleTag("", value)); }
        return new ListTag<>(name, DoubleTag.class, list);
    }

    private static ListTag<FloatTag> floats(String name, float... values) {
        final List<FloatTag> list = new ArrayList<>();
        for (float value : values) { list.add(new FloatTag("", value)); }
        return new ListTag<>(name, FloatTag.class, list);
    }

    // MCEdit schematic with entities: an armour stand, an item frame and a painting; their Pos is the relative position.
    private static void menagerie(Path path) throws Exception {
        final int width = 4, length = 3, height = 3;
        final byte[] blocks = new byte[width * length * height], data = new byte[blocks.length];
        for (int z = 0; z < length; z++) {
            for (int x = 0; x < width; x++) { blocks[x + width * z] = 98; }
        }
        blocks[0 + width * 1 + width * length] = 4;
        blocks[0 + width * 1 + width * length * 2] = 4;
        final List<CompoundTag> entities = new ArrayList<>();
        entities.add(compound("", new StringTag("id", "ArmorStand"), doubles("Pos", 1.5, 1.0, 1.5), floats("Rotation", 45.0f, 0.0f),
                doubles("Motion", 0.25, 0.0, -0.5), new ShortTag("Fire", (short) -1), new ShortTag("Air", (short) 300),
                new ByteTag("OnGround", (byte) 1), new ByteTag("Invisible", (byte) 0), new LongTag("UUIDMost", 11L),
                new LongTag("UUIDLeast", 12L), new IntArrayTag("UUID", new int[] {1, 2, 3, 4})));
        entities.add(compound("", new StringTag("id", "ItemFrame"), doubles("Pos", 1.03125, 1.5, 0.5), new IntTag("TileX", 1),
                new IntTag("TileY", 1), new IntTag("TileZ", 0), new ByteTag("Facing", (byte) 2), floats("Rotation", 180.0f, 0.0f),
                compound("Item", new StringTag("id", "minecraft:apple"), new ByteTag("Count", (byte) 1), new ShortTag("Damage", (short) 0))));
        entities.add(compound("", new StringTag("id", "Painting"), doubles("Pos", 3.0625, 1.5, 1.5), new IntTag("TileX", 3),
                new IntTag("TileY", 1), new IntTag("TileZ", 1), new ByteTag("Facing", (byte) 5), new ByteTag("facing", (byte) 1),
                new StringTag("Motive", "Kebab"), floats("Rotation", 270.0f, 0.0f)));
        writeNbt(path, compound("Schematic", new ShortTag("Width", (short) width), new ShortTag("Length", (short) length),
                new ShortTag("Height", (short) height), new StringTag("Materials", "Alpha"), new ByteArrayTag("Blocks", blocks),
                new ByteArrayTag("Data", data), new ListTag<>("Entities", CompoundTag.class, entities),
                new ListTag<>("TileEntities", CompoundTag.class, new ArrayList<>())), true);
    }

    // Minecraft structure with entities: entries with pos, blockPos and nbt.
    private static void camp(Path path) throws Exception {
        final List<CompoundTag> palette = List.of(state("minecraft:spruce_planks"), state("minecraft:campfire", "facing", "north",
                "lit", "true", "signal_fire", "false", "waterlogged", "false"));
        final List<CompoundTag> blocks = new ArrayList<>();
        for (int x = 0; x < 3; x++) {
            for (int z = 0; z < 3; z++) { blocks.add(block(x, 0, z, 0)); }
        }
        blocks.add(block(1, 1, 1, 1));
        final List<CompoundTag> entities = new ArrayList<>();
        entities.add(compound("", doubles("pos", 0.5, 1.0, 2.5), new ListTag<>("blockPos", IntTag.class,
                new ArrayList<>(List.of(new IntTag("", 0), new IntTag("", 1), new IntTag("", 2)))),
                compound("nbt", new StringTag("id", "minecraft:armor_stand"), doubles("Pos", 10.5, 64.0, 12.5),
                        floats("Rotation", 90.0f, 0.0f), doubles("Motion", 0.0, 0.0, 0.0), new ByteTag("NoGravity", (byte) 1),
                        new IntArrayTag("UUID", new int[] {5, 6, 7, 8}))));
        entities.add(compound("", doubles("pos", 2.96875, 1.5, 0.5), new ListTag<>("blockPos", IntTag.class,
                new ArrayList<>(List.of(new IntTag("", 2), new IntTag("", 1), new IntTag("", 0)))),
                compound("nbt", new StringTag("id", "minecraft:item_frame"), doubles("Pos", 12.96875, 65.5, 10.5),
                        new IntTag("TileX", 12), new IntTag("TileY", 65), new IntTag("TileZ", 10), new ByteTag("Facing", (byte) 4),
                        floats("Rotation", 90.0f, 0.0f),
                        compound("Item", new StringTag("id", "minecraft:compass"), new ByteTag("Count", (byte) 1)))));
        final List<IntTag> size = List.of(new IntTag("", 3), new IntTag("", 2), new IntTag("", 3));
        writeNbt(path, compound("", new IntTag("DataVersion", 3700), new ListTag<>("size", IntTag.class, new ArrayList<>(size)),
                new ListTag<>("palette", CompoundTag.class, new ArrayList<>(palette)), new ListTag<>("blocks", CompoundTag.class, blocks),
                new ListTag<>("entities", CompoundTag.class, entities)), true);
    }

    public static void main(String[] args) throws Exception {
        final Path folder = Files.createDirectories(Path.of(args[0]));
        if (args.length > 1 && args[1].equals("entities")) {
            menagerie(folder.resolve("menagerie.schematic"));
            camp(folder.resolve("camp.nbt"));
            return;
        }
        schematic(folder.resolve("tower.schematic"));
        schem(folder.resolve("porch.schem"));
        structure(folder.resolve("ruin.nbt"));
        bo3(folder.resolve("shrine.bo3"));
    }
}
