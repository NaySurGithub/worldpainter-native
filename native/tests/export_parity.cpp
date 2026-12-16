#include "anvil.h"
#include "legacy_world.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    using namespace wp;
    try {
        QTemporaryDir directory;
        if (!directory.isValid()) { throw std::runtime_error("Could not create an export test directory."); }
        const auto bounds = QRect(0, 0, 128, 128);
        World world{.name = "Controlled Flat", .seed = 123, .seaLevel = MinY, .bounds = bounds, .spawn = {64, 64}};
        world.cells.fill(Cell{.height = 58, .terrain = Terrain::Stone}, 128 * 128);
        struct Fixture { const char *path; const char *sha256; };
        enum class Pass { Terrain, Resources, Caverns, Chasms, Lighting, LegacyLighting, MaterialLighting, Dripstone, Lush, LitLush, LitCaverns, Caves, Ceiling, Frost, FrozenLake, Selection, Combined, SelectedCombined };
        using Border = DimensionEdges::Border;
        using Boundary = DimensionEdges::Boundary;
        struct Case {
            const char *directory;
            ExportSettings::Edition edition;
            std::initializer_list<Fixture> files;
            Pass pass = Pass::Terrain;
            DimensionEdges edges;
            bool decorated = false;
            bool waterlogged = false;
            std::optional<Terrain> subsurface;
            bool readOnly = false;
            std::optional<Biome> undergroundBiome;
        };
        const Case cases[]{
            {"1.21.11", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"26.1", ExportSettings::Edition::Java261, {
                {"level.dat", "6d1b69f6e9d026c87e88a625c41560941037e03b45714c638080b9ab3558abe1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"data/minecraft/world_gen_settings.dat", "614d064988443f3f54d4c311756c1044432dcf33207072e13c06350ad6e509f8"},
                {"dimensions/minecraft/overworld/region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.21.11-resources", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "4be4ae189f83bb7bae120a21fb8e547053accdde0b398a53bb3d609db7eedc34"}}, Pass::Resources},
            {"1.21.11-caverns", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "9610172c68fd4832cd2be5a226785db3cca0895ddc02221a5a988007a7ee71a6"}}, Pass::Caverns},
            {"1.21.11-chasms", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "b2e7e49839f4aa4b3e22794cef9155ae64eb087cd37640a5b444ffffbb9694db"}}, Pass::Chasms},
            {"1.20.5", ExportSettings::Edition::Java1205, {
                {"level.dat", "fa8c19c4552d546f86a434b1a30d171261314e5238d379cbd0ebfeec9af08fca"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.19", ExportSettings::Edition::Java119, {
                {"level.dat", "a0200c5976cca855ecd0559e8039a7d8095b073fb9c4a76546475e12c323e911"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.18", ExportSettings::Edition::Java118, {
                {"level.dat", "eaeeaf1dbd8e5be5200b9915870d17942d4e2caa9564063b968356891385ceef"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"}}},
            {"1.17", ExportSettings::Edition::Java117, {
                {"level.dat", "ddc24eca50512c7cfb463d218dd0cd80dbdb979efe4d682002a2eb4811cd9ab6"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a62337f64aee35efc0e138d3a7b1f59d47986a207d804876df8a849044ae6c14"}}},
            {"1.15", ExportSettings::Edition::Java115, {
                {"level.dat", "ffcf99182bcc0a829eaef5347394035af8389deccb1e20f5d62e44a90f535e39"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a62337f64aee35efc0e138d3a7b1f59d47986a207d804876df8a849044ae6c14"}}},
            {"1.12", ExportSettings::Edition::Java112, {
                {"level.dat", "343ee9de0e1fed0932476dc1893ee53b73eac278456f438b600282208c831f70"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "54652cecda7d1fa40228b2aa931de54d83a340558e50f86c8607897ce19637d8"}}},
            {"McRegion", ExportSettings::Edition::McRegion, {
                {"level.dat", "689b2f90c0ee77982183a05b40b3aa6fbcab1bbc7e90f83392bde6dc24da8054"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mcr", "0c84071a25e596cc22ee535a05159400fec7c319bc20eb8d0cc53ff81f10bc99"}}},
            {"1.21.11-skylight", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "52ed223d507376544a1d48496fed7d43ca2a56ef784e1fce1e975215ce4dfa9b"}}, Pass::Lighting},
            {"1.21.11-lava-light", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "e43fe7f85218b83f9b2445e45af6e862a2e23a7671c2d3f746eb36f7238fc68f"}}, Pass::LitCaverns},
            {"1.21.11-caves", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "54b36aeafbfbd8b60217ce8582115e14dc92dcd95e579567cfc4cc9a39c29d39"}}, Pass::Caves},
            {"1.21.11-ceiling", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "9b6c938d195955c377bc9cccfaa6f78a0f7f2db91afe2d9f9786e41959fc70c8"}}, Pass::Ceiling},
            {"1.21.11-frost", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "186d6c790774ad2d45202e4f986ff26ed27398b10c23fe5494640f45b946ae8b"}}, Pass::Frost},
            {"1.21.11-frozen-lake", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "ffc0fd11549f05251ba897bf329648e0e5e4591e7afec3d2acfe07f308d0dac1"}}, Pass::FrozenLake},
            {"1.21.11-selected-tile", ExportSettings::Edition::Java12111, {
                {"level.dat", "93b2751fd6547d07db2709faba828f643f899a7498650ba78e27ff78db88cf0f"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "f628dc50c1e63d37765e7375258c458b8d19cbfea6405fabbc977661c7b2711a"}}, Pass::Selection},
            {"1.21.11-water-border", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.-1.-1.mca", "0619b039ded49ea77c6b55a7244f0fab311682674d8615f9a43153aaa76c0316"},
                {"region/r.-1.0.mca", "cd30e803beb9acddcb6f8662f568e73be4f17558c73e4d113a0c4142e373ce6b"},
                {"region/r.0.-1.mca", "3d662f6eece34dc1923519d3444eb1e6625448fd35a93561fad28c0fec2e01ad"},
                {"region/r.0.0.mca", "124a4c467ea8103524b2d02f48a47391f6eb9171c159f72d0d567097d50a2135"}}, Pass::Terrain,
                {Border::Water, 1, 53, Boundary::Bedrock}},
            {"1.21.11-lava-border", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.-1.-1.mca", "830702b1f1e2cb518a2309d4e4eda7eb6510539979f6194a4003a4844426d487"},
                {"region/r.-1.0.mca", "f088978e5348145d3be0ee070eea9659d72129f445ab7b5df8b64b576d3a473c"},
                {"region/r.0.-1.mca", "640cc8a84f65b79a2dfb1b744f74cebdec4625d19d5874061acfdaa022609b02"},
                {"region/r.0.0.mca", "af4f7cfbcb918603b9ea86760bf8d336436624cc47507631665c5ac5b07da08d"}}, Pass::Terrain,
                {Border::Lava, 1, 53}},
            {"1.21.11-void-border", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.-1.-1.mca", "6edbf28a3e68c6f5475fac547098c4996f8f9d0bed09b6aadc81a94761bb7010"},
                {"region/r.-1.0.mca", "be7feb8b7b13d56a0a6ffa76bbca2887882a77e4cbb914f121ce00c88a40f9b0"},
                {"region/r.0.-1.mca", "6e8680c6d999e4cbb13599db33c20e70f0cfef346fe9f500e7c360e5f1be2849"},
                {"region/r.0.0.mca", "1280569018d535dfc0cf809112dade7734b6d7ee99be2919b9d8289ef3ef3134"}}, Pass::Terrain,
                {Border::Void, 1, 53}},
            {"1.21.11-barrier-border", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.-1.-1.mca", "44359b312366c36387f5514009b72e5e510e16f6a239320a084290db712d4750"},
                {"region/r.-1.0.mca", "e26f921c24e72ce7e1abddda716b63a57df05ba4c050ab3368ae8ee6d2b7dae7"},
                {"region/r.0.-1.mca", "f9fb776bcba56457faf3d7a3ba9a64626dd8e29b30810a722eef6acf76a9e645"},
                {"region/r.0.0.mca", "e728c1bcdff38c49ab14fd372be410570c693fe6b2284c933ffd9d988dd89055"}}, Pass::Terrain,
                {Border::Barrier, 1, 53, Boundary::None, Boundary::Bedrock}},
            {"Java12111-endless-water", ExportSettings::Edition::Java12111, {
                {"level.dat", "5b7d7f68f7e44459eebd6840105484d068fa3ec0df2f592b5a62d6b6e45009b0"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessWater, 1, 53}},
            {"Java12111-endless-lava", ExportSettings::Edition::Java12111, {
                {"level.dat", "ddd338e8cd5fa8dcd93f83fc043d1fbe7f2d858e599dd0b2a7d84939dba4ea5a"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessLava, 1, 53}},
            {"Java12111-endless-void", ExportSettings::Edition::Java12111, {
                {"level.dat", "8183e2c2a3e31b5dc6cc12bf84137a1962024b6dfabdfde301dc374b2ea7c1ca"},
                {"region/r.0.0.mca", "5d4c8381171d0f833f007bc6a6ecb662afd3a5199e982daae6f34dd7d78085e4"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessVoid, 1, 53}},
            {"Java12111-endless-barrier", ExportSettings::Edition::Java12111, {
                {"level.dat", "878ccad2c76e92e0043276b7e95552ce564893f53f7b7427b8e4648591a18dc4"},
                {"region/r.0.0.mca", "dbf9aec2bd8587d19e747e38bf10866d6925072c8559727a72dc90e602599471"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessBarrier, 1, 53, Boundary::None, Boundary::Bedrock}},
            {"Java261-endless-barrier26", ExportSettings::Edition::Java261, {
                {"data/minecraft/world_gen_settings.dat", "2551350d3d1f53a80242a882aec304e86eea9b415a511fa52e51782a875e022b"},
                {"dimensions/minecraft/overworld/region/r.0.0.mca", "dbf9aec2bd8587d19e747e38bf10866d6925072c8559727a72dc90e602599471"},
                {"level.dat", "6d1b69f6e9d026c87e88a625c41560941037e03b45714c638080b9ab3558abe1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessBarrier, 1, 53, Boundary::None, Boundary::Bedrock}},
            {"Java117-endless-lava17", ExportSettings::Edition::Java117, {
                {"level.dat", "2db72a911ad7875969dd125d683856f9b65b4ee34340982230048fad0f58fef3"},
                {"region/r.0.0.mca", "a62337f64aee35efc0e138d3a7b1f59d47986a207d804876df8a849044ae6c14"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessLava, 1, 53}},
            {"Java115-endless-water15", ExportSettings::Edition::Java115, {
                {"level.dat", "038fb733e624ae76e1c60e1233f5a5d5b7bbeb4312ac01a31052baea1c7cfe7e"},
                {"region/r.0.0.mca", "a62337f64aee35efc0e138d3a7b1f59d47986a207d804876df8a849044ae6c14"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessWater, 1, 53}},
            {"Java112-endless-void12", ExportSettings::Edition::Java112, {
                {"level.dat", "3fc50dee05a4fae524df47f858f9fc3055ccc18870d8c6ede14be376b236cc05"},
                {"region/r.0.0.mca", "54652cecda7d1fa40228b2aa931de54d83a340558e50f86c8607897ce19637d8"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessVoid, 1, 53}},
            {"McRegion-endless-voidregion", ExportSettings::Edition::McRegion, {
                {"level.dat", "eec2a91d7d1ee05e0411a40c2ee82b6b86cbba6e59be8fa587b24a33493566e3"},
                {"region/r.0.0.mcr", "0c84071a25e596cc22ee535a05159400fec7c319bc20eb8d0cc53ff81f10bc99"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"}}, Pass::Terrain,
                {Border::EndlessVoid, 1, 53}},
            {"1.21.11-decorated-caverns", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "82e5b454601bb88ca7c3d918e0589757a0a12b11d6afb0d2d580b15102483802"}}, Pass::Caverns, {}, true},
            {"1.21.11-decorated-chasms", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "6f01745bafec67f3ef27806e25c70a484c7d1dea17d9b1fc9cdda6e0835d82e8"}}, Pass::Chasms, {}, true},
            {"1.21.11-decorated-caves", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "8fa346bb9790bbe4921c20e16d2f098388bdbd101b21af44d83c660cf0115e5f"}}, Pass::Caves, {}, true},
            {"1.21.11-waterlogged-lichen", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a22d0b50a7472c0807e05b1fff2b444f95a0dbd6515d9f6edae9ead9567c1902"}}, Pass::Caverns, {}, true, true},
            {"Java12111-stonemix", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "b26e1e97a8791a63b59f8ce49f9bc95b1c43878e2dd61afe1a87dce7c2a003d0"}}, Pass::Terrain, {}, false, false, Terrain::StoneMix},
            {"Java112-stonemix12", ExportSettings::Edition::Java112, {
                {"level.dat", "343ee9de0e1fed0932476dc1893ee53b73eac278456f438b600282208c831f70"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "6409da7721f7096826edb3af880f564849da677291ac5badca140853b2c76f82"}}, Pass::Terrain, {}, false, false, Terrain::StoneMix},
            {"Java12111-sandstonesubsurface", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "0b6ba508c1d599f3568085dadacdcd78890a3ee390c186525e681824a824a5b0"}}, Pass::Terrain, {}, false, false, Terrain::Sandstone},
            {"1.21.11-read-only-chunks", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "4ea9463da5792a40b93aeafda655adb107387026bcc6e23f9335898ccc0a6015"}}, Pass::Terrain, {}, false, false, {}, true},
            {"1.21.11-underground-biome", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "656ac22fdf1e938a1e19cc8032ddcabb85522e0735a7cd52dda08efe6b3847d5"}}, Pass::Terrain, {}, false, false, {}, false, Biome::LushCaves},
            {"1.12-lighting", ExportSettings::Edition::Java112, {
                {"level.dat", "343ee9de0e1fed0932476dc1893ee53b73eac278456f438b600282208c831f70"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "cf60015b4d9529149dd6dd00e14b9bc58d824e067b85219aa99d8ac08f1d5317"}}, Pass::LegacyLighting},
            {"1.15-lighting", ExportSettings::Edition::Java115, {
                {"level.dat", "ffcf99182bcc0a829eaef5347394035af8389deccb1e20f5d62e44a90f535e39"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "7a3697900051a2bba164ef898b9c8e6aab2977e7971d9bda8b16c097cbfac59d"}}, Pass::LegacyLighting},
            {"1.17-lighting", ExportSettings::Edition::Java117, {
                {"level.dat", "ddc24eca50512c7cfb463d218dd0cd80dbdb979efe4d682002a2eb4811cd9ab6"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "ebdd12f78d9530fcc183bb7d863e8474c8784f9625c6664a9267838358e89cfd"}}, Pass::LegacyLighting},
            {"McRegion-lighting", ExportSettings::Edition::McRegion, {
                {"level.dat", "689b2f90c0ee77982183a05b40b3aa6fbcab1bbc7e90f83392bde6dc24da8054"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mcr", "dba80e7bb0f62544d9f5dc9bb87e04505f5a63dafca4713b23d8a57a4fb66bf5"}}, Pass::LegacyLighting},
            {"1.21.11-material-lighting", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "9bd4dbf82f2629bd424e16bad7008d971ad75cb14e41b4ca6dcac0dc54374b60"}}, Pass::MaterialLighting},
            {"1.21.11-dripstone", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "19dddde2c7ed9b99922bd13c0b6f701991badeace7aa409084769790614f9dc3"}}, Pass::Dripstone},
            {"1.17-dripstone", ExportSettings::Edition::Java117, {
                {"level.dat", "ddc24eca50512c7cfb463d218dd0cd80dbdb979efe4d682002a2eb4811cd9ab6"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "28101419599dbe6650dee4fb1c28b651dd0d0fa10870ffe8f6bcec819c1d1f54"}}, Pass::Dripstone},
            {"1.21.11-lush", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "63c71d9b7229c70de600e9933c9324206b73b68350fdae48d1dcd371121287c3"}}, Pass::Lush},
            {"1.17-lush-and-dripstone", ExportSettings::Edition::Java117, {
                {"level.dat", "ddc24eca50512c7cfb463d218dd0cd80dbdb979efe4d682002a2eb4811cd9ab6"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "86ae2317497edcf5313312c02ea0822a4af453de9e83235d38d1b31867635022"}}, Pass::Lush},
            {"1.21.11-lush-with-lighting", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a7eed521b103487e706d5d0d0ae81bf7544446849163f32d385c389be13c6f21"}}, Pass::LitLush},
            {"1.21.11-combined", ExportSettings::Edition::Java12111, {
                {"level.dat", "4d7fa5c62b0ad396e66230c43ef62f8085e29767fff6255e05275165ee6592d1"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "a3cff0230f048e9fb3f45efcc87f654d1e91e24c58db254b414b2c1abe4037d5"}}, Pass::Combined},
            {"1.21.11-combined-selected", ExportSettings::Edition::Java12111, {
                {"level.dat", "93b2751fd6547d07db2709faba828f643f899a7498650ba78e27ff78db88cf0f"},
                {"session.lock", "121bd109d766c8df8316f3924cbb3023e02ae3d4e0fdd3174dd7736eba53ac0f"},
                {"region/r.0.0.mca", "24a81301c940349f07652d05901c1d499d71e825dea500862940aa5ac368f8f9"}}, Pass::SelectedCombined},
        };
        int failures = 0;
        int argument = 1;
        for (const auto &test : cases) {
            const auto path = QDir(directory.path()).filePath(QString::fromLatin1(test.directory));
            const bool combined = test.pass == Pass::Combined || test.pass == Pass::SelectedCombined;
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
                .edition = test.edition, .layout = ExportSettings::Layout::WorldPainter,
                .subsurface = test.subsurface ? ExportSettings::Subsurface::Project : ExportSettings::Subsurface::Stone, .starterChest = true,
                .includeResources = test.pass == Pass::Resources || combined,
                .includeCaverns = test.pass == Pass::Caverns || test.pass == Pass::Chasms || test.pass == Pass::LitCaverns ||
                    test.pass == Pass::Caves || test.pass == Pass::Dripstone || test.pass == Pass::Lush || test.pass == Pass::LitLush,
                .includeLighting = test.pass == Pass::Lighting || test.pass == Pass::LegacyLighting ||
                    test.pass == Pass::MaterialLighting || test.pass == Pass::LitCaverns || test.pass == Pass::LitLush || test.waterlogged,
                .scheduleFluids = test.pass == Pass::LitCaverns,
                .selectedOverworldTiles = test.pass == Pass::Selection || test.pass == Pass::SelectedCombined
                    ? std::optional<QRect>(QRect(1, 0, 1, 1)) : std::nullopt,
                .clockMillis = 1700000000000LL};
            auto input = world;
            if (combined) {
                QString source = QStringLiteral(WP_FIXTURES_DIR "/combined-layers.world");
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    source = save.dir().filePath(save.fileName() + ".world");
                }
                const auto imported = readLegacyWorld(source);
                const auto &original = imported.world;
                const auto outer = original.combinedLayers.value("Reference combined outer");
                const auto inner = original.combinedLayers.value("Reference combined inner");
                if (original.combinedLayers.size() != 3 || outer.tiles.size() != 2 || outer.terrain != "SANDSTONE" ||
                    outer.biome != 37 || outer.components.size() != 4 || outer.components[1].factor != 0.7f ||
                    inner.components.size() != 2 || inner.applyTerrainAndBiome || original.groundCover.size() != 1 ||
                    original.undergroundPockets.size() != 1 || original.combinedLayers.value("Reference combined disabled").exportLayer) {
                    throw std::runtime_error("Combined Layer configuration changed during Java project import.");
                }
                const auto projectPath = path + ".wpnative";
                writeProject(original, projectPath);
                input = readProject(projectPath);
                if (input.combinedLayers != original.combinedLayers || input.combinedTileOrder != original.combinedTileOrder) {
                    throw std::runtime_error("Combined Layers changed during the native project round trip.");
                }
                const auto unchanged = path + ".world";
                writeLegacyCopy(imported.sourceBytes, imported.project(), unchanged);
                QFile copy(unchanged);
                if (!copy.open(QIODevice::ReadOnly) || copy.readAll() != imported.sourceBytes) {
                    throw std::runtime_error("Unedited Combined Layers changed the original Java project bytes.");
                }
            }
            if (test.undergroundBiome) {
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    input = readLegacyWorld(save.dir().filePath(save.fileName() + ".world")).world;
                } else {
                    input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true};
                    Document document;
                    document.replace(input);
                    document.setUndergroundBiome(test.undergroundBiome);
                    input = document.world();
                }
                const auto projectPath = path + ".wpnative";
                writeProject(input, projectPath);
                input = readProject(projectPath);
                if (!input.surfaceSettings || input.surfaceSettings->undergroundBiome != test.undergroundBiome) {
                    throw std::runtime_error("Incorrect underground biome after project round trip.");
                }
            }
            if (test.readOnly) {
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    input = readLegacyWorld(save.dir().filePath(save.fileName() + ".world")).world;
                } else {
                    Document document;
                    document.replace(input);
                    Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 3, .layer = Layer::ReadOnly};
                    document.applyBrush(brush, {23, 24});
                    document.applyBrush(brush, {119, 88});
                    document.history().undo();
                    if (document.world().at({119, 88}).readOnly) { throw std::runtime_error("Undo did not unprotect a whole chunk."); }
                    document.history().redo();
                    input = document.world();
                }
                const auto projectPath = path + ".wpnative";
                writeProject(input, projectPath);
                input = readProject(projectPath);
                if (!input.at({16, 16}).readOnly || !input.at({112, 80}).readOnly ||
                    std::count_if(input.cells.cbegin(), input.cells.cend(), [](const Cell &cell) { return cell.readOnly; }) != 512) {
                    throw std::runtime_error("Read-only chunks changed during the project round trip.");
                }
            }
            if (test.subsurface) {
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    input = readLegacyWorld(save.dir().filePath(save.fileName() + ".world")).world;
                } else {
                    input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true,
                                                             .subsurface = test.subsurface};
                }
                const auto projectPath = path + ".wpnative";
                writeProject(input, projectPath);
                input = readProject(projectPath);
                if (!input.surfaceSettings || input.surfaceSettings->subsurface != test.subsurface) {
                    throw std::runtime_error("Incorrect subsurface material after project round trip.");
                }
            }
            if (test.edges.border != Border::None) {
                input.edges = test.edges;
                input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true};
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    const auto source = save.dir().filePath(save.fileName() + ".world");
                    input = readLegacyWorld(source).world;
                    if (input.edges != test.edges) { throw std::runtime_error("Incorrect border settings in imported Java project."); }
                }
                const auto projectPath = path + ".wpnative";
                writeProject(input, projectPath);
                input = readProject(projectPath);
                if (input.edges != test.edges) { throw std::runtime_error("Incorrect border settings after native project round trip."); }
            }
            if (test.pass == Pass::Selection) {
                input.bounds = QRect(0, 0, 256, 128);
                input.cells.fill(Cell{.height = 58, .terrain = Terrain::Stone}, 256 * 128);
            }
            if (test.pass == Pass::Resources) {
                input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true,
                    .resourceMinimum = 8, .deposits = {
                        {"minecraft:coal_ore", 0, 319, 18, 82421607},
                        {"minecraft:diamond_ore", -64, 15, 7, 1099270954},
                        {"minecraft:iron_ore", -64, 319, 34, 719547928},
                        {"minecraft:gravel", -64, 319, 65, -1138481804},
                    }};
                for (int z = 29; z < 44; ++z) {
                    for (int x = 26; x < 42; ++x) { input.at({x, z}).resourceLevel = 15; }
                }
            }
            if (options.includeCaverns) {
                input.surfaceSettings = SurfaceSettings{.terrainSeed = 123, .minimumTopDepth = 3, .coverSteepTerrain = true};
                const bool chasms = test.pass == Pass::Chasms;
                const bool caves = test.pass == Pass::Caves;
                auto &caveSettings = chasms ? input.chasmSettings : caves ? input.caveSettings : input.cavernSettings;
                caveSettings = CaveLayerSettings{.minimumY = -58, .maximumY = 49, .minimumIntensity = quint8(caves ? 2 : 6)};
                if (test.decorated) {
                    caveSettings->mushrooms.emplace();
                    caveSettings->lichen.emplace();
                }
                if (test.waterlogged) { caveSettings->waterLevel = -30; }
                if (test.pass == Pass::LitCaverns) {
                    caveSettings->waterLevel = -30;
                    caveSettings->floodWithLava = true;
                    caveSettings->surfaceBreaking = true;
                }
                for (int z = 29; z < 44; ++z) {
                    for (int x = 26; x < 42; ++x) {
                        auto &cell = input.at({x, z});
                        (chasms ? cell.chasmLevel : caves ? cell.caveLevel : cell.cavernLevel) = 15;
                    }
                }
                if (test.decorated) {
                    if (argc > argument) {
                        const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                        const auto source = save.dir().filePath(save.fileName() + ".world");
                        input = readLegacyWorld(source).world;
                    }
                    const auto projectPath = path + ".wpnative";
                    writeProject(input, projectPath);
                    input = readProject(projectPath);
                    if (!caveSettings || !caveSettings->mushrooms || !caveSettings->lichen) {
                        throw std::runtime_error("Cave decorations were lost during project round trip.");
                    }
                }
            }
            if (test.pass == Pass::MaterialLighting) {
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    input = readLegacyWorld(save.dir().filePath(save.fileName() + ".world")).world;
                } else {
                    const auto cover = [&](QString name, TerrainMaterial material, QRect area) {
                        GroundCoverSettings settings{.name = name, .material = {.name = name, .rows = {{material}}}};
                        GroundCoverLayer layer{settings, QBitArray(input.cells.size())};
                        for (int z = area.top(); z <= area.bottom(); ++z) {
                            for (int x = area.left(); x <= area.right(); ++x) { layer.painted.setBit(input.index({x, z})); }
                        }
                        input.groundCover.insert(name, std::move(layer));
                    };
                    cover("Steps", {.id = "minecraft:oak_stairs", .properties = {{"facing", "east"}, {"half", "bottom"}, {"shape", "straight"},
                        {"waterlogged", "false"}}, .propertyOrder = {"waterlogged", "half", "shape", "facing"}}, QRect(24, 7, 18, 4));
                    cover("Torches", {"minecraft:torch"}, QRect(31, 23, 1, 1));
                    cover("Chains", {"minecraft:chain", {{"axis", "y"}, {"waterlogged", "true"}}}, QRect(47, 43, 7, 9));
                    for (int z = 43; z < 52; ++z) {
                        for (int x = 46; x < 55; ++x) {
                            auto &cell = input.at({x, z});
                            cell.height = 53;
                            cell.water = 56;
                        }
                    }
                }
                const auto project = path + ".wpnative";
                writeProject(input, project);
                input = readProject(project);
            }
            if (test.pass == Pass::LegacyLighting) {
                for (int z = 25; z < 44; ++z) {
                    for (int x = 26; x < 42; ++x) {
                        auto &cell = input.at({x, z});
                        cell.height = 52;
                        cell.water = 61;
                    }
                }
                for (int z = 27; z < 41; ++z) {
                    for (int x = 60; x < 68; ++x) {
                        auto &cell = input.at({x, z});
                        cell.height = 54;
                        cell.water = 59;
                        cell.layers |= quint8(Layer::Lava);
                    }
                }
                for (int z = 66; z < 87; ++z) {
                    for (int x = 72; x < 96; ++x) { input.at({x, z}).height = 86; }
                }
            }
            if (test.pass == Pass::Dripstone || test.pass == Pass::Lush || test.pass == Pass::LitLush) {
                const bool legacy = test.edition == ExportSettings::Edition::Java117;
                const bool lush = test.pass != Pass::Dripstone;
                const bool mixed = lush && legacy;
                const CaveLayerSettings::Patch dripstonePatch{{legacy ? 7 : -38, legacy ? 44 : 35}, {650, 0, 2.25f, 11}};
                const CaveLayerSettings::Patch lushPatch{{legacy ? 12 : -36, legacy ? 39 : 42}, {625, 1, 2, 13}};
                const CaveLayerSettings settings{.minimumY = legacy ? 5 : -58, .maximumY = 49, .waterLevel = legacy ? 18 : -30,
                    .minimumIntensity = 10, .mushrooms = mixed ? std::optional(CaveLayerSettings::ElevationRange{}) : std::nullopt,
                    .lichen = mixed ? std::optional(CaveLayerSettings::ElevationRange{}) : std::nullopt,
                    .dripstone = !lush || mixed ? std::optional(dripstonePatch) : std::nullopt,
                    .lush = lush ? std::optional(lushPatch) : std::nullopt};
                input.cavernSettings = settings;
                if (argc > argument) {
                    const QFileInfo save(QString::fromLocal8Bit(argv[argument]));
                    input = readLegacyWorld(save.dir().filePath(save.fileName() + ".world")).world;
                }
                const auto project = path + ".wpnative";
                writeProject(input, project);
                input = readProject(project);
                if (input.cavernSettings != settings) {
                    throw std::runtime_error("Cave patch settings changed during project import or native persistence.");
                }
            }
            if (test.pass == Pass::Frost) {
                for (int z = 22; z < 104; ++z) {
                    for (int x = 20; x < 97; ++x) {
                        auto &cell = input.at({x, z});
                        cell.height = 58 + ((x * 7 + z * 3) % 8) * 0.125f;
                        if ((x + z) % 11 != 0) { cell.layers |= quint8(Layer::Frost); }
                    }
                }
            }
            if (test.pass == Pass::FrozenLake) {
                for (int z = 22; z < 79; ++z) {
                    for (int x = 14; x < 56; ++x) {
                        auto &cell = input.at({x, z});
                        if (x < 16 || x >= 54 || z < 24 || z >= 77) { cell.height = 67; }
                        else {
                            cell.height = x < 33 ? 58 : 61;
                            cell.water = 64;
                            if (z < 63) { cell.layers |= quint8(Layer::Frost); }
                        }
                    }
                }
            }
            if (test.pass == Pass::Ceiling) {
                auto roof = input;
                roof.cells.fill(Cell{.height = -47, .terrain = Terrain::Stone}, 128 * 128);
                roof.ceilingHeight = 281;
                exportAnvil(Project{{{Overworld, input}, {DimensionKey{.inverted = true}, roof}}}, path, options);
            } else { exportAnvil(input, path, options); }
            QSet<QString> expectedFiles;
            for (const auto &fixture : test.files) { expectedFiles.insert(QString::fromLatin1(fixture.path)); }
            const auto paths = [](const QString &directory) {
                const QDir root(directory);
                QSet<QString> files;
                QDirIterator entries(directory, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
                while (entries.hasNext()) { files.insert(root.relativeFilePath(entries.next())); }
                return files;
            };
            const auto nativeFiles = paths(path);
            if (nativeFiles != expectedFiles ||
                (argc > argument && nativeFiles != paths(QString::fromLocal8Bit(argv[argument])))) {
                ++failures;
                std::cerr << test.directory << " has different save files from the Java reference\n";
            }
            for (const auto &fixture : test.files) {
                QFile native(QDir(path).filePath(QString::fromLatin1(fixture.path)));
                if (!native.open(QIODevice::ReadOnly)) { throw std::runtime_error(native.errorString().toStdString()); }
                const auto bytes = native.readAll();
                const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
                if (hash != fixture.sha256) {
                    ++failures;
                    std::cerr << test.directory << '/' << fixture.path << " expected " << fixture.sha256 << ", got "
                              << hash.constData() << '\n';
                }
                if (argc > argument) {
                    QFile reference(QDir(QString::fromLocal8Bit(argv[argument])).filePath(QString::fromLatin1(fixture.path)));
                    if (!reference.open(QIODevice::ReadOnly)) { throw std::runtime_error(reference.errorString().toStdString()); }
                    if (reference.readAll() != bytes) {
                        ++failures;
                        std::cerr << test.directory << '/' << fixture.path << " differs from Java output\n";
                    }
                }
            }
            ++argument;
        }
        if (!failures) { std::cout << "All " << std::size(cases) << " controlled Minecraft exports match the Java reference.\n"; }
        else { directory.setAutoRemove(false); std::cerr << directory.path().toStdString() << '\n'; }
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
