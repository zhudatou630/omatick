// omatick — a light multi-market (A-share, US, HK) quote viewer.

#include <cstdlib>
#include <malloc.h>
#include <memory>

#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "candlechartitem.h"
#include "fakequotesource.h"
#include "longbridgequotesource.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // Realtime HK and A-share quotes need a mainland IP, so the Longbridge SDK
    // must reach its .cn gateway directly. Done before any thread exists,
    // because changing the environment isn't thread-safe.
    for (const char *name : {"http_proxy", "https_proxy", "all_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY"})
        unsetenv(name);
    // The SDK also loads a .env file from the working directory, which could
    // bring a proxy back; this one wins over it.
    setenv("no_proxy", "*", 1);
    setenv("NO_PROXY", "*", 1);
    setenv("LONGBRIDGE_REGION", "cn", 1);
    // The SDK reads each of its settings under both names.
    for (const char *name : {"LONGBRIDGE_HTTP_URL", "LONGPORT_HTTP_URL", "LONGBRIDGE_QUOTE_WS_URL", "LONGPORT_QUOTE_WS_URL",
                             "LONGBRIDGE_LOG_PATH", "LONGPORT_LOG_PATH"})
        unsetenv(name);

    // The SDK starts a thread per core and glibc would give each its own heap,
    // which measured 3 to 6 MB more for a process that is mostly idle.
    mallopt(M_ARENA_MAX, 2);
    // Fix the mmap threshold so multi-megabyte buffers (chart backing images
    // replaced on a tiled resize, the search catalog) munmap back to the OS
    // instead of staying trapped in the render or main arena.
    mallopt(M_MMAP_THRESHOLD, 1 << 20);

    QGuiApplication app(argc, argv);
    app.setApplicationName("omatick");
    app.setApplicationVersion("0.1.0");

    // Matches the window to omatick.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omatick");
    app.setWindowIcon(QIcon::fromTheme("omatick", QIcon(":/omatick.svg")));

    QQuickStyle::setStyle("Material");
    qmlRegisterType<CandleChartItem>("Omatick", 1, 0, "CandleChartItem");
    qmlRegisterUncreatableType<WatchlistStore>("Omatick", 1, 0, "WatchlistStore", "The backend makes these");
    qmlRegisterUncreatableType<SymbolGroup>("Omatick", 1, 0, "SymbolGroup", "The backend makes these");
    qmlRegisterUncreatableType<ChartController>("Omatick", 1, 0, "ChartController", "The backend makes these");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;

    // A screenshot shows made-up quotes, and with them the watchlist stays in
    // a temporary directory, so neither the network nor the user's own is touched.
    // OMATICK_FAKE_SCENARIO is a FakeQuoteSource::Scenario by number.
    const bool fake = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT") || app.arguments().contains("--fake");
    std::unique_ptr<QuoteSource> source;
    if (fake)
        source = std::make_unique<FakeQuoteSource>(FakeQuoteSource::Scenario(qEnvironmentVariableIntValue("OMATICK_FAKE_SCENARIO")));
    else
        source = std::make_unique<LongbridgeQuoteSource>();
    const QTemporaryDir temporary;
    Backend backend(source.get(),
                    fake ? temporary.path() : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/omatick", {},
                    fake ? temporary.path() + "/indicators"
                         : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/omatick/indicators");
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    // Once the event loop runs, so the window never waits for the network.
    QTimer::singleShot(0, &backend, &Backend::start);

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
