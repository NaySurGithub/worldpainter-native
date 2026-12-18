cmake_minimum_required(VERSION 3.24)
project(WorldPainterNative VERSION 0.1.0 LANGUAGES CXX)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Concurrent)
find_package(ZLIB REQUIRED)
find_package(TIFF 4.5 REQUIRED)
qt_standard_project_setup()

add_library(worldpainter_core STATIC src/terrain.cpp src/upstream_terrain.cpp src/nbt.cpp src/anvil.cpp src/java_serialization.cpp
    src/java_project.cpp src/java_terrain.cpp src/legacy_world.cpp src/height_map.cpp src/custom_terrain.cpp src/combined_layers.cpp src/biome_studio.cpp src/generation.cpp
    src/object_render.cpp src/plants.cpp src/trees.cpp src/surface_objects.cpp src/builtin_terrain.cpp src/custom_objects.cpp src/tunnel_layers.cpp)
qt_add_resources(worldpainter_core "java_project" PREFIX "/worldpainter" BASE resources FILES resources/java-project-schema.gz)
set(MINECRAFT_DATA "${CMAKE_CURRENT_SOURCE_DIR}/resources/minecraft")
qt_add_resources(worldpainter_core "minecraft_materials" PREFIX "/worldpainter" BASE "${MINECRAFT_DATA}"
    FILES "${MINECRAFT_DATA}/mc-materials.csv" "${MINECRAFT_DATA}/legacy-mc-blocks.json")
target_compile_features(worldpainter_core PUBLIC cxx_std_20)
target_compile_options(worldpainter_core PRIVATE
    $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-ffp-contract=off>
    $<$<CXX_COMPILER_ID:MSVC>:/fp:strict>)
target_include_directories(worldpainter_core PUBLIC src)
target_link_libraries(worldpainter_core PUBLIC Qt6::Core Qt6::Gui ZLIB::ZLIB PRIVATE TIFF::TIFF)

add_library(worldpainter_mcp STATIC src/mcp.cpp)
target_compile_features(worldpainter_mcp PUBLIC cxx_std_20)
target_include_directories(worldpainter_mcp PUBLIC src)
target_link_libraries(worldpainter_mcp PUBLIC Qt6::Core Qt6::Network)

add_executable(wp_bench bench/wp_bench.cpp)
target_link_libraries(wp_bench PRIVATE worldpainter_core)

add_library(worldpainter_desktop STATIC src/editor.cpp src/canvas.cpp src/mcp_window.cpp src/relief_view.cpp src/theme.cpp
    src/custom_terrain_dialog.cpp src/block_picker.cpp src/session.cpp src/biome_studio_dialog.cpp src/custom_objects_dialog.cpp src/tunnel_dialog.cpp)
target_link_libraries(worldpainter_desktop PUBLIC worldpainter_core worldpainter_mcp Qt6::Widgets Qt6::Concurrent)

qt_add_executable(WorldPainterNative MACOSX_BUNDLE WIN32 src/main.cpp src/mcp_server.cpp)
target_link_libraries(WorldPainterNative PRIVATE worldpainter_desktop)
set_target_properties(WorldPainterNative PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "WorldPainter Native"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.pepsoft.community.worldpainter.native"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")

include(CTest)
if(BUILD_TESTING)
    # The 512 x 512 benchmark map (terrain mix, plants, custom objects crossing the map edge) against Java's export.
    add_test(NAME bench_parity COMMAND wp_bench verify "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-512.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-512.sha256")
    add_test(NAME bench_parity_full COMMAND wp_bench verify-full "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-512.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-512-full.sha256")
    # Frost across region borders, with objects whose fixups reapply Frost, light and (1.12) the fluids pass.
    add_test(NAME bench_parity_frost COMMAND wp_bench verify-full "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-frost-640.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-frost-640-full.sha256")
    add_test(NAME bench_parity_frost_1_12 COMMAND wp_bench verify-full "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-frost-640-1.12.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/bench-frost-640-1.12-full.sha256" 1.12)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    add_executable(desktop_checks tests/desktop_checks.cpp)
    target_link_libraries(desktop_checks PRIVATE worldpainter_desktop Qt6::Test)
    target_compile_definitions(desktop_checks PRIVATE WP_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME desktop_workflows COMMAND desktop_checks)
    add_executable(layout_checks tests/layout_checks.cpp)
    target_link_libraries(layout_checks PRIVATE worldpainter_desktop Qt6::Test)
    add_test(NAME desktop_layout COMMAND layout_checks)
    set_tests_properties(desktop_layout PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    set_tests_properties(desktop_workflows PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(mcp_checks tests/mcp_checks.cpp)
    target_link_libraries(mcp_checks PRIVATE worldpainter_mcp worldpainter_core Qt6::Test)
    add_test(NAME mcp_connections COMMAND mcp_checks $<TARGET_FILE:WorldPainterNative>)
    add_executable(worldpainter_checks tests/core_checks.cpp)
    target_link_libraries(worldpainter_checks PRIVATE worldpainter_core)
    add_test(NAME custom_terrain_parity COMMAND worldpainter_checks --check-custom-terrain
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-terrain.world")
    add_test(NAME ground_cover_parity COMMAND worldpainter_checks --check-ground-cover
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ground-cover.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ground-cover-1.12.world")
    add_test(NAME ground_cover_authoring_parity COMMAND worldpainter_checks --check-ground-cover-authoring)
    foreach(preset river patterned)
        add_test(NAME ground_cover_preset_${preset} COMMAND worldpainter_checks --roundtrip-ground-cover-preset
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ground-cover-${preset}.layer")
    endforeach()
    foreach(preset gravel ore)
        add_test(NAME underground_pockets_preset_${preset} COMMAND worldpainter_checks --roundtrip-underground-pockets-preset
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/underground-pockets-${preset}.layer")
    endforeach()
    add_test(NAME underground_pockets_parity COMMAND worldpainter_checks --check-underground-pockets
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/underground-pockets.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/underground-pockets-1.12.world")
    add_test(NAME underground_pockets_authoring_parity COMMAND worldpainter_checks --check-underground-pockets-authoring)
    add_test(NAME custom_layer_export_order COMMAND worldpainter_checks --check-custom-layer-order
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-layer-order.world")
    add_test(NAME annotations_parity COMMAND worldpainter_checks --check-annotations
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/annotations.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/annotations-1.12.world")
    add_test(NAME dripstone_projects COMMAND worldpainter_checks --check-dripstone-projects
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/dripstone.world")
    add_test(NAME lush_cave_projects COMMAND worldpainter_checks --check-lush-cave-projects
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lush-caves-1.17.world")
    add_test(NAME combined_layer_paint COMMAND worldpainter_checks --check-combined-paint
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/combined-layers.world")
    add_test(NAME combined_layer_authoring COMMAND worldpainter_checks --check-combined-authoring
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/combined-layers.world")
    add_test(NAME selection_new_tiles_parity COMMAND worldpainter_checks --check-selection-new-tiles
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/selection-new-tile.world")
    add_test(NAME selection_blending_parity COMMAND worldpainter_checks --check-blend-selection
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/blend-selection.world")
    add_executable(object_checks tests/object_checks.cpp)
    target_link_libraries(object_checks PRIVATE worldpainter_core)
    # New Java projects keep Custom Objects layers read from Java (Java's export of them matches the fixture digests), and
    # edited Java copies keep changed and added layers: Java's export of the copy gave this digest.
    add_test(NAME objects_new_project COMMAND object_checks --new-project
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" "${CMAKE_CURRENT_BINARY_DIR}/objects-new.world")
    add_test(NAME object_files_new_project COMMAND object_checks --new-project
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.21.11.world" "${CMAKE_CURRENT_BINARY_DIR}/object-files-new.world")
    add_test(NAME object_entities_new_project COMMAND object_checks --new-project
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-entities-12111.world" "${CMAKE_CURRENT_BINARY_DIR}/object-entities-new.world")
    add_test(NAME objects_edited_definitions COMMAND object_checks --edit-definitions
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects"
        "${CMAKE_CURRENT_BINARY_DIR}/objects-edited-definitions")
    set_tests_properties(objects_edited_definitions PROPERTIES
        PASS_REGULAR_EXPRESSION "8788c534e9b3d0cfcd5b9b6fd99de6c3e5b5a8ad67440623a646d7e9334e734e")
    add_test(NAME objects_export_1_21_11 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/objects-1.21.11"
        94acd7b4883f609661a0aff7679bf573c342c8fe3bd8b633c2b5f1f7fb618c8c)
    add_test(NAME objects_export_1_12 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/objects-1.12"
        7ede5c23de8728bea91eafb14a5e87a183c9dc18f6867be081a5a904be54107b)
    add_test(NAME object_files_export_1_21_11 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/object-files-1.21.11"
        e62f5c59d162571b0151233e6383fe7b6cdfae31b6d9fd05211dfaf9232179f5)
    add_test(NAME object_files_export_1_12 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/object-files-1.12"
        ccca863eabf0a035cf37c7b1d87a88bb5a255d85099af89f3ec9b92512e5ba13)
    add_test(NAME objects_native_edit COMMAND object_checks --edit
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" "${CMAKE_CURRENT_BINARY_DIR}/objects-edit")
    set_tests_properties(objects_native_edit PROPERTIES PASS_REGULAR_EXPRESSION fb944f7e4945edf4fe36bd8e5c9038d34319b59dbb31ed5d749d26f2eaaabd48)
    add_test(NAME objects_preset_native_bo3 COMMAND object_checks --native-file-preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects" "${CMAKE_CURRENT_BINARY_DIR}/objects-native-bo3.layer" shrine.bo3)
    add_test(NAME objects_preset_native_files COMMAND object_checks --native-file-preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects" "${CMAKE_CURRENT_BINARY_DIR}/objects-native-files.layer"
        tower.schematic menagerie.schematic porch.schem camp.nbt ruin.nbt cache.bo3 shrine.bo3 candelabra.bo2)
    add_test(NAME objects_preset_native COMMAND object_checks --native-preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects" "${CMAKE_CURRENT_BINARY_DIR}/objects-native.layer")
    add_test(NAME objects_preset_forest COMMAND object_checks --preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" "Reference objects forest"
        "${CMAKE_CURRENT_BINARY_DIR}/objects-forest.layer" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-forest.layer")
    add_test(NAME objects_preset_structures COMMAND object_checks --preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.21.11.world" "Reference objects structures"
        "${CMAKE_CURRENT_BINARY_DIR}/objects-structures.layer")
    add_test(NAME object_files_load COMMAND object_checks --files
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.21.11.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    add_test(NAME object_files_load_bo2 COMMAND object_checks --files
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    add_test(NAME object_files_loaded_1_21_11 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/object_files_loaded_1_21_11"
        e23bddf8624608891ef59c470ac52f8994b91cd70f54ba7cd6fccd2a3f68f6ad "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    add_test(NAME object_files_loaded_1_12 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-files-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/object_files_loaded_1_12"
        1fc4ea66acc22ab8bccae443bf27c4d4419a8e10a320a2ca874c9940c52d7ea8 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    add_test(NAME objects_loaded_1_21_11 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/objects_loaded_1_21_11"
        94acd7b4883f609661a0aff7679bf573c342c8fe3bd8b633c2b5f1f7fb618c8c "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    add_test(NAME objects_loaded_1_12 COMMAND object_checks --export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/objects_loaded_1_12"
        7ede5c23de8728bea91eafb14a5e87a183c9dc18f6867be081a5a904be54107b "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    # bo3 objects with chests read from NBT files (Java export digests, from ExportReference.java controlledObjectRandom*)
    set(OBJECT_TILES_12111 96563d40f81f92b30c7ecd9734eac3a043d965c5a71587436056f60d0c2a59b0)
    # 1.12: Java's export of the project read from disk differs from its export of freshly loaded objects.
    set(OBJECT_TILES_112 63af3da4e44998db66086be483dbe9516069f868553a4bffe67a2f131c20aec2)
    set(OBJECT_TILES_LOADED_112 188b6676eaecd0f383e7819836411733eec045344b490b380e047c66b5f809fb)
    set(OBJECT_TILES_LOADED_12111 ${OBJECT_TILES_12111})
    foreach(version 12111 112)
        add_test(NAME object_tiles_export_${version} COMMAND object_checks --export
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-tiles-${version}.world" ${version} "${CMAKE_CURRENT_BINARY_DIR}/object-tiles-${version}"
            ${OBJECT_TILES_${version}})
        add_test(NAME object_tiles_loaded_${version} COMMAND object_checks --export
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-tiles-${version}.world" ${version} "${CMAKE_CURRENT_BINARY_DIR}/object-tiles-loaded-${version}"
            ${OBJECT_TILES_LOADED_${version}} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    endforeach()
    # Objects with entities (ExportReference.java controlledObjectEntities*; Java digests of objects-copy with pinned UUIDs)
    set(OBJECT_ENTITIES_12111 1db19ee1d5a5e852c8f0fdcaf8a53286b25169ea3c79de7952bfb58ab4d51939)
    set(OBJECT_ENTITIES_112 4ea1d98c8bcf87dfbf6d06007d9301c914e65eaf6ec80debc6b489f682fdfb00)
    foreach(version 12111 112)
        add_test(NAME object_entities_export_${version} COMMAND object_checks --export
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-entities-${version}.world" ${version} "${CMAKE_CURRENT_BINARY_DIR}/object-entities-${version}"
            ${OBJECT_ENTITIES_${version}})
        add_test(NAME object_entities_loaded_${version} COMMAND object_checks --export
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-entities-${version}.world" ${version} "${CMAKE_CURRENT_BINARY_DIR}/object-entities-loaded-${version}"
            ${OBJECT_ENTITIES_${version}} "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    endforeach()
    set_tests_properties(object_entities_export_12111 object_entities_loaded_12111 PROPERTIES
        ENVIRONMENT WP_ENTITIES_DIGEST=997e37e4a35521c1daf21dba5dbe7e9ac060e698e32e3b0ac96de37122e6b617)
    add_test(NAME object_random_bo3 COMMAND object_checks --random-bo3
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/object-tiles-12111.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects"
        "${CMAKE_CURRENT_BINARY_DIR}/object-random-bo3")
    # World2 export options in level.dat (ExportReference.java controlledLevel*)
    foreach(entry Level:12111 LevelHardcore:12111 Level17:117 LevelHardcore17:117 Level15:115 Level12:112 LevelHardcore12:112
                  LevelRegion:region LevelHardcoreRegion:region LevelLarge:12111 LevelAmplified:12111 LevelLarge17:117
                  LevelAmplified17:117 LevelLarge15:115 LevelLarge12:112 LevelAmplified12:112
                  LevelFlat:12111 LevelFlat17:117 LevelFlat15:115 LevelFlat12:112 LevelFlatRegion:region
                  LevelCustom:12111 LevelCustom15:115 LevelCustom12:112 LevelCustomRegion:region)
        string(REPLACE ":" ";" parts ${entry})
        list(GET parts 0 name)
        list(GET parts 1 version)
        add_test(NAME export_options_${name} COMMAND worldpainter_checks --export-level
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/level/${name}.world" ${version} "${CMAKE_CURRENT_BINARY_DIR}/export-options-${name}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/level/${name}.level.dat")
    endforeach()
    add_test(NAME data_packs COMMAND worldpainter_checks --data-packs "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/data-packs.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/datapacks" "${CMAKE_CURRENT_BINARY_DIR}/data-packs" "${CMAKE_CURRENT_BINARY_DIR}/data-packs")
    add_test(NAME generator_options COMMAND worldpainter_checks --generator-options "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/level/LevelFlat.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/level/LevelCustom.world" "${CMAKE_CURRENT_BINARY_DIR}/generator-options")
    add_test(NAME world_options COMMAND worldpainter_checks --world-options "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/level/Level.world"
        "${CMAKE_CURRENT_BINARY_DIR}/world-options-edited.world" "${CMAKE_CURRENT_BINARY_DIR}/world-options-new.world")
    add_executable(export_parity tests/export_parity.cpp)
    target_link_libraries(export_parity PRIVATE worldpainter_core)
    target_compile_definitions(export_parity PRIVATE WP_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME export_parity COMMAND export_parity)
    add_executable(terrain_parity tests/terrain_parity.cpp)
    target_link_libraries(terrain_parity PRIVATE worldpainter_core)
    add_test(NAME terrain_parity COMMAND terrain_parity)
    add_executable(height_map_parity tests/height_map_parity.cpp)
    target_link_libraries(height_map_parity PRIVATE worldpainter_core)
    add_test(NAME height_map_parity COMMAND height_map_parity)
    add_test(NAME native_format_versions COMMAND worldpainter_checks --native-format-versions)
    add_test(NAME biome_studio COMMAND worldpainter_checks --studio-checks "${CMAKE_CURRENT_BINARY_DIR}/studio"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/objects")
    add_test(NAME generate_terrain COMMAND worldpainter_checks --generate-terrain)
    add_test(NAME object_stamps COMMAND worldpainter_checks --stamp-objects "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    add_test(NAME combined_layer_apply COMMAND worldpainter_checks --apply-combined-layer
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/combined-layers.world" "${CMAKE_CURRENT_BINARY_DIR}/combined-applied.world"
        "Reference combined outer" 4242)
    add_test(NAME combined_layer_preset COMMAND worldpainter_checks --combined-layer-preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/combined-layers.world" "Reference combined outer"
        "${CMAKE_CURRENT_BINARY_DIR}/combined-outer.layer" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/combined-layer-outer.layer")
    add_test(NAME biomes_export_1_21_11 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/biomes-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/biomes-12111"
        f6c08cf88aeb31315e446e7e1433fdc1880c6735efa316a18a38beb8988d1583)
    add_test(NAME biomes_export_1_17 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/biomes-117.world" 117 "${CMAKE_CURRENT_BINARY_DIR}/biomes-117"
        a98f38c8d80bc7d063fb5a0cf2a89ea2265224a8c380306aae7c00f69c4b1a76)
    add_test(NAME biomes_export_1_12 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/biomes-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/biomes-112"
        b0a6935303eb3a2eabc7cfc02225b42c65fb4af6dcad685937945102abf4294a)
    add_test(NAME populate_export_1_21_11 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/populate-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/populate-12111"
        187fa78a64834123cae1e62c2e13275fd970735e9a756844cdebe31026a655e0)
    add_test(NAME populate_export_1_12 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/populate-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/populate-112"
        6f538b5515221621070c4ebd5643c432be07d31b7e13472cbb7416e5ee9d0bb1)
    add_test(NAME populate_export_mcregion COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/populate-region.world" region "${CMAKE_CURRENT_BINARY_DIR}/populate-region"
        d33b85d4a3e31dd22448faff3a9cf7999626420c59ce56e7e2c3021eb9101b11)
    add_test(NAME populate_round_trips COMMAND worldpainter_checks --populate-round-trips
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/populate-112.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/populate-region.world"
        "${CMAKE_CURRENT_BINARY_DIR}/populate-round-trips")
    add_test(NAME import_nether_end_1_12 COMMAND worldpainter_checks --import-map
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/nether-end-save-112" NONE+dims "${CMAKE_CURRENT_BINARY_DIR}/nether-end-import.world"
        cdb75ad451b3b288f3f3fa63b2d81abf1b4da98645eca7c8faeb652d6e1a0c56)
    add_test(NAME custom_biomes_export_1_21_11 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-biomes-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/custom-biomes-12111"
        d6d93438b5b3d9a2460eb44bcee597883ab6d22e223738965e5a772800e692bf)
    add_test(NAME custom_biomes_export_1_12 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-biomes-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/custom-biomes-112"
        e24af0c1f4c8302c98c3f5b3433d02716e44c30542684609b43d6caf05befbe4)
    add_test(NAME custom_biomes_import_1_21_11 COMMAND worldpainter_checks --import-map
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-biomes-save-12111" NONE "${CMAKE_CURRENT_BINARY_DIR}/custom-biomes-import-12111.world"
        2e997fef649940d8971a1f3401216828bd566627f8c1f8a8013713302f2c22f4)
    add_test(NAME custom_biomes_import_1_12 COMMAND worldpainter_checks --import-map
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-biomes-save-112" NONE "${CMAKE_CURRENT_BINARY_DIR}/custom-biomes-import-112.world"
        befa5709db399957395493aed97565b67c2102cd8afb7df6559d844ded235185)
    add_test(NAME biomes_saves COMMAND worldpainter_checks --biome-saves
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/biomes-12111.world" "${CMAKE_CURRENT_BINARY_DIR}/biomes-saves")
    add_test(NAME trees_export_1_21_11 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trees-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/trees-1.21.11"
        378d4caa8bba0cfda66da88b83682c3c37ba65f1812633de173af6246cf55fe4)
    add_test(NAME trees_export_1_12 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trees-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/trees-1.12"
        c917d1aa0eaa5bcb62111ec840e4ab062f9c50487fbf7e424f60539266550c2a)
    add_test(NAME export_settings_A_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-A-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/export-settings-A-12111"
        5ccd2013395184fee9f15a2328976aa52f061e4f150ab6ebf13ccd9ef4dc6b77)
    add_test(NAME export_settings_A_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-A-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/export-settings-A-112"
        b37a7af709a273f01e491ad3d84f910acbe927b8365087c4a33d41a9289bc291)
    add_test(NAME export_settings_B_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-B-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/export-settings-B-12111"
        abde914813996f62aad423bf5bc2262f1544d921bf11669242c9e00de6949227)
    add_test(NAME export_settings_B_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-B-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/export-settings-B-112"
        cf07beac185d1cedd6f265571f17b1a404ea0eddad95db93ec096dc99fa0df9f)
    add_test(NAME export_settings_C_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-C-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/export-settings-C-12111"
        213029f55ca177cb9b2e47283eb6be7c0ad526949a3f795dd92e8b7a1cdf1b7b)
    add_test(NAME export_settings_C_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-C-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/export-settings-C-112"
        82bf081294a889e28385fd46c1cfdba57f6b2de90cd5f8668b8b1f70ea92f668)
    add_test(NAME export_settings_D_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-D-12111.world" 12111L "${CMAKE_CURRENT_BINARY_DIR}/export-settings-D-12111"
        867c75f28fd938a13d4911c357f25a895b721ffd6637ea42b9448c115d75ee48)
    add_test(NAME export_settings_D_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-D-112.world" 112L "${CMAKE_CURRENT_BINARY_DIR}/export-settings-D-112"
        059baf97277c794326b78c2c137825d289dd0dcc6108820d09faad509becc446)
    add_test(NAME export_settings_E_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-E-12111.world" 12111L "${CMAKE_CURRENT_BINARY_DIR}/export-settings-E-12111"
        c0063f51804ab823c4b23b57eaa2f5390942a680027fcd1fb5c50496c14f1f63)
    add_test(NAME export_settings_E_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-E-112.world" 112L "${CMAKE_CURRENT_BINARY_DIR}/export-settings-E-112"
        95d4cf59d76331a4eac882fd9654e2af3d069e3b7caa45db7ef1f328c67d5210)
    add_test(NAME export_settings_F_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-F-12111.world" 12111LV "${CMAKE_CURRENT_BINARY_DIR}/export-settings-F-12111"
        932e873a6ac6609ba3232afcb9926e4f0635fdef7bf7a01117da33f47d376584)
    add_test(NAME export_settings_F_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-F-112.world" 112LV "${CMAKE_CURRENT_BINARY_DIR}/export-settings-F-112"
        6792de06d7c5c15aca00664e70cb16619a8ddb19ee7137d9636d3ba541c28744)
    add_test(NAME export_settings_G_12111 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-G-12111.world" 12111V "${CMAKE_CURRENT_BINARY_DIR}/export-settings-G-12111"
        90ef8029969d0846b931b6cde58f18e93feca8e4e020b45fe52f0b1c98eedcce)
    add_test(NAME export_settings_G_112 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-G-112.world" 112V "${CMAKE_CURRENT_BINARY_DIR}/export-settings-G-112"
        c0a8f8c5c9205e44bfe7d8676204b9d1c89d40bb0055d9467e8856b703d37a2c)
    # JavaMapImporter: each digest is of an import that matches Java's on every column (ProjectReference import-map, compare-tiles).
    foreach(case IN ITEMS "bench-512;12111;MAN_MADE;1;da8d53efd24d5384957ab5c36a955356975d498863ef7e258bc5f5e5107fa360"
                          "terrains-1.12;112;NONE;0;fa276b3c0fde5f7703ee409f0c3a80e93d067b619b9b58e7567ecce613bd20ec"
                          "terrains-1.17;117;ALL;0;a3086e2db7703bb21919c9947024454d94b25cd744c5d6ca4bfe068f2489196c"
                          "objects-1.21.11;12111;MAN_MADE_ABOVE_GROUND;0;ab6e25152d2bcc5db2b75cbae3d79eb53b49f6145ca3784ed0124ab154ad983b")
        list(GET case 0 fixture)
        list(GET case 1 edition)
        list(GET case 2 mode)
        list(GET case 3 holes)
        list(GET case 4 digest)
        add_test(NAME import_map_${fixture}_${mode} COMMAND worldpainter_checks --import-check
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/${fixture}.world" ${edition} ${mode} ${holes} ${digest})
    endforeach()
    add_test(NAME export_settings_saves COMMAND worldpainter_checks --export-settings
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/export-settings-B-12111.world" "${CMAKE_CURRENT_BINARY_DIR}/export-settings-saves")
    add_test(NAME custom_annotations COMMAND worldpainter_checks --custom-annotations
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/custom-annotations.world" "${CMAKE_CURRENT_BINARY_DIR}/custom-annotations")
    add_test(NAME dimension_scale_up COMMAND worldpainter_checks --scale
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/combined-layers.world" "${CMAKE_CURRENT_BINARY_DIR}/combined-scaled.world" 150)
    add_test(NAME dimension_scale_down COMMAND worldpainter_checks --scale
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trees-1.21.11.world" "${CMAKE_CURRENT_BINARY_DIR}/trees-scaled.world" 33)
    # Change height to new build limits (WorldUtils.resizeWorld, ChangeHeightDialog.changePlatform): the native result
    # matches Java's resized project column by column, and the exports at those limits match Java's regions.
    foreach(case "tall;-128;512;100;0;-" "tallx;-256;1024;150;40;-" "short;0;256;50;-20;org.pepsoft.anvil.1.18" "legacy;0;256;100;0;org.pepsoft.anvil")
        list(GET case 0 name)
        list(GET case 1 low)
        list(GET case 2 high)
        list(GET case 3 percent)
        list(GET case 4 shift)
        list(GET case 5 platform)
        add_test(NAME change_limits_${name} COMMAND worldpainter_checks --change-limits "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-base.world"
            "${CMAKE_CURRENT_BINARY_DIR}/limits-${name}-native.world" ${low} ${high} ${percent} ${shift} 1 ${platform}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-${name}.world")
    endforeach()
    add_test(NAME limits_export_tall COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-tall.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/limits-tall"
        f4ff1d5e4768f141b3d7bd7bdb60115df7139813977602edfa25f43098fb2fd7)
    add_test(NAME limits_export_tallx COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-tallx.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/limits-tallx"
        88dd47910ac24f2fbf8f4d468f34aee8aa57960a70e76387bb7a5771601ca50e)
    add_test(NAME limits_level_datapack COMMAND worldpainter_checks --limits-level
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-tallx.world" "${CMAKE_CURRENT_BINARY_DIR}/limits-tallx-level"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-tallx-level.nbt" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-tallx-overworld.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-tallx-pack.mcmeta")
    add_test(NAME limits_export_short COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-short.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/limits-short"
        2abe430443084987fb813aca0ed046bd608c125f7e474c75fe8ba57b993ccf98)
    # limits-117 (0 to 512) and limits-mcregion (0 to 256) are limits-base retargeted with Java's WorldUtils.resizeWorld
    # (BuildLimitsReference.java resize ... org.pepsoft.anvil.1.17 / org.pepsoft.mcregion). The 1.17 region matches Java's
    # byte for byte; McRegion chunks match Java's except LastUpdate (Java's wall clock), so that test keeps the native digest.
    add_test(NAME limits_export_117 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-117.world" 117 "${CMAKE_CURRENT_BINARY_DIR}/limits-117"
        83500a700ebd47132425adb5cd4207ea6212de6a634608be8c2268cbff41a76c)
    add_test(NAME limits_export_mcregion COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-mcregion.world" region "${CMAKE_CURRENT_BINARY_DIR}/limits-mcregion"
        9f7b1456e5f7aebde41630ac2c8f3125652cde03cfa212d691fcee411964f9e2)
    add_test(NAME limits_level_117 COMMAND worldpainter_checks --limits-level
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-117.world" "${CMAKE_CURRENT_BINARY_DIR}/limits-117-level"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-117-level.nbt" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-117-overworld.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-117-pack.mcmeta" 117)
    add_test(NAME limits_level_mcregion COMMAND worldpainter_checks --limits-level
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-mcregion.world" "${CMAKE_CURRENT_BINARY_DIR}/limits-mcregion-level"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-mcregion-level.nbt" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-mcregion-maxheight.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-mcregion-height.txt" region)
    add_test(NAME change_height COMMAND worldpainter_checks --change-height
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trees-1.12.world" "${CMAKE_CURRENT_BINARY_DIR}/trees-heights.world" 150 -20)
    add_test(NAME dimension_transform COMMAND worldpainter_checks --transform
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trees-1.21.11.world" "${CMAKE_CURRENT_BINARY_DIR}/trees-rotated.world" 90 256 -128)
    add_test(NAME tree_settings COMMAND worldpainter_checks --tree-settings "${CMAKE_CURRENT_BINARY_DIR}/tree-settings")
    add_test(NAME surface_objects_1_21_11 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/surface-objects-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/surface-objects-1.21.11"
        01281f9900e6102f2876bf7c6d2fbca81cab49cb9a2d73eddd308a60676b94c4)
    add_test(NAME surface_objects_1_12 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/surface-objects-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/surface-objects-1.12"
        38d8e5a1312ade67fb937d4b1223837ed3936289ac1216be2d3967c9d77b12bd)
    add_test(NAME terrains_1_21_11 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/terrains-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/terrains-1.21.11"
        09c1cb999a1c14f6ea2f76c4c5233146222942e0f1fb598d4962361fc30bf4c2)
    add_test(NAME terrains_1_12 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/terrains-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/terrains-1.12"
        ab09ffed9eb8168eb951792cc3a6cf467616927b368191a06e03edebfdbc8c14)
    add_test(NAME terrains_1_17 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/terrains-1.17.world" 117 "${CMAKE_CURRENT_BINARY_DIR}/terrains-1.17"
        2a1ddb853e83c6becc8af478ff18521d3965239e5d452aad2fe0d345ae29d81d)
    add_test(NAME terrains_1_15 COMMAND worldpainter_checks --export-region
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/terrains-1.15.world" 115 "${CMAKE_CURRENT_BINARY_DIR}/terrains-1.15"
        ab8f7cb0e4ba4827113e02b1508aa30f8159bfcf192db29d14b4e76b136e8182)
    add_test(NAME terrains_roundtrip COMMAND worldpainter_checks --terrains-roundtrip
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/terrains-1.21.11.world" 66)
    add_test(NAME tunnels_export_1_21_11 COMMAND worldpainter_checks --tunnels-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-1.21.11"
        e71f629a501dfb3ce1f8a0adb3f53d2d3daace5b9d8d7fd4ab568f5852dc9600)
    add_test(NAME tunnels_objects_export_1_21_11 COMMAND worldpainter_checks --tunnels-objects-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-objects-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-objects-1.21.11"
        30d731112bf1fcd4aabbef8472f3d96a72537692db84ed2db309c54702f49206)
    add_test(NAME tunnels_objects_export_1_12 COMMAND worldpainter_checks --tunnels-objects-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-objects-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-objects-1.12"
        b554e5e6707b662cc84e12dc0ffbb58f6e603e9d06eaa03b0b82d5c5104bd36e)
    add_test(NAME tunnels_roof_export_1_21_11 COMMAND worldpainter_checks --tunnels-objects-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-roof-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-roof-1.21.11"
        eb4fa9be5009d31fb2367af27f88fea4e55c085294f89b49dc0b8aa585465140)
    add_test(NAME tunnels_roof_export_1_12 COMMAND worldpainter_checks --tunnels-objects-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-roof-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-roof-1.12"
        716e31fa0e0936f3b2c58a411fa8e5bcea70732fe54f4b8dd5954c364cb3d7c4)
    add_test(NAME tunnels_floating_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-floating-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-floating-1.21.11"
        07ef632ea80070e85a7e937d59f2823a17a3c646f1daafdbc92fa2b944b99a4d)
    add_test(NAME tunnels_floating_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-floating-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-floating-1.12"
        71080cef1f246499099e3480cf8108a1e70b4f1458dbdd50747f640d7b2c4ca1)
    add_test(NAME tunnels_cavefloor_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-cavefloor-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-cavefloor-1.21.11"
        bd5715a7e710a3e89d01682403f6637b1f053d9efcbd2920ae63cb4fa6ea0005)
    add_test(NAME tunnels_cavefloor_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-cavefloor-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-cavefloor-1.12"
        9bb5cb310e0d52d2f0d8841056dafb6fc9f843c1cd7120d5d33a03ceab044cb6)
    add_test(NAME floating_layers_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-layers-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/floating-layers-1.21.11"
        6d6e1a9f0af2011e62bb504b3d1f4d212b30d44c6f29a91e8dd493956d1103aa)
    add_test(NAME floating_layers_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-layers-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/floating-layers-1.12"
        e0f1a526fca032b628362a853e4d07fd69c7525fd614e7597a05912c4bbaba71)
    add_test(NAME cavefloor_layers_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cavefloor-layers-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/cavefloor-layers-1.21.11"
        dbefdf2b1b16d2846a35ab00c3fb9061157653399c0488924d6d24b78fbae551)
    add_test(NAME cavefloor_layers_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cavefloor-layers-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/cavefloor-layers-1.12"
        0a56632c3998769c8c7226186576fe5c7dc0e3b1502a0d27eef160699ce9366c)
    add_test(NAME floating_biomes_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-biomes-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/floating-biomes-1.21.11"
        49f9895a47207c72d034e060fce1078a5bb09d72bf8bd399b153bf22a1afcb09)
    add_test(NAME floating_biomes_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-biomes-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/floating-biomes-1.12"
        503c215e4a4fc6c08863f1d665d13396585a2b200775f11a36f637284f21e907)
    add_test(NAME floating_beyond_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-beyond-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/floating-beyond-1.21.11"
        a8197fa215ac8268e28c6bb0ac2c28b93423cb12a920ad98f4b70300cfc9f686)
    add_test(NAME floating_beyond_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-beyond-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/floating-beyond-1.12"
        3f7ecdab0a7713ee9ca5a6e1e49cd27f1dc64d02580a2f2721c84b8a4887e81f)
    add_test(NAME floating_cover_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-cover-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/floating-cover-1.21.11"
        4a8afdcedb099bf4d20a68dfe47691afd2fcbaec28ddbf077d82fe0174e01dc7)
    add_test(NAME floating_cover_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/floating-cover-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/floating-cover-1.12"
        27217801251a2334b139b22f572a4828f1d4e3431bf8dd403f48cacaf9240fb7)
    add_test(NAME cavefloor_cover_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cavefloor-cover-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/cavefloor-cover-1.21.11"
        190b617fcb36ef77c14ca89627d8c4d6234b8dc06363d059d9ced465069d4369)
    add_test(NAME cavefloor_cover_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cavefloor-cover-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/cavefloor-cover-1.12"
        faec54394fd1f51fb07cdef8f25f1ccf755e74ca2ea473dc927ad4e9292fdfa6)
    add_test(NAME ceiling_floors_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-floors-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-floors-1.21.11"
        37dd69fefa808187bcdd65791a105c18762472fb472bd20423583dd87ecbfa25)
    add_test(NAME ceiling_floors_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-floors-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-floors-1.12"
        1e31516de36660ed053b88e365be1b7751abe5c8f49850304fec99af54cca1cd)
    add_test(NAME ceiling_biomes_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-biomes-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-biomes-1.21.11"
        37dd69fefa808187bcdd65791a105c18762472fb472bd20423583dd87ecbfa25)
    add_test(NAME ceiling_biomes_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-biomes-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-biomes-1.12"
        1e31516de36660ed053b88e365be1b7751abe5c8f49850304fec99af54cca1cd)
    add_test(NAME ceiling_caves_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-caves-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-caves-1.21.11"
        12da440e9dee56a154caeb341e2afc38d81fc26bb3f82008973c60075eb121d1)
    add_test(NAME ceiling_caves_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-caves-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-caves-1.12"
        70010a0d4e920980d962f39cfaa156410c861a789f6ca14c95151fc8e2147ae1)
    add_test(NAME ceiling_features_export_1_21_11 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-features-12111.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-features-1.21.11"
        87b222f3edd2182584153a8a0326717b18b8c10db827f393084b9d9fc6db380a)
    add_test(NAME ceiling_features_export_1_12 COMMAND worldpainter_checks --tunnels-floating-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ceiling-features-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/ceiling-features-1.12"
        518ba746a71388f4d61fb78213971e82ad3dce2080344b24640c447fb2ee52a9)
    add_test(NAME tunnels_export_1_12 COMMAND worldpainter_checks --tunnels-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/tunnels-112.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/tunnels-1.12"
        1028547212c972aaf7a6e5750b981f9f378ca131bf0760cbc566c32539b20cc7)
    add_test(NAME plants_export_1_21_11 COMMAND worldpainter_checks --plants-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-1.21.11.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/plants-1.21.11"
        f55880d6283dc283bf4147bfcdf30ffc609d4d517f6454e7e3c2ff2cc7979c77)
    add_test(NAME plants_export_1_12 COMMAND worldpainter_checks --plants-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-1.12.world" 112 "${CMAKE_CURRENT_BINARY_DIR}/plants-1.12"
        251ad817813853c6f2f8a07a9fb58cce7e74fcd703d2dae6a125513f0e4fc974)
    add_test(NAME plants_export_native_edit COMMAND worldpainter_checks --plants-export
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-native-edit.world" 12111 "${CMAKE_CURRENT_BINARY_DIR}/plants-native-edit"
        3732079a9c4c879b38b02be9f4dbcd03c72c24caac40ce820da01459d6791ed5)
    add_test(NAME plants_preset_meadow COMMAND worldpainter_checks --plants-preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-1.21.11.world" "Reference plants meadow"
        "${CMAKE_CURRENT_BINARY_DIR}/plants-meadow.layer" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-meadow.layer")
    add_test(NAME plants_preset_anywhere COMMAND worldpainter_checks --plants-preset
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-1.21.11.world" "Reference plants anywhere"
        "${CMAKE_CURRENT_BINARY_DIR}/plants-anywhere.layer" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/plants-anywhere.layer")
    add_test(NAME merge_115_default COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-115-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-115" "${CMAKE_CURRENT_BINARY_DIR}/merge_115_default" default 4693858a8fd6285351eaff37076dcb54334430968e80004b154ec64bcd189f5a
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-level-115.nbt")
    add_test(NAME merge_115_default_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-115-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-115" "${CMAKE_CURRENT_BINARY_DIR}/merge_115_default_lit" default-lit f3b12a7c061dba3e441dc795465dddf08d3f5d9890272f9b81e4c6bca2e77346)
    add_test(NAME merge_115_replace COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-115-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-115" "${CMAKE_CURRENT_BINARY_DIR}/merge_115_replace" replace 8e116f7cb232ffd8e68324b20da5d55d0ddc45d3bfbb8413d85f1470a0304027)
    add_test(NAME merge_117_default COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-117-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-117" "${CMAKE_CURRENT_BINARY_DIR}/merge_117_default" default c25ef6b918a5653ee1c37b09a56dffe6d09b74c809dd3fcf5f00d56ef44c3a10
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-level-117.nbt")
    add_test(NAME merge_117_clear COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-117-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-117" "${CMAKE_CURRENT_BINARY_DIR}/merge_117_clear" clear ac24dbd25f46e0144da3a92bf570634908d1e5e2dd21c4c017108199b2840bf4)
    add_test(NAME merge_117_clear_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-117-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-117" "${CMAKE_CURRENT_BINARY_DIR}/merge_117_clear_lit" clear-lit e91099e85c8534027e240e8889796655afbde10bde9a61768aa9fc3e063eaa82)
    add_test(NAME merge_112_default COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-112-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-112" "${CMAKE_CURRENT_BINARY_DIR}/merge_112_default" default b8e4d8a1e105cce44a34de43234ed6d472af27f67a116ca07dae0d5487949ed9
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-level-112.nbt")
    add_test(NAME merge_112_default_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-112-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-112" "${CMAKE_CURRENT_BINARY_DIR}/merge_112_default_lit" default-lit ce7036d489b65c0894ecf51d987fa774d64066f8bfc40c95eae43790ce273dc3)
    add_test(NAME merge_112_replace COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-112-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-112" "${CMAKE_CURRENT_BINARY_DIR}/merge_112_replace" replace e3d1fedd7f45e05e8144b6f839136e3bc3b0e2e0c8f94172b7b4b81cf92eaec2)
    add_test(NAME merge_112_trees_default COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-112-trees-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-112-trees" "${CMAKE_CURRENT_BINARY_DIR}/merge_112_trees_default" default 9b2364778f63f1a3fbd9b8e2d03d278614ad72801efb77ad3ea3b6f6f4029f50)
    add_test(NAME merge_112_trees_default_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-112-trees-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-112-trees" "${CMAKE_CURRENT_BINARY_DIR}/merge_112_trees_default_lit" default-lit 2c406ef05aa2d130154c83083f56495ff6c22716f0b30a1d777f24dac3126da7)
    add_test(NAME merge_beta_blocks COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-beta-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-beta" "${CMAKE_CURRENT_BINARY_DIR}/merge_beta_blocks" blocks e7968763686b7a83207ebd343b4b05390617ef6e40ed6249244c2836ddd1e2ab
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-level-beta.nbt")
    add_test(NAME merge_beta_blocks_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-beta-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-beta" "${CMAKE_CURRENT_BINARY_DIR}/merge_beta_blocks_lit" blocks-lit 0c517962345b22889417f09a60de746c52aa990803cf787ab31b72821de4649b)
    add_test(NAME merge_beta_replace COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-beta-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-beta" "${CMAKE_CURRENT_BINARY_DIR}/merge_beta_replace" replace 784632284c592bd2b200030d7965b306eaefe990aa8bfcf108a8779d462880b6)
    add_test(NAME merge_default COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing" "${CMAKE_CURRENT_BINARY_DIR}/merge-default" default 4decf610d37ada29a430a81d64cc788df8fa13b2a39e36b6d95e58ac8bbeae8d
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-level-12111.nbt")
    add_test(NAME merge_replace COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing" "${CMAKE_CURRENT_BINARY_DIR}/merge-replace" replace 53a01ce7e323ec8eada4bbf78615002f80cd2d5b7fb1554fac02b1a0b39af391)
    add_test(NAME merge_clear COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing" "${CMAKE_CURRENT_BINARY_DIR}/merge-clear" clear d1d2337673c53529187cb769601e5fd94610187bd77db22f3b035075b73ae70c)
    add_test(NAME merge_default_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing" "${CMAKE_CURRENT_BINARY_DIR}/merge-default-lit" default-lit c5d721c3866395aa068d94db8c059c696754b7a6840b0b7f297de17d6a0614e0)
    add_test(NAME merge_clear_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing" "${CMAKE_CURRENT_BINARY_DIR}/merge-clear-lit" clear-lit 3b28f2e289acf69dc681cb017dacef31dc2ce957a409f2f5908ac33efda06fb6)
    add_test(NAME merge_two_regions COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-two-regions" default 982e4d5ba43371588d9fcd92edb028aee14af606175aa31543ef137cadbbcbe0)
    add_test(NAME merge_two_regions_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-two-regions-lit" default-lit c561b356fb0e3472b9983e9c0608141d9e0c3e146eb4a76dd949d69ce0a1331d)
    # The bench map retargeted to Beta (BuildLimitsReference.java resize ... 0 128 100 0 1 org.pepsoft.mcregion), merged across
    # two McRegion regions; compares every chunk's NBT with LastUpdate zeroed against Java's merge.
    add_test(NAME merge_two_regions_beta COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-edited-beta.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-beta.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-two-regions-beta" blocks b8a57f9fa77b8b4e693fe14fe7f4fec20733deb98b28fb3fb4aa81b467ac4fe8)
    add_test(NAME merge_two_regions_beta_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-edited-beta.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-beta.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-two-regions-beta-lit" blocks-lit 420b7e181a5ff3802914bbc149b8e2490ae13dac9831da4e6f81e13d4791ad09)
    # The bench map retargeted to Minecraft 1.2 - 1.12 (BuildLimitsReference.java resize ... org.pepsoft.anvil): objects
    # crossing a region border are fixed up with Java1_2PostProcessor, like WPObjectFixup on that platform.
    add_test(NAME merge_two_regions_112 COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-edited-112.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-112.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-two-regions-112" default cd92e51e146845c6d0f10feb4006e1077483f1b0bf4b8692d4b5a456ea3cbc7c)
    add_test(NAME merge_two_regions_112_lit COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-edited-112.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-wide-112.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-two-regions-112-lit" default-lit e185591d3b0f3205cd271e81bac3ca594a660a2c6eb6ea90ca8b60aa6c2a23c3)
    # MCNamedBlocksChunk.normalise: the existing save has a chest and a sign block entity on a stone block (injected with
    # MergeReference.java inject-block-entities); the merge drops both, like Java.
    add_test(NAME merge_block_entities COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-block-entities" "${CMAKE_CURRENT_BINARY_DIR}/merge-block-entities" default 4decf610d37ada29a430a81d64cc788df8fa13b2a39e36b6d95e58ac8bbeae8d)
    # A Beta save with a Trap (dispenser) tile entity on stone and an unknown Foo at the same position
    # (MergeReference.java inject-block-entities ... Trap Foo): like MCNumberedBlocksChunk.normalise, the merge drops the
    # Trap by its legacy block IDs and keeps the unknown id.
    add_test(NAME merge_beta_block_entities COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-beta-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing-beta-block-entities" "${CMAKE_CURRENT_BINARY_DIR}/merge-beta-block-entities" blocks 39dae441bf2c120f4182b65b2a8321e2cec985a2a43e8cbce1875396bec3b810)
    # TerrainReference.java's Master fixture (a detail tile over a 16x Master tile, 16 regions), edited with
    # MergeReference.java edit-master and merged into its own export: only the region with detail tiles is merged, the
    # Master filling it in, and all 16 region files match Java's merge byte for byte.
    add_test(NAME merge_master COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-master-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-master.world" "${CMAKE_CURRENT_BINARY_DIR}/merge-master" default 07bb5405ab4b9acba91140b67333d9c0343efa21f45c770c515ccfc9e16ad452)
    add_test(NAME merge_underground COMMAND worldpainter_checks --merge "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-edited.world"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/merge-existing" "${CMAKE_CURRENT_BINARY_DIR}/merge-underground" underground 46e179233244fe8a7625460cf25627d93843f686c999d329e57b3e1851b767df)
    add_test(NAME factory_resize_maps COMMAND worldpainter_checks --edit-java-tiles
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-source.world" "${CMAKE_CURRENT_BINARY_DIR}/factory-maps-native.world"
        expand-noise "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-java.world")
    add_test(NAME factory_resize_maps_columns COMMAND worldpainter_checks --factory-resize-parity
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-source.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-java.world")
    add_test(NAME factory_resize_fancy COMMAND worldpainter_checks --factory-resize-parity
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-fancy-source.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-fancy-java.world")
    add_test(NAME factory_scale_150 COMMAND worldpainter_checks --factory-transform-parity
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-source.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-scaled-150-java.world" scale 150)
    add_test(NAME factory_scale_33 COMMAND worldpainter_checks --factory-transform-parity
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-source.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-scaled-33-java.world" scale 33)
    add_test(NAME factory_rotate_270 COMMAND worldpainter_checks --factory-transform-parity
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-source.world" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/factory-maps-rotated-270-java.world" transform 270 0 0)
    add_test(NAME worldpainter_core COMMAND worldpainter_checks "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/upstream")
endif()
