// Checks for the Custom Objects layer (WorldPainter's Bo2Layer): object files, Java projects, editing and export.
#include "anvil.h"
#include "custom_objects.h"
#include "java_project.h"
#include "legacy_world.h"
#include "nbt.h"
#include <set>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

using namespace wp;

namespace {

void require(bool condition, const char *message) {
    if (!condition) { throw std::runtime_error(message); }
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Could not read a test file");
    return file.readAll();
}

// Replaces the objects in a project's Custom Objects layers by the same objects loaded from their files.
Project withLoadedObjects(const LegacyImport &imported, const QString &directory) {
    auto project = imported.project();
    for (auto &layer : project.dimensions[Overworld].objectLayers) {
        for (auto &object : layer.objects) {
            for (const auto &suffix : customObjectFileSuffixes()) {
                const auto file = QDir(directory).filePath(object.name + "." + suffix);
                if (!QFile::exists(file)) { continue; }
                auto loaded = loadCustomObject(file);
                const auto attributes = object.attributes;
                object = loaded;
                object.attributes = attributes;
                object.attributes.file = loaded.attributes.file;
            }
        }
        layer.java.clear();
    }
    return project;
}

// --export <project.world> <12111|112> <output> [Java region or SHA-256 digest]
int exportProject(const QStringList &arguments) {
    const auto imported = readLegacyWorld(arguments[2]);
    require(!imported.world.objectLayers.isEmpty(), "The fixture has Custom Objects layers");
    const auto edition = arguments[3] == "112" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111;
    const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
        .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed,
        .objectSeed = 1700000000000LL, .entityUuidSeed = 1700000000000LL};
    QDir(arguments[4]).removeRecursively();
    exportAnvil(arguments.size() == 7 ? withLoadedObjects(imported, arguments[6]) : imported.project(), arguments[4], options);
    const auto bytes = readFile(QDir(arguments[4]).filePath("region/r.0.0.mca"));
    const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    if (arguments.size() >= 6) {
        if (QFile::exists(arguments[5])) {
            require(readFile(arguments[5]) == bytes, "The Custom Objects region differs from the Java reference");
        } else {
            require(digest == arguments[5].toLatin1(), "The Custom Objects region digest differs from the Java reference");
        }
    }
    std::cout << digest.constData() << '\n';
    // WP_ENTITIES_DIGEST: the SHA-256 digest of Java's entities region file (Minecraft 1.18 and later).
    if (const auto expected = qEnvironmentVariable("WP_ENTITIES_DIGEST"); !expected.isEmpty()) {
        const auto entities = readFile(QDir(arguments[4]).filePath("entities/r.0.0.mca"));
        const auto entityDigest = QCryptographicHash::hash(entities, QCryptographicHash::Sha256).toHex();
        require(entityDigest == expected.toLatin1(), "The entities region digest differs from the Java reference");
        std::cout << entityDigest.constData() << '\n';
    }
    return 0;
}

// --random-bo3 <project.world> <objects directory> <output>: bo3 RandomBlock lines. WorldPainter 2.27.1 cannot load
// them (Bo3BlockSpec hands Bo2BlockSpec a null material), so this checks the native behaviour on its own: the draws
// follow Bo3BlockSpec.getMaterial, the same seed gives the same world, and every alternative's chest is placed.
int randomBo3(const QStringList &arguments) {
    const auto altar = loadCustomObject(QDir(arguments[3]).filePath("altar.bo3"));
    require(altar.randomBlocks.size() == 6 && altar.blockEntities.size() == 1, "altar.bo3 has six random blocks and one chest");
    const auto placed = placeObject(altar);
    // RandomBlock(-1,1,-1,WOOL:14,40,WOOL:11,40,WOOL:4,100) sits at x 0, height 1, z 0 of the object.
    const auto value = placed.blockAt(0, 0, 1);
    require(value >= CustomObject::RandomBlock, "The random block keeps its alternatives");
    seedBo3Random(1);
    std::map<QString, int> counts;
    for (int i = 0; i < 100000; ++i) {
        const auto &m = placed.palette[placed.material(value)];
        counts[m.id + ':' + QString::number(m.blockData)] += 1;
    }
    const auto share = [&](const char *key) { return counts[QString::fromLatin1(key)] / 1000.0; };
    // 40 %, then 40 % of the remaining 60 %, then the rest.
    require(std::abs(share("minecraft:red_wool:14") - 40) < 1 && std::abs(share("minecraft:blue_wool:11") - 24) < 1 &&
            std::abs(share("minecraft:yellow_wool:4") - 36) < 1, "RandomBlock picks alternatives in order by their chances");
    auto imported = readLegacyWorld(arguments[2]);
    auto project = imported.project();
    for (auto &layer : project.dimensions[Overworld].objectLayers) {
        layer.objects = {altar};
        layer.java.clear();
    }
    const auto run = [&](qint64 seed, const QString &name) {
        const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false,
            .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
            .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed, .objectSeed = seed};
        const auto folder = QDir(arguments[4]).filePath(name);
        QDir(folder).removeRecursively();
        exportAnvil(project, folder, options);
        return readFile(QDir(folder).filePath("region/r.0.0.mca"));
    };
    QDir().mkpath(arguments[4]);
    const auto first = run(7, "a"), again = run(7, "b"), other = run(8, "c");
    require(first == again && first != other, "The object seed decides the random blocks");
    std::cout << "random bo3 blocks ok\n";
    return 0;
}

void printGraph(const java::Object *object, int depth, std::set<const java::Object *> &seen, int maxDepth) {
    const std::string indent(depth * 2, ' ');
    if (!object) { std::cout << indent << "null\n"; return; }
    const char *kinds[] = {"Descriptor", "Instance", "Array", "String", "Enum", "Class"};
    std::cout << indent << kinds[int(object->kind)];
    if (object->descriptor) { std::cout << " " << object->descriptor->text.toStdString(); }
    if (object->kind == java::Object::Kind::String || object->kind == java::Object::Kind::Enum) { std::cout << " \"" << object->text.toStdString() << "\""; }
    if (object->kind == java::Object::Kind::Array) { std::cout << " len(children)=" << object->children.size() << " bytes=" << object->primitiveArray().size(); }
    if (seen.count(object)) { std::cout << " (seen)\n"; return; }
    seen.insert(object);
    std::cout << '\n';
    if (depth >= maxDepth) { return; }
    for (const auto &[name, value] : object->scalars) { std::cout << indent << "  ." << name.toStdString() << " = " << value << '\n'; }
    for (const auto &[field, value] : object->shadowScalars) { std::cout << indent << "  ^" << field->name.toStdString() << " = " << value << '\n'; }
    for (const auto &[name, value] : object->fields) { std::cout << indent << "  ." << name.toStdString() << ":\n"; printGraph(value, depth + 2, seen, maxDepth); }
    int i = 0;
    for (const auto *child : object->children) {
        if (i++ > 12) { std::cout << indent << "  ...\n"; break; }
        printGraph(child, depth + 1, seen, maxDepth);
    }
    int j = 0;
    for (const auto &annotation : object->annotations) {
        if (j++ > 6) { break; }
        if (annotation.object) { std::cout << indent << "  @\n"; printGraph(annotation.object, depth + 2, seen, maxDepth); }
        else { std::cout << indent << "  @block " << annotation.block.size() << "\n"; }
    }
}

// --edit <project.world> <directory>: paint, undo and save a Custom Objects layer, then export the edited project.
int editProject(const QStringList &arguments) {
    const auto imported = readLegacyWorld(arguments[2]);
    const QString forest = "Reference objects forest";
    require(imported.world.objectLayers.contains(forest), "The fixture has the forest layer");
    QDir directory(arguments[3]);
    require(directory.mkpath("."), "Could not create the output directory");
    Document document;
    document.replace(imported.project());
    const auto intensity = [&](QPoint point) { return int(document.world().nibbleIntensity(forest, point)); };
    const QPoint added(88, 40), erased(30, 30);
    require(intensity(added) == 0 && intensity(erased) > 0, "The fixture paint is where the test expects it");
    Brush brush{.tool = Tool::Layer, .shape = BrushShape::Square, .radius = 3, .strength = 100, .undergroundPockets = forest};
    document.applyBrush(brush, added);
    require(intensity(added) == 15, "The layer brush paints a Custom Objects layer");
    document.applyBrush(brush, erased, true);
    require(intensity(erased) == 0, "The layer brush erases a Custom Objects layer");
    const auto painted = document.world().objectLayers;
    document.history().undo();
    document.history().undo();
    require(document.world().objectLayers == imported.world.objectLayers, "Undo restores the Custom Objects paint");
    document.history().redo();
    document.history().redo();
    require(document.world().objectLayers == painted, "Redo repaints the Custom Objects layer");
    Brush filtered{.tool = Tool::Paint, .shape = BrushShape::Square, .radius = 2, .strength = 100, .terrain = Terrain::Sand,
                   .onlyOn = CustomLayerTarget{CustomLayerTarget::Type::Objects, forest}};
    document.applyBrush(filtered, {40, 40});
    require(document.world().at({40, 40}).terrain == Terrain::Sand && document.world().at({70, 40}).terrain != Terrain::Sand,
            "Brushes filter by Custom Objects paint");
    document.history().undo();
    const auto project = document.project();
    const auto workspace = directory.filePath("edited.wpnative");
    writeWorkspace(project, workspace);
    require(readWorkspace(workspace).dimensions.constFind(Overworld)->objectLayers == painted, "Native projects keep Custom Objects layers");
    const auto copy = directory.filePath("edited.world");
    writeLegacyCopy(imported.sourceBytes, project, copy);
    require(readLegacyWorld(copy).world.objectLayers == painted, "Java copies keep Custom Objects paint");
    const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = ExportSettings::Edition::Java12111,
        .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed};
    const auto output = directory.filePath("native-export");
    QDir(output).removeRecursively();
    exportAnvil(project, output, options);
    const auto bytes = readFile(QDir(output).filePath("region/r.0.0.mca"));
    std::cout << QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().constData() << '\n';
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    try {
        if (arguments.size() >= 5 && arguments.size() <= 7 && arguments[1] == "--export") { return exportProject(arguments); }
        if (arguments.size() == 4 && arguments[1] == "--edit") { return editProject(arguments); }
        if (arguments.size() == 5 && arguments[1] == "--edit-definitions") {
            // --edit-definitions <project.world> <objects directory> <output directory>: changes a layer read from Java (its
            // settings and an object's attributes), adds a layer made from a bo2 file and paints it, saves a Java copy
            // and exports it. Java's export of the copy must give the same digest.
            const auto imported = readLegacyWorld(arguments[2]);
            QDir directory(arguments[4]);
            require(directory.mkpath("."), "Could not create the output directory");
            Document document;
            document.replace(imported.project());
            auto world = document.world();
            require(!world.objectLayers.isEmpty(), "The fixture has Custom Objects layers");
            auto &changed = world.objectLayers.first();
            changed.density = changed.density * 2;
            changed.name += " (edited)";
            changed.objects.first().attributes.frequency = 50;
            changed.objects.first().attributes.randomRotation = !changed.objects.first().attributes.randomRotation;
            changed.java.clear();
            CustomObjectLayer added{.name = "Native floaters", .description = "Made in C++", .color = 0xff3366cc};
            added.objects.push_back(loadCustomObject(QDir(arguments[3]).filePath("floater.bo2")));
            added.density = 30;
            added.gridX = added.gridY = 8;
            world.objectLayers.insert("native-floaters", added);
            for (int z = 70; z < 110; ++z) {
                for (int x = 70; x < 110; ++x) { world.setNibbleIntensity("native-floaters", {x, z}, 12); }
            }
            auto project = imported.project();
            project.dimensions[Overworld] = world;
            const auto copy = directory.filePath("edited.world");
            writeLegacyCopy(imported.sourceBytes, project, copy);
            const auto reread = readLegacyWorld(copy);
            const auto definitions = [](QMap<QString, CustomObjectLayer> layers) {
                for (auto &layer : layers) {
                    layer.java.clear();
                    for (auto &object : layer.objects) { object.java.clear(); object.source.clear(); }
                }
                return layers;
            };
            {
                auto a = definitions(reread.world.objectLayers), b = definitions(world.objectLayers);
                // The layer made natively comes back in Java's form: compare what defines its objects.
                auto &fromJava = a["native-floaters"], &native = b["native-floaters"];
                require(fromJava.objects.size() == 1 && fromJava.objects[0].attributes == native.objects[0].attributes &&
                        fromJava.objects[0].name == native.objects[0].name && fromJava.objects[0].size == native.objects[0].size &&
                        fromJava.painted == native.painted && fromJava.density == native.density && fromJava.gridX == native.gridX,
                        "The Java copy keeps the added layer");
                fromJava = native;
                require(a == b, "The Java copy keeps the changed layers and paint");
            }
            const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = ExportSettings::Edition::Java12111,
                .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
                .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed,
                .objectSeed = 1700000000000LL, .entityUuidSeed = 1700000000000LL};
            const auto output = directory.filePath("native-export");
            QDir(output).removeRecursively();
            exportAnvil(reread.project(), output, options);
            std::cout << QCryptographicHash::hash(readFile(QDir(output).filePath("region/r.0.0.mca")), QCryptographicHash::Sha256).toHex().constData() << '\n';
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--new-project") {
            // --new-project <project.world> <output.world>: a new Java project keeps the Custom Objects layers read from Java.
            const auto imported = readLegacyWorld(arguments[2]);
            require(!imported.world.objectLayers.isEmpty(), "The fixture has Custom Objects layers");
            writeJavaProject(imported.project(), arguments[3], 1700000000000LL);
            const auto reread = readLegacyWorld(arguments[3]);
            const auto definitions = [](QMap<QString, CustomObjectLayer> layers) {
                for (auto &layer : layers) {
                    layer.java.clear();
                    for (auto &object : layer.objects) { object.java.clear(); }
                }
                return layers;
            };
            require(definitions(reread.world.objectLayers) == definitions(imported.world.objectLayers),
                    "The new Java project keeps the Custom Objects layers and their paint");
            std::cout << imported.world.objectLayers.size() << " layers kept\n";
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--random-bo3") { return randomBo3(arguments); }
        if (arguments.size() == 4 && arguments[1] == "--files") {
            // --files <project.world> <directory>: object files load like the objects Java stored in the project.
            const auto imported = readLegacyWorld(arguments[2]);
            int checked = 0;
            for (const auto &layer : imported.world.objectLayers) {
                for (const auto &stored : layer.objects) {
                    QString file;
                    for (const auto &suffix : customObjectFileSuffixes()) {
                        const auto candidate = QDir(arguments[3]).filePath(stored.name + "." + suffix);
                        if (QFile::exists(candidate)) { file = candidate; }
                    }
                    if (file.isEmpty()) { continue; }
                    auto loaded = loadCustomObject(file);
                    // The fixture turns random rotation on and clears the file attribute.
                    loaded.attributes.randomRotation = stored.attributes.randomRotation;
                    loaded.attributes.connectBlocks = stored.attributes.connectBlocks;
                    loaded.attributes.file = stored.attributes.file;
                    const auto describe = [](const CustomObject &object) {
                        QStringList blocks;
                        for (int x = 0; x < object.size.x; ++x) {
                            for (int y = 0; y < object.size.y; ++y) {
                                for (int z = 0; z < object.size.z; ++z) {
                                    const auto index = object.blockAt(x, y, z);
                                    if (index < 0) { continue; }
                                    const auto &m = object.palette[index];
                                    QStringList properties;
                                    for (auto it = m.properties.cbegin(); it != m.properties.cend(); ++it) { properties.append(it.key() + '=' + it.value()); }
                                    blocks.append(QStringLiteral("%1,%2,%3 %4[%5]").arg(x).arg(y).arg(z).arg(m.id, properties.join(',')));
                                }
                            }
                        }
                        return blocks;
                    };
                    if (loaded.size != stored.size || describe(loaded) != describe(stored) || !(loaded.offset() == stored.offset()) ||
                        loaded.blockEntities.size() != stored.blockEntities.size() || loaded.ignoreAir != stored.ignoreAir) {
                        std::cerr << "Object " << stored.name.toStdString() << " differs: offset " << loaded.offset().x << "," << loaded.offset().y << ","
                                  << loaded.offset().z << " vs " << stored.offset().x << "," << stored.offset().y << "," << stored.offset().z << '\n';
                        for (const auto &line : describe(loaded)) { if (!describe(stored).contains(line)) { std::cerr << "  native " << line.toStdString() << '\n'; } }
                        for (const auto &line : describe(stored)) { if (!describe(loaded).contains(line)) { std::cerr << "  java " << line.toStdString() << '\n'; } }
                        return 1;
                    }
                    ++checked;
                }
            }
            require(checked > 0, "No object files were checked");
            std::cout << checked << " objects match\n";
            return 0;
        }
        if (arguments.size() >= 5 && arguments[1] == "--native-file-preset") {
            // --native-file-preset <objects folder> <output.layer> <file>...: a layer of natively loaded object files,
            // written as a Java preset and read back.
            const QDir folder(arguments[2]);
            CustomObjectLayer layer{.name = "Native files", .description = "Made in C++", .color = 0xff663333};
            for (int i = 4; i < arguments.size(); ++i) { layer.objects.append(loadCustomObject(folder.filePath(arguments[i]))); }
            writeJavaObjectLayerPreset(layer, arguments[3]);
            // A new Java project with the layer painted (<output>.world) reads back with the same objects; Java can load
            // it too (ProjectReference.java check-objects).
            {
                auto world = generate("Native files", QRect(0, 0, 128, 128), 1, 62, Landscape::Flat);
                auto painted = layer;
                world.setObjectIntensity(painted, {20, 30}, 15);
                world.setObjectIntensity(painted, {90, 70}, 8);
                world.objectLayers.insert("native-files", painted);
                world.spawn = {64, 64};
                writeJavaProject(Project{{{Overworld, world}}}, arguments[3] + ".world", 1700000000000LL);
                const auto reread = readLegacyWorld(arguments[3] + ".world").world;
                require(reread.objectLayers.size() == 1 && reread.objectLayers.first().objects.size() == layer.objects.size() &&
                        reread.objectIntensity(reread.objectLayers.first(), {20, 30}) == 15,
                        "The new Java project keeps the natively loaded objects and their paint");
            }
            auto [id, preset] = readJavaLayerPreset(arguments[3]);
            const auto *objects = std::get_if<CustomObjectLayer>(&preset);
            require(objects && objects->objects.size() == layer.objects.size(), "The preset reads back as a Custom Objects layer");
            for (int i = 0; i < layer.objects.size(); ++i) {
                const auto &read = objects->objects[i], &written = layer.objects[i];
                require(read.name == written.name && read.size == written.size && read.attributes == written.attributes &&
                        read.blockEntities.size() == written.blockEntities.size() && read.entities.size() == written.entities.size(),
                        "The preset keeps each object's shape, attributes and entities");
                for (int x = 0; x < read.size.x; ++x) {
                    for (int y = 0; y < read.size.y; ++y) {
                        for (int z = 0; z < read.size.z; ++z) {
                            const auto a = read.blockAt(x, y, z), b = written.blockAt(x, y, z);
                            // Java resolves a deserialized material to its canonical legacy form, so compare block states.
                            require((a < 0) == (b < 0) && (a < 0 || (read.palette[read.firstChoice(a)].id == written.palette[written.firstChoice(b)].id &&
                                    read.palette[read.firstChoice(a)].properties == written.palette[written.firstChoice(b)].properties)),
                                    "The preset keeps each object's blocks");
                        }
                    }
                }
            }
            return 0;
        }
        if (arguments.size() == 4 && arguments[1] == "--native-preset") {
            // --native-preset <objects folder> <output.layer>: a layer made in the native editor from bo2 files.
            const QDir folder(arguments[2]);
            CustomObjectLayer layer{.name = "Native grove", .description = "Made in C++", .color = 0xff336633};
            layer.density = 7;
            layer.gridX = 3;
            layer.gridY = 2;
            layer.randomDisplacement = 1;
            auto candelabra = loadCustomObject(folder.filePath("candelabra.bo2"));
            candelabra.attributes.frequency = 40;
            candelabra.attributes.randomRotation = false;
            candelabra.attributes.leafDecay = CustomObjectAttributes::LeafDecayOff;
            candelabra.attributes.verticalOffset = 2;
            auto cedar = loadCustomObject(folder.filePath("cedar.bo2"));
            cedar.attributes.heightMode = CustomObjectAttributes::HeightFixed;
            cedar.attributes.replaceWithAir = legacyTerrainMaterial(81, 0);
            layer.objects = {candelabra, cedar};
            writeJavaObjectLayerPreset(layer, arguments[3]);
            auto [id, preset] = readJavaLayerPreset(arguments[3]);
            const auto *objects = std::get_if<CustomObjectLayer>(&preset);
            require(objects && objects->name == layer.name && objects->density == 7 && objects->gridX == 3 && objects->objects.size() == 2,
                    "The native preset reads back as a Custom Objects layer");
            for (int i = 0; i < 2; ++i) {
                const auto &read = objects->objects[i], &written = layer.objects[i];
                require(read.name == written.name && read.size == written.size && read.attributes == written.attributes,
                        "The native preset keeps each object's shape and attributes");
                for (int x = 0; x < read.size.x; ++x) {
                    for (int y = 0; y < read.size.y; ++y) {
                        for (int z = 0; z < read.size.z; ++z) {
                            const auto a = read.blockAt(x, y, z), b = written.blockAt(x, y, z);
                            require((a < 0) == (b < 0) && (a < 0 || read.palette[a].id == written.palette[b].id),
                                    "The native preset keeps each object's blocks");
                        }
                    }
                }
            }
            // A new Java project with the layer painted on it.
            if (arguments.size() == 4) {
                auto project = readLegacyWorld(folder.filePath("../objects-1.21.11.world")).project();
                auto &world = project.dimensions[Overworld];
                world.objectLayers.clear();
                auto painted = layer;
                world.setObjectIntensity(painted, {40, 50}, 12);
                world.setObjectIntensity(painted, {41, 50}, 5);
                world.objectLayers.insert("native-grove", painted);
                const auto path = QFileInfo(arguments[3]).dir().filePath("objects-native.world");
                writeJavaProject(project, path, 1700000000000LL);
                const auto reread = readLegacyWorld(path).world;
                const auto found = reread.objectLayers.constFind("native-grove");
                require(found != reread.objectLayers.cend() && reread.objectIntensity(*found, {40, 50}) == 12 &&
                        reread.objectIntensity(*found, {41, 50}) == 5 && found->objects.size() == 2,
                        "A new Java project keeps the native Custom Objects layer and its paint");
            }
            return 0;
        }
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--preset") {
            // --preset <project.world> <layer id> <output.layer> [Java preset]
            const auto imported = readLegacyWorld(arguments[2]);
            const auto layer = imported.world.objectLayers.value(arguments[3]);
            writeJavaObjectLayerPreset(layer, arguments[4]);
            if (arguments.size() == 6) { require(readFile(arguments[4]) == readFile(arguments[5]), "The preset differs from the Java reference"); }
            auto [id, preset] = readJavaLayerPreset(arguments[4]);
            const auto *objects = std::get_if<CustomObjectLayer>(&preset);
            auto expected = layer;
            expected.painted.clear();
            require(id == arguments[3] && objects && *objects == expected, "The preset reads back as the same Custom Objects layer");
            Document document;
            document.replace(imported.project());
            document.setObjectLayer(arguments[3], std::nullopt);
            require(!document.world().objectLayers.contains(arguments[3]), "Removing the layer works");
            document.importLayerPresets({{id, preset}});
            require(document.world().objectLayers.value(arguments[3]).objects == layer.objects, "Importing the preset restores the layer");
            return 0;
        }
        if (arguments.size() == 5 && arguments[1] == "--graph") {
            const auto stream = java::read(nbt::unzip(readFile(arguments[2]), 512 * 1024 * 1024));
            std::set<const java::Object *> seen;
            for (const auto &object : stream.objects) {
                if (object->kind == java::Object::Kind::Instance && object->is(arguments[3])) {
                    printGraph(object.get(), 0, seen, arguments[4].toInt());
                    break;
                }
            }
            return 0;
        }
        if (arguments.size() == 3 && arguments[1] == "--dump") {
            const auto imported = readLegacyWorld(arguments[2]);
            for (auto it = imported.world.objectLayers.cbegin(); it != imported.world.objectLayers.cend(); ++it) {
                std::cout << it.key().toStdString() << " name=" << it->name.toStdString() << " density=" << it->density << " grid=" << it->gridX << "x" << it->gridY
                          << " displacement=" << it->randomDisplacement << " palette=" << it->palette.toStdString() << " color=" << std::hex << it->color << std::dec << '\n';
                for (const auto &object : it->objects) {
                    const auto &a = object.attributes;
                    std::cout << "  " << object.name.toStdString() << " size=" << object.size.x << "," << object.size.y << "," << object.size.z
                              << " offset=" << object.offset().x << "," << object.offset().y << "," << object.offset().z << " freq=" << a.frequency
                              << " leaf=" << a.leafDecay << " rot=" << a.randomRotation << " rotOnly=" << a.randomRotationOnly << " mirOnly=" << a.randomMirroringOnly
                              << " coll=" << a.collisionMode << " under=" << a.undergroundMode << " height=" << a.heightMode << " vo=" << a.verticalOffset
                              << " yvar=" << a.yVariation << " water=" << a.spawnInWater << " found=" << a.needsFoundation << " ext=" << a.extendFoundation
                              << " connect=" << a.connectBlocks << " replace=" << (a.replaceWithAir ? a.replaceWithAir->id.toStdString() : "-") << " palette=";
                    for (const auto &m : object.palette) { std::cout << m.id.toStdString() << "(" << m.blockType << ":" << m.blockData << ") "; }
                    std::cout << '\n';
                }
            }
            return 0;
        }
        std::cerr << "Unknown arguments\n";
        return 2;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
