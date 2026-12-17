import org.pepsoft.minecraft.Direction;
import org.pepsoft.minecraft.Material;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.layers.DeciduousForest;
import org.pepsoft.worldpainter.layers.Jungle;
import org.pepsoft.worldpainter.layers.PineForest;
import org.pepsoft.worldpainter.layers.SwampLand;
import org.pepsoft.worldpainter.layers.trees.TreeType;

import java.util.Random;

import static org.pepsoft.minecraft.Constants.BLK_WOOD;
import static org.pepsoft.minecraft.Constants.MC_EAST;
import static org.pepsoft.minecraft.Constants.MC_NORTH;
import static org.pepsoft.minecraft.Constants.MC_SOUTH;
import static org.pepsoft.minecraft.Constants.MC_WEST;
import static org.pepsoft.minecraft.Material.*;

/**
 * Prints the blocks WorldPainter 2.27.1's tree layers place, with property order and legacy IDs, and the tree layer
 * constants (identities, hash codes, default settings).
 */
public class TreesReference {
    static void print(String label, Material m) {
        System.out.println(label + "\t" + m.name + "\t" + (m.identity.properties == null ? "{}" : m.identity.properties.toString())
                + "\t" + m.blockType + "\t" + m.data + "\tempty=" + m.empty + " air=" + m.air + " insub=" + m.insubstantial
                + " veryInsub=" + m.veryInsubstantial + " leaf=" + m.leafBlock + " sustains=" + m.sustainsLeaves);
    }

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        for (Material m : new Material[]{WOOD_OAK, WOOD_BIRCH, WOOD_PINE, WOOD_JUNGLE, LEAVES_OAK, LEAVES_BIRCH, LEAVES_PINE,
                LEAVES_JUNGLE, DIRT, BROWN_MUSHROOM, RED_MUSHROOM, VINE, LILY_PAD, COCOA_PLANT, COCOA_PLANT_HALF_RIPE, COCOA_PLANT_RIPE}) {
            print("const", m);
        }
        for (Material trunk : new Material[]{WOOD_OAK, WOOD_BIRCH, WOOD_PINE, WOOD_JUNGLE}) {
            final String wood = trunk.name.substring(0, trunk.name.length() - 4);
            print("cap " + trunk.name, Material.get(wood + "_wood", "axis", "y"));
            print("branch8 " + trunk.name, Material.get(trunk.blockType, (trunk.data & 0x3) | 0x8));
            print("branch4 " + trunk.name, Material.get(trunk.blockType, (trunk.data & 0x3) | 0x4));
        }
        for (Material cocoa : new Material[]{COCOA_PLANT, COCOA_PLANT_HALF_RIPE, COCOA_PLANT_RIPE}) {
            for (Direction d : Direction.values()) {
                print("cocoa " + cocoa.name + " " + d, cocoa.setDirection(d));
            }
        }
        final String[] sides = {MC_NORTH, MC_EAST, MC_SOUTH, MC_WEST};
        for (int mask = 1; mask < 16; mask++) {
            for (int first = 0; first < 4; first++) {
                if ((mask & (1 << first)) == 0) { continue; }
                Material vine = VINE.withProperty(sides[first], "true");
                for (int i = 0; i < 4; i++) {
                    if (i != first && (mask & (1 << i)) != 0) { vine = vine.withProperty(sides[i], "true"); }
                }
                print("vine " + mask + " first " + sides[first], vine);
            }
        }
        for (var layer : new org.pepsoft.worldpainter.layers.Layer[]{DeciduousForest.INSTANCE, PineForest.INSTANCE, Jungle.INSTANCE, SwampLand.INSTANCE}) {
            final var tree = (org.pepsoft.worldpainter.layers.TreeLayer) layer;
            System.out.println("layer\t" + layer.getId() + "\t" + layer.getName() + "\thash=" + layer.hashCode() + "\tpriority=" + layer.getPriority()
                    + "\tchance=" + tree.getDefaultTreeChance() + "\twater=" + tree.getDefaultMaxWaterDepth() + "\tmushInc=" + tree.getDefaultMushroomIncidence()
                    + "\tmushChance=" + Integer.toHexString(Float.floatToIntBits(tree.getDefaultMushroomChance())) + "\tcap=" + tree.getDefaultLayerStrengthCap()
                   );
        }
        // Material.get for the legacy branch logs of every wood type, in case a 1.12 export needs them.
        for (int data = 0; data < 16; data++) { print("log17:" + data, Material.get(BLK_WOOD, data)); }
    }
}
