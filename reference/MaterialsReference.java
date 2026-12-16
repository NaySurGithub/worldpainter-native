import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.UUID;
import org.pepsoft.minecraft.Material;
import org.pepsoft.worldpainter.Configuration;
import org.pepsoft.worldpainter.WPContext;
import org.pepsoft.worldpainter.plugins.WPPluginManager;

/**
 * Lists the material identities WorldPainter has created before it loads a project. Materials read from a project
 * that are not among them keep the uninterned block name of the serialized identity, which WorldPainter's
 * connecting-block test compares by reference.
 */
public final class MaterialsReference {
    public static void main(String[] args) throws Exception {
        Configuration.setInstance(new Configuration());
        WPPluginManager.initialise(UUID.fromString("315a64a1-1458-4b13-8a01-f4d95eae057c"), WPContext.INSTANCE);
        // Classes a project load initialises before its custom layers.
        Class.forName("org.pepsoft.worldpainter.Terrain");
        final var field = Material.class.getDeclaredField("ALL_MATERIALS");
        field.setAccessible(true);
        final List<String> lines = new ArrayList<>();
        synchronized (field.get(null)) {
            for (Object key : ((Map<?, ?>) field.get(null)).keySet()) {
                final var identity = (Material.Identity) key;
                final StringBuilder line = new StringBuilder(identity.name);
                if (identity.properties != null) {
                    for (var entry : new TreeMap<>(identity.properties).entrySet()) {
                        line.append('|').append(entry.getKey()).append('=').append(entry.getValue());
                    }
                }
                lines.add(line.toString());
            }
        }
        lines.sort(null);
        Files.write(Path.of(args[0]), lines);
    }
}
