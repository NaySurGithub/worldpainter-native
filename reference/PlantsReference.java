import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.layers.plants.Plant;
import org.pepsoft.worldpainter.layers.plants.Plants;

import static org.pepsoft.worldpainter.DefaultPlugin.JAVA_ANVIL_1_20_5;

/** Prints every plant in Plants.ALL_PLANTS with its categories and the blocks each growth stage places. */
public class PlantsReference {
    public static void main(String[] args) {
        Configuration.setInstance(new Configuration());
        for (int i = 0; i < Plants.ALL_PLANTS.length; i++) {
            final Plant plant = Plants.ALL_PLANTS[i];
            final StringBuilder line = new StringBuilder();
            line.append(i).append('\t').append(plant.getName()).append('\t').append(plant.getClass().getSimpleName())
                    .append('\t').append(java.util.Arrays.toString(plant.getCategories())).append('\t').append(plant.getMaxGrowth())
                    .append('\t').append(plant.getDefaultGrowth());
            for (int growth = 1; growth <= plant.getMaxGrowth(); growth++) {
                final Plant realised = plant.realise(growth, JAVA_ANVIL_1_20_5);
                line.append("\tg").append(growth).append('=');
                for (int z = 0; z < realised.getDimensions().z; z++) {
                    if (z > 0) { line.append('|'); }
                    final var m = realised.getMaterial(0, 0, z); line.append(m.name).append(m.identity.properties == null ? "" : m.identity.properties.toString()).append("#").append(m.blockType).append(":").append(m.data);
                }
            }
            System.out.println(line);
        }
    }
}
