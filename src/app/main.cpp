#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "MapItem.h"
#include "Platform.h"
#include "PhotoRenderer.h"
#include "SimController.h"

namespace {

// The default avatar pack (data/avatars/avatars.bin) is relative to the checkout, not to wherever the app was started
// (a shortcut, or the full path to build-win/bin). If it isn't in the current folder, look beside the region pack
// (<data>/<pack>/../avatars) and up from the program's folder (build-win/bin, build/src/app). A path given with
// --avatars is used as it is.
QString FindAvatarPack(const QString& path, bool given, const QString& pack) {
    if (given || QFileInfo::exists(path)) return path;
    QStringList candidates;
    if (!pack.isEmpty()) candidates << QDir(pack).absoluteFilePath("../avatars/avatars.bin");
    QDir dir(QCoreApplication::applicationDirPath());
    for (int up = 0; up < 5; ++up) {
        candidates << dir.absoluteFilePath(path);
        if (!dir.cdUp()) break;
    }
    for (const QString& c : candidates)
        if (QFileInfo::exists(c)) return QDir::cleanPath(c);
    return path;
}

} // namespace

int main(int argc, char* argv[]) {
    gisdata::AttachParentConsole();   // Windows: show printed messages in the console it was started from
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("CrossPlatformZombies");
    QGuiApplication::setOrganizationName("CrossPlatformZombies");

    QCommandLineParser cli;
    cli.setApplicationDescription("Zombie outbreak simulation over real GIS data");
    cli.addHelpOption();
    QCommandLineOption packOpt("pack", "Region pack to load (see zsim fetch).", "dir");
    QCommandLineOption humansOpt("humans", "Number of humans, or 'census' for the census population.", "n");
    QCommandLineOption legacyOpt("legacy", "The MFC app's model: no census/jobs/POI/levels/NOAA data, flat terrain.");
    QCommandLineOption zombiesOpt("zombies", "Number of zombies.", "n");
    QCommandLineOption runOpt("run", "Start running as soon as the world is loaded.");
    QCommandLineOption speedOpt("speed", "Simulated seconds per real second (0 = unlimited).", "x");
    QCommandLineOption targetOpt("target", "Initial camera target in world metres: x,y.", "x,y");
    QCommandLineOption followOpt("follow", "Testing: once loaded, select the person (or zombie) nearest the view centre and follow them.", "human|zombie", "human");
    QCommandLineOption streetOpt("street", "Start in street view: eye height in metres, optionally ,lookPitch degrees (default 1.7,-3).", "metres[,pitch]", "1.7");
    QCommandLineOption cameraOpt("camera", "Initial camera: yaw,pitch,distance (degrees, degrees, metres).", "yaw,pitch,dist");
    QCommandLineOption shotOpt("screenshot", "Save the window to FILE after the world loads, then quit.", "file");
    QCommandLineOption shotDelayOpt("screenshot-delay", "Milliseconds to wait after loading before the screenshot (default 3000).", "ms", "3000");
    QCommandLineOption msaaOpt("msaa", "Multisample anti-aliasing samples (1 = off, default 4).", "n", "4");
    QCommandLineOption focusZombieOpt("focus-zombie", "Testing: before the screenshot, centre the view on the first zombie.");
    QCommandLineOption selectBuildingOpt("select-building", "Testing: before the screenshot, select the building nearest the view centre.");
    QCommandLineOption tuningOpt("tuning", "Testing: open the Tuning dialog for zombies or people.", "zombies|people");
    QCommandLineOption hourOpt("hour", "Testing: clock time to start a new world at (0-24; e.g. 21 to see night).", "h");
    QCommandLineOption selectOpt("select", "Testing: before the screenshot, select what is at the view centre.");
    QCommandLineOption lateOpt("late", "Start a late-stage world DAYS after the outbreak began (survivors in groups, decayed zombies, ruins).", "days");
    QCommandLineOption openOpt("open", "Open a saved simulation (.zsim).", "file");
    QCommandLineOption panelOpt("panel", "Testing: side panel tab to show (0 stats, 1 selection, 2 combat).", "n");
    QCommandLineOption saveToOpt("save-to", "Testing: save the simulation to FILE just before the screenshot.", "file");
    QCommandLineOption noSlowMoOpt("no-slowmo", "Don't slow down for combat in view.");
    QCommandLineOption avatarsOpt("avatars", "People's 3D bodies: avatar pack (zsim import-avatars; default data/avatars/avatars.bin).", "file", "data/avatars/avatars.bin");
    QCommandLineOption avatarCountOpt("avatar-count", "Most people drawn as 3D bodies at once, nearest first (default 48; 0 = sprites only). Given above 0, turns them on (the View menu has them off by default).", "n", "48");
    QCommandLineOption spawnOpt("spawn", "Testing: once loaded, place N people or zombies round a point (repeatable): human|zombie,X,Y[,N].", "spec");
    QCommandLineOption dropOpt("drop", "Testing: drop something once loaded (repeatable), as zsim --drop: TYPE[:KIND],X,Y[,AMOUNT].", "spec");
    QCommandLineOption focusFortOpt("focus-fortified", "Testing: before the screenshot, centre the view on the most fortified building (the Nth most with a number).", "n", "0");
    QCommandLineOption dayOpt("daylight", "Render night as day (View > Always Daylight); the simulation keeps its real night.");
    QCommandLineOption photoOpt("photo", "Start in the photo-realistic view (View > Photo-realistic World).");
    QCommandLineOption writeTexOpt("write-textures", "Write the generated photo-realistic materials as PNGs into DIR, then quit. Edited copies in <exe>/textures, data/textures or $CPZ_TEXTURES replace the generated ones.", "dir");
    QCommandLineOption demoBuildOpt("demo-build", "Testing: before the screenshot, build at the view centre: a ring of barriers, a generator cabled to the nearest street, a box selection formed into a group (selected).");
    cli.addOptions({ photoOpt, writeTexOpt, focusFortOpt, dayOpt, demoBuildOpt });
    cli.addOptions({ tuningOpt, selectBuildingOpt, hourOpt, avatarsOpt, avatarCountOpt, spawnOpt, dropOpt, followOpt, streetOpt, targetOpt, legacyOpt, lateOpt, noSlowMoOpt, openOpt, panelOpt, saveToOpt, focusZombieOpt, selectOpt, msaaOpt, packOpt, humansOpt, zombiesOpt, runOpt, speedOpt, cameraOpt, shotOpt, shotDelayOpt });
    cli.process(app);

    if (cli.isSet(writeTexOpt)) {
        QString err;
        const int n = PhotoRenderer::WriteTextureFiles(cli.value(writeTexOpt), &err);
        if (!err.isEmpty()) qWarning("%s", qPrintable(err));
        qInfo("Wrote %d texture files to %s", n, qPrintable(cli.value(writeTexOpt)));
        return err.isEmpty() ? 0 : 1;
    }

    SimController controller;
    QQmlApplicationEngine engine;
    controller.setPhotorealRequested(cli.isSet(photoOpt));
    controller.setDaylightRequested(cli.isSet(dayOpt));
    controller.setAvatarsRequested(cli.isSet(avatarCountOpt) && cli.value(avatarCountOpt).toInt() > 0);   // Before Main.qml reads it
    engine.setInitialProperties({ { "sim", QVariant::fromValue(&controller) } });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Zombies", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (QObject* map = window->findChild<QObject*>("map")) map->setProperty("sampleCount", cli.value(msaaOpt).toInt());
    if (cli.isSet(tuningOpt)) QMetaObject::invokeMethod(window, "openTuning", Q_ARG(QVariant, cli.value(tuningOpt)));

    QObject::connect(&controller, &SimController::loadFailed, &app, [&](const QString& e) {
        std::fprintf(stderr, "Load failed: %s\n", qPrintable(e));
        if (cli.isSet(shotOpt)) QCoreApplication::exit(1);
    });
    QObject::connect(&controller, &SimController::loadedChanged, &app, [&] {
        if (cli.isSet(speedOpt)) controller.setSpeed(cli.value(speedOpt).toDouble());
        if (cli.isSet(targetOpt)) {
            const QStringList t = cli.value(targetOpt).split(',');
            if (QObject* map = window->findChild<QObject*>("map"))
                QMetaObject::invokeMethod(map, "flyTo", Q_ARG(double, t.value(0).toDouble()), Q_ARG(double, t.value(1).toDouble()), Q_ARG(double, -1.0));
        }
        if (cli.isSet(cameraOpt)) {
            const QStringList c = cli.value(cameraOpt).split(',');
            if (QObject* map = window->findChild<QObject*>("map"))
                QMetaObject::invokeMethod(map, "setCamera", Q_ARG(double, c.value(0, "-1").toDouble()),
                                          Q_ARG(double, c.value(1, "-1").toDouble()), Q_ARG(double, c.value(2, "-1").toDouble()));
        }
        if (cli.isSet(streetOpt))
            if (auto* map = window->findChild<MapItem*>("map")) {
                const QStringList v = cli.value(streetOpt).split(',');
                map->setStreetView(true);
                map->zoomBy(v.value(0, "1.7").toDouble() / 1.7);
                if (v.size() > 1) map->tiltBy(v[1].toDouble() + 3.0);
            }
        if (cli.isSet(followOpt))
            if (auto* map = window->findChild<MapItem*>("map")) {
                // Once the world is in: select the person nearest the view centre and follow them.
                auto* poll = new QTimer(&app);
                const bool zombie = cli.value(followOpt) == "zombie";
                QObject::connect(poll, &QTimer::timeout, &app, [map, &controller, poll, zombie] {
                    auto snap = controller.engine() && controller.loaded() ? controller.engine()->GetSnapshot() : nullptr;
                    if (!snap || snap->Humans.empty() || (zombie && snap->Zombies.empty())) return;
                    poll->stop();
                    const auto& c = map->camera();
                    double bx = 0, by = 0, bd = 1e30;
                    auto pick = [&](const auto& list) {
                        for (const auto& e : list) { const double d = std::hypot(e.X - c.targetX, e.Y - c.targetY); if (d < bd) { bd = d; bx = e.X; by = e.Y; } }
                    };
                    if (zombie) pick(snap->Zombies); else pick(snap->Humans);
                    controller.selectAt(bx, by, 25);   // The engine may be a step ahead of the snapshot
                    map->setFollowing(true);
                    std::printf("follow: human %d zombie %d at %.0f,%.0f, following %d\n", controller.selectedHumanId(), controller.selectedZombieId(), bx, by, (int)map->following());
                });
                poll->start(500);
            }
        for (const QString& sp : cli.values(spawnOpt)) {
            const QStringList f = sp.split(',');
            const bool zombie = f.value(0) == "zombie";
            const double x = f.value(1).toDouble(), y = f.value(2).toDouble();
            const int n = std::max(1, f.value(3, "1").toInt());
            for (int i = 0; i < n; ++i) {   // A loose cluster (golden-angle spiral, ~1.2 m apart)
                const double r = 1.2 * std::sqrt(double(i)), a = i * 2.39996;
                if (zombie) controller.placeZombie(x + r * std::cos(a), y + r * std::sin(a));
                else controller.placeHuman(x + r * std::cos(a), y + r * std::sin(a));
            }
        }
        for (const QString& d : cli.values(dropOpt)) {
            int type = 0, kind = 0; double x = 0, y = 0, amount = -1;
            if (SimulationEngine::ParseDrop(d.toStdString(), type, kind, x, y, amount)) controller.placeResource(x, y, type, kind, amount);
            else std::fprintf(stderr, "bad --drop %s\n", qPrintable(d));
        }
        if (cli.isSet(noSlowMoOpt)) controller.setSlowMo(false);
        if (cli.isSet(runOpt)) controller.run();
        // --screenshot FILE: wait for the world (and a few frames of motion), save the window and quit.
        if (cli.isSet(shotOpt)) {
            const QString path = cli.value(shotOpt);
            const int delay = cli.value(shotDelayOpt).toInt();
            auto* map = qobject_cast<MapItem*>(window->findChild<QObject*>("map"));
            if (map && cli.isSet(focusFortOpt)) {
                const int rank = cli.value(focusFortOpt).toInt();
                QTimer::singleShot(std::max(0, delay - 6000), &app, [map, &controller, rank] {
                    auto snap = controller.engine() ? controller.engine()->GetSnapshot() : nullptr;
                    auto src = controller.photoSource();
                    if (!snap || !snap->BuildingStatus || !src) return;
                    const auto& st = *snap->BuildingStatus;
                    std::vector<std::pair<int, int>> fort;   // (-level, building)
                    for (size_t i = 0; i < st.size() && i < src->buildings.size(); ++i)
                        if ((st[i] & BUILDING_CODE_MASK) == BUILDING_FORTIFIED) fort.push_back({ -(st[i] >> BUILDING_LEVEL_SHIFT), int(i) });
                    std::sort(fort.begin(), fort.end());
                    if (fort.empty()) return;
                    const auto& b = src->buildings[size_t(fort[size_t(std::min<int>(rank, int(fort.size()) - 1))].second)];
                    map->flyTo(b.cx, b.cy);
                });
            }
            if (map && (cli.isSet(focusZombieOpt) || cli.isSet(selectOpt) || cli.isSet(selectBuildingOpt))) {
                const bool focus = cli.isSet(focusZombieOpt), select = cli.isSet(selectOpt), building = cli.isSet(selectBuildingOpt);
                QTimer::singleShot(std::max(0, delay - 1500), &app, [map, &controller, focus, select, building] {
                    if (building) { controller.selectBuildingAt(map->camera().targetX, map->camera().targetY, 150); return; }
                    auto snap = controller.engine() ? controller.engine()->GetSnapshot() : nullptr;
                    if (focus && snap && !snap->Zombies.empty()) map->flyTo(snap->Zombies[0].X, snap->Zombies[0].Y);
                    if (select) {
                        const auto& c = map->camera();
                        if (focus && snap && !snap->Zombies.empty()) controller.selectAt(snap->Zombies[0].X, snap->Zombies[0].Y, 5);
                        else controller.selectAt(c.targetX, c.targetY, 30);
                    }
                });
            }
            if (map && cli.isSet(demoBuildOpt)) {
                QTimer::singleShot(std::max(0, delay - 4000), &app, [map, &controller] {
                    const float cx = map->camera().targetX, cy = map->camera().targetY;
                    // One run of each barrier type, side by side, and a closed sandbag ring.
                    for (int t = 0; t < BARRIER_TYPE_COUNT; ++t) {
                        controller.beginTool("barrier", t);
                        controller.toolClick(cx - 40 + t * 12, cy - 30);
                        controller.toolClick(cx - 40 + t * 12 + 9, cy - 30);
                        controller.toolClick(cx - 40 + t * 12 + 9, cy - 22);
                        controller.toolFinish(false);
                    }
                    controller.beginTool("barrier", BARRIER_CHAINLINK);
                    for (int k = 0; k < 6; ++k) controller.toolClick(cx + 30 + 12 * std::cos(k * 1.047), cy + 20 + 12 * std::sin(k * 1.047));
                    controller.toolFinish(true);
                    controller.cancelTool();
                    // Generators: each size, the trailer cabled to the street.
                    for (int s = 0; s < GENERATOR_SIZE_COUNT; ++s) {
                        controller.beginTool("generator", s);
                        controller.toolClick(cx - 30 + s * 15, cy + 10);
                        if (s == GENERATOR_TRAILER) {
                            float bestD = 1e9f; double bx = cx, by = cy;
                            if (auto layout = controller.engine()->GetPowerLayout())
                                for (const StreetLight& l : layout->Lights) {
                                    const float d = std::hypot(l.X - (cx - 30 + s * 15), l.Y - (cy + 10));
                                    if (d < bestD) { bestD = d; bx = l.X; by = l.Y; }
                                }
                            controller.toolClick(bx, by);
                            if (const auto& gens = controller.engine()->GetGenerators(); !gens.empty())
                                std::fprintf(stderr, "Demo: trailer generator, street light %.0f m away, %d cable(s), %s\n", bestD, int(gens.back().Links.size()),
                                             gens.back().Running ? "running" : "stopped");
                            if (const auto& gens = controller.engine()->GetGenerators(); !gens.empty()) {
                                auto layout = controller.engine()->GetPowerLayout();
                                const auto& g = gens.back();
                                std::fprintf(stderr, "Demo: grid %s, %d lights, %d feeders; generator load %.0f/%.0f kW, %d sections powered",
                                             controller.engine()->GridUp() ? "up" : "down", layout ? int(layout->Lights.size()) : -1,
                                             layout ? int(layout->Feeders.size()) : -1, g.LoadKW, g.CapacityKW, int(g.Powered.size()));
                                if (layout && !g.Links.empty() && g.Links[0].Feeder >= 0)
                                    std::fprintf(stderr, ", linked section load %.0f kW", layout->Feeders[g.Links[0].Feeder].LoadKW);
                                std::fprintf(stderr, "\n");
                            }
                        }
                        controller.cancelTool();
                    }
                    // A box of people round the centre, formed into a group.
                    QVariantList box{ cx - 150, cy - 150, cx + 150, cy - 150, cx + 150, cy + 150, cx - 150, cy + 150 };
                    controller.selectInPolygon(box);
                    if (controller.multiCount() == 0 && !controller.groups().isEmpty()) {   // Nobody here: box the biggest group instead
                        const QVariantMap g = controller.groups()[0].toMap();
                        const double gx = g["x"].toDouble(), gy = g["y"].toDouble();
                        controller.selectInPolygon(QVariantList{ gx - 60, gy - 60, gx + 60, gy - 60, gx + 60, gy + 60, gx - 60, gy + 60 });
                        map->flyTo(gx, gy);
                    }
                    const int picked = controller.multiCount();
                    controller.createGroupFromSelection("Test Squad");
                    std::fprintf(stderr, "Demo: box picked %d, selected group %d, %d groups\n", picked, controller.selectedGroupId(), int(controller.groups().size()));
                });
            }
            QTimer::singleShot(std::max(0, delay - 500), &app, [&, window] {
                if (cli.isSet(panelOpt))
                    if (QObject* panel = window->findChild<QObject*>("sidePanel")) panel->setProperty("currentIndex", cli.value(panelOpt).toInt());
                if (cli.isSet(saveToOpt)) controller.saveTo(cli.value(saveToOpt));
            });
            QTimer::singleShot(delay, &app, [window, path] {
                const bool ok = window->grabWindow().save(path);
                std::fprintf(stderr, ok ? "Saved %s\n" : "Could not save %s\n", qPrintable(path));
                QCoreApplication::exit(ok ? 0 : 1);
            });
        }
    });

    controller.loadAvatars(FindAvatarPack(cli.value(avatarsOpt), cli.isSet(avatarsOpt), cli.value(packOpt)),
                           cli.value(avatarCountOpt).toInt());
    if (cli.isSet(openOpt)) controller.loadSave(cli.value(openOpt));
    else if (cli.isSet(packOpt))
        controller.loadPack(cli.value(packOpt), cli.value(humansOpt) == "census" ? -1 : cli.value(humansOpt).toInt(),
                            cli.value(zombiesOpt).toInt(), QString(), cli.isSet(hourOpt) ? cli.value(hourOpt).toDouble() : -1, -1, !cli.isSet(legacyOpt),
                            cli.isSet(lateOpt) ? cli.value(lateOpt).toDouble() : 0.0);
    return app.exec();
}
