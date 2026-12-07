#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <cstdio>

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("CrossPlatformZombies");
    QGuiApplication::setOrganizationName("CrossPlatformZombies");

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Zombies", "Main");

    // --screenshot FILE: grab the window after it has rendered for a moment, save it and quit
    // (automated visual checks; no OS screenshot tool needed).
    const QStringList args = app.arguments();
    const qsizetype shot = args.indexOf("--screenshot");
    if (shot >= 0 && shot + 1 < args.size() && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        const QString path = args[shot + 1];
        QTimer::singleShot(2000, &app, [window, path] {
            const bool ok = window && window->grabWindow().save(path);
            std::fprintf(stderr, ok ? "Saved %s\n" : "Could not save %s\n", qPrintable(path));
            QCoreApplication::exit(ok ? 0 : 1);
        });
    }
    return app.exec();
}
