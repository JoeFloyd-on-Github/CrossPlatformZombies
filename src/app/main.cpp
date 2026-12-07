#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <cstdio>

#include "SimController.h"

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("CrossPlatformZombies");
    QGuiApplication::setOrganizationName("CrossPlatformZombies");

    QCommandLineParser cli;
    cli.setApplicationDescription("Zombie outbreak simulation over real GIS data");
    cli.addHelpOption();
    QCommandLineOption packOpt("pack", "Region pack to load (see zsim fetch).", "dir");
    QCommandLineOption humansOpt("humans", "Number of humans.", "n");
    QCommandLineOption zombiesOpt("zombies", "Number of zombies.", "n");
    QCommandLineOption runOpt("run", "Start running as soon as the world is loaded.");
    QCommandLineOption speedOpt("speed", "Simulated seconds per real second (0 = unlimited).", "x");
    QCommandLineOption cameraOpt("camera", "Initial camera: yaw,pitch,distance (degrees, degrees, metres).", "yaw,pitch,dist");
    QCommandLineOption shotOpt("screenshot", "Save the window to FILE after the world loads, then quit.", "file");
    QCommandLineOption shotDelayOpt("screenshot-delay", "Milliseconds to wait after loading before the screenshot (default 3000).", "ms", "3000");
    QCommandLineOption msaaOpt("msaa", "Multisample anti-aliasing samples (1 = off, default 4).", "n", "4");
    cli.addOptions({ msaaOpt, packOpt, humansOpt, zombiesOpt, runOpt, speedOpt, cameraOpt, shotOpt, shotDelayOpt });
    cli.process(app);

    SimController controller;
    QQmlApplicationEngine engine;
    engine.setInitialProperties({ { "sim", QVariant::fromValue(&controller) } });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Zombies", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (QObject* map = window->findChild<QObject*>("map")) map->setProperty("sampleCount", cli.value(msaaOpt).toInt());

    QObject::connect(&controller, &SimController::loadFailed, &app, [&](const QString& e) {
        std::fprintf(stderr, "Load failed: %s\n", qPrintable(e));
        if (cli.isSet(shotOpt)) QCoreApplication::exit(1);
    });
    QObject::connect(&controller, &SimController::loadedChanged, &app, [&] {
        if (cli.isSet(speedOpt)) controller.setSpeed(cli.value(speedOpt).toDouble());
        if (cli.isSet(cameraOpt)) {
            const QStringList c = cli.value(cameraOpt).split(',');
            if (QObject* map = window->findChild<QObject*>("map"))
                QMetaObject::invokeMethod(map, "setCamera", Q_ARG(double, c.value(0, "-1").toDouble()),
                                          Q_ARG(double, c.value(1, "-1").toDouble()), Q_ARG(double, c.value(2, "-1").toDouble()));
        }
        if (cli.isSet(runOpt)) controller.run();
        // --screenshot FILE: wait for the world (and a few frames of motion), save the window and quit.
        if (cli.isSet(shotOpt)) {
            const QString path = cli.value(shotOpt);
            QTimer::singleShot(cli.value(shotDelayOpt).toInt(), &app, [window, path] {
                const bool ok = window->grabWindow().save(path);
                std::fprintf(stderr, ok ? "Saved %s\n" : "Could not save %s\n", qPrintable(path));
                QCoreApplication::exit(ok ? 0 : 1);
            });
        }
    });

    if (cli.isSet(packOpt))
        controller.loadPack(cli.value(packOpt), cli.value(humansOpt).toInt(), cli.value(zombiesOpt).toInt());
    return app.exec();
}
