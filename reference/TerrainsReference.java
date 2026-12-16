import org.pepsoft.minecraft.Material;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.Terrain;

/** Prints the built-in WorldPainter terrains (ordinal, name, default biome, surface and layer blocks) and the
 * materials the noise-based terrains use, as C++ initialisers for src/data/terrains.inc. */
public class TerrainsReference {
    static String spec(Material m) {
        final StringBuilder props = new StringBuilder("{");
        if (m.identity.properties != null) {
            m.identity.properties.entrySet().stream().sorted(java.util.Map.Entry.comparingByKey()).forEach(e -> {
                if (props.length() > 1) { props.append(", "); }
                props.append("{\"").append(e.getKey()).append("\", \"").append(e.getValue()).append("\"}");
            });
        }
        props.append('}');
        return "{\"" + m.name + "\", " + props + ", " + m.blockType + ", " + m.data + "}";
    }

    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        final var top = Terrain.class.getDeclaredField("topMaterial");
        final var layer = Terrain.class.getDeclaredField("topLayerMaterial");
        top.setAccessible(true);
        layer.setAccessible(true);
        for (Terrain terrain : Terrain.values()) {
            if (terrain.isCustom()) { continue; }
            System.out.println("    {\"" + terrain.name() + "\", " + terrain.ordinal() + ", \"" + terrain.getName() + "\", "
                    + terrain.getDefaultBiome() + ", " + spec((Material) top.get(terrain)) + ", " + spec((Material) layer.get(terrain)) + "},");
        }
        System.out.println("// materials");
        for (String name : args) {
            System.out.println("    // " + name + " = " + spec((Material) Material.class.getField(name).get(null)));
        }
    }
}
