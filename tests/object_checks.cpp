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

// --export <project.world> <12111|112> <output> [Java region or SHA-256 digest]
int exportProject(const QStringList &arguments) {
    const auto imported = readLegacyWorld(arguments[2]);
    require(!imported.world.objectLayers.isEmpty(), "The fixture has Custom Objects layers");
    const auto edition = arguments[3] == "112" ? ExportSettings::Edition::Java112 : ExportSettings::Edition::Java12111;
    const ExportSettings options{.mode = ExportSettings::Mode::Survival, .allowCommands = false, .edition = edition,
        .layout = ExportSettings::Layout::WorldPainter, .subsurface = ExportSettings::Subsurface::Project,
        .scheduleFluids = true, .clockMillis = 1700000000000LL, .plantSeed = imported.world.seed};
    QDir(arguments[4]).removeRecursively();
    exportAnvil(imported.project(), arguments[4], options);
    const auto bytes = readFile(QDir(arguments[4]).filePath("region/r.0.0.mca"));
    const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    if (arguments.size() == 6) {
        if (QFile::exists(arguments[5])) {
            require(readFile(arguments[5]) == bytes, "The Custom Objects region differs from the Java reference");
        } else {
            require(digest == arguments[5].toLatin1(), "The Custom Objects region digest differs from the Java reference");
        }
    }
    std::cout << digest.constData() << '\n';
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

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    try {
        if ((arguments.size() == 5 || arguments.size() == 6) && arguments[1] == "--export") { return exportProject(arguments); }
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
