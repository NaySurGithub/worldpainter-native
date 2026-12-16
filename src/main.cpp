#include "editor.h"
#include "mcp_server.h"
#include "theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileOpenEvent>

namespace {

class Application : public QApplication {
public:
    using QApplication::QApplication;
    wp::Editor *editor = nullptr;
    QString pending;
protected:
    bool event(QEvent *event) override {
        if (event->type() == QEvent::FileOpen) {
            const auto path = static_cast<QFileOpenEvent *>(event)->file();
            if (editor) { editor->open(path); }
            else { pending = path; }
            return true;
        }
        return QApplication::event(event);
    }
};


} // namespace

int main(int argc, char **argv) {
    if (argc > 1 && QByteArrayView(argv[1]) == "--mcp") { return wp::runMcpServer(argc, argv); }
    Application app(argc, argv);
    app.setApplicationName("WorldPainter Native");
    app.setOrganizationName("WorldPainter Community");
    app.setApplicationVersion("0.1.0");
    wp::installTheme(app);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("project", "A Native or Java WorldPainter project to open.");
    parser.process(app);

    wp::Editor editor;
    app.editor = &editor;
    editor.show();
    const auto paths = parser.positionalArguments();
    const auto path = !paths.isEmpty() ? paths.front() : app.pending;
    if (!path.isEmpty()) { editor.open(path); }
    return app.exec();
}
