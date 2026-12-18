import org.pepsoft.worldpainter.biomeschemes.*;
import org.pepsoft.worldpainter.dynmap.DynmapColourScheme;

/** Dumps WorldPainter's biome table: id, modern name, display name, colour, and presence per biome scheme. */
public class BiomesReference {
    public static void main(String[] args) {
        final var colours = DynmapColourScheme.loadDynMapColourScheme("default", 0);
        final var modern = StaticBiomeInfo.INSTANCE;
        final var mc117 = Minecraft1_17BiomeInfo.INSTANCE;
        final var mc112 = Minecraft1_12BiomeInfo.INSTANCE;
        for (int id = 0; id < 256; id++) {
            final String modernId = Minecraft1_21Biomes.MODERN_IDS[id];
            final boolean in118 = modern.isBiomePresent(id), in117 = id < mc117.getBiomeCount() && mc117.isBiomePresent(id),
                    in112 = id < mc112.getBiomeCount() && mc112.isBiomePresent(id);
            if (modernId == null && !in117 && !in112) { continue; }
            final String name = in118 ? modern.getBiomeName(id) : in117 ? mc117.getBiomeName(id) : mc112.getBiomeName(id);
            int colour;
            try { colour = (in118 ? modern : in117 ? mc117 : mc112).getColour(id, colours) & 0xffffff; } catch (RuntimeException e) { colour = 0x808080; }
            System.out.printf("%d\t%s\t%s\t%06x\t%d%d%d%n", id, modernId == null ? "" : modernId, name, colour, in118 ? 1 : 0, in117 ? 1 : 0, in112 ? 1 : 0);
        }
    }
}
