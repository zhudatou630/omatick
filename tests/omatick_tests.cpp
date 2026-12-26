#include <QAccessible>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>
#include <functional>
#include <limits>

#include "backend.h"
#include "candlechartitem.h"
#include "candleseries.h"
#include "chartcontroller.h"
#include "fakequotesource.h"
#include "indicatorengine.h"
#include "longbridgequotesource.h"
#include "securitycatalog.h"
#include "symbolresolver.h"
#include "theme.h"
#include "translator.h"

using namespace omatick;

namespace {

// Before the application, whichever way the tests are run: the desktop's input
// method would take their windows' focus for real, and clear what is being typed.
const bool noInputMethod = qunsetenv("QT_IM_MODULES") && qputenv("QT_IM_MODULE", "none");

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

QImage render(CandleChartItem &chart, QImage::Format format = QImage::Format_ARGB32_Premultiplied) {
    QImage image((QSizeF(1000, 500) * chart.pixelRatio()).toSize(), format);
    image.setDevicePixelRatio(chart.pixelRatio());
    image.fill(Qt::transparent);
    QPainter painter(&image);
    chart.paint(&painter);
    return image;
}

// Bars at every step of the sessions of so many weekdays up to 2026-01-23.
QVector<CandleBar> sessionBars(const QTimeZone &zone, int days, int minutes, const QList<std::pair<QTime, int>> &sessions) {
    QVector<CandleBar> bars;
    QDate day(2026, 1, 23);
    for (int left = days - 1; left > 0; --left)
        do
            day = day.addDays(-1);
        while (day.dayOfWeek() > 5);
    for (; day <= QDate(2026, 1, 23); day = day.addDays(1)) {
        if (day.dayOfWeek() > 5)
            continue;
        for (const auto &[open, length] : sessions)
            for (int at = 0; at < length; at += minutes) {
                const double price = 100 + 5 * std::sin(double(bars.size()) / 9);
                bars << CandleBar{QDateTime(day, open.addSecs(at * 60), zone).toSecsSinceEpoch(), price, price + 1, price - 1, price + 0.5, 100, 1};
            }
    }
    return bars;
}

QStringList textsOf(const QVector<CandleChartItem::TimeTick> &ticks) {
    QStringList texts;
    for (const auto &tick : ticks)
        texts << tick.text;
    return texts;
}

QStringList majorsOf(const QVector<CandleChartItem::TimeTick> &ticks) {
    QStringList texts;
    for (const auto &tick : ticks)
        if (tick.major)
            texts << tick.text;
    return texts;
}

// The default locale names the months; back to what it was at the end.
struct InLocale {
    explicit InLocale(const char *name) { QLocale::setDefault(QLocale(name)); }
    ~InLocale() { QLocale::setDefault(before); }
    const QLocale before;
};

// What is wrong with where the ticks are, or nothing.
QString crowded(const CandleChartItem &chart) {
    const auto ticks = chart.timeTicks();
    if (ticks.isEmpty())
        return "no ticks";
    const double right = chart.inspectAt(0)["plotRight"].toDouble();
    const double pitch = (chart.labelPixelSize() + 4) * 5;
    const auto middle = [&](int i) { return ticks[i].left + ticks[i].width / 2; };
    for (int i = 0; i < ticks.size(); ++i) {
        if (ticks[i].left < 0 || ticks[i].left + ticks[i].width > right)
            return ticks[i].text + " is outside";
        if (i > 0 && middle(i) - middle(i - 1) < pitch - 1e-6)
            return ticks[i - 1].text + " crowds " + ticks[i].text;
    }
    return {};
}

QColor over(const QColor &color, double alpha, const QColor &paper) {
    const auto mix = [&](int a, int b) { return qRound(a * alpha + b * (1 - alpha)); };
    return QColor(mix(color.red(), paper.red()), mix(color.green(), paper.green()), mix(color.blue(), paper.blue()));
}

// What is wrong with a candle chart's pixels, or nothing: every one has to be
// exactly one of the chart's colors, never a mix of two, and every candle has
// to be equally wide. The area is of the price and volume panes, in pixels.
QString blurIn(const QImage &image, const QRect &area, const CandleChartItem &chart) {
    const QColor paper = chart.backgroundColor();
    const int step = std::max(2, qRound(chart.barStep() * chart.pixelRatio()));
    const double densityFade = step <= 2 ? 0.55 : step <= 4 ? 0.75 : 1.0;
    QList<QColor> palette{paper, chart.upColor(), chart.downColor(),
                          over(chart.upColor(), (chart.hollowRises() ? 44 : 64) / 255.0 * densityFade, paper),
                          over(chart.downColor(), (chart.hollowRises() ? 92 : 138) / 255.0 * densityFade, paper)};
    palette << over(chart.mutedColor(), 0.5, paper); // The last price's line.
    if (step <= 3 && chart.hollowRises())
        palette << over(chart.upColor(), 0.52, paper);
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            const bool known = std::any_of(palette.begin(), palette.end(), [&](const QColor &c) {
                return std::abs(c.red() - pixel.red()) <= 1 && std::abs(c.green() - pixel.green()) <= 1
                    && std::abs(c.blue() - pixel.blue()) <= 1;
            });
            if (!known)
                return QString("%1 at %2,%3").arg(pixel.name()).arg(x).arg(y);
        }
    }
    // Along the bottom of the volume every candle shows its whole width.
    QSet<int> widths, gaps;
    int run = 0;
    bool inside = false;
    for (int x = area.left(); x <= area.right(); ++x) {
        const bool filled = image.pixelColor(x, area.bottom()) != paper;
        if (filled != inside) {
            if (run > 0 && (inside || !widths.isEmpty()))
                (inside ? widths : gaps) << run;
            inside = filled;
            run = 0;
        }
        ++run;
    }
    if (widths.size() != 1 || gaps.size() != 1)
        return QString("%1 widths and %2 gaps").arg(widths.size()).arg(gaps.size());
    return {};
}

// The price and volume panes of a chart whose top left is at a pixel.
QRect panes(const CandleChartItem &chart, const QPoint &at) {
    const double ratio = chart.pixelRatio();
    const QVariantMap found = chart.inspectAt(0);
    return QRect(at, QSize(qRound(found["plotRight"].toDouble() * ratio), qRound(chart.height() * ratio) - qRound(20 * ratio)));
}

// What is wrong with a chart in a picture of its window: it has to be on whole
// pixels of the screen, and have no blur.
QString flawIn(const QImage &window, const CandleChartItem &chart) {
    const double ratio = chart.pixelRatio();
    const QPointF at = chart.mapToScene(QPointF(0, 0)) * ratio;
    for (double edge : {at.x(), at.y(), chart.width() * ratio, chart.height() * ratio})
        if (std::abs(edge - std::round(edge)) >= 1e-6)
            return "off the grid: " + QString::number(edge);
    return blurIn(window.convertToFormat(QImage::Format_RGB32), panes(chart, at.toPoint()), chart);
}

// Daily bars from Monday 2024-01-01 in Shanghai, rising and falling in turn.
QVector<omatick::CandleBar> dailyBars(int count) {
    QVector<omatick::CandleBar> bars;
    for (int i = 0; i < count; ++i) {
        const double open = 100 + 10 * std::sin(i / 15.0);
        const double close = open + (i % 3 ? 1.5 : -1.2);
        bars.append({1704038400 + i * 86400LL, open, std::max(open, close) + 0.8, std::min(open, close) - 0.8, close,
                     1000 + i % 7 * 300, 1e5});
    }
    return bars;
}

// With the usual 7 % of its width beside the newest candle.
int restingOffset(const CandleChartItem &chart) {
    const double step = std::max(2, qRound(chart.barStep() * chart.pixelRatio())) / chart.pixelRatio();
    return -qRound(chart.plotGeometry()["width"].toDouble() * 0.07 / step);
}

// Both with a value in the same places, and the same one but for rounding.
bool same(const QList<double> &a, const QList<double> &b) {
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i)
        if (std::isnan(a[i]) != std::isnan(b[i]) || std::abs(a[i] - b[i]) > 1e-12)
            return false;
    return true;
}

void toggleExtend(Backend &backend, int index) {
    bool extended = false;
    for (const QVariantList all = backend.currentDrawings(); const QVariant &each : all)
        if (each.toMap()["index"].toInt() == index)
            extended = each.toMap()["extendRight"].toBool();
    backend.styleDrawing(index, {{"extendRight", !extended}});
}

// A minute apart from 09:30 on 2024-01-02 in Shanghai.
QVector<omatick::IntradayPoint> intradayPoints(int count, double price, double average) {
    QVector<omatick::IntradayPoint> points;
    for (int i = 0; i < count; ++i)
        points.append({1704159000 + i * 60LL, price * (1 + 0.004 * std::sin(i / 25.0)), average, 500 + i % 11 * 90, 1e4});
    return points;
}

// The whole window over made-up quotes, on the daily candles of 700.HK, with
// the averages on and all the candles it wants loaded.
struct Shown {
    QTemporaryDir dir;
    QTemporaryDir dataDir;
    Translator translator{dir.path() + "/language"};
    Theme theme{dir.path()};
    FakeQuoteSource source;
    Backend backend;
    QStringList warnings;
    QQmlApplicationEngine engine; // Goes first, as its bindings use the others.
    QQuickWindow *window = nullptr;
    QQuickItem *root = nullptr;
    CandleChartItem *chart = nullptr;
    bool log = false; // Places are easier to tell without.

    explicit Shown(bool persist = false)
        : backend(&source, persist ? dataDir.path() : QString()) {}

    bool show() {
        backend.setLogScale(log);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(4);
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        if (!window || !QTest::qWaitForWindowExposed(window))
            return false;
        window->requestActivate();
        backend.start();
        root = window->contentItem();
        chart = qobject_cast<CandleChartItem *>(item(root, "chart"));
        const bool loaded = QTest::qWaitForWindowActive(window) && QTest::qWaitFor([this] { return chart->inspectAt(0)["index"].toInt() >= 250; });
        QTest::qWait(300);
        return loaded;
    }
    QQuickItem *part(const char *name) const { return item(root, name); }
    bool visible(const char *name) const { return part(name) && part(name)->isVisible(); }
    QString text(const char *name) const { return part(name)->property("text").toString(); }
    QObject *popup(const char *name) const { return window->findChild<QObject *>(name); }
    QVariantMap drawing(int i) const { return backend.currentDrawings().value(i).toMap(); }
    int selected() const { return part("chartPane")->property("selectedDrawing").toInt(); }
    QPoint at(double x, double y) const { return chart->mapToScene(QPointF(x, y)).toPoint(); }

    void key(int key, Qt::KeyboardModifiers modifiers = {}) { QTest::keyClick(window, Qt::Key(key), modifiers); }
    void type(const char *text) {
        for (; *text; ++text)
            QTest::keyClick(window, *text);
    }
    void move(double x, double y, Qt::KeyboardModifiers modifiers = {}, Qt::MouseButton button = Qt::NoButton) {
        QTest::mouseEvent(QTest::MouseMove, window, button, modifiers, at(x, y));
    }
    void click(double x, double y, Qt::KeyboardModifiers modifiers = {}) {
        // Past the double click interval of the click before.
        QTest::mouseClick(window, Qt::LeftButton, modifiers, at(x, y), QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
    }
    void press(const char *name) {
        QTest::qWait(50); // Until it is in its place.
        const QPointF to = chart->mapFromItem(part(name), QPointF(part(name)->width() / 2, part(name)->height() / 2));
        click(to.x(), to.y());
    }
    // Without letting go.
    void hold(const QPointF &from, const QPointF &to, Qt::KeyboardModifiers modifiers = {}) {
        QTest::mousePress(window, Qt::LeftButton, modifiers, at(from.x(), from.y()), 500);
        for (int i = 1; i <= 20; ++i)
            move(from.x() + (to.x() - from.x()) * i / 20, from.y() + (to.y() - from.y()) * i / 20, modifiers, Qt::LeftButton);
    }
    void release(const QPointF &to, Qt::KeyboardModifiers modifiers = {}) { QTest::mouseRelease(window, Qt::LeftButton, modifiers, at(to.x(), to.y())); }
    void drag(const QPointF &from, const QPointF &to, Qt::KeyboardModifiers modifiers = {}) {
        hold(from, to, modifiers);
        release(to, modifiers);
    }
};

// Two charts of one symbol side by side, the days of it and its hours, with all
// the candles they want loaded.
struct ShownPair {
    QTemporaryDir dir;
    Translator translator{dir.path() + "/language"};
    Theme theme{dir.path()};
    FakeQuoteSource source;
    Backend backend{&source};
    ChartController &day = *backend.primaryChart();
    std::unique_ptr<ChartController> hour = backend.createChart(nullptr, ChartPeriod::Min60);
    QStringList warnings;
    QQmlApplicationEngine engine; // Goes first, as its bindings use the others.
    QQuickWindow *window = nullptr;
    QQuickItem *left = nullptr;
    QQuickItem *right = nullptr;

    bool show() {
        backend.setDebounceInterval(10);
        day.setPeriod(int(ChartPeriod::Day));
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("dayChart", &day);
        engine.rootContext()->setContextProperty("hourChart", hour.get());
        engine.load(QUrl::fromLocalFile(QFINDTESTDATA("ChartPanes.qml")));
        window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        if (!window || !QTest::qWaitForWindowExposed(window))
            return false;
        left = item(window->contentItem(), "left");
        right = item(window->contentItem(), "right");
        backend.start();
        return loaded();
    }
    // With their older candles, after which nothing changes by itself.
    bool loaded() {
        const bool all = QTest::qWaitFor([this] { return chart(left)->inspectAt(0)["index"].toInt() >= 200 && chart(right)->inspectAt(0)["index"].toInt() >= 200; });
        QTest::qWait(300);
        return all;
    }
    CandleChartItem *chart(QQuickItem *pane) const { return qobject_cast<CandleChartItem *>(item(pane, "chart")); }
    QPoint at(QQuickItem *pane, double x, double y) const { return chart(pane)->mapToScene(QPointF(x, y)).toPoint(); }
    void clickAt(const QPoint &at) {
        // Past the double click interval of the click before.
        QTest::mouseClick(window, Qt::LeftButton, {}, at, QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
    }
    void click(QQuickItem *pane, double x, double y) { clickAt(at(pane, x, y)); }
    void press(QQuickItem *part) { clickAt(part->mapToScene(QPointF(part->width() / 2, part->height() / 2)).toPoint()); }
    void drag(const QPoint &from, const QPoint &to) {
        QTest::mousePress(window, Qt::LeftButton, {}, from, 500);
        for (int i = 1; i <= 20; ++i)
            QTest::mouseEvent(QTest::MouseMove, window, Qt::LeftButton, {}, from + (to - from) * i / 20);
        QTest::mouseRelease(window, Qt::LeftButton, {}, to);
    }
};

} // namespace

class OmatickTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qmlRegisterType<CandleChartItem>("Omatick", 1, 0, "CandleChartItem");
        qmlRegisterUncreatableType<ChartController>("Omatick", 1, 0, "ChartController", "The backend makes these");
    }

    void resolvesSymbols_data() {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QStringList>("symbols");
        QTest::addColumn<bool>("error");
        const auto row = [](const char *input, const QStringList &symbols) {
            QTest::newRow(input) << QString(input) << symbols << symbols.isEmpty();
        };
        row("00700", {"700.HK"});
        row(" 700 ", {"700.HK"});
        row("00700.HK", {"700.HK"});
        row("00000.hk", {"0.HK"});
        row("HSI.HK", {"HSI.HK"});
        row("600519", {"600519.SH"});
        row("510300", {"510300.SH"});
        row("300750", {"300750.SZ"});
        row("159915", {"159915.SZ"});
        row("002594", {"002594.SZ"});
        row("000001", {"000001.SH", "000001.SZ"});
        row("000001.sz", {"000001.SZ"});
        row("aapl", {"AAPL.US"});
        row("BRK.B", {"BRK.B.US"});
        row("BRK.B.US", {"BRK.B.US"});
        row(".DJI.US", {".DJI.US"});
        row("^HSI", {});
        row("1234567", {});
        row("700.SH", {});
        row(".HK", {});
        row("832566", {});
        row("430047", {});
        row("920047", {});
        row("920047.BJ", {});
        QTest::newRow("empty") << QString("  ") << QStringList() << false;
    }

    void resolvesSymbols() {
        QFETCH(QString, input);
        QFETCH(QStringList, symbols);
        QFETCH(bool, error);
        const auto result = SymbolResolver::resolve(input);
        QCOMPARE(result.symbols, symbols);
        QCOMPARE(!result.error.isEmpty(), error);
    }

    void beijingIsNamedInTheError() {
        for (const char *input : {"832566", "920047.BJ"})
            QVERIFY(SymbolResolver::resolve(input).error.contains("Beijing"));
    }

    void legacyCodesConvert() {
        QCOMPARE(SymbolResolver::convertLegacyWatchlistCode("sh600519"), QString("600519.SH"));
        QCOMPARE(SymbolResolver::convertLegacyWatchlistCode("sz300750"), QString("300750.SZ"));
        QCOMPARE(SymbolResolver::convertLegacyWatchlistCode("bj832566"), QString());
        QCOMPARE(SymbolResolver::convertLegacyWatchlistCode("600519"), QString());
    }

    void credentialsComeFromTheFile() {
        for (const char *name : {"LONGBRIDGE_APP_KEY", "LONGBRIDGE_APP_SECRET", "LONGBRIDGE_ACCESS_TOKEN"})
            qunsetenv(name);
        QTemporaryDir dir;
        const QString path = dir.filePath("longbridge.env");
        QVERIFY(!LongbridgeQuoteSource::readCredentials(path).complete());
        QVERIFY(write(path, "# keys\n\nLONGBRIDGE_APP_KEY=\"a\"\nLONGBRIDGE_APP_SECRET='b='\n LONGBRIDGE_ACCESS_TOKEN = c \n"));
        const auto found = LongbridgeQuoteSource::readCredentials(path);
        QCOMPARE(found.appKey, QString("a"));
        QCOMPARE(found.appSecret, QString("b="));
        QCOMPARE(found.accessToken, QString("c"));

        LongbridgeQuoteSource source(dir.filePath("missing.env"));
        QList<ConnectionState> states;
        connect(&source, &QuoteSource::connectionStateChanged, this, [&](ConnectionState state) { states << state; });
        source.connectSource();
        QCOMPARE(states, QList<ConnectionState>{ConnectionState::MissingCredentials});
    }

    void legacyWatchlistIsImportedAndLeftAlone() {
        QTemporaryDir dir;
        const QByteArray legacy = "[ {\"code\":\"sh600519\",\"name\":\"x\"},\n{\"code\":\"sz300750\"}, {\"code\":\"junk\"},{\"code\":\"sh600519\"} ]\n\n";
        QVERIFY(write(dir.filePath("watchlist.json"), legacy));
        const QStringList expected{"600519.SH", "300750.SZ"};
        {
            Backend backend(nullptr, dir.path());
            QCOMPARE(backend.watchlist()->symbols(), expected);
            backend.removeSymbol("300750.SZ");
        }
        QCOMPARE(read(dir.filePath("watchlist.json")), legacy);
        const QJsonObject saved = QJsonDocument::fromJson(read(dir.filePath("symbols.json"))).object();
        QCOMPARE(saved["version"].toInt(), 2);
        QCOMPARE(saved["activeGroupId"].toString(), QString("default"));
        QCOMPARE(saved["groups"].toArray().size(), 1);
        QCOMPARE(saved["groups"].toArray()[0].toObject()["symbols"].toArray(), QJsonArray{"600519.SH"});
        // Once there is a list of its own, the old one isn't imported again.
        Backend again(nullptr, dir.path());
        QCOMPARE(again.watchlist()->symbols(), QStringList{"600519.SH"});
    }

    void watchlistSurvivesARestart() {
        QTemporaryDir dir;
        FakeQuoteSource source;
        {
            Backend backend(&source, dir.path());
            QCOMPARE(backend.watchlist()->symbols(), (QStringList{"700.HK", "AAPL.US", "600519.SH"}));
            backend.start();
            QTRY_VERIFY(backend.selectedHasQuote());
            backend.addAndSelectSymbol("300750");
            QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
            QCOMPARE(backend.selectedName(), QString("宁德时代"));
            QTRY_VERIFY(backend.selectedHasQuote());
            QTRY_VERIFY(source.subscribed.contains("300750.SZ"));
            backend.removeSymbol("700.HK");
            QVERIFY(!source.subscribed.contains("700.HK"));
        }
        Backend backend(&source, dir.path());
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"AAPL.US", "600519.SH", "300750.SZ"}));
    }

    void brokenWatchlistIsSetAside() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("symbols.json"), "[\"700.HK\", "));
        Backend backend(nullptr, dir.path());
        QVERIFY(!backend.errorMessage().isEmpty());
        QCOMPARE(backend.watchlist()->rowCount(), 3);
        const QStringList aside = QDir(dir.path()).entryList({"symbols.json.broken-*"});
        QCOMPARE(aside.size(), 1);
        QCOMPARE(read(dir.filePath(aside.first())), QByteArray("[\"700.HK\", "));
    }

    void ambiguousCodeOffersBoth() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        backend.querySymbolInput("000001");
        QTRY_COMPARE(backend.searchCandidates().size(), 2);
        QCOMPARE(backend.searchCandidates()[0].toMap()["symbol"].toString(), QString("000001.SH"));
        QCOMPARE(backend.searchCandidates()[0].toMap()["isIndex"].toBool(), true);
        QCOMPARE(backend.searchCandidates()[1].toMap()["isIndex"].toBool(), false);
        backend.addAndSelectSymbol("000001.SH");
        QCOMPARE(backend.selectedSymbol(), QString("000001.SH"));
        QVERIFY(backend.selectedIsIndex());
        QVERIFY(backend.searchCandidates().isEmpty());

        // Nothing unknown gets into the list.
        const int rows = backend.watchlist()->rowCount();
        backend.addAndSelectSymbol("ZZZZ");
        QTRY_VERIFY(backend.searchHint().contains("No security"));
        QCOMPARE(backend.watchlist()->rowCount(), rows);
        backend.querySymbolInput("920047");
        QVERIFY(backend.searchHint().contains("Beijing"));
    }

    void dailyTailFollowsTheRegularSession() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setCandleIntervals(50, 50);
        backend.setChartPeriod(4);
        backend.selectSymbol("AAPL.US");
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        const CandleBar before = backend.currentCandles().last();
        QCOMPARE(source.candleRequests, QStringList{"candles:AAPL.US:4:0:1000"});
        QTRY_VERIFY(backend.selectedSubscribed());

        // 23:59 UTC is still the same afternoon in New York: replaced whole.
        QuoteSnapshot push = source.snapshot("AAPL.US");
        push.timestamp = QDateTime::fromString("2026-12-22T23:59:00Z", Qt::ISODate).toSecsSinceEpoch();
        push.lastPrice = 300;
        push.highPrice = 301;
        push.volume = 7;
        source.emitPush(push);
        CandleBar tail = backend.currentCandles().last();
        QCOMPARE(tail.close, 300.0);
        QCOMPARE(tail.high, 301.0);
        QCOMPARE(tail.volume, 7);
        QCOMPARE(tail.timestamp, before.timestamp);

        // Overnight, on the next day in New York, touches nothing but the
        // extended price.
        QuoteSnapshot overnight;
        overnight.symbol = "AAPL.US";
        overnight.session = overnight.extendedSession = TradeSession::Overnight;
        overnight.hasExtendedQuote = true;
        overnight.extendedPrice = 330;
        overnight.extendedTimestamp = QDateTime::fromString("2026-12-23T06:00:00Z", Qt::ISODate).toSecsSinceEpoch();
        source.emitPush(overnight);
        QCOMPARE(backend.currentCandles().last(), tail);
        QCOMPARE(backend.currentCandles().size(), 120);
        QCOMPARE(backend.selectedPrice(), 300.0);
        QCOMPARE(backend.selectedExtendedPrice(), 330.0);
        QCOMPARE(backend.selectedExtendedChangePercent(), 10.0);
        QCOMPARE(backend.selectedSessionLabel(), QString("Overnight"));
        QCOMPARE(source.candleRequests.size(), 1);

        // The next day's regular session has a bar of its own, which comes from
        // the server, and a new previous close.
        const int quoteRequests = source.quoteRequests.size();
        auto &all = source.candles("AAPL.US", ChartPeriod::Day);
        all.last().close = 300;
        const std::int64_t nextDay = all.last().timestamp + 86400;
        all << CandleBar{nextDay, 299, 303, 298, 302, 9, 9};
        push.timestamp = QDateTime::fromString("2026-12-23T14:31:00Z", Qt::ISODate).toSecsSinceEpoch();
        push.lastPrice = 302;
        push.openPrice = 299;
        push.highPrice = 303;
        push.lowPrice = 298;
        push.volume = 9;
        source.emitPush(push);
        QCOMPARE(backend.currentCandles().last().timestamp, before.timestamp);
        QTRY_COMPARE(backend.currentCandles().last().timestamp, nextDay);
        QCOMPARE(backend.currentCandles().last().close, 302.0);
        QTRY_COMPARE(source.quoteRequests.size(), quoteRequests + 1);
        QCOMPARE(source.quoteRequests.last(), QStringList{"AAPL.US"});
        QVERIFY(!backend.selectedHasExtended());

        // Before the open there is no open price, and nothing to draw.
        push.openPrice = 0;
        push.lastPrice = 1;
        ++push.timestamp;
        source.emitPush(push);
        QCOMPARE(backend.currentCandles().last().close, 302.0);
    }

    void candlesAreComparedNowAndThen() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setCandleIntervals(200, 50);
        backend.setChartPeriod(int(ChartPeriod::Min5));
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QTRY_VERIFY(backend.selectedSubscribed());
        QCOMPARE(source.candleRequests, QStringList{"candles:700.HK:1:0:1000"});

        // The quote moves the bar it falls in, and no more than its prices.
        const CandleBar before = backend.currentCandles().last();
        QuoteSnapshot push = source.snapshot("700.HK");
        push.lastPrice = before.high + 5;
        source.emitPush(push);
        CandleBar tail = backend.currentCandles().last();
        QCOMPARE(tail.close, before.high + 5);
        QCOMPARE(tail.high, before.high + 5);
        QCOMPARE(tail.open, before.open);
        QCOMPARE(tail.volume, before.volume);

        // However many pushes there are, one request sees to the volume.
        auto &all = source.candles("700.HK", ChartPeriod::Min5);
        all.last().volume = 4242;
        all.last().high = all.last().close = push.lastPrice;
        for (int i = 0; i < 10; ++i) {
            source.emitPush(push);
            QTest::qWait(5);
        }
        QTRY_COMPARE(backend.currentCandles().last().volume, 4242);
        QCOMPARE(source.candleRequests.mid(1), QStringList{"candles:700.HK:1:0:2"});

        // Hidden, it waits until the window is seen again.
        source.candleRequests.clear();
        backend.setWindowState(false, false);
        source.emitPush(push);
        QTest::qWait(300);
        QVERIFY(source.candleRequests.isEmpty());
        backend.setWindowState(true, true);
        QCOMPARE(source.candleRequests.size(), 1);

        // Another period has its own requests and its own candles.
        source.setOffline(true);
        backend.setChartPeriod(int(ChartPeriod::Week));
        QVERIFY(backend.currentCandles().isEmpty());
        backend.setChartPeriod(int(ChartPeriod::Month));
        QCOMPARE(source.candleRequests.last(2), (QStringList{"candles:700.HK:5:0:1000", "candles:700.HK:6:0:1000"}));
        backend.setChartPeriod(int(ChartPeriod::Min5));
        QCOMPARE(backend.currentCandles().size(), 120);
    }

    void newerCandlesWinOverTheOldQuote_data() {
        QTest::addColumn<int>("period");
        QTest::newRow("day") << int(ChartPeriod::Day);
        QTest::newRow("5m") << int(ChartPeriod::Min5);
    }

    void newerCandlesWinOverTheOldQuote() {
        QFETCH(int, period);
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setCandleIntervals(20, 50);
        backend.setChartPeriod(period);
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QTRY_VERIFY(backend.selectedSubscribed());
        source.setOffline(true); // The replies are sent by hand from here.
        source.candleRequests.clear();
        QuoteSnapshot push = source.snapshot("700.HK");
        push.lastPrice = 613;
        source.emitPush(push);
        QCOMPARE(backend.currentCandles().last().close, 613.0);
        QTRY_COMPARE(source.candleRequests.size(), 1);

        // The server knows of trades the pushes haven't told about yet.
        QVector<CandleBar> reply = backend.currentCandles().last(2);
        reply.last() = {reply.last().timestamp, 605, 690, 590, 688, 987654321, 1e12};
        emit source.candlesReceived("700.HK", ChartPeriod(period), AdjustType::Forward, 2, reply);
        QCOMPARE(backend.currentCandles().last(), reply.last());

        // Nor does the old quote come back another way.
        source.emitPush(push);
        QuoteSnapshot overnight;
        overnight.symbol = "700.HK";
        overnight.session = overnight.extendedSession = TradeSession::PostMarket;
        overnight.extendedPrice = 1;
        overnight.extendedTimestamp = push.timestamp + 5;
        source.emitPush(overnight);
        QuoteSnapshot older = push;
        --older.timestamp;
        emit source.quotesReceived({older, source.snapshot("AAPL.US")});
        backend.toggleIntraday();
        backend.toggleIntraday();
        QCOMPARE(backend.currentCandles().last(), reply.last());

        // A new one counts again.
        ++push.timestamp;
        push.lastPrice = 689;
        source.emitPush(push);
        QCOMPARE(backend.currentCandles().last().close, 689.0);
    }

    void pushesDuringARequestAreKept_data() { newerCandlesWinOverTheOldQuote_data(); }

    void pushesDuringARequestAreKept() {
        QFETCH(int, period);
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setCandleIntervals(20, 50);
        backend.setChartPeriod(period);
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QTRY_VERIFY(backend.selectedSubscribed());
        source.setOffline(true);
        source.candleRequests.clear();
        const QVector<CandleBar> reply = backend.currentCandles().last(2);
        QuoteSnapshot push = source.snapshot("700.HK");
        push.lastPrice = 613;
        source.emitPush(push);
        QTRY_COMPARE(source.candleRequests.size(), 1);

        // In the same second as the one before, and yet news.
        push.lastPrice = 614;
        push.volume += 100;
        source.emitPush(push);
        emit source.candlesReceived("700.HK", ChartPeriod(period), AdjustType::Forward, 2, reply);
        QCOMPARE(backend.currentCandles().last().close, 614.0);
        if (period == int(ChartPeriod::Day))
            QCOMPARE(backend.currentCandles().last().volume, push.volume);
    }

    void olderCandlesOutliveAReconnect() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setCandleIntervals(20, 60);
        backend.setChartPeriod(int(ChartPeriod::Day));
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QTRY_VERIFY(backend.selectedSubscribed());

        // A failure rests a while, and then the chart is told to ask again.
        source.setFailNextFetch(true);
        backend.loadOlderCandles();
        backend.loadOlderCandles();
        QCOMPARE(source.historyRequests.size(), 1);
        QSignalSpy redraws(&backend, &Backend::chartDataChanged);
        QTest::qWait(20);
        backend.loadOlderCandles();
        QCOMPARE(source.historyRequests.size(), 1);
        QTRY_COMPARE(redraws.size(), 1);

        // The server repeats the bar it is asked from, which isn't shown twice.
        backend.loadOlderCandles();
        QTRY_COMPARE(backend.currentCandles().size(), 239);
        const auto inOrder = [&] {
            const auto bars = backend.currentCandles();
            return std::adjacent_find(bars.begin(), bars.end(), [](const CandleBar &a, const CandleBar &b) {
                       return a.timestamp >= b.timestamp;
                   }) == bars.end();
        };
        QVERIFY(inOrder());

        auto &all = source.candles("700.HK", ChartPeriod::Day);
        backend.retryConnection();
        QTRY_VERIFY(backend.selectedSubscribed());
        QTest::qWait(50);
        QCOMPARE(backend.currentCandles().size(), 239);

        // To the first bar there is, and no further.
        for (int i = 0; i < 2; ++i) {
            const auto size = backend.currentCandles().size();
            backend.loadOlderCandles();
            QTRY_VERIFY(backend.currentCandles().size() > size);
        }
        QCOMPARE(backend.currentCandles(), all);
        backend.loadOlderCandles();
        QTest::qWait(30);
        const auto asked = source.historyRequests.size();
        backend.loadOlderCandles();
        QCOMPARE(source.historyRequests.size(), asked);

        // A split makes every loaded price wrong, so none of them is kept.
        for (CandleBar &bar : all)
            bar = {bar.timestamp, bar.open / 2, bar.high / 2, bar.low / 2, bar.close / 2, bar.volume, bar.turnover};
        source.emitPush(source.snapshot("700.HK"));
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QCOMPARE(backend.currentCandles().first(), all[all.size() - 120]);
        backend.loadOlderCandles();
        QTRY_COMPARE(backend.currentCandles().size(), 239);
    }

    void candlesJoinOnlyWhereTheyAgree() {
        const auto bar = [](std::int64_t time, double price) { return CandleBar{time, price, price, price, price, 1, 1}; };
        const QVector<CandleBar> loaded{bar(1, 10), bar(2, 11), bar(3, 12)};
        QVector<CandleBar> bars = loaded;
        QVERIFY(candles::splice(bars, {bar(2, 11), bar(3, 13), bar(4, 14)}));
        QCOMPARE(bars, (QVector<CandleBar>{bar(1, 10), bar(2, 11), bar(3, 13), bar(4, 14)}));
        // Overtaken by what is loaded already.
        QVERIFY(candles::splice(bars, {bar(2, 11), bar(3, 12)}));
        QCOMPARE(bars.last(), bar(4, 14));
        // Other prices, or a gap.
        bars = loaded;
        QVERIFY(!candles::splice(bars, {bar(3, 6), bar(4, 7)}));
        QVERIFY(!candles::splice(bars, {bar(5, 12), bar(6, 12)}));
        QCOMPARE(bars, loaded);

        QVERIFY(candles::prepend(bars, {bar(0, 9), bar(-1, 8), bar(0, 9), bar(1, 10)}));
        QCOMPARE(bars, (QVector<CandleBar>{bar(-1, 8), bar(0, 9)} + loaded));
        QVERIFY(!candles::prepend(bars, {bar(-2, 8), bar(-1, 4)}));
    }

    void closingAuctionJoinsTheBarBefore() {
        // Bars at these times of 2026-12-<day>, in UTC+8, each with prices of its own.
        const auto bars = [](int day, const QStringList &times) {
            QVector<CandleBar> all;
            for (const QString &time : times) {
                const double price = 100 + all.size();
                all << CandleBar{QDateTime::fromString(QString("2026-12-%1T%2:00+08:00").arg(day).arg(time), Qt::ISODate).toSecsSinceEpoch(),
                                 price, price + 2, price - 2, price + 1, 10 + all.size(), 1000.0 + double(all.size())};
            }
            return all;
        };
        using P = ChartPeriod;
        const auto merged = [](const QVector<CandleBar> &raw, Market market, P period) {
            return candles::mergeClosingAuction(raw, market, period);
        };

        const auto mainland = bars(22, {"09:30", "10:30", "13:00", "14:00", "15:00"});
        for (Market market : {Market::SH, Market::SZ}) {
            const auto shown = merged(mainland, market, P::Min60);
            QCOMPARE(shown.size(), 4);
            QCOMPARE(shown.first(3), mainland.first(3));
            QCOMPARE(shown[3], (CandleBar{mainland[3].timestamp, 103, 106, 101, 105, 13 + 14, 1003 + 1004}));
        }
        // The auction may also set the day's low.
        auto falling = mainland;
        falling[4] = {falling[4].timestamp, 90, 90, 90, 90, 1, 1};
        QCOMPARE(merged(falling, Market::SH, P::Min60).last(), (CandleBar{mainland[3].timestamp, 103, 105, 90, 90, 14, 1004}));
        const auto fives = bars(22, {"14:50", "14:55", "15:00"});
        QCOMPARE(merged(fives, Market::SZ, P::Min5).size(), 2);
        QCOMPARE(merged(fives, Market::SZ, P::Min5).last().timestamp, fives[1].timestamp);
        QCOMPARE(merged(fives, Market::SZ, P::Min15).size(), 2);

        const auto hongKong = bars(22, {"09:30", "10:30", "11:30", "13:00", "14:00", "15:00", "16:00"});
        const auto shown = merged(hongKong, Market::HK, P::Min60);
        QCOMPARE(shown.size(), 6);
        QCOMPARE(shown.last(), (CandleBar{hongKong[5].timestamp, 105, 108, 103, 107, 15 + 16, 1005 + 1006}));
        // 15:00 is an hour like any other there, and a half day has no auction bar.
        const auto halfDay = bars(24, {"09:30", "10:30", "11:30"});
        QCOMPARE(merged(halfDay, Market::HK, P::Min60), halfDay);

        // Nothing to merge in New York, nor in longer bars.
        QCOMPARE(merged(hongKong, Market::US, P::Min60), hongKong);
        for (P period : {P::Intraday, P::Day, P::Week, P::Month})
            QCOMPARE(merged(mainland, Market::SH, period), mainland);

        // An auction without a bar before it that day stays, whatever came the
        // day before, and so does a slot nobody traded in.
        QCOMPARE(merged({mainland[4]}, Market::SH, P::Min60), QVector<CandleBar>{mainland[4]});
        const QVector<CandleBar> apart{bars(21, {"14:00"})[0], mainland[4]};
        QCOMPARE(merged(apart, Market::SH, P::Min60), apart);
        auto quiet = mainland;
        quiet[1].volume = 0;
        QCOMPARE(merged(quiet, Market::SH, P::Min60).size(), 4);
        QCOMPARE(merged(quiet, Market::SH, P::Min60)[1], quiet[1]);
        QVERIFY(merged({}, Market::SH, P::Min60).isEmpty());
    }

    void closingAuctionDoesNotMoveTheView() {
        FakeQuoteSource source;
        // 120 days of five bars each, the last one still without its auction. The
        // newest 400, all a request gets, then start with an auction by itself.
        source.setPageSize(400);
        auto &all = source.candles("600519.SH", ChartPeriod::Min60);
        all.clear();
        for (int day = 0; day < 120; ++day) {
            const auto midnight = QDateTime(QDate(2026, 11, 14).addDays(day), QTime(0, 0), QTimeZone("Asia/Shanghai")).toSecsSinceEpoch();
            for (double hour : {9.5, 10.5, 13.0, 14.0, 15.0}) {
                const double price = 1400 + 5 * std::sin(double(all.size()));
                all << CandleBar{midnight + std::int64_t(hour * 3600), price, price + 3, price - 3, price + 1, 100, 1e5};
            }
        }
        CandleBar auction = all.takeLast();
        auction.high = 1500;
        auction.close = 1450;

        Backend backend(&source);
        backend.setCandleIntervals(20, 20);
        backend.setChartPeriod(int(ChartPeriod::Min60));
        backend.selectSymbol("600519.SH");
        CandleChartItem chart;
        chart.setSize({290, 500}); // Narrow enough not to ask for older bars yet.
        chart.setController(backend.primaryChart());
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 400);
        QTRY_VERIFY(backend.selectedSubscribed());
        chart.pan(60 + 8 * 8);
        const int offset = chart.rightOffset();
        QVERIFY(offset > 5);
        const auto seen = [&](double x) {
            const QVariantMap found = chart.inspectAt(x);
            return std::tuple(found["timestamp"].toLongLong(), found["snapX"].toDouble(), found["close"].toDouble());
        };
        const auto before = seen(200);

        // The auction arrives: the newest bar changes, and the view doesn't move.
        all << auction;
        QuoteSnapshot push = source.snapshot("600519.SH");
        push.timestamp = auction.timestamp + 3;
        push.lastPrice = auction.close;
        QSignalSpy redraws(&backend, &Backend::chartDataChanged);
        source.emitPush(push);
        QTRY_COMPARE(backend.currentCandles().size(), 401);
        QCOMPARE(backend.currentCandles().last(), auction); // The server's own.
        QTRY_VERIFY(!redraws.isEmpty());
        QCOMPARE(chart.rightOffset(), offset);
        QCOMPARE(seen(200), before);

        // Older bars come, and the first auction finds the day it belongs to.
        const qint64 oldest = backend.currentCandles().first().timestamp;
        QCOMPARE(oldest, all[199].timestamp);
        QSignalSpy history(&source, &QuoteSource::historyCandlesReceived);
        backend.loadOlderCandles();
        QTRY_COMPARE(backend.currentCandles(), all);
        QCOMPARE(history[0][3].toLongLong(), oldest);
        QCOMPARE(chart.rightOffset(), offset);
        QCOMPARE(seen(200), before);

        // What is read out is what is drawn: four bars a day, the auction in the last.
        chart.resetView();
        const QVariantMap last = chart.inspectAt(450);
        QCOMPARE(last["index"].toInt(), 479);
        QCOMPARE(last["timestamp"].toLongLong(), all[598].timestamp);
        QCOMPARE(last["high"].toDouble(), 1500.0);
        QCOMPARE(last["close"].toDouble(), 1450.0);
        QCOMPARE(last["volume"].toLongLong(), 200);
    }

    void barsEndByTheExchangesCalendar() {
        const auto at = [](const char *time) { return QDateTime::fromString(time, Qt::ISODate).toSecsSinceEpoch(); };
        using P = ChartPeriod;
        const auto open = at("2026-12-23T14:30:00Z"); // 09:30 in New York.
        QVERIFY(candles::sameBar("AAPL.US", P::Min5, open, open + 299));
        QVERIFY(!candles::sameBar("AAPL.US", P::Min5, open, open + 300));
        QVERIFY(!candles::sameBar("AAPL.US", P::Min5, open, open - 1));
        QVERIFY(candles::sameBar("AAPL.US", P::Min60, open, open + 3599));
        // The clocks go forward on 2026-03-08, so that day has 23 hours.
        QVERIFY(candles::sameBar("AAPL.US", P::Day, at("2026-03-08T05:00:00Z"), at("2026-03-09T03:59:59Z")));
        QVERIFY(!candles::sameBar("AAPL.US", P::Day, at("2026-03-08T05:00:00Z"), at("2026-03-09T04:00:00Z")));
        QVERIFY(candles::sameBar("700.HK", P::Week, at("2026-12-20T16:00:00Z"), at("2026-12-25T08:00:00Z")));
        QVERIFY(!candles::sameBar("700.HK", P::Week, at("2026-12-20T16:00:00Z"), at("2026-12-27T16:00:00Z")));
        QVERIFY(candles::sameBar("600519.SH", P::Month, at("2026-11-30T16:00:00Z"), at("2026-12-31T07:00:00Z")));
        QVERIFY(!candles::sameBar("600519.SH", P::Month, at("2026-11-30T16:00:00Z"), at("2026-12-31T16:00:00Z")));
    }

    void historyIsAskedForOnTheExchangesClock() {
        const auto local = [](const char *symbol, const char *utc) {
            return SymbolResolver::exchangeTime(symbol, QDateTime::fromString(utc, Qt::ISODate).toSecsSinceEpoch())
                .toString("yyyy-MM-dd HH:mm:ss");
        };
        QCOMPARE(local("600519.SH", "2026-12-22T16:00:00Z"), QString("2026-12-23 00:00:00"));
        QCOMPARE(local("700.HK", "2026-12-23T01:30:00Z"), QString("2026-12-23 09:30:00"));
        // Winter and summer time.
        QCOMPARE(local("AAPL.US", "2026-12-23T14:30:00Z"), QString("2026-12-23 09:30:00"));
        QCOMPARE(local("AAPL.US", "2026-07-01T13:30:00Z"), QString("2026-07-01 09:30:00"));
        QCOMPARE(local("AAPL.US", "2026-07-01T04:00:00Z"), QString("2026-07-01 00:00:00"));
    }

    void unknownClosesAreGatheredOnce() {
        FakeQuoteSource source;
        // The network drops right after connecting, before the first snapshot.
        connect(&source, &QuoteSource::connectionStateChanged, this, [&](ConnectionState state) {
            if (state == ConnectionState::Connected)
                source.setOffline(true);
        });
        Backend backend(&source);
        backend.setRetryDelays({400});
        backend.start();
        QTRY_COMPARE(source.quoteRequests.size(), 1);
        emit source.requestFailed("quotes", "Simulated failure");

        const auto pushFor = [&](int ms) {
            QElapsedTimer clock;
            for (clock.start(); clock.elapsed() < ms; QTest::qWait(5)) {
                for (const char *symbol : {"700.HK", "AAPL.US"}) {
                    QuoteSnapshot push = source.snapshot(symbol);
                    push.prevClose = 0;
                    source.emitPush(push);
                }
            }
        };
        // Pushes keep coming, and neither delay the request nor repeat it.
        pushFor(350);
        QCOMPARE(source.quoteRequests.size(), 2);
        QCOMPARE(QSet<QString>(source.quoteRequests[1].begin(), source.quoteRequests[1].end()), (QSet<QString>{"700.HK", "AAPL.US"}));
        emit source.requestFailed("quotes", "Simulated failure");
        pushFor(250);
        QCOMPARE(source.quoteRequests.size(), 2);
        pushFor(250);
        QCOMPARE(source.quoteRequests.size(), 3);
        emit source.quotesReceived({source.snapshot("700.HK"), source.snapshot("AAPL.US")});
        QVERIFY(backend.selectedHasChange());
    }

    void appearanceIsRemembered() {
        QTemporaryDir dir;
        const QString path = dir.filePath("prefs.json");
        QVERIFY(write(path, "{\"other\": true}"));
        {
            Backend backend(nullptr, dir.path());
            QCOMPARE(backend.appearanceMode(), 0);
            // The first switch is one the user can see, whatever the system has.
            backend.toggleAppearance(false);
            QCOMPARE(backend.appearanceMode(), 1);
            backend.toggleAppearance(false);
            QCOMPARE(backend.appearanceMode(), 2);
            backend.resetAppearanceToAuto();
            QCOMPARE(backend.appearanceMode(), 0);
            backend.toggleAppearance(true);
            QCOMPARE(backend.appearanceMode(), 2);
        }
        QCOMPARE(QJsonDocument::fromJson(read(path)).object(),
                 (QJsonObject{{"other", true}, {"appearanceMode", 2}, {"showOhlc", true}, {"showVolume", true}, {"logScale", true}, {"showCrosshair", true}, {"showWatermark", false}, {"ownColors", QJsonArray()}, {"rightMargin", 7}, {"verticalMargin", 8}, {"showLastPriceLine", true}, {"showDrawingTools", true}, {"drawingMagnet", false}, {"keepDrawingTool", false}, {"adjustType", "forward"}}));
        QCOMPARE(Backend(nullptr, dir.path()).appearanceMode(), 2);
        for (const char *broken : {"nonsense", "{\"appearanceMode\": 7}", "[1]"}) {
            QVERIFY(write(path, broken));
            QCOMPARE(Backend(nullptr, dir.path()).appearanceMode(), 0);
        }
        // What can't be read is kept, not written over by the next change.
        const auto aside = [&] { return QDir(dir.path()).entryList({"prefs.json.broken-*"}); };
        for (const QString &name : aside())
            QVERIFY(QFile::remove(dir.filePath(name)));
        QVERIFY(write(path, "{\"drawingDefaults\": "));
        Backend backend(nullptr, dir.path());
        QVERIFY(backend.errorMessage().contains("settings"));
        backend.setLogScale(false);
        QVERIFY(backend.errorMessage().isEmpty());
        QCOMPARE(aside().size(), 1);
        QCOMPARE(read(dir.filePath(aside()[0])), QByteArray("{\"drawingDefaults\": "));
        QVERIFY(!Backend(nullptr, dir.path()).logScale());
    }

    void drawingsSurviveARestart() {
        QTemporaryDir dir;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const auto line = [](const Backend &backend, int at) { return backend.currentDrawings().value(at).toMap(); };
        {
            Backend backend(nullptr, dir.path());
            backend.setChartPeriod(int(ChartPeriod::Intraday));
            backend.addHorizontalLine(1); // Not on the intraday chart.
            QVERIFY(!QFile::exists(dir.filePath("drawings.json")));
            backend.setChartPeriod(int(ChartPeriod::Day));
            QSignalSpy changes(&backend, &Backend::drawingsChanged);
            backend.addHorizontalLine(nan);
            backend.addTrendLine(100, 1, 100, 2);
            backend.addTrendLine(100, 1, 200, nan);
            QCOMPARE(changes.size(), 0);

            backend.addTrendLine(200, 2.5, 100, 1.5); // Later end first.
            backend.addHorizontalLine(410.5);
            QCOMPARE(changes.size(), 2);
            QVariantMap first = line(backend, 0);
            QCOMPARE(first.take("style").toMap()["width"].toInt(), 1);
            QCOMPARE(first, (QVariantMap{{"index", 0}, {"kind", "trend"}, {"period", 4}, {"price1", 1.5},
                                                    {"time1", 100LL}, {"price2", 2.5}, {"time2", 200LL},
                                                    {"offset", 0.0}, {"extendRight", false}}));

            // A trendline is its own period's; a horizontal line is on them all,
            // and is still known by its place among all of the symbol's.
            backend.setChartPeriod(int(ChartPeriod::Week));
            QCOMPARE(changes.size(), 3);
            QCOMPARE(backend.currentDrawings().size(), 1);
            QCOMPARE(line(backend, 0)["index"].toInt(), 1);
            QCOMPARE(line(backend, 0)["price1"].toDouble(), 410.5);
            backend.setChartPeriod(int(ChartPeriod::Intraday));
            QVERIFY(backend.currentDrawings().isEmpty());
            backend.setChartPeriod(int(ChartPeriod::Day));

            changes.clear();
            backend.updateHorizontalLine(0, 9); // That one is a trendline.
            backend.updateHorizontalLine(1, nan);
            backend.updateHorizontalLine(2, 9);
            backend.updateTrendLine(1, 1, 1, 2, 2);
            backend.updateTrendLine(0, 5, 1, 5, 2);
            backend.removeDrawing(-1);
            backend.removeDrawing(2);
            QCOMPARE(changes.size(), 0);
            backend.updateHorizontalLine(1, 420);
            backend.updateTrendLine(0, 300, 3, 150, 1);
            QCOMPARE(changes.size(), 2);

            backend.selectSymbol("AAPL.US");
            QCOMPARE(changes.size(), 3);
            QVERIFY(backend.currentDrawings().isEmpty());
            backend.addHorizontalLine(200);
            backend.removeDrawing(0);
            QVERIFY(backend.currentDrawings().isEmpty());
            backend.removeSymbol("700.HK");
        }
        const QJsonObject trend{{"period", 4}, {"t1", 150}, {"p1", 1}, {"t2", 300}, {"p2", 3}, {"extendRight", false}};
        QCOMPARE(QJsonDocument::fromJson(read(dir.filePath("drawings.json"))).object(),
                 (QJsonObject{{"700.HK", QJsonArray{trend, QJsonObject{{"period", 0}, {"p1", 420}}}}}));

        // Added again, the symbol has its lines back.
        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        backend.setChartPeriod(int(ChartPeriod::Day));
        backend.start();
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Connected));
        backend.addAndSelectSymbol("700.HK");
        QTRY_COMPARE(backend.selectedSymbol(), QString("700.HK"));
        QCOMPARE(backend.currentDrawings().size(), 2);
        QCOMPARE(line(backend, 0)["time1"].toLongLong(), 150);
        QCOMPARE(line(backend, 1)["price1"].toDouble(), 420.0);
    }

    void ohlcPreferenceIsRemembered() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QVERIFY(backend.showOhlc());
            QSignalSpy changes(&backend, &Backend::showOhlcChanged);
            backend.toggleShowOhlc();
            QVERIFY(!backend.showOhlc());
            QCOMPARE(changes.size(), 1);
        }
        Backend backend(nullptr, dir.path());
        QVERIFY(!backend.showOhlc());
        backend.toggleAppearance(false); // Which saves the same file.
        QVERIFY(!Backend(nullptr, dir.path()).showOhlc());
    }

    void crosshairAndWatermarkPreferencesAreRemembered() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QVERIFY(backend.showCrosshair() && !backend.showWatermark());
            QSignalSpy crosshair(&backend, &Backend::showCrosshairChanged);
            QSignalSpy watermark(&backend, &Backend::showWatermarkChanged);
            backend.toggleShowCrosshair();
            QVERIFY(!backend.showCrosshair() && !backend.showWatermark());
            backend.toggleShowWatermark();
            QVERIFY(!backend.showCrosshair() && backend.showWatermark());
            QCOMPARE(crosshair.size(), 1);
            QCOMPARE(watermark.size(), 1);
        }
        Backend backend(nullptr, dir.path());
        QVERIFY(!backend.showCrosshair() && backend.showWatermark());
    }

    void ownColorsAreRemembered() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QSignalSpy changes(&backend, &Backend::ownColorsChanged);
            for (const char *code : {"#ff8800", "#FF8800", "#12", "orange", "", "#000000"})
                backend.addOwnColor(code);
            QCOMPARE(backend.ownColors(), (QStringList{"#FF8800", "#000000"}));
            QCOMPARE(changes.size(), 2);
            for (int i = 0; i < 9; ++i)
                backend.addOwnColor(QString("#00000%1").arg(i));
            QCOMPARE(backend.ownColors().size(), 8);
            backend.removeOwnColor(8);
            backend.removeOwnColor(-1);
            QCOMPARE(backend.ownColors().size(), 8);
            while (backend.ownColors().size() > 2)
                backend.removeOwnColor(2);
            backend.removeOwnColor(0);
        }
        QCOMPARE(Backend(nullptr, dir.path()).ownColors(), QStringList{"#000000"});
        QVERIFY(write(dir.filePath("prefs.json"), "{\"ownColors\": [\"#abcdef\", 3, \"red\", \"#ABCDEF\"]}"));
        QCOMPARE(Backend(nullptr, dir.path()).ownColors(), QStringList{"#ABCDEF"});
    }

    void marginsAreRemembered() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QCOMPARE(backend.rightMargin(), 7);
            QCOMPARE(backend.verticalMargin(), 8);
            backend.setRightMargin(20);
            backend.setVerticalMargin(99);
        }
        QCOMPARE(Backend(nullptr, dir.path()).rightMargin(), 20);
        QCOMPARE(Backend(nullptr, dir.path()).verticalMargin(), 30);
        QVERIFY(write(dir.filePath("prefs.json"), "{\"rightMargin\": -5, \"verticalMargin\": \"much\"}"));
        QCOMPARE(Backend(nullptr, dir.path()).rightMargin(), 0);
        QCOMPARE(Backend(nullptr, dir.path()).verticalMargin(), 8);
    }

    void marginsAreSharesOfTheChart() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(2000));
        const auto close = [](double share, double wanted, double off) { return std::abs(share - wanted) <= off; };
        // As much at every zoom, from beside the newest candle or from the left, and at every width.
        for (int percent : {0, 7, 20, 50}) {
            chart.setRightMargin(percent);
            for (double width : {1000.0, 600.0}) {
                chart.setSize({width, 500});
                for (double steps : {0.0, -4.0, 8.0}) {
                    chart.resetView();
                    chart.zoomAt(width - 68, steps);
                    const double step = std::max(2, qRound(chart.barStep()));
                    QVERIFY(close(-chart.rightOffset() * step, (width - 68) * percent / 100, step));
                    QVERIFY(!chart.awayFromLatest());
                }
                chart.resetView();
                chart.zoomAt(0, -4);
                const double step = std::max(2, qRound(chart.barStep()));
                QVERIFY(close(-chart.rightOffset() * step, (width - 68) * percent / 100, step));
            }
        }
        // Nor does it matter where beside the newest candle the pointer is.
        chart.setSize({626, 500}); // 558 of them for the candles.
        for (int fromRight = 0; fromRight <= 272; fromRight += 4) {
            chart.setRightMargin(50);
            chart.resetView();
            QCOMPARE(chart.rightOffset(), -34);
            chart.zoomAt(558 - fromRight, 1);
            QCOMPARE(chart.rightOffset(), -31);
            chart.setRightMargin(0);
            QCOMPARE(chart.rightOffset(), 0);
        }
        // Back from a look closer it rests again, and so follows both the width and the setting,
        // which looking up and down doesn't end either.
        chart.setSize({1000, 500});
        chart.setRightMargin(7);
        chart.resetView();
        chart.zoomAt(400, 1);
        chart.zoomAt(400, -1);
        chart.scalePriceAxis(20);
        chart.pan(0, 10);
        QCOMPARE(chart.rightOffset(), -8);
        chart.setSize({1932, 500});
        QCOMPARE(chart.rightOffset(), -16);
        chart.setRightMargin(20);
        QCOMPARE(chart.rightOffset(), -47);
        // A slow drag gets somewhere from there.
        for (int i = 0; i < 80; ++i)
            chart.pan(1);
        QCOMPARE(chart.rightOffset(), -37);
        // A view of older candles stays where it is.
        chart.resetView();
        chart.pan(2000);
        const int offset = chart.rightOffset();
        QVERIFY(offset > 0);
        chart.setRightMargin(10);
        QCOMPARE(chart.rightOffset(), offset);

        // With no room at all the lowest candle is still seen, though it is flat.
        CandleChartItem flat;
        flat.setSize({1000, 500});
        flat.setPeriod(4);
        flat.setShowVolume(false);
        flat.setShowLastPriceLine(false);
        flat.setVerticalMargin(0);
        flat.setUpColor("#ff0000");
        flat.setCandles({{1704038400, 20, 21, 19, 20, 1, 1}, {1704124800, 10, 10, 10, 10, 1, 1}});
        QCOMPARE(render(flat).pixelColor(int(flat.inspectAt(1000)["snapX"].toDouble()), 479), QColor("#ff0000"));

        // Above and below the prices, with more below for the volume.
        chart.setSize({1000, 500});
        chart.resetView();
        for (bool volume : {false, true}) {
            chart.setShowVolume(volume);
            for (int percent : {0, 8, 30}) {
                chart.setVerticalMargin(percent);
                double high = 0, low = 1e9;
                for (int x = 0; x < 932; x += 4) {
                    const QVariantMap bar = chart.inspectAt(x);
                    high = std::max(high, bar["high"].toDouble());
                    low = std::min(low, bar["low"].toDouble());
                }
                QVERIFY(close(chart.mapHorizontal(high)["y"].toDouble(), 480 * percent / 100.0, 0.5));
                QVERIFY(close(480 - chart.mapHorizontal(low)["y"].toDouble(), 480 * (percent / 100.0 + (volume ? 0.09 : 0)), 0.5));
            }
        }
    }

    void lastPriceLineCanBeLeftOut() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QVERIFY(backend.showLastPriceLine());
            backend.toggleShowLastPriceLine();
        }
        QVERIFY(!Backend(nullptr, dir.path()).showLastPriceLine());

        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(200));
        const QImage with = render(chart);
        chart.setShowLastPriceLine(false);
        const QImage without = render(chart);
        // Gone from the candles, while the axis still has its price.
        const QRect plot(0, 0, int(chart.plotGeometry()["right"].toDouble()), 500);
        const QRect axis(plot.width(), 0, 1000 - plot.width(), 500);
        QVERIFY(with.copy(plot) != without.copy(plot));
        QCOMPARE(with.copy(axis), without.copy(axis));
    }

    void drawingKindsAreKept() {
        QTemporaryDir dir;
        const QString path = dir.filePath("drawings.json");
        // The first two as they were saved before there were rectangles. A
        // horizontal line is never one, nor does a rectangle go on.
        QVERIFY(write(path, R"({"700.HK": [{"period": 4, "t1": 1, "p1": 1, "t2": 2, "p2": 2}, {"period": 0, "p1": 7},
            {"period": 4, "t1": 1, "p1": 1, "t2": 2, "p2": 2, "rect": true, "extendRight": true}, {"period": 0, "p1": 8, "rect": true, "extendRight": true}]})"));
        const auto kinds = [](const Backend &backend) {
            QStringList all;
            for (const QVariant &each : backend.currentDrawings()) {
                const QVariantMap drawing = each.toMap();
                all << drawing["kind"].toString().first(1) + QString(drawing["extendRight"].toBool() ? ">" : "");
            }
            return all;
        };
        {
            Backend backend(nullptr, dir.path());
            backend.setChartPeriod(4);
            QCOMPARE(kinds(backend), (QStringList{"t>", "h", "r", "h"}));
            backend.addTrendLine(1, 1, 2, 2);
            backend.addTrendLine(1, 1, 2, 2, true);
            backend.addShape("rect", 20, 5, 10, 6);
            QCOMPARE(kinds(backend), (QStringList{"t>", "h", "r", "h", "t", "t>", "r"}));

            QSignalSpy changes(&backend, &Backend::drawingsChanged);
            backend.updateTrendLine(2, 3, 3, 4, 4); // Each is only changed as what it is.
            backend.updateHorizontalLine(2, 3);
            backend.updateShape(0, "rect", 3, 3, 4, 4);
            backend.updateShape(1, "rect", 3, 3, 4, 4);
            toggleExtend(backend, 1);
            toggleExtend(backend, 2);
            toggleExtend(backend, -1);
            toggleExtend(backend, 7);
            backend.addShape("rect", 5, 1, 5, 2);
            backend.addShape("rect", 5, 1, 6, 1); // No height.
            backend.updateShape(2, "rect", 5, 1, 6, 1);
            QCOMPARE(changes.size(), 0);
            QVERIFY(backend.canUndoDrawing());

            backend.updateTrendLine(0, 3, 4, 4, 4); // A line may well be level.
            backend.updateShape(6, "rect", 40, 1, 30, 2);
            toggleExtend(backend, 4);
            toggleExtend(backend, 5);
            QCOMPARE(changes.size(), 4);
        }
        Backend backend(nullptr, dir.path());
        backend.setChartPeriod(4);
        QCOMPARE(kinds(backend), (QStringList{"t>", "h", "r", "h", "t>", "t", "r"}));
        const QVariantMap rect = backend.currentDrawings().last().toMap();
        QCOMPARE(rect["time1"].toLongLong(), 30);
        QCOMPARE(rect["price1"].toDouble(), 2.0);
    }

    void otherShapesAreKept() {
        QTemporaryDir dir;
        const auto kinds = [](const Backend &backend) {
            QStringList all;
            for (const QVariant &each : backend.currentDrawings())
                all << each.toMap()["kind"].toString();
            return all;
        };
        QVariantList saved;
        {
            Backend backend(nullptr, dir.path());
            backend.setChartPeriod(4);
            backend.addShape("vline", 7, 5, 9, 6);
            backend.addShape("channel", 20, 5, 10, 6, -2);
            backend.addShape("fib", 10, 5, 20, 6, 3, true);
            backend.addHorizontalLine(4);
            QSignalSpy changes(&backend, &Backend::drawingsChanged);
            backend.addShape("channel", 10, 5, 20, 6); // No height,
            backend.addShape("fib", 10, 5, 20, 5);
            backend.addShape("circle", 10, 5, 20, 6); // or not known.
            backend.updateShape(1, "fib", 10, 5, 20, 6);
            toggleExtend(backend, 0);
            QCOMPARE(changes.size(), 0);
            toggleExtend(backend, 1);
            backend.updateShape(1, "channel", 10, 6, 20, 5, 3);
            saved = backend.currentDrawings();
            QCOMPARE(saved[0].toMap()["time2"].toLongLong(), 7);
            QCOMPARE(saved[1].toMap()["offset"].toDouble(), 3.0);
            QVERIFY(saved[1].toMap()["extendRight"].toBool() && saved[2].toMap()["extendRight"].toBool());
            QCOMPARE(saved[2].toMap()["offset"].toDouble(), 0.0);
        }
        Backend backend(nullptr, dir.path());
        backend.setChartPeriod(4);
        QCOMPARE(backend.currentDrawings(), saved);

        // Clearing takes what is on this chart, the horizontal line with it, in one step.
        backend.setChartPeriod(5);
        backend.addShape("rect", 1, 1, 2, 2);
        backend.setChartPeriod(4);
        backend.clearDrawings();
        QVERIFY(backend.currentDrawings().isEmpty());
        backend.undoDrawing();
        QCOMPARE(kinds(backend), (QStringList{"vline", "channel", "fib", "hline"}));
        backend.clearDrawings();
        backend.setChartPeriod(5);
        QCOMPARE(kinds(backend), QStringList{"rect"});
    }

    void drawingStylesAreKept() {
        QTemporaryDir dir;
        const auto drawing = [](const Backend &backend, int at) { return backend.currentDrawings().value(at).toMap(); };
        const auto style = [&](const Backend &backend, int at) { return drawing(backend, at)["style"].toMap(); };
        const auto shown = [&](const Backend &backend, int at) {
            QStringList all;
            for (const QVariant &level : style(backend, at)["levels"].toList())
                if (level.toMap()["shown"].toBool())
                    all << QString::number(level.toMap()["ratio"].toDouble());
            return all.join(' ');
        };
        const QString usual = "0 0.236 0.382 0.5 0.618 0.786 1";
        {
            Backend backend(nullptr, dir.path());
            backend.setChartPeriod(4);
            ChartController &chart = *backend.primaryChart();
            backend.addShape("fib", 10, 5, 20, 6, 0, true);
            backend.addShape("rect", 10, 5, 20, 6);
            backend.addTrendLine(10, 5, 20, 6);
            QCOMPARE(shown(backend, 0), usual);
            const QVariantMap plain = style(backend, 1);

            // The next of the kind is like the last one that was changed, the others stay.
            backend.styleDrawing(1, {{"color", 2}, {"width", 3}, {"dashed", true}});
            backend.styleDrawing(2, {{"extendRight", true}});
            QVariantList levels = style(backend, 0)["levels"].toList();
            levels[1] = QVariantMap{{"ratio", 0.25}, {"shown", true}};
            levels[3] = QVariantMap{{"ratio", 0.5}, {"shown", false}};
            backend.styleDrawing(0, {{"levels", levels}, {"extendRight", false}});
            backend.addShape("rect", 30, 5, 40, 6);
            QCOMPARE(style(backend, 3), style(backend, 1));
            QCOMPARE(style(backend, 3)["color"].toInt(), 2);
            QCOMPARE(style(backend, 2), plain);
            QCOMPARE(shown(backend, 0), QString("0 0.25 0.382 0.618 0.786 1"));
            // A trendline that goes on is a ray, which is another tool.
            QVERIFY(!chart.drawingDefaults()["trend"].toMap()["extendRight"].toBool());
            QVERIFY(!chart.drawingDefaults()["fib"].toMap()["extendRight"].toBool());

            // One of the two stays, and nothing is out of range.
            backend.styleDrawing(3, {{"border", false}, {"fill", false}, {"width", 9}, {"color", 7}});
            QVERIFY(style(backend, 3)["border"].toBool() != style(backend, 3)["fill"].toBool());
            QCOMPARE(style(backend, 3)["width"].toInt(), 3);
            QCOMPARE(style(backend, 3)["color"].toInt(), -1);
            backend.undoDrawing();
            QCOMPARE(style(backend, 3), style(backend, 1));
            // A copy is like what it was made of, and moving changes no style.
            chart.copyDrawing(1, 50, 5, 60, 6);
            backend.updateShape(1, "rect", 11, 5, 21, 6);
            QCOMPARE(style(backend, 4), style(backend, 1));
            QCOMPARE(style(backend, 1)["color"].toInt(), 2);
            backend.styleDrawing(3, {{"width", 2}});
            // A code is kept as it is, black and white too, and what is none is the usual.
            for (const char *code : {"#000000", "#ffffff", "#12ab34"}) {
                backend.styleDrawing(4, {{"color", code}});
                QCOMPARE(style(backend, 4)["color"].toString(), QString(code));
            }
            backend.styleDrawing(4, {{"width", 1}});
            backend.styleDrawing(2, {{"color", "#12"}, {"color2", "#ffffff"}});
            QCOMPARE(style(backend, 2)["color2"].toInt(), -1); // Which only a ratio has.
            backend.undoDrawing();
            backend.styleDrawing(3, {{"width", 2}});
            backend.toggleKeepDrawingTool();
        }
        Backend backend(nullptr, dir.path());
        backend.setChartPeriod(4);
        QVERIFY(backend.keepDrawingTool());
        QCOMPARE(style(backend, 4)["color"].toString(), QString("#12ab34"));
        // A retracement never has neither its levels nor the line between its points.
        QVariantList none = style(backend, 0)["levels"].toList();
        for (QVariant &level : none)
            level = QVariantMap{{"ratio", level.toMap()["ratio"]}, {"shown", false}};
        backend.styleDrawing(0, {{"levels", none}, {"joined", false}});
        QVERIFY(style(backend, 0)["joined"].toBool());
        backend.undoDrawing();
        backend.styleDrawing(0, {{"joined", true}, {"levels", style(backend, 0)["levels"]}});
        QCOMPARE(style(backend, 1)["color"].toInt(), 2);
        QCOMPARE(shown(backend, 0), QString("0 0.25 0.382 0.618 0.786 1"));
        backend.addShape("rect", 70, 5, 80, 6);
        QCOMPARE(style(backend, 5)["width"].toInt(), 2);
        const QVariantMap fib = backend.primaryChart()->drawingDefaults()["fib"].toMap();
        QCOMPARE(fib["style"].toMap(), style(backend, 0));
        QVERIFY(!fib["extendRight"].toBool());

        // The levels alone, and then everything.
        backend.styleDrawing(0, {{"color", 1}});
        backend.styleDrawing(0, {{"levels", QVariantList()}});
        QCOMPARE(shown(backend, 0), usual);
        QCOMPARE(style(backend, 0)["color"].toInt(), 1);
        backend.primaryChart()->resetDrawingStyle(0);
        QCOMPARE(style(backend, 0)["color"].toInt(), -1);
        QVERIFY(drawing(backend, 0)["extendRight"].toBool());
        const QJsonObject preferences = QJsonDocument::fromJson(read(dir.filePath("prefs.json"))).object();
        QCOMPARE(preferences["drawingDefaults"].toObject().keys(), QStringList{"rect"});
    }

    void ratiosHaveAStopAndATarget() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            backend.setChartPeriod(4);
            QSignalSpy changes(&backend, &Backend::drawingsChanged);
            backend.addShape("ratio", 10, 100, 20, 95, -3); // Both on one side,
            backend.addShape("ratio", 10, 100, 20, 95, 0);  // no target,
            backend.addShape("ratio", 10, 100, 20, 100, 5); // or no risk.
            backend.addShape("ratio", 10, 100, 10, 95, 5);
            QCOMPARE(changes.size(), 0);
            backend.addShape("ratio", 10, 100, 20, 95, 10, true);
            backend.addShape("ratio", 20, 100, 10, 104, -8); // Short, and drawn to the left.
            backend.updateShape(0, "ratio", 10, 100, 20, 101, 10);
            QCOMPARE(changes.size(), 2);
        }
        Backend backend(nullptr, dir.path());
        backend.setChartPeriod(4);
        const QVariantMap longer = backend.currentDrawings()[0].toMap();
        const QVariantMap shorter = backend.currentDrawings()[1].toMap();
        QCOMPARE(longer["kind"].toString(), QString("ratio"));
        QCOMPARE(longer["offset"].toDouble(), 10.0);
        QVERIFY(!longer["extendRight"].toBool());
        QCOMPARE(shorter["time1"].toLongLong(), 10);
        QCOMPARE(shorter["price1"].toDouble(), 100.0);
        QCOMPARE(shorter["price2"].toDouble(), 104.0);
    }

    void drawingsAreUndone() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path());
        backend.undoDrawing();
        backend.setChartPeriod(4);
        QVERIFY(!backend.canUndoDrawing());
        QList<QVariantList> states{backend.currentDrawings()};
        const QList<std::function<void()>> steps{
            [&] { backend.addHorizontalLine(5); },
            [&] { backend.addTrendLine(1, 1, 2, 2); },
            [&] { backend.addShape("rect", 1, 1, 2, 2); },
            [&] { toggleExtend(backend, 1); },
            [&] { backend.updateHorizontalLine(0, 6); },
            [&] { backend.updateTrendLine(1, 1, 3, 2, 4); },
            [&] { backend.updateShape(2, "rect", 1, 3, 2, 4); },
            [&] { backend.removeDrawing(1); },
        };
        for (const auto &step : steps) {
            step();
            QVERIFY(backend.currentDrawings() != states.last());
            states << backend.currentDrawings();
        }
        backend.updateHorizontalLine(0, 6); // Nothing new, so nothing to undo.
        backend.removeDrawing(9);
        while (states.size() > 1) {
            states.removeLast();
            QVERIFY(backend.canUndoDrawing());
            backend.undoDrawing();
            QCOMPARE(backend.currentDrawings(), states.last());
            Backend saved(nullptr, dir.path());
            saved.setChartPeriod(4);
            QCOMPARE(saved.currentDrawings(), states.last());
        }
        QVERIFY(!backend.canUndoDrawing());

        // Only so many, and only for the symbol and period on show.
        for (int i = 1; i <= 60; ++i)
            backend.addHorizontalLine(i);
        for (int i = 0; i < 60; ++i)
            backend.undoDrawing();
        QCOMPARE(backend.currentDrawings().size(), 10);
        backend.addHorizontalLine(1);
        backend.setChartPeriod(5);
        QVERIFY(!backend.canUndoDrawing());
        backend.addHorizontalLine(2);
        backend.selectSymbol("AAPL.US");
        QVERIFY(!backend.canUndoDrawing());
        backend.undoDrawing();
        backend.selectSymbol("700.HK");
        QCOMPARE(backend.currentDrawings().size(), 12);
    }

    void chartsOfAGroupShareTheirSymbol() {
        QTemporaryDir dir;
        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        backend.setDebounceInterval(20);
        backend.setCandleIntervals(100, 50);
        ChartController &day = *backend.primaryChart();
        day.setPeriod(int(ChartPeriod::Day));
        const auto hour = backend.createChart(nullptr, ChartPeriod::Min60);
        const auto twin = backend.createChart(nullptr, ChartPeriod::Min60);
        const auto minute = backend.createChart();
        const auto elsewhere = backend.createGroup();
        const auto other = backend.createChart(elsewhere.get(), ChartPeriod::Day);
        QVERIFY(other->symbol().isEmpty());
        elsewhere->select("MSFT.US"); // Not listed.
        QVERIFY(elsewhere->symbol().isEmpty());
        elsewhere->select("AAPL.US");
        QCOMPARE(day.symbol(), QString("700.HK"));

        // The same candles are asked for once, however many charts show them.
        backend.start();
        const auto sorted = [&] {
            QStringList all = source.candleRequests;
            all.sort();
            return all;
        };
        QTRY_VERIFY(hour->candles().size() == 120 && day.candles().size() == 120 && other->candles().size() == 120 && minute->intraday().size() == 180);
        QCOMPARE(twin->candles(), hour->candles());
        QCOMPARE(twin->candles().constData(), hour->candles().constData());
        const auto once = [&](const QString &symbol, int count) {
            return QStringList{QString("candles:%1:3:0:%2").arg(symbol).arg(count), QString("candles:%1:4:0:%2").arg(symbol).arg(count)};
        };
        QTest::qWait(60); // Nor again once the selection, which was just made, settles.
        QCOMPARE(sorted(), once("700.HK", 1000) << "candles:AAPL.US:4:0:1000");
        QCOMPARE(source.intradayRequests, QStringList{"700.HK"});
        QTRY_VERIFY(backend.selectedSubscribed());
        QTest::qWait(250);

        // A push reaches all of them, each drawn once, and is compared once for each period.
        source.candleRequests.clear();
        QSignalSpy dayDraws(&day, &ChartController::chartDataChanged), hourDraws(hour.get(), &ChartController::chartDataChanged),
            twinDraws(twin.get(), &ChartController::chartDataChanged), otherDraws(other.get(), &ChartController::chartDataChanged);
        QuoteSnapshot push = source.snapshot("700.HK");
        push.lastPrice += 0.1;
        source.emitPush(push);
        push.lastPrice += 0.1;
        ++push.volume;
        source.emitPush(push);
        for (const ChartController *chart : {&day, hour.get(), twin.get()})
            QCOMPARE(chart->candles().last().close, push.lastPrice);
        source.setOffline(true); // The comparison would bring news of its own.
        QTRY_COMPARE(dayDraws.size(), 1);
        QCOMPARE(hourDraws.size(), 1);
        QCOMPARE(twinDraws.size(), 1);
        QCOMPARE(otherDraws.size(), 0);
        QTRY_COMPARE(sorted(), once("700.HK", 2));
        for (const QString &context : once("700.HK", 2))
            emit source.requestFailed(context, "Simulated failure"); // Or they would still be under way.
        source.setOffline(false);

        // Another period of one, drawn at once, doesn't hold up the others.
        twin->setPeriod(int(ChartPeriod::Week));
        QCOMPARE(hour->period(), int(ChartPeriod::Min60));
        QTRY_COMPARE(twin->candles().size(), 120);
        QTest::qWait(250);
        dayDraws.clear();
        push.lastPrice += 0.1;
        source.emitPush(push);
        twin->setPeriod(int(ChartPeriod::Min60));
        QTRY_COMPARE(dayDraws.size(), 1);

        // Hidden, all of it waits for the window.
        QTest::qWait(250);
        source.candleRequests.clear();
        source.setOffline(true);
        backend.setWindowState(false, false);
        dayDraws.clear();
        hourDraws.clear();
        push.lastPrice += 0.1;
        source.emitPush(push);
        QTest::qWait(250);
        QVERIFY(source.candleRequests.isEmpty() && dayDraws.isEmpty() && hourDraws.isEmpty());
        backend.setWindowState(true, true);
        QCOMPARE(sorted(), once("700.HK", 2));
        QCOMPARE(dayDraws.size(), 1);
        QCOMPARE(hourDraws.size(), 1);

        // After a reconnect all are loaded whole again.
        source.candleRequests.clear();
        source.intradayRequests.clear();
        backend.retryConnection();
        QTRY_VERIFY(source.candleRequests.size() >= 3);
        QTest::qWait(60);
        QCOMPARE(sorted(), once("700.HK", 1000) << "candles:AAPL.US:4:0:1000");
        QCOMPARE(source.intradayRequests, QStringList{"700.HK"});
        QTRY_VERIFY(backend.selectedSubscribed());

        // One selection for the group, and the other group's stays.
        QTest::qWait(250);
        source.candleRequests.clear();
        backend.selectSymbol("600519.SH");
        for (const ChartController *chart : {&day, hour.get(), twin.get(), minute.get()})
            QCOMPARE(chart->symbol(), QString("600519.SH"));
        QCOMPARE(hour->name(), backend.selectedName());
        QCOMPARE(other->symbol(), QString("AAPL.US"));
        QVERIFY(source.candleRequests.isEmpty());
        QTRY_VERIFY(hour->candles().size() == 120 && day.candles().size() == 120 && minute->intraday().size() == 180);
        QCOMPARE(sorted(), once("600519.SH", 1000));

        // Only the primary chart's adjustment is the one to remember.
        hour->setAdjustType(int(AdjustType::None));
        QCOMPARE(day.adjustType(), int(AdjustType::Forward));
        QCOMPARE(twin->adjustType(), int(AdjustType::Forward));
        QCOMPARE(backend.createChart()->adjustType(), int(AdjustType::Forward));
        QVERIFY(!QFile::exists(dir.filePath("prefs.json")));
        day.setAdjustType(int(AdjustType::None));
        QCOMPARE(twin->adjustType(), int(AdjustType::Forward));
        QCOMPARE(backend.createChart()->adjustType(), int(AdjustType::None));
        QCOMPARE(QJsonDocument::fromJson(read(dir.filePath("prefs.json"))).object()["adjustType"].toString(), QString("none"));
    }

    // While one chart's symbol settles, another chart goes on.
    void chartsWaitForTheirOwnSelection() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setCandleIntervals(20, 20);
        const auto group = backend.createGroup();
        group->select("AAPL.US");
        const auto day = backend.createChart(group.get(), ChartPeriod::Day);
        const auto minute = backend.createChart(group.get());
        backend.setDebounceInterval(10);
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        backend.start();
        QTRY_VERIFY(!backend.currentIntraday().isEmpty());
        backend.selectSymbol("AAPL.US");
        backend.selectSymbol("700.HK");
        QTRY_VERIFY(!day->candles().isEmpty() && !minute->intraday().isEmpty());
        QTRY_VERIFY(backend.selectedSubscribed());
        backend.setDebounceInterval(60000);
        backend.selectSymbol("600519.SH");
        source.candleRequests.clear();
        source.intradayRequests.clear();
        QuoteSnapshot push = source.snapshot("AAPL.US");
        push.timestamp += 60;
        source.emitPush(push);
        QCOMPARE(source.intradayRequests, QStringList{"AAPL.US"});
        QTRY_COMPARE(source.candleRequests, QStringList{"candles:AAPL.US:4:0:2"});

        // A failure is worth a word only for a chart that is shown.
        source.setOffline(true);
        emit source.requestFailed("candles:700.HK:4:0:1000", "Simulated failure");
        QVERIFY(backend.errorMessage().isEmpty());
        emit source.requestFailed("candles:AAPL.US:4:0:1000", "Simulated failure");
        QVERIFY(!backend.errorMessage().isEmpty());
        // It isn't the primary chart's to take back.
        backend.setAdjustType(int(AdjustType::None));
        QVERIFY(!backend.errorMessage().isEmpty());
        day->setAdjustType(int(AdjustType::None));
        QVERIFY(backend.errorMessage().isEmpty());

        // Older candles that failed rest for themselves.
        day->setAdjustType(int(AdjustType::Forward));
        source.setOffline(false);
        source.setFailNextFetch(true);
        day->loadOlderCandles();
        QSignalSpy redraws(day.get(), &ChartController::chartDataChanged), others(&backend, &Backend::chartDataChanged);
        QTRY_COMPARE(redraws.size(), 1);
        QCOMPARE(others.size(), 0);
        day->loadOlderCandles();
        QTRY_COMPARE(day->candles().size(), 239);
    }

    void chartsShareTheirDrawings() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path());
        ChartController &day = *backend.primaryChart();
        day.setPeriod(int(ChartPeriod::Day));
        const auto hour = backend.createChart(nullptr, ChartPeriod::Min60);
        const auto elsewhere = backend.createGroup();
        elsewhere->select("AAPL.US");
        const auto other = backend.createChart(elsewhere.get(), ChartPeriod::Day);
        const auto ids = [](const ChartController &chart) {
            QList<int> all;
            for (const QVariant &each : chart.drawings())
                all << each.toMap()["index"].toInt();
            return all;
        };
        const auto price = [](const ChartController &chart, int at) { return chart.drawings().value(at).toMap()["price1"].toDouble(); };

        // A horizontal line is on both at once, a trendline on its own period only.
        QSignalSpy hourChanges(hour.get(), &ChartController::drawingsChanged), otherChanges(other.get(), &ChartController::drawingsChanged);
        day.addHorizontalLine(5);
        QCOMPARE(hourChanges.size(), 1);
        QCOMPARE(hour->drawings(), day.drawings());
        day.addTrendLine(1, 1, 2, 2);
        hour->addTrendLine(1, 3, 2, 4);
        QCOMPARE(ids(day), (QList<int>{0, 1}));
        QCOMPARE(ids(*hour), (QList<int>{0, 2}));
        QVERIFY(other->drawings().isEmpty() && otherChanges.isEmpty());

        // What one removes or takes back changes nothing about the other's.
        day.removeDrawing(1);
        QCOMPARE(ids(*hour), (QList<int>{0, 2}));
        hour->updateTrendLine(2, 1, 7, 2, 8);
        QCOMPARE(price(*hour, 1), 7.0);
        day.undoDrawing();
        QCOMPARE(ids(day), (QList<int>{0, 1}));
        QCOMPARE(price(*hour, 1), 7.0);
        hour->undoDrawing();
        QCOMPARE(price(*hour, 1), 3.0);
        QCOMPARE(ids(day), (QList<int>{0, 1}));

        // An id isn't used again, and the order is the same in the file.
        day.undoDrawing();
        day.addTrendLine(1, 5, 2, 6);
        QCOMPARE(ids(day), (QList<int>{0, 3}));
        day.clearDrawings();
        day.undoDrawing();
        const QJsonArray saved = QJsonDocument::fromJson(read(dir.filePath("drawings.json"))).object()["700.HK"].toArray();
        QCOMPARE(saved.size(), 3);
        QCOMPARE(saved[1]["period"].toInt(), 3);
        QVERIFY(!saved[0].toObject().contains("id"));

        // A change that the other has changed since is passed over, for the one before it.
        day.updateHorizontalLine(0, 6);
        hour->updateHorizontalLine(0, 7);
        QVERIFY(day.canUndoDrawing());
        day.undoDrawing(); // Of its trendline.
        QCOMPARE(price(day, 0), 7.0);
        QCOMPARE(ids(day), QList<int>{0});
        day.undoDrawing(); // The horizontal line isn't as it was drawn either.
        QVERIFY(!day.canUndoDrawing());
        QCOMPARE(price(day, 0), 7.0);
        hour->undoDrawing();
        QCOMPARE(price(day, 0), 6.0);

        // What was cleared comes back in its place, and the other's newer line stays.
        day.addTrendLine(1, 1, 2, 2);
        day.clearDrawings();
        hour->addHorizontalLine(9);
        day.undoDrawing();
        QCOMPARE(ids(day), (QList<int>{0, 4, 5}));
        hour->removeDrawing(5);
        day.undoDrawing();
        QCOMPARE(ids(day), QList<int>{0});
        day.setPeriod(int(ChartPeriod::Week));
        QVERIFY(!day.canUndoDrawing() && hour->canUndoDrawing());
    }

    // What another chart made of a drawing stays, also when it looks like what this
    // chart once made of it.
    void undoPassesOverWhatAnotherChartChanged() {
        Backend backend;
        ChartController &day = *backend.primaryChart();
        day.setPeriod(int(ChartPeriod::Day));
        const auto hour = backend.createChart(nullptr, ChartPeriod::Min60);
        day.addTrendLine(1, 1, 2, 2);
        day.addHorizontalLine(5);
        day.updateHorizontalLine(1, 6);
        hour->updateHorizontalLine(1, 5);
        const QVariantList shared = hour->drawings();
        day.undoDrawing(); // The trendline, as the only one that is still as this chart left it.
        QCOMPARE(day.drawings(), shared);
        QVERIFY(!day.canUndoDrawing());

        // Also when the other put it back as it was, and it is told at once.
        hour->undoDrawing();
        day.addHorizontalLine(5);
        const int line = day.drawings().last().toMap()["index"].toInt();
        bool undoable = true;
        connect(&day, &ChartController::drawingsChanged, this, [&] { undoable = day.canUndoDrawing(); });
        hour->updateHorizontalLine(line, 6);
        QVERIFY(!undoable);
        hour->updateHorizontalLine(line, 5);
        const QVariantList back = day.drawings();
        day.undoDrawing();
        QVERIFY(!day.canUndoDrawing());
        QCOMPARE(day.drawings(), back);
        // Which takes nothing from the one who did.
        hour->undoDrawing();
        hour->undoDrawing();
        QCOMPARE(day.drawings(), back);
        // Another drawing's steps can still be undone.
        day.addTrendLine(1, 1, 2, 2);
        day.updateHorizontalLine(line, 7);
        hour->updateHorizontalLine(line, 6);
        hour->updateHorizontalLine(line, 7);
        QVERIFY(undoable);
        day.undoDrawing();
        QVERIFY(!undoable);
        QCOMPARE(day.drawings().size(), back.size());
        QCOMPARE(day.drawings().last().toMap()["price1"].toDouble(), 7.0);
        hour->removeDrawing(line);
        hour->updateHorizontalLine(1, 6);

        // They stay before and after the ones that are dropped.
        day.addHorizontalLine(10);
        const int other = day.drawings().last().toMap()["index"].toInt();
        day.updateHorizontalLine(1, 8);
        day.updateHorizontalLine(other, 11);
        hour->updateHorizontalLine(1, 6);
        const auto price = [&](int at) { return day.drawings().value(at).toMap()["price1"].toDouble(); };
        day.undoDrawing();
        QCOMPARE(price(1), 10.0);
        day.undoDrawing();
        QCOMPARE(day.drawings().size(), 1);
        QCOMPARE(price(0), 6.0);
    }

    // A slot may delete a chart, or a group, that has yet to be told.
    void chartsMayGoWhileOthersAreTold() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        ChartController &day = *backend.primaryChart();
        day.setPeriod(int(ChartPeriod::Day));
        std::unique_ptr<SymbolGroup> group;
        std::unique_ptr<ChartController> chart, grouped;
        const auto goesOn = [&](void (ChartController::*signal)(), const std::function<void()> &act) {
            group = backend.createGroup();
            group->select(day.symbol());
            chart = backend.createChart(nullptr, ChartPeriod::Day);
            grouped = backend.createChart(group.get(), ChartPeriod::Day);
            connect(&day, signal, this, [&] {
                chart.reset();
                grouped.reset();
                group.reset();
            }, Qt::SingleShotConnection);
            act();
            return QTest::qWaitFor([&] { return !chart && !grouped && !group; });
        };
        QVERIFY(goesOn(&ChartController::chartDataChanged, [&] { backend.start(); })); // The candles' reply.
        QTRY_VERIFY(backend.selectedSubscribed());
        QuoteSnapshot push = source.snapshot("700.HK");
        const auto pushOne = [&] {
            push.lastPrice += 0.1;
            source.emitPush(push);
        };
        QVERIFY(goesOn(&ChartController::chartDataChanged, pushOne)); // The refresh.
        QVERIFY(goesOn(&ChartController::securityChanged, pushOne));
        QVERIFY(goesOn(&ChartController::drawingsChanged, [&] { day.addHorizontalLine(1); }));
        QVERIFY(goesOn(&ChartController::chartDataChanged, [&] {
            backend.setWindowState(false, false);
            pushOne();
            backend.setWindowState(true, true);
        }));
        QVERIFY(goesOn(&ChartController::chartDataChanged, [&] { day.loadOlderCandles(); }));
        QVERIFY(goesOn(&ChartController::symbolChanged, [&] { backend.removeSelectedFromActiveGroup(); }));
        QCOMPARE(day.symbol(), QString("AAPL.US"));
    }

    void groupsLeaveARemovedSymbol() {
        Backend backend; // 700.HK, AAPL.US and 600519.SH.
        const auto same = backend.createGroup(), different = backend.createGroup();
        const auto chart = backend.createChart(same.get(), ChartPeriod::Day);
        backend.selectSymbol("AAPL.US");
        same->select("AAPL.US");
        different->select("700.HK");

        // Removing from the watchlist leaves every chart on the symbol it shows.
        backend.removeSymbol("AAPL.US");
        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));
        QVERIFY(!backend.selectedInActiveGroup());
        QVERIFY(!backend.selectedInWatchlist());
        QVERIFY(backend.isTracked("AAPL.US"));
        QCOMPARE(chart->symbol(), QString("AAPL.US"));
        QCOMPARE(different->symbol(), QString("700.HK"));

        // Alt+Backspace moves only the default group to the next symbol in place.
        backend.selectSymbol("700.HK");
        same->select("700.HK");
        different->select("600519.SH");
        backend.removeSelectedFromActiveGroup();
        QCOMPARE(backend.selectedSymbol(), QString("600519.SH"));
        QVERIFY(backend.selectedInActiveGroup());
        QCOMPARE(chart->symbol(), QString("700.HK"));
        QCOMPARE(different->symbol(), QString("600519.SH"));

        // Emptying the active group leaves the default group on that symbol (unlisted).
        backend.removeSelectedFromActiveGroup();
        QCOMPARE(backend.watchlist()->rowCount(), 0);
        QCOMPARE(backend.selectedSymbol(), QString("600519.SH"));
        QVERIFY(!backend.selectedInActiveGroup());
        QVERIFY(!backend.selectedInWatchlist());
        QVERIFY(backend.isTracked("600519.SH"));
        QCOMPARE(chart->symbol(), QString("700.HK"));
        QCOMPARE(different->symbol(), QString("600519.SH"));
        chart->addHorizontalLine(1);
        QCOMPARE(chart->drawings().size(), 1);
    }

    void chartsComeAndGo() {
        FakeQuoteSource source;
        auto backend = std::make_unique<Backend>(&source);
        backend->setDebounceInterval(10);
        backend->setChartPeriod(int(ChartPeriod::Intraday));
        backend->start();
        QTRY_VERIFY(backend->selectedSubscribed());
        // One made while connected asks for its candles by itself.
        auto gone = backend->createChart(nullptr, ChartPeriod::Day);
        QTRY_COMPARE(gone->candles().size(), 120);
        CandleChartItem item;
        backend->indicators()->toggle("ma");
        item.setController(gone.get());
        QVERIFY(!item.empty() && !item.indicatorLegend().isEmpty());
        item.setController(nullptr);
        QVERIFY(item.empty() && item.indicatorLegend().isEmpty());
        QVERIFY(!item.inspectAt(0)["valid"].toBool());
        item.setController(gone.get());
        QVERIFY(!item.empty());
        QSignalSpy controllers(&item, &CandleChartItem::controllerChanged);
        gone.reset();
        QVERIFY(item.empty() && item.indicatorLegend().isEmpty() && !item.controller());
        QCOMPARE(controllers.size(), 1);

        gone = backend->createChart(nullptr, ChartPeriod::Day);
        backend->selectSymbol("AAPL.US"); // Its timer is running, and its redraw waits.
        gone.reset();
        source.emitPush(source.snapshot("AAPL.US"));
        QTest::qWait(50);
        QVERIFY(!source.candleRequests.contains("candles:AAPL.US:4:0:1000"));

        // A chart whose group goes has nothing to show, nor to undo.
        auto lost = backend->createGroup();
        lost->select("700.HK");
        const auto lonely = backend->createChart(lost.get(), ChartPeriod::Day);
        lonely->addHorizontalLine(1);
        item.setController(lonely.get());
        QVERIFY(!item.empty() && lonely->canUndoDrawing());
        QSignalSpy symbols(lonely.get(), &ChartController::symbolChanged), drawn(lonely.get(), &ChartController::drawingsChanged);
        lost.reset();
        QCOMPARE(symbols.size(), 1);
        QCOMPARE(drawn.size(), 1);
        QVERIFY(lonely->symbol().isEmpty() && lonely->drawings().isEmpty() && !lonely->canUndoDrawing());
        QVERIFY(item.empty() && item.indicatorLegend().isEmpty());

        // The backend may go first, and what is left is a chart of nothing.
        const auto group = backend->createGroup();
        group->select("700.HK");
        const auto left = backend->createChart(group.get(), ChartPeriod::Day);
        left->addHorizontalLine(1);
        group->select("AAPL.US");
        left->addHorizontalLine(1);
        group->select("700.HK");
        item.setController(left.get());
        QVERIFY(!item.empty());
        backend.reset();
        QVERIFY(item.empty() && item.indicatorLegend().isEmpty());
        group->select("700.HK");
        left->setPeriod(int(ChartPeriod::Week));
        left->setAdjustType(int(AdjustType::None));
        left->loadOlderCandles();
        left->addHorizontalLine(2);
        left->removeDrawing(0);
        left->clearDrawings();
        left->undoDrawing();
        QVERIFY(left->symbol().isEmpty() && left->candles().isEmpty() && left->drawings().isEmpty() && !left->indicators());
        item.pan(10);
        QTest::qWait(30);
    }

    void adjustmentsAreKeptApart() {
        QTemporaryDir dir;
        FakeQuoteSource source;
        const auto newest = [&](AdjustType adjust) { return source.candles("700.HK", ChartPeriod::Day, adjust).last(120); };
        QVERIFY(newest(AdjustType::Forward) != newest(AdjustType::None));
        {
            Backend backend(&source, dir.path());
            backend.setDebounceInterval(10);
            backend.setChartPeriod(4);
            QCOMPARE(backend.adjustType(), 0);
            QSignalSpy changes(&backend, &Backend::adjustTypeChanged);
            backend.setAdjustType(2);
            backend.setAdjustType(-1);
            backend.setAdjustType(0);
            QCOMPARE(changes.size(), 0);
            backend.start();
            QTRY_COMPARE(source.candleRequests, QStringList{"candles:700.HK:4:0:1000"});
            // Switched while the first reply is on its way, which then isn't taken
            // for the other's.
            backend.setAdjustType(1);
            QCOMPARE(changes.size(), 1);
            QCOMPARE(source.candleRequests.last(), QString("candles:700.HK:4:1:1000"));
            QVERIFY(backend.currentCandles().isEmpty());
            QTRY_COMPARE(backend.currentCandles(), newest(AdjustType::None));
            backend.setAdjustType(0);
            QCOMPARE(backend.currentCandles(), newest(AdjustType::Forward)); // Kept, though it came unseen.
            QCOMPARE(source.candleRequests.last(), QString("candles:700.HK:4:0:2"));
            // The same with older ones.
            backend.loadOlderCandles();
            QCOMPARE(source.historyRequests, QStringList{"history:700.HK:4:0"});
            backend.setAdjustType(1);
            backend.loadOlderCandles();
            QCOMPARE(source.historyRequests.last(), QString("history:700.HK:4:1"));
            QTRY_COMPARE(backend.currentCandles(), source.candles("700.HK", ChartPeriod::Day, AdjustType::None).last(239));
            backend.setAdjustType(0);
            QCOMPARE(backend.currentCandles(), source.candles("700.HK", ChartPeriod::Day).last(239));
            // One that fails says nothing about the other.
            source.setOffline(true);
            backend.setAdjustType(1);
            emit source.requestFailed("candles:700.HK:4:0:1000", "Simulated failure");
            QVERIFY(backend.errorMessage().isEmpty());
            // Its own does, until another chart is shown.
            emit source.requestFailed("candles:700.HK:4:1:1000", "Simulated failure");
            QVERIFY(!backend.errorMessage().isEmpty());
            backend.setAdjustType(0);
            QVERIFY(backend.errorMessage().isEmpty());
            backend.setAdjustType(1);
            QCOMPARE(backend.currentCandles().size(), 239);
            // Gone with the symbol, both of them.
            backend.removeSymbol("700.HK");
        }
        QCOMPARE(QJsonDocument::fromJson(read(dir.filePath("prefs.json"))).object()["adjustType"].toString(), QString("none"));
        QCOMPARE(Backend(nullptr, dir.path()).adjustType(), 1);
        QVERIFY(write(dir.filePath("prefs.json"), "{\"adjustType\": \"backward\"}"));
        QCOMPARE(Backend(nullptr, dir.path()).adjustType(), 0);
    }

    void adjustingKeepsTheView() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(4);
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setController(backend.primaryChart());
        backend.start();
        QTRY_VERIFY(backend.currentCandles().size() >= 350);
        chart.pan(1600);
        const int offset = chart.rightOffset();
        QVERIFY(offset > 150); // Further back than the first reply reaches.
        const auto seen = [&] { return chart.inspectAt(400)["timestamp"].toLongLong(); };
        const qint64 before = seen();
        chart.scalePriceAxis(50);
        backend.setAdjustType(1);
        QVERIFY(chart.autoScale());
        QTRY_COMPARE(chart.rightOffset(), offset);
        QTRY_COMPARE(seen(), before);
        chart.scalePriceAxis(50);
        backend.setAdjustType(0); // At once, from what is kept.
        QVERIFY(chart.autoScale());
        QCOMPARE(chart.rightOffset(), offset);
        QCOMPARE(seen(), before);
        // Unless the user goes elsewhere meanwhile, or to another symbol.
        chart.jumpToLatest();
        backend.setAdjustType(1);
        QCOMPARE(chart.rightOffset(), -8);
        chart.pan(400);
        backend.selectSymbol("AAPL.US");
        QCOMPARE(chart.rightOffset(), -8);
        QTRY_VERIFY(!chart.empty());
        QCOMPARE(chart.rightOffset(), -8);
    }

    void adjustingComputesTheIndicatorsAnew() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(4);
        backend.indicators()->toggle("ma");
        backend.indicators()->setParam("ma", "periods", "5");
        backend.indicators()->toggle("boll");
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setController(backend.primaryChart());
        backend.start();
        QTRY_VERIFY(backend.currentCandles().size() >= 350);
        // MA, UP, MB and DN of the closes there are now, at the bar under x.
        const auto expected = [&](qreal x) {
            QList<double> closes;
            for (const auto &bar : backend.currentCandles())
                closes << bar.close;
            TaLibrary ta;
            const int i = chart.inspectAt(x)["index"].toInt();
            const double mid = ta.sma(closes, 20)[i], sd = ta.stdev(closes, 20)[i];
            return QList<double>{ta.sma(closes, 5)[i], mid + 2 * sd, mid, mid - 2 * sd};
        };
        const auto shown = [&](qreal x) {
            QList<double> values;
            for (const QVariant &value : chart.inspectAt(x)["indicatorValues"].toList())
                values << value.toDouble();
            return values;
        };
        const qreal older = 400, newest = 1000;
        const QVariant time = chart.inspectAt(older)["timestamp"];
        const QList<double> forward = shown(older), latest = shown(newest);
        const qsizetype loaded = backend.currentCandles().size();
        QVERIFY(same(forward, expected(older)));

        backend.setAdjustType(int(AdjustType::None));
        // As many as before, so that only their prices tell them apart.
        QTRY_COMPARE(backend.currentCandles().size(), loaded);
        QCOMPARE(chart.inspectAt(older)["timestamp"], time);
        QVERIFY(same(shown(older), expected(older)));
        // The source has these a quarter higher, and the last 20 as they were.
        for (int i = 0; i < 4; ++i)
            QVERIFY(std::abs(shown(older)[i] - 1.25 * forward[i]) < 1e-9);
        QVERIFY(std::abs(shown(newest)[0] - latest[0]) < 1e-9);

        backend.setAdjustType(int(AdjustType::Forward));
        QCOMPARE(chart.inspectAt(older)["timestamp"], time);
        QVERIFY(same(shown(older), expected(older)));
        for (int i = 0; i < 4; ++i)
            QVERIFY(std::abs(shown(older)[i] - forward[i]) < 1e-9);
    }

    void adjustingStaysAtTheSameCandle() {
        // The other prices were loaded before the newest candle began.
        for (int back : {1, 30}) {
            FakeQuoteSource source;
            Backend backend(&source);
            backend.setDebounceInterval(10);
            backend.setChartPeriod(4);
            CandleChartItem chart;
            chart.setSize({1000, 500});
            chart.setController(backend.primaryChart());
            auto &unadjusted = source.candles("700.HK", ChartPeriod::Day, AdjustType::None);
            const CandleBar newest = unadjusted.takeLast();
            backend.start();
            QTRY_VERIFY(backend.currentCandles().size() >= 350);
            backend.setAdjustType(1);
            QTRY_VERIFY(backend.currentCandles().size() >= 350);
            QVERIFY(backend.currentCandles().last().timestamp < newest.timestamp);
            QTest::qWait(50);
            backend.setAdjustType(0);
            unadjusted << newest;
            chart.pan((back + 8) * 8);
            QCOMPARE(chart.rightOffset(), back);
            const auto seen = [&] { return chart.inspectAt(1000)["timestamp"].toLongLong(); };
            const qint64 before = seen();
            backend.setAdjustType(1);
            QCOMPARE(chart.rightOffset(), back - 1);
            QCOMPARE(seen(), before);
            QTRY_COMPARE(chart.rightOffset(), back); // The newest has come.
            QCOMPARE(backend.currentCandles().last().timestamp, newest.timestamp);
            QCOMPARE(seen(), before);
        }
    }

    void volumeCanBeLeftOut() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QVERIFY(backend.showVolume());
            QSignalSpy changes(&backend, &Backend::showVolumeChanged);
            backend.toggleShowVolume();
            QVERIFY(!backend.showVolume());
            QCOMPARE(changes.size(), 1);
        }
        QVERIFY(!Backend(nullptr, dir.path()).showVolume());

        CandleChartItem chart;
        chart.setSize({1000, 500});
        for (int period : {4, 0}) {
            chart.setShowVolume(true);
            chart.setPeriod(period);
            QVector<CandleBar> bars = dailyBars(200);
            QVector<IntradayPoint> points = intradayPoints(240, 100, 100);
            chart.setCandles(bars);
            chart.setIntradayPoints(points);
            const QImage with = render(chart);
            const auto range = [&] { return chart.pointAt(100, 0)["price"].toDouble() - chart.pointAt(100, 479)["price"].toDouble(); };
            const double before = range();
            const quint64 revision = chart.layoutRevision();
            chart.setShowVolume(false);
            QVERIFY(chart.layoutRevision() > revision);
            QVERIFY(std::abs(range() / before - (1 - 0.08 - 0.17) / (1 - 0.08 - 0.08)) < 0.01);
            const QImage without = render(chart);
            QVERIFY(with != without);
            // As if there had been none.
            for (CandleBar &bar : bars)
                bar.volume = 0;
            for (IntradayPoint &point : points)
                point.volume = 0;
            chart.setCandles(bars);
            chart.setIntradayPoints(points);
            QCOMPARE(render(chart), without);
        }
    }

    void timeAxisStartsOver() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(500));
        const double step = chart.barStep();
        chart.zoomAt(300, 4);
        chart.pan(500);
        chart.scalePriceAxis(60);
        const QVariantMap price = chart.pointAt(100, 100);
        chart.resetTimeAxis();
        QCOMPARE(chart.barStep(), step);
        QCOMPARE(chart.rightOffset(), -8);
        QVERIFY(!chart.autoScale());
        QCOMPARE(chart.pointAt(100, 100)["price"], price["price"]);
    }

    void indicatorLinesAreHiddenOneByOne() {
        QTemporaryDir dir;
        const QString path = dir.filePath("indicators.json");
        const auto bars = dailyBars(100);
        const auto hidden = [&](IndicatorEngine &engine) {
            QList<bool> all;
            for (const IndicatorOutput &output : engine.evaluate(bars, ChartPeriod::Day))
                for (const IndicatorPlot &plot : output.plots)
                    all << plot.hidden;
            return all;
        };
        {
            IndicatorEngine engine(path, {});
            engine.toggle("ma");
            QSignalSpy changes(&engine, &IndicatorEngine::changed);
            engine.toggleSeries("nothing", "5");
            engine.toggleSeries("ma", "");
            QCOMPARE(changes.size(), 0);
            engine.toggleSeries("ma", "10");
            engine.toggleSeries("ma", "60");
            engine.toggleSeries("ma", "60");
            QCOMPARE(changes.size(), 3);
            QCOMPARE(hidden(engine), (QList<bool>{false, true, false, false}));
        }
        IndicatorEngine engine(path, {});
        QCOMPARE(hidden(engine), (QList<bool>{false, true, false, false}));
        engine.resetParams("ma");
        QCOMPARE(hidden(engine), (QList<bool>{false, false, false, false}));
        QCOMPARE(QJsonDocument::fromJson(read(path)).object(), (QJsonObject{{"ma", QJsonObject{{"enabled", true}}}}));

        // The band goes with the last of its lines, and comes back with the first.
        engine.toggle("ma");
        engine.toggle("boll");
        engine.toggleSeries("boll", "UP");
        engine.toggleSeries("boll", "DN");
        QCOMPARE(hidden(engine), (QList<bool>{false, true, false, true}));
        engine.toggleSeries("boll", "MB");
        QCOMPARE(hidden(engine), (QList<bool>{true, true, true, true}));

        // What is hidden isn't drawn, and still has its place among the values.
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(bars);
        const QImage without = render(chart);
        chart.setIndicators(engine.evaluate(bars, ChartPeriod::Day));
        QCOMPARE(render(chart), without);
        QCOMPARE(chart.inspectAt(1000)["indicatorValues"].toList().size(), 3);
        QVERIFY(chart.indicatorLegend()[0].toMap()["series"].toList()[1].toMap()["hidden"].toBool());
        engine.toggleSeries("boll", "UP");
        chart.setIndicators(engine.evaluate(bars, ChartPeriod::Day));
        QVERIFY(render(chart) != without);
    }

    void storageErrorsAreKeptApart() {
        QTemporaryDir dir;
        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        backend.setChartPeriod(4);
        // A directory in its place is something no save can replace.
        QVERIFY(QDir(dir.path()).mkdir("drawings.json"));
        backend.addHorizontalLine(1);
        const QString error = backend.errorMessage();
        QVERIFY(error.contains("drawings"));
        // Neither other files that are saved nor a new connection solve it.
        backend.moveSelected(1);
        QVERIFY(QFile::exists(dir.filePath("symbols.json")));
        backend.indicators()->toggle("ma");
        QVERIFY(QFile::exists(dir.filePath("indicators.json")));
        QCOMPARE(backend.errorMessage(), error);
        backend.retryConnection();
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Connected));
        QCOMPARE(backend.errorMessage(), error);
        // The watchlist's comes first, and gives way again.
        QVERIFY(QFile::remove(dir.filePath("symbols.json")) && QDir(dir.path()).mkdir("symbols.json"));
        backend.moveSelected(1);
        QVERIFY(backend.errorMessage().contains("watchlist"));
        QVERIFY(QDir(dir.path()).rmdir("symbols.json"));
        backend.moveSelected(-1);
        QCOMPARE(backend.errorMessage(), error);

        QVERIFY(QDir(dir.path()).rmdir("drawings.json"));
        backend.addHorizontalLine(2);
        QVERIFY(backend.errorMessage().isEmpty());

        // The indicators' is one of them, and there from the start.
        QVERIFY(write(dir.filePath("indicators.json"), "[1]"));
        Backend reloaded(nullptr, dir.path());
        QVERIFY(reloaded.errorMessage().contains("indicator"));
        QVERIFY(QDir(dir.path()).mkdir("prefs.json"));
        reloaded.indicators()->toggle("ma");
        QVERIFY(reloaded.errorMessage().isEmpty());
        reloaded.toggleAppearance(false);
        QVERIFY(reloaded.errorMessage().contains("settings"));
        QVERIFY(QDir(dir.path()).rmdir("prefs.json"));
        reloaded.toggleAppearance(false);
        QVERIFY(reloaded.errorMessage().isEmpty());
    }

    void taComputes() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        TaLibrary ta;
        QVERIFY(same(ta.sma({1, 2, 3, 4, 5}, 3), {nan, nan, 2, 3, 4}));
        QVERIFY(same(ta.sma({1, 2}, 1), {1, 2}));
        QVERIFY(same(ta.ema({1, 2, 3, 6, 5}, 3), {nan, nan, 2, 4, 4.5}));
        QVERIFY(same(ta.stdev({2, 4, 4, 4, 5, 5, 7, 9}, 8), {nan, nan, nan, nan, nan, nan, nan, 2}));
        QVERIFY(same(ta.stdev({1e9 + 1, 1e9 + 1, 1e9 + 3}, 2), {nan, 0, 1}));
        // A gap starts them over, and goes no further than that.
        QVERIFY(same(ta.sma({nan, nan, 1, 3, 5, inf, 7, 9}, 2), {nan, nan, nan, 2, 4, nan, nan, 8}));
        QVERIFY(same(ta.ema({nan, 1, 3, 5, nan, 7, 9}, 2), {nan, nan, 2, 4, nan, nan, 8}));
        QVERIFY(same(ta.stdev({nan, 1, 3, nan, 7, 9}, 2), {nan, nan, 1, nan, nan, 1}));
        QVERIFY(same(ta.sma(ta.ema({1, 2, 3, 6, 5}, 3), 2), {nan, nan, nan, 3, 4.25}));
        for (const auto &all : {ta.sma({1, 2}, 3), ta.ema({1, 2}, 3), ta.stdev({1, 2}, 3), ta.sma({1, 2}, std::numeric_limits<int>::max())})
            QVERIFY(same(all, {nan, nan}));
        QVERIFY(ta.sma({}, 3).isEmpty());

        QJSEngine engine;
        QJSEngine::setObjectOwnership(&ta, QJSEngine::CppOwnership);
        ta.setEngine(&engine);
        engine.globalObject().setProperty("ta", engine.newQObject(&ta));
        for (const char *name : {"sma", "ema", "stdev"}) {
            const QJSValue error = engine.evaluate(QString("ta.%1([1, 2], 0)").arg(name));
            QVERIFY(error.isError());
            QCOMPARE(error.errorType(), QJSValue::RangeError);
        }
    }

    void slidingDeviationsStayAccurate() {
        constexpr double nan = std::numeric_limits<double>::quiet_NaN();
        QList<double> offset, flattened;
        for (int i = 0; i < 700; ++i) {
            offset << 1e7 + 3 * std::sin(i / 9.0) + i % 7 * 0.01;
            flattened << (i < 400 ? 100 + 40 * std::sin(i / 5.0) : 12.37);
        }
        QList<double> gapped = offset;
        gapped[250] = nan;
        TaLibrary ta;
        for (const auto &series : {offset, flattened, gapped}) {
            for (int period : {2, 20, 200}) {
                const QList<double> found = ta.stdev(series, period);
                QCOMPARE(found.size(), series.size());
                for (int i = 0; i < series.size(); ++i) {
                    if (i < period - 1) {
                        QVERIFY(std::isnan(found[i]));
                        continue;
                    }
                    // Each window by itself, in two passes; a gap makes it NaN.
                    const long double first = series[i - period + 1];
                    long double mean = 0, squares = 0;
                    for (int j = i - period + 1; j <= i; ++j)
                        mean += (series[j] - first) / period;
                    for (int j = i - period + 1; j <= i; ++j)
                        squares += (series[j] - first - mean) * (series[j] - first - mean);
                    const double expected = double(std::sqrt(squares / period));
                    QVERIFY2(std::isnan(expected) ? std::isnan(found[i]) : std::abs(found[i] - expected) <= 1e-11 * expected,
                             qPrintable(QString("%1 over %2: %3, not %4").arg(i).arg(period).arg(found[i], 0, 'g', 17).arg(expected, 0, 'g', 17)));
                }
            }
        }
        // Nothing is left of what came before.
        QCOMPARE(ta.stdev(flattened, 20).mid(419), QList<double>(281, 0.0));
    }

    // What is computed natively is what the scripts say, which are what the user
    // gets to edit.
    void builtInsMatchTheirScripts() {
        QTemporaryDir dir;
        for (const char *name : {"ma.js", "boll.js"})
            QVERIFY(QFile::copy(QString(":/indicators/") + name, dir.filePath(name)));
        IndicatorEngine native({}, {}), scripted({}, dir.path());
        for (int i = 0; i < 2; ++i) {
            const QVariantMap a = native.items()[i].toMap(), b = scripted.items()[i].toMap();
            QVERIFY(!a["custom"].toBool() && b["custom"].toBool());
            for (const char *key : {"id", "name", "error", "timeframes", "params"})
                QCOMPARE(a[key], b[key]);
        }
        const auto both = [&](const auto &change) {
            change(native);
            change(scripted);
        };
        both([](IndicatorEngine &engine) {
            engine.toggle("ma");
            engine.toggle("boll");
        });
        const auto bars = dailyBars(300);
        auto gapped = bars;
        gapped[120].close = std::numeric_limits<double>::quiet_NaN();
        // What differs, or nothing.
        const auto difference = [&]() -> QString {
            for (const auto &series : {bars, gapped, bars.first(10)}) {
                const auto a = native.evaluate(series, ChartPeriod::Day), b = scripted.evaluate(series, ChartPeriod::Day);
                if (a.size() != 2 || b.size() != 2)
                    return "outputs";
                for (int i = 0; i < 2; ++i) {
                    // A script's error also has its line.
                    if (a[i].id != b[i].id || a[i].name != b[i].name || a[i].error.isEmpty() != b[i].error.isEmpty()
                        || !b[i].error.contains(a[i].error) || a[i].plots.size() != b[i].plots.size())
                        return a[i].id + ": " + a[i].error + " / " + b[i].error;
                    for (int j = 0; j < a[i].plots.size(); ++j) {
                        const IndicatorPlot &p = a[i].plots[j], &q = b[i].plots[j];
                        if (p.kind != q.kind || p.label != q.label || p.colorIndex != q.colorIndex || p.color != q.color
                            || p.width != q.width || p.hidden != q.hidden || !same(p.values, q.values) || !same(p.values2, q.values2))
                            return QString("%1: plot %2").arg(a[i].id).arg(j);
                    }
                }
            }
            return {};
        };
        QCOMPARE(difference(), QString());
        const QList<std::tuple<const char *, const char *, QJsonValue>> settings{
            {"ma", "colors", QJsonArray{5, "#102030"}}, {"ma", "width", 2.5}, {"ma", "periods", " 9，21, 007"},
            {"ma", "method", "EMA"}, {"ma", "periods", "5\u300030"}, {"ma", "periods", "5,501"}, {"ma", "periods", "1e2"},
            {"ma", "periods", " ， "}, {"boll", "period", 30}, {"boll", "multiplier", 2.5}, {"boll", "width", 3}, {"boll", "color", "#a0b0c0"},
        };
        for (const auto &[id, key, value] : settings) {
            both([&](IndicatorEngine &engine) { engine.setParam(id, key, value); });
            QVERIFY2(difference().isEmpty(), qPrintable(QString("%1 %2: %3").arg(id, key, difference())));
        }
        both([](IndicatorEngine &engine) { engine.setParam("ma", "periods", "5,10"); });
        for (const auto &[id, label] : {std::pair("ma", "E5"), {"boll", "UP"}, {"boll", "MB"}, {"boll", "DN"}}) {
            both([&](IndicatorEngine &engine) { engine.toggleSeries(id, label); });
            QCOMPARE(difference(), QString());
        }
        QVERIFY(native.evaluate(bars, ChartPeriod::Day)[1].plots[0].hidden); // The band.
    }

    void builtInIndicators() {
        const auto bars = dailyBars(100);
        IndicatorEngine engine({}, {});
        const auto evaluate = [&] { return engine.evaluate(bars, ChartPeriod::Day); };
        const auto labels = [](const IndicatorOutput &output) {
            QStringList all;
            for (const auto &plot : output.plots)
                all << plot.label;
            return all;
        };
        // With all of them off there isn't even an engine.
        QVERIFY(!engine.anyEnabled());
        QVERIFY(evaluate().isEmpty());
        QVERIFY(!engine.isLoaded());
        engine.toggle("nothing");
        QVERIFY(!engine.anyEnabled());

        engine.toggle("ma");
        QVERIFY(engine.anyEnabled());
        QVERIFY(engine.evaluate(bars, ChartPeriod::Intraday).isEmpty());
        QVERIFY(engine.evaluate({}, ChartPeriod::Day).isEmpty());
        QVERIFY(!engine.isLoaded());
        auto outputs = evaluate();
        QVERIFY(engine.isLoaded());
        QCOMPARE(outputs.size(), 1);
        QCOMPARE(outputs[0].id, QString("ma"));
        QCOMPARE(outputs[0].name, QString("MA"));
        QVERIFY2(outputs[0].error.isEmpty(), qPrintable(outputs[0].error));
        QCOMPARE(labels(outputs[0]), (QStringList{"5", "10", "20", "60"}));
        const std::array periods{5, 10, 20, 60};
        for (int i = 0; i < 4; ++i) {
            const IndicatorPlot &plot = outputs[0].plots[i];
            QCOMPARE(plot.kind, IndicatorPlot::Kind::Line);
            QCOMPARE(plot.colorIndex, i);
            QVERIFY(!plot.color.isValid());
            QCOMPARE(plot.width, 1.0);
            QCOMPARE(plot.values.size(), bars.size());
            for (int bar = 0; bar < bars.size(); ++bar) {
                if (bar < periods[i] - 1) {
                    QVERIFY(std::isnan(plot.values[bar]));
                    continue;
                }
                double sum = 0;
                for (int each = bar - periods[i] + 1; each <= bar; ++each)
                    sum += bars[each].close;
                QVERIFY(std::abs(plot.values[bar] - sum / periods[i]) < 1e-9);
            }
        }
        engine.setParam("ma", "method", "EMA");
        for (const char *wrong : {"-5,20", "1e2", "9, x", "0", "1.5", "501", "5;10"}) {
            engine.setParam("ma", "periods", wrong);
            outputs = evaluate();
            QVERIFY2(outputs[0].error.contains("between 1 and 500"), wrong);
            QVERIFY(outputs[0].plots.isEmpty());
        }
        for (const char *none : {"", " , "}) {
            engine.setParam("ma", "periods", none);
            QVERIFY(evaluate()[0].error.contains("Enter periods"));
        }
        engine.setParam("ma", "periods", " 9，21, ");
        engine.setParam("ma", "colors", QJsonArray{5, "#102030"});
        engine.setParam("ma", "width", 2.5);
        outputs = evaluate();
        QCOMPARE(labels(outputs[0]), (QStringList{"E9", "E21"}));
        QCOMPARE(outputs[0].plots[0].colorIndex, 5);
        QCOMPARE(outputs[0].plots[1].color, QColor("#102030"));
        QCOMPARE(outputs[0].plots[1].width, 2.5);
        QList<double> closes;
        for (const auto &bar : bars)
            closes << bar.close;
        TaLibrary ta;
        QCOMPARE(outputs[0].plots[0].values.mid(8), ta.ema(closes, 9).mid(8));

        engine.toggle("ma");
        engine.toggle("boll");
        outputs = evaluate();
        QCOMPARE(outputs.size(), 1);
        QVERIFY2(outputs[0].error.isEmpty(), qPrintable(outputs[0].error));
        QCOMPARE(labels(outputs[0]), (QStringList{"", "UP", "MB", "DN"}));
        const auto &band = outputs[0].plots[0];
        QCOMPARE(band.kind, IndicatorPlot::Kind::Band);
        QCOMPARE(band.colorIndex, 1);
        const auto mid = ta.sma(closes, 20), sd = ta.stdev(closes, 20);
        for (int bar = 0; bar < bars.size(); ++bar) {
            QCOMPARE(std::isnan(band.values[bar]), bar < 19);
            if (bar < 19)
                continue;
            QVERIFY(std::abs(band.values[bar] - (mid[bar] + 2 * sd[bar])) < 1e-9);
            QVERIFY(std::abs(band.values2[bar] - (mid[bar] - 2 * sd[bar])) < 1e-9);
            QCOMPARE(outputs[0].plots[1].values[bar], band.values[bar]);
            QCOMPARE(outputs[0].plots[2].values[bar], mid[bar]);
            QCOMPARE(outputs[0].plots[3].values[bar], band.values2[bar]);
        }

        // Each is on the timeframes it is wanted on.
        engine.toggleTimeframe("boll", int(ChartPeriod::Day));
        engine.toggleTimeframe("boll", 0);
        engine.toggleTimeframe("boll", 7);
        QVERIFY(evaluate().isEmpty());
        QCOMPARE(engine.evaluate(bars, ChartPeriod::Week).size(), 1);
        engine.toggleTimeframe("boll", int(ChartPeriod::Day));
        QCOMPARE(evaluate().size(), 1);

        engine.toggle("ma");
        engine.resetParams("ma");
        const auto year = dailyBars(1000);
        QElapsedTimer clock;
        constexpr int rounds = 50;
        engine.evaluate(year, ChartPeriod::Day);
        clock.start();
        for (int i = 0; i < rounds; ++i)
            QCOMPARE(engine.evaluate(year, ChartPeriod::Day).size(), 2);
        qInfo("MA and BOLL over 1000 bars: %.3f ms", double(clock.nsecsElapsed()) / rounds / 1e6);
    }

    void brokenScriptsOnlyFailThemselves() {
        QTemporaryDir dir;
        const auto bars = dailyBars(10);
        const auto plots = [](const QByteArray &result) {
            return "defineIndicator({\n compute(bars, p, ta) {\n  return " + result + "\n }\n}) // The end";
        };
        const QList<std::pair<QByteArray, QString>> scripts{
            {"let a = 1\nlet b = = 2\n", "a.js:2)"},
            {"\n\nnothing()", "a.js:3)"},
            {"let b = 1", "defineIndicator()"},
            {"defineIndicator({ name: 'X' })", "defineIndicator()"},
            {"defineIndicator({ params: [{ key: 'n', type: 'integer', default: 1 }], compute() { return [] } })", "\"n\""},
            {"defineIndicator({ params: [{ key: 'n', type: 'number', max: 3, default: 4 }], compute() { return [] } })", "\"n\""},
            {plots("bars.nothing.length"), "a.js:3)"},
            {plots("ta.sma(bars.close, 0)"), "RangeError"},
            {plots("7"), "array"},
            {plots("undefined"), "array"},
            {plots("[{ type: 'dots', values: bars.close }]"), "type"},
            {plots("[{ type: 'line' }]"), "values"},
            {plots("[{ type: 'line', values: [1, 2] }]"), "values"},
            {plots("[{ type: 'line', values: bars.close.concat([1]) }]"), "values"},
            {plots("[{ type: 'line', values: { length: 1e12 } }]"), "values"},
            {plots("[{ type: 'line', values: { length: bars.close.length } }]"), "values"},
            {plots("[{ type: 'band', values: bars.close, values2: { length: bars.close.length } }]"), "values2"},
            {plots("[{ type: 'line', values: '0123456789' }]"), "values"},
            {plots("[{ type: 'line', values: bars.close }, { type: 'band', values: bars.close, values2: [1] }]"), "values2"},
            {plots("[{ type: 'band', values: bars.close }]"), "values2"},
        };
        for (const auto &[script, expected] : scripts) {
            QVERIFY(write(dir.filePath("a.js"), script));
            IndicatorEngine engine({}, dir.path());
            engine.toggle("ma");
            engine.toggle("a");
            const auto outputs = engine.evaluate(bars, ChartPeriod::Day);
            QCOMPARE(outputs.size(), 2);
            QVERIFY(outputs[0].error.isEmpty() && outputs[0].plots.size() == 4);
            QVERIFY2(outputs[1].error.contains(expected), script + ": " + outputs[1].error.toUtf8());
            QVERIFY(outputs[1].plots.isEmpty());
        }

        // What can be made sense of is, and a script can't spoil another's bars.
        QVERIFY(write(dir.filePath("a.js"), plots("(bars.close[0] = 5, bars.close = 1, [{ type: 'line', values: bars.open.map((x, i) => i ? x : null), color: -1, width: 99 },"
                                                  " { type: 'line', values: bars.open, color: 'red', width: 0 }, { type: 'line', values: bars.time, color: '#00ff00' }])")));
        QVERIFY(write(dir.filePath("b.js"), plots("[{ type: 'line', values: bars.close }]")));
        IndicatorEngine engine({}, dir.path());
        engine.toggle("a");
        engine.toggle("b");
        const auto outputs = engine.evaluate(bars, ChartPeriod::Day);
        QVERIFY2(outputs[0].error.isEmpty(), qPrintable(outputs[0].error));
        QCOMPARE(outputs[0].name, QString("a"));
        const auto &made = outputs[0].plots;
        QVERIFY(std::isnan(made[0].values[0]));
        QCOMPARE(made[0].values[1], bars[1].open);
        QCOMPARE(made[0].colorIndex, 5);
        QCOMPARE(made[0].width, 4.0);
        QCOMPARE(made[1].colorIndex, 1);
        QVERIFY(!made[1].color.isValid());
        QCOMPARE(made[1].width, 0.5);
        QCOMPARE(made[2].color, QColor("#00ff00"));
        QCOMPARE(made[2].values[0], double(bars[0].timestamp));
        QCOMPARE(outputs[1].plots[0].values[0], bars[0].close);
    }

    void indicatorSettingsSurviveARestart() {
        QTemporaryDir dir;
        const QString path = dir.filePath("indicators.json");
        const auto saved = [&] { return QJsonDocument::fromJson(read(path)).object(); };
        // Those of a script that isn't there, a parameter it doesn't have now
        // and one that doesn't fit are kept, and not used.
        QVERIFY(write(path, R"({"gone": {"enabled": true, "params": {"n": 3}}, "ma": {"params": {"old": 1, "width": 9}}})"));
        {
            IndicatorEngine engine(path, {});
            QSignalSpy changes(&engine, &IndicatorEngine::changed);
            QVERIFY(!engine.anyEnabled());
            const auto width = [&] { return engine.items()[0].toMap()["params"].toList()[2].toMap()["value"].toDouble(); };
            QCOMPARE(width(), 1.0);
            engine.setParam("ma", "width", 7);
            engine.setParam("ma", "width", "2");
            engine.setParam("ma", "method", "WMA");
            engine.setParam("ma", "colors", QJsonArray{});
            engine.setParam("ma", "colors", QJsonArray{6});
            engine.setParam("ma", "nothing", 1);
            engine.setParam("ma", "periods", "5,10,20,60"); // As it is.
            QCOMPARE(changes.size(), 0);
            engine.toggle("ma");
            engine.setParam("ma", "width", 2);
            engine.setParam("ma", "periods", "7");
            engine.toggleTimeframe("ma", 1);
            QCOMPARE(changes.size(), 4);
            QCOMPARE(width(), 2.0);
            engine.setParam("ma", "width", 1); // The default isn't saved.
        }
        const QJsonObject gone{{"enabled", true}, {"params", QJsonObject{{"n", 3}}}};
        QCOMPARE(saved(), (QJsonObject{{"gone", gone}, {"ma", QJsonObject{{"enabled", true}, {"timeframes", QJsonArray{2, 3, 4, 5, 6}},
                                                                         {"params", QJsonObject{{"old", 1}, {"periods", "7"}}}}}}));
        IndicatorEngine engine(path, {});
        QVERIFY(engine.anyEnabled());
        QVERIFY(engine.storageError().isEmpty());
        QCOMPARE(engine.evaluate(dailyBars(10), ChartPeriod::Day)[0].plots[0].label, QString("7"));
        QVERIFY(engine.evaluate(dailyBars(10), ChartPeriod::Min5).isEmpty());
        engine.resetParams("ma");
        QCOMPARE(saved(), (QJsonObject{{"gone", gone}, {"ma", QJsonObject{{"enabled", true}}}}));
        QCOMPARE(engine.evaluate(dailyBars(10), ChartPeriod::Min5)[0].plots.size(), 4);

        // Kept aside when broken; the next change starts a new one.
        QVERIFY(write(path, "{\"ma\": "));
        IndicatorEngine broken(path, {});
        QVERIFY(broken.storageError().contains("read"));
        const QStringList aside = QDir(dir.path()).entryList({"indicators.json.broken-*"});
        QCOMPARE(aside.size(), 1);
        QCOMPARE(read(dir.filePath(aside.first())), QByteArray("{\"ma\": "));
        QSignalSpy errors(&broken, &IndicatorEngine::storageErrorChanged);
        broken.toggle("boll");
        QCOMPARE(errors.size(), 1);
        QVERIFY(broken.storageError().isEmpty());
        QCOMPARE(saved(), (QJsonObject{{"boll", QJsonObject{{"enabled", true}}}}));
        QVERIFY(QFile::remove(path) && QDir(dir.path()).mkdir("indicators.json"));
        broken.toggle("boll");
        QVERIFY(broken.storageError().contains("saved"));
    }

    void wholeParametersStayWhole() {
        QTemporaryDir dir;
        const QString path = dir.filePath("indicators.json");
        QVERIFY(write(path, R"({"boll": {"enabled": true, "params": {"period": 20.5, "multiplier": 2.5}}})"));
        IndicatorEngine engine(path, {});
        const auto param = [&](int i) { return engine.items()[1].toMap()["params"].toList()[i].toMap()["value"].toDouble(); };
        const auto mid = [&] { return engine.evaluate(dailyBars(60), ChartPeriod::Day)[0].plots[2].values; };
        const auto firstValue = [&] {
            const auto values = mid();
            return std::find_if(values.begin(), values.end(), [](double v) { return std::isfinite(v); }) - values.begin();
        };
        QCOMPARE(param(0), 20.0);
        QCOMPARE(param(1), 2.5); // Goes in halves.
        QCOMPARE(firstValue(), 19);
        engine.setParam("boll", "period", 30);
        engine.setParam("boll", "period", 20.5);
        QCOMPARE(param(0), 20.0);
        engine.setParam("boll", "period", 24.7);
        QCOMPARE(param(0), 25.0);
        QCOMPARE(firstValue(), 24);
        engine.setParam("boll", "period", 1.2);
        QCOMPARE(param(0), 2.0);
        engine.setParam("boll", "period", 1e9);
        QCOMPARE(param(0), 200.0);
        engine.setParam("boll", "period", "30");
        QCOMPARE(param(0), 200.0);
    }

    void scriptErrorsAreKeptFromTheSettings() {
        QTemporaryDir dir;
        const QByteArray data = qgetenv("XDG_DATA_HOME");
        const auto restore = qScopeGuard([&] { data.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", data); });
        qputenv("XDG_DATA_HOME", dir.filePath("data").toUtf8()); // For the trash.
        QVERIFY(QDir(dir.path()).mkpath("data"));
        const QString folder = dir.filePath("indicators");
        Backend backend(nullptr, dir.path(), {}, folder);
        IndicatorEngine &engine = *backend.indicators();
        bool starts = false;
        engine.setEditorLauncher([&](const QString &) { return starts; });
        const auto lock = [&](bool locked) {
            return QFile::setPermissions(folder, locked ? QFile::ReadOwner | QFile::ExeOwner : QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        const auto unlock = qScopeGuard([&] { lock(false); }); // Or it can't be removed.
        // Saving the settings solves nothing about a script.
        const auto stays = [&](const char *what) {
            const QString error = backend.errorMessage();
            engine.toggle("boll");
            return error.contains(what) && backend.errorMessage() == error;
        };

        QVERIFY(!engine.editScript("ma"));
        QVERIFY(stays("editor"));
        starts = true;
        QVERIFY(engine.editScript("ma"));
        QVERIFY(backend.errorMessage().isEmpty());
        starts = false;
        QCOMPARE(engine.newScript(), QString("custom")); // It is there all the same.
        QVERIFY(stays("editor"));
        starts = true;
        QCOMPARE(engine.newScript(), QString("custom-2"));
        QVERIFY(backend.errorMessage().isEmpty());

        QVERIFY(lock(true));
        if (QFileInfo(folder).isWritable())
            QSKIP("Nothing is read-only to root");
        engine.resetScript("ma");
        QVERIFY(QFile::exists(folder + "/ma.js"));
        QVERIFY(stays("trash"));
        QVERIFY(!engine.editScript("boll"));
        QVERIFY(stays("saved"));
        QVERIFY(engine.newScript().isEmpty());
        QVERIFY(stays("saved"));

        // Nor does a script solve anything about the settings, whose error is first.
        QVERIFY(QFile::remove(dir.filePath("indicators.json")) && QDir(dir.path()).mkdir("indicators.json"));
        engine.toggle("boll");
        QVERIFY(backend.errorMessage().contains("settings"));
        QVERIFY(lock(false));
        QVERIFY(engine.editScript("boll"));
        QVERIFY(backend.errorMessage().contains("settings"));
        QVERIFY(QDir(dir.path()).rmdir("indicators.json"));
        engine.toggle("boll");
        QVERIFY(backend.errorMessage().isEmpty());
    }

    void scriptsReloadAsTheyChange() {
        QTemporaryDir dir;
        const QString folder = dir.filePath("made/indicators");
        const QString path = folder + "/x.js";
        const auto script = [](const char *label) {
            return QByteArray("defineIndicator({ params: [{ key: 'n', type: 'number', default: 1 }],"
                              " compute(bars, p) { return [{ type: 'line', label: '") + label + "' + p.n, values: bars.close }] } })";
        };
        IndicatorEngine engine({}, folder);
        QVERIFY(QDir(folder).exists());
        const auto label = [&] {
            const auto outputs = engine.evaluate(dailyBars(5), ChartPeriod::Day);
            return outputs.isEmpty() ? QString() : outputs[0].plots.isEmpty() ? outputs[0].error : outputs[0].plots[0].label;
        };
        QVERIFY(write(path, script("a")));
        QTRY_COMPARE(engine.items().size(), 3);
        engine.toggle("x");
        engine.setParam("x", "n", 4);
        QCOMPARE(label(), QString("a4"));
        // Saved in place, twice, and replaced, as editors do.
        QVERIFY(write(path, script("b")));
        QTRY_COMPARE(label(), QString("b4"));
        QVERIFY(write(path, script("c")));
        QTRY_COMPARE(label(), QString("c4"));
        for (const char *next : {"d", "e"}) {
            QVERIFY(write(folder + "/x.tmp", script(next)));
            QCOMPARE(std::rename(qPrintable(folder + "/x.tmp"), qPrintable(path)), 0);
            QTRY_COMPARE(label(), QString(next) + "4");
        }
        QVERIFY(write(path, script("f")));
        QTRY_COMPARE(label(), QString("f4"));
        // Broken for a while, it comes back as it was.
        QVERIFY(write(path, "("));
        QTRY_VERIFY(label().contains("SyntaxError"));
        QVERIFY(engine.anyEnabled());
        QVERIFY(QFile::remove(path));
        QTRY_VERIFY(!engine.anyEnabled());
        QVERIFY(write(path, script("g")));
        QTRY_COMPARE(label(), QString("g4"));
    }

    void scriptsAreEditedInTheUsersFolder() {
        QTemporaryDir dir;
        const QByteArray data = qgetenv("XDG_DATA_HOME");
        const auto restore = qScopeGuard([&] { data.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", data); });
        qputenv("XDG_DATA_HOME", dir.filePath("data").toUtf8()); // For the trash.
        QVERIFY(QDir(dir.path()).mkpath("data"));
        const QString folder = dir.filePath("indicators");
        IndicatorEngine engine({}, folder);
        QStringList opened;
        engine.setEditorLauncher([&](const QString &path) { opened << path; return true; });
        const auto entry = [&](int i) { return engine.items().value(i).toMap(); };

        QVERIFY(!entry(0)["custom"].toBool());
        QVERIFY(engine.editScript("ma"));
        QCOMPARE(opened, QStringList{folder + "/ma.js"});
        QCOMPARE(read(folder + "/ma.js"), read(":/indicators/ma.js"));
        QVERIFY(QFileInfo(folder + "/ma.js").isWritable());
        QVERIFY(entry(0)["overridden"].toBool());
        QCOMPARE(engine.items().size(), 2);
        const QByteArray mine = read(folder + "/ma.js").replace("name: \"MA\"", "name: \"Mine\"");
        QVERIFY(write(folder + "/ma.js", mine));
        QTRY_COMPARE(entry(0)["name"].toString(), QString("Mine"));
        QVERIFY(engine.editScript("ma")); // Not copied over it.
        QCOMPARE(opened.size(), 2);
        QCOMPARE(read(folder + "/ma.js"), mine);
        QVERIFY(!engine.editScript("../nothing"));
        QCOMPARE(opened.size(), 2);

        engine.resetScript("ma");
        QVERIFY(!QFile::exists(folder + "/ma.js"));
        QCOMPARE(entry(0)["name"].toString(), QString("MA"));
        QCOMPARE(read(dir.filePath("data/Trash/files/ma.js")), mine);

        QCOMPARE(engine.newScript(), QString("custom"));
        QCOMPARE(engine.newScript(), QString("custom-2"));
        QCOMPARE(opened.last(), folder + "/custom-2.js");
        QCOMPARE(engine.items().size(), 4);
        QVERIFY(entry(2)["error"].toString().isEmpty());
        engine.toggle("custom");
        const auto outputs = engine.evaluate(dailyBars(30), ChartPeriod::Day);
        QVERIFY2(outputs[0].error.isEmpty(), qPrintable(outputs[0].error));
        QCOMPARE(outputs[0].plots[0].label, QString("C20"));
        engine.resetScript("custom"); // Has nothing to go back to.
        QVERIFY(QFile::exists(folder + "/custom.js"));
    }

    void unusableDrawingsAreLeftOut() {
        QTemporaryDir dir;
        const QString path = dir.filePath("drawings.json");
        QVERIFY(write(path, R"({"700.HK": [{"period": 0, "p1": "x"}, {"p1": 1}, {"period": -1, "p1": 1}, {"period": 7, "t1": 1, "p1": 1, "t2": 2, "p2": 2},
            {"period": 4, "t1": 5, "p1": 1, "t2": 5, "p2": 2}, {"period": 4, "t1": 1, "p1": 1, "t2": 2}, 3, {"period": 0, "p1": 7}], "AAPL.US": 1})"));
        {
            Backend backend(nullptr, dir.path());
            backend.setChartPeriod(4);
            QVERIFY(backend.errorMessage().isEmpty());
            QCOMPARE(backend.currentDrawings().size(), 1);
            QCOMPARE(backend.currentDrawings().first().toMap()["price1"].toDouble(), 7.0);
        }
        // A broken file is kept aside, and the next line starts a new one, also
        // when an old watchlist is imported and saved at the same start.
        QVERIFY(write(path, "[1]"));
        QVERIFY(write(dir.filePath("watchlist.json"), "[{\"code\":\"sh600519\"}]"));
        Backend backend(nullptr, dir.path());
        QVERIFY(backend.errorMessage().contains("drawings"));
        const QStringList aside = QDir(dir.path()).entryList({"drawings.json.broken-*"});
        QCOMPARE(aside.size(), 1);
        QCOMPARE(read(dir.filePath(aside.first())), QByteArray("[1]"));
        backend.setChartPeriod(4);
        backend.addHorizontalLine(3);
        QVERIFY(QJsonDocument::fromJson(read(path)).isObject());
    }

    void watchlistOrderIsKept() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            backend.selectSymbol("600519.SH");
            backend.moveSelected(1); // Last already.
            QVERIFY(!QFile::exists(dir.filePath("symbols.json")));
            backend.moveSelected(-1);
            backend.moveSelected(-1);
            backend.moveSelected(-1);
            QCOMPARE(backend.selectedSymbol(), QString("600519.SH"));
            backend.selectSymbol("700.HK");
            backend.moveSelected(1);
        }
        Backend backend(nullptr, dir.path());
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"600519.SH", "AAPL.US", "700.HK"}));
    }

    void daysTurnAtTheExchange() {
        const auto at = [](const char *utc) { return QDateTime::fromString(utc, Qt::ISODate).toSecsSinceEpoch(); };
        QCOMPARE(SymbolResolver::exchangeDate("AAPL.US", at("2026-12-23T02:00:00Z")), QDate(2026, 12, 22));
        QCOMPARE(SymbolResolver::exchangeDate("700.HK", at("2026-12-22T17:00:00Z")), QDate(2026, 12, 23));
        QCOMPARE(SymbolResolver::exchangeDate("600519.SH", at("2026-12-22T17:00:00Z")), QDate(2026, 12, 23));
    }

    void intradayReloadsOnANewMinute() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        backend.start();
        QTRY_COMPARE(backend.currentIntraday().size(), 180);
        QCOMPARE(source.intradayRequests.size(), 1);

        QuoteSnapshot push = source.snapshot("700.HK");
        push.timestamp += 59 - push.timestamp % 60;
        source.emitPush(push);
        QCOMPARE(source.intradayRequests.size(), 1);
        ++push.timestamp;
        source.emitPush(push);
        ++push.timestamp;
        source.emitPush(push);
        QCOMPARE(source.intradayRequests, (QStringList{"700.HK", "700.HK"}));
    }

    void silenceIsProbed() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setProbeIntervals(200, 50);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        QCOMPARE(source.quoteRequests.size(), 1);

        // Closed markets are silent too: an answered probe changes nothing.
        QTRY_COMPARE(source.quoteRequests.size(), 2);
        QTest::qWait(80);
        QCOMPARE(backend.connectionState(), int(ConnectionState::Connected));

        source.setOffline(true);
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Degraded));

        // The reply that ends it brings the previous close along.
        QuoteSnapshot push = source.snapshot("700.HK");
        const double close = push.prevClose;
        QSignalSpy quotes(&source, &QuoteSource::quotesReceived);
        source.setOffline(false);
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Connected));
        QVERIFY(quotes.size() >= 1);
        QCOMPARE(backend.selectedPrevClose(), close);

        // A hidden window doesn't ask.
        backend.setWindowState(false, false);
        const int asked = source.quoteRequests.size();
        QTest::qWait(300);
        QCOMPARE(source.quoteRequests.size(), asked);
    }

    void failedProbeCountsAsLost() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setProbeIntervals(100, 5000);
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        QTRY_COMPARE(backend.currentIntraday().size(), 180);
        source.setFailNextFetch(true);
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Degraded));
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Connected));
    }

    void onlyTheLastSelectionLoadsItsChart() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(60);
        backend.setChartPeriod(4);
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        source.candleRequests.clear();
        for (const char *symbol : {"AAPL.US", "600519.SH", "700.HK", "AAPL.US", "600519.SH"}) {
            backend.selectSymbol(symbol);
            QCOMPARE(backend.selectedSymbol(), QString(symbol));
        }
        QVERIFY(backend.selectedHasQuote());
        QVERIFY(source.candleRequests.isEmpty());
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QCOMPARE(source.candleRequests, QStringList{"candles:600519.SH:4:0:1000"});
        // Loaded once per session, and only compared when shown again.
        backend.selectSymbol("700.HK");
        QCOMPARE(backend.currentCandles().size(), 120);
        QTest::qWait(120);
        QCOMPARE(source.candleRequests.mid(1), QStringList{"candles:700.HK:4:0:2"});
    }

    void pushesRedrawTheChartInBatches() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setChartPeriod(4);
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QTest::qWait(250);
        QuoteSnapshot push = source.snapshot("700.HK");
        const auto pushFor = [&](int ms) {
            QElapsedTimer clock;
            for (clock.start(); clock.elapsed() < ms; QTest::qWait(5)) {
                push.lastPrice += 0.01;
                source.emitPush(push);
            }
        };
        QSignalSpy redraws(&backend, &Backend::chartDataChanged);
        pushFor(500);
        QVERIFY2(redraws.size() >= 2 && redraws.size() <= 4, qPrintable(QString::number(redraws.size())));

        backend.setWindowState(false, false);
        redraws.clear();
        pushFor(250);
        QCOMPARE(redraws.size(), 0);
        QCOMPARE(backend.currentCandles().last().close, push.lastPrice);
        backend.setWindowState(true, true);
        QCOMPARE(redraws.size(), 1);

        // The same quote again is nothing new to draw.
        source.emitPush(push);
        QTest::qWait(250);
        QCOMPARE(redraws.size(), 1);
    }

    void theChartRestsBehindTheSearch() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(int(ChartPeriod::Day));
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        // Seen once, so that coming back to it later brings nothing new.
        backend.selectSymbol("AAPL.US");
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        backend.selectSymbol("700.HK");
        QTest::qWait(300);

        QuoteSnapshot push = source.snapshot("700.HK");
        const auto pushOne = [&] {
            push.lastPrice += 0.01;
            source.emitPush(push);
        };
        QSignalSpy redraws(&backend, &Backend::chartDataChanged);
        pushOne(); // One that is still waiting to be drawn rests as well.
        backend.openSearch();
        const auto before = redraws.size();
        for (int i = 0; i < 5; ++i) {
            pushOne();
            QTest::qWait(60);
        }
        QCOMPARE(redraws.size(), before);
        QCOMPARE(backend.currentCandles().last().close, push.lastPrice);
        backend.closeSearch();
        QTRY_COMPARE(redraws.size(), before + 1);
        QTest::qWait(300);
        QCOMPARE(redraws.size(), before + 1);

        // Another symbol is drawn at once, which leaves nothing to catch up on.
        backend.openSearch();
        pushOne();
        redraws.clear();
        backend.addAndSelectSymbol("AAPL.US");
        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));
        QCOMPARE(redraws.size(), 1);
        backend.closeSearch();
        QTest::qWait(300);
        QCOMPARE(redraws.size(), 1);
    }

    void rowsChangeOneAtATime() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        QSignalSpy changes(backend.watchlist(), &QAbstractItemModel::dataChanged);
        QuoteSnapshot push = source.snapshot("AAPL.US");
        push.lastPrice += 1;
        source.emitPush(push);
        source.emitPush(push);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes[0][0].toModelIndex().row(), 1);
        QCOMPARE(changes[0][1].toModelIndex().row(), 1);
    }

    void onlyChangedRolesAreAnnounced() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed());
        QSignalSpy changes(backend.watchlist(), &QAbstractItemModel::dataChanged);
        QSignalSpy selected(&backend, &Backend::selectedQuoteChanged);

        // No role shows these, but the quote has them.
        QuoteSnapshot push = source.snapshot("700.HK");
        push.volume += 100;
        push.turnover += 100;
        push.highPrice += 1;
        ++push.timestamp;
        source.emitPush(push);
        QCOMPARE(backend.watchlist()->quote("700.HK").volume, push.volume);
        QCOMPARE(backend.watchlist()->quote("700.HK").timestamp, push.timestamp);
        QCOMPARE(changes.size(), 0);
        QCOMPARE(selected.size(), 0);

        push.lastPrice += 1;
        source.emitPush(push);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(selected.size(), 1);
        QCOMPARE(changes[0][2].value<QList<int>>(),
                 (QList<int>{WatchlistModel::LastPriceRole, WatchlistModel::ChangeRole, WatchlistModel::ChangePercentRole}));
    }

    void hiddenRowsAreAnnouncedOnceShown() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed());
        QSignalSpy changes(backend.watchlist(), &QAbstractItemModel::dataChanged);
        QSignalSpy selected(&backend, &Backend::selectedQuoteChanged);

        backend.setWindowState(false, false);
        QuoteSnapshot push = source.snapshot("700.HK");
        for (int i = 0; i < 3; ++i) {
            push.lastPrice += 1;
            source.emitPush(push);
        }
        push.volume += 100; // Doesn't make it forget the price.
        source.emitPush(push);
        QCOMPARE(backend.selectedPrice(), push.lastPrice);
        QCOMPARE(backend.watchlist()->quote("700.HK").volume, push.volume);
        backend.retranslate();
        QVERIFY(backend.watchlists()->moveSymbol("700.HK", 1)); // What waits moves along.
        QCOMPARE(changes.size(), 0);
        QCOMPARE(selected.size(), 0);

        backend.setWindowState(true, true);
        QCOMPARE(changes.size(), 3); // The labels of all three rows.
        QCOMPARE(selected.size(), 1);
        QMap<int, QList<int>> byRow;
        for (const QList<QVariant> &args : std::as_const(changes))
            byRow[args[0].toModelIndex().row()] = args[2].value<QList<int>>();
        QCOMPARE(byRow.size(), 3);
        QCOMPARE(byRow[0], QList<int>{WatchlistModel::SessionLabelRole});
        QCOMPARE(byRow[1],
                 (QList<int>{WatchlistModel::LastPriceRole, WatchlistModel::ChangeRole, WatchlistModel::ChangePercentRole,
                             WatchlistModel::SessionLabelRole}));
        QCOMPARE(byRow[2], QList<int>{WatchlistModel::SessionLabelRole});
        backend.setWindowState(true, false);
        QCOMPARE(changes.size(), 3);
    }

    void slotsMayChangeTheRowsWhileResuming() {
        const QStringList symbols{"A.US", "B.US", "C.US"};
        for (const bool pauseAgain : {false, true}) {
            WatchlistStore store;
            QuoteStore quotes;
            WatchlistModel model(&store, &quotes);
            for (const QString &symbol : symbols) {
                QVERIFY(store.addSymbol(symbol));
                QVERIFY(quotes.ensure(symbol));
            }
            quotes.setNotificationsPaused(true);
            quotes.setSubscribed(symbols, true);
            QStringList announced;
            connect(&model, &QAbstractItemModel::dataChanged, this, [&](const QModelIndex &at) {
                const QString sym = at.data(WatchlistModel::SymbolRole).toString();
                announced << sym;
                if (announced.size() > 1)
                    return;
                if (pauseAgain)
                    quotes.setNotificationsPaused(true);
                else
                    store.removeSymbol(sym);
            });
            quotes.setNotificationsPaused(false);
            if (pauseAgain) {
                QCOMPARE(announced.size(), 1);
                quotes.setNotificationsPaused(false);
            }
            QCOMPARE(announced.size(), symbols.size());
            QCOMPARE(QSet<QString>(announced.cbegin(), announced.cend()), QSet<QString>(symbols.cbegin(), symbols.cend()));
        }
    }

    void rowsAreFoundAfterTheyMove() {
        WatchlistStore store;
        QuoteStore quotes;
        WatchlistModel model(&store, &quotes);
        const auto matches = [&] {
            const QStringList symbols = model.symbols();
            for (int i = 0; i < symbols.size(); ++i)
                if (model.indexOf(symbols[i]) != i || model.quote(symbols[i]).symbol != symbols[i])
                    return false;
            return symbols.size() == model.rowCount();
        };
        for (const char *symbol : {"A.US", "B.US", "C.US", "D.US", "E.US"}) {
            QVERIFY(store.addSymbol(symbol));
            QVERIFY(quotes.ensure(symbol));
        }
        QVERIFY(!store.addSymbol("C.US"));
        QVERIFY(matches());
        QVERIFY(store.moveSymbol("B.US", 2));
        QVERIFY(matches());
        QVERIFY(store.moveSymbol("E.US", 3));
        QVERIFY(matches());
        QVERIFY(store.moveSymbol("A.US", 3));
        QVERIFY(matches());
        QCOMPARE(model.symbols(), (QStringList{"C.US", "B.US", "E.US", "A.US", "D.US"}));
        QVERIFY(store.removeSymbol("B.US"));
        QVERIFY(matches());
        QCOMPARE(model.indexOf("B.US"), -1);
        QVERIFY(store.addSymbol("B.US"));
        QCOMPARE(model.indexOf("B.US"), 4);
        QVERIFY(matches());
    }

    void refusedSubscriptionIsShownAndTriedAgain() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setRetryDelays({30, 60});
        backend.start();
        const auto subscribed = [&](const char *symbol) {
            return backend.watchlist()->value(symbol, WatchlistModel::SubscribedRole).toBool();
        };
        QTRY_VERIFY(subscribed("700.HK") && subscribed("AAPL.US") && subscribed("600519.SH"));

        source.refused = {"300750.SZ"};
        backend.addAndSelectSymbol("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(backend.errorMessage().contains("300750.SZ"));
        // The others keep trading, which hides nothing and repairs nothing.
        QuoteSnapshot push = source.snapshot("700.HK");
        for (int i = 0; i < 20; ++i) {
            push.lastPrice += 0.01;
            source.emitPush(push);
            QTest::qWait(10);
        }
        QCOMPARE(backend.connectionState(), int(ConnectionState::Connected));
        QVERIFY(backend.selectedHasQuote());
        QVERIFY(!backend.selectedSubscribed());
        QVERIFY(subscribed("700.HK"));

        source.refused.clear();
        QTRY_VERIFY(backend.selectedSubscribed());
        QVERIFY(backend.errorMessage().isEmpty());
        QCOMPARE(source.subscribed.count("300750.SZ"), 1);
    }

    void oneRefusedSymbolDoesNotHoldBackTheRest() {
        QTemporaryDir dir;
        QJsonArray symbols{"9999.HK"};
        for (int i = 0; i < 29; ++i)
            symbols << QString::number(600000 + i) + ".SH";
        QVERIFY(write(dir.filePath("symbols.json"), QJsonDocument(symbols).toJson()));
        FakeQuoteSource source;
        source.refused = {"9999.HK"};
        Backend backend(&source, dir.path());
        backend.setRetryDelays({10});
        backend.start();
        QTRY_COMPARE(source.subscribed.size(), 29);
        QVERIFY(backend.errorMessage().contains("9999.HK"));
        backend.removeSymbol("9999.HK");
        // Still tracked while the chart stays on it; leaving it settles subscriptions.
        QCOMPARE(backend.selectedSymbol(), QString("9999.HK"));
        QVERIFY(backend.errorMessage().contains("9999.HK"));
        backend.selectSymbol("600000.SH");
        QVERIFY(backend.errorMessage().isEmpty());
    }

    void yesterdaysSnapshotIsNoPreviousClose() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setRetryDelays({60});
        backend.start();
        QTRY_VERIFY(backend.selectedHasChange());
        const QuoteSnapshot yesterday = source.snapshot("700.HK");
        source.setOffline(true); // The replies are sent by hand from here.

        // Late, but of the same day: its previous close still counts.
        QuoteSnapshot push = yesterday;
        push.prevClose = 0;
        push.timestamp += 60;
        source.emitPush(push);
        QuoteSnapshot corrected = yesterday;
        corrected.prevClose = 600;
        emit source.quotesReceived({corrected});
        QCOMPARE(backend.selectedPrevClose(), 600.0);
        QCOMPARE(backend.watchlist()->quote("700.HK").timestamp, push.timestamp);

        // The new day's push comes first, and no close is known for it.
        push.timestamp = yesterday.timestamp + 86400;
        push.lastPrice = 620;
        source.emitPush(push);
        QVERIFY(backend.selectedHasQuote());
        QVERIFY(!backend.selectedHasChange());
        emit source.quotesReceived({yesterday});
        QVERIFY(!backend.selectedHasChange());
        QCOMPARE(backend.selectedPrevClose(), 0.0);
        QCOMPARE(backend.selectedPrice(), 620.0);

        // So it is still being asked for, until today's snapshot is here.
        int asked = source.quoteRequests.size();
        QTRY_VERIFY(source.quoteRequests.size() > asked);
        QCOMPARE(source.quoteRequests.last(), QStringList{"700.HK"});
        QuoteSnapshot today = push;
        today.prevClose = 612.5;
        emit source.quotesReceived({today});
        QVERIFY(backend.selectedHasChange());
        QCOMPARE(backend.selectedChange(), 7.5);
        QTest::qWait(80);
        asked = source.quoteRequests.size();
        QTest::qWait(150);
        QCOMPARE(source.quoteRequests.size(), asked);
    }

    void failedIntradayComesBackWithTheNextMinute() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        backend.start();
        QTRY_VERIFY(!backend.currentIntraday().isEmpty());
        source.intradayRequests.clear();
        source.setFailNextFetch(true);
        backend.selectSymbol("600519.SH");
        QTRY_VERIFY(!backend.errorMessage().isEmpty());
        QVERIFY(backend.currentIntraday().isEmpty());
        QCOMPARE(source.intradayRequests.size(), 1);

        // Fails again: asked once in a minute, however many pushes it has.
        source.setFailNextFetch(true);
        QuoteSnapshot push = source.snapshot("600519.SH");
        push.timestamp += 60 - push.timestamp % 60;
        for (int i = 0; i < 5; ++i) {
            ++push.timestamp;
            source.emitPush(push);
            QTest::qWait(5);
        }
        QCOMPARE(source.intradayRequests.size(), 2);
        QVERIFY(backend.currentIntraday().isEmpty());

        push.timestamp += 60;
        source.emitPush(push);
        source.emitPush(push);
        QCOMPARE(source.intradayRequests.size(), 3);
        QTRY_COMPARE(backend.currentIntraday().size(), 180);
        QVERIFY(backend.errorMessage().isEmpty());

        // An overtaken reply doesn't take minutes away again.
        const auto points = backend.currentIntraday();
        emit source.intradayReceived("600519.SH", points.first(100));
        emit source.intradayReceived("600519.SH", {});
        QCOMPARE(backend.currentIntraday().size(), 180);
    }

    void lateExtendedPushStaysHistory() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.selectSymbol("AAPL.US");
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        QuoteSnapshot push = source.snapshot("AAPL.US");
        ++push.timestamp;
        source.emitPush(push);
        QuoteSnapshot late;
        late.symbol = "AAPL.US";
        late.session = late.extendedSession = TradeSession::PreMarket;
        late.hasExtendedQuote = true;
        late.extendedPrice = 1;
        late.extendedTimestamp = push.timestamp;
        source.emitPush(late);
        QVERIFY(!backend.selectedHasExtended());
        QVERIFY(backend.selectedSessionLabel().isEmpty());
        ++late.extendedTimestamp;
        source.emitPush(late);
        QVERIFY(backend.selectedHasExtended());
    }

    void onlyTheLatestLookupAnswers() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        source.setHoldStaticInfo(true);
        backend.addAndSelectSymbol("ZZZZ");
        backend.addAndSelectSymbol("300750");
        // The older, empty answer neither ends the newer lookup nor says so.
        source.releaseStaticInfo(0);
        QVERIFY(backend.searchHint().contains("300750.SZ"));
        source.releaseStaticInfo(0);
        QCOMPARE(backend.selectedSymbol(), QString("300750.SZ"));

        // Nor does one that arrives after the search was given up.
        backend.addAndSelectSymbol("NVDA");
        backend.querySymbolInput("");
        source.releaseStaticInfo(0);
        QVERIFY(backend.searchCandidates().isEmpty());
        QCOMPARE(backend.watchlist()->indexOf("NVDA.US"), -1);
    }

    void watchlistStopsAtItsLimit() {
        const auto codes = [](int count) {
            QJsonArray all;
            for (int i = 0; i < count; ++i)
                all << QJsonObject{{"code", "sh" + QString::number(600000 + i)}};
            return QJsonDocument(all).toJson();
        };
        QTemporaryDir full;
        QVERIFY(write(full.filePath("watchlist.json"), codes(kMaxWatchlistSize)));
        FakeQuoteSource source;
        Backend backend(&source, full.path());
        QCOMPARE(backend.watchlist()->rowCount(), kMaxWatchlistSize);
        QVERIFY(backend.errorMessage().isEmpty());
        backend.start();
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::Connected));
        backend.addAndSelectSymbol("AAPL");
        QTRY_VERIFY(backend.searchHint().contains("500"));
        QCOMPARE(backend.watchlist()->indexOf("AAPL.US"), -1);
        backend.removeSymbol("600000.SH");
        backend.addAndSelectSymbol("AAPL");
        QTRY_COMPARE(backend.selectedSymbol(), QString("AAPL.US"));

        // A longer list isn't cut short on disk.
        QTemporaryDir over;
        QVERIFY(write(over.filePath("watchlist.json"), codes(kMaxWatchlistSize + 1)));
        Backend cut(nullptr, over.path());
        QCOMPARE(cut.watchlist()->rowCount(), kMaxWatchlistSize);
        QVERIFY(cut.errorMessage().contains("500"));
        cut.removeSymbol("600000.SH");
        QCOMPARE(read(over.filePath("watchlist.json")), codes(kMaxWatchlistSize + 1));
        QVERIFY(!QFile::exists(over.filePath("symbols.json")));
        // Only the watchlist is held back: lines are still saved.
        cut.setChartPeriod(4);
        cut.addHorizontalLine(5);
        Backend again(nullptr, over.path());
        again.selectSymbol(cut.selectedSymbol());
        again.setChartPeriod(4);
        QCOMPARE(again.currentDrawings().size(), 1);
    }

    void missingCredentialsAreExplained() {
        FakeQuoteSource source(FakeQuoteSource::Scenario::MissingCredentials);
        Backend backend(&source);
        backend.start();
        QTRY_COMPARE(backend.connectionState(), int(ConnectionState::MissingCredentials));
        QVERIFY(backend.statusMessage().contains("longbridge.env"));
        source.setScenario(FakeQuoteSource::Scenario::UsOvernight);
        backend.retryConnection();
        QTRY_VERIFY(backend.selectedHasQuote());
        backend.selectSymbol("AAPL.US");
        QVERIFY(backend.selectedHasExtended());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void chineseCatalogIsComplete() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QStringList english = readCatalog(folder + "/en.json").keys();
        QVERIFY(!english.isEmpty());
        QCOMPARE(readCatalog(folder + "/zh-CN.json").keys(), english);
    }

    void chartSurvivesDegenerateData() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const QList<QVector<omatick::CandleBar>> daily{
            {},
            {{1704038400, 10, 11, 9, 10.5, 100, 1000}},
            {{1704038400, 10, 10, 10, 10, 0, 0}, {1704124800, 10, 10, 10, 10, 0, 0}},
            {{1704038400, 0, 0, 0, 0, 0, 0}},
            {{1704038400, nan, 11, 9, 10, 1, 1}, {1704124800, 10, inf, 9, 10, 1, 1}, {1704211200, 10, 11, 9, 10, -5, nan}},
        };
        const QList<QVector<omatick::IntradayPoint>> intraday{
            {},
            {{1704159000, 10, 10, 100, 1000}},
            {{1704159000, 10, 10, 0, 0}, {1704159060, 10, 10, 0, 0}},
            {{1704159000, nan, 10, 1, 1}, {1704159060, inf, 10, 1, 1}, {1704159120, 10, nan, -5, nan}, {1704159180, 0, 0, 0, 0}},
        };
        const QList<int> dailyKept{0, 1, 2, 1, 1};
        const QList<int> intradayKept{0, 1, 2, 1};

        CandleChartItem chart;
        for (const QSizeF size : {QSizeF(1000, 500), QSizeF(0, 0), QSizeF(-5, -5), QSizeF(70, 30), QSizeF(90, 60)}) {
            chart.setSize(size);
            for (double prevClose : {0.0, 10.0, nan}) {
                chart.setPrevClose(prevClose);
                auto check = [&](int kept) {
                    const int before = chart.paintCount();
                    render(chart);
                    QCOMPARE(chart.paintCount(), before + 1);
                    const QVariantMap found = chart.inspectAt(1000);
                    if (size.width() == 1000)
                        QCOMPARE(found.value("valid").toBool(), kept > 0);
                    if (!found.value("valid").toBool())
                        return;
                    QCOMPARE(found.value("index").toInt(), kept - 1);
                    for (const char *key : {"snapX", "snapY", "turnover", "avgPrice", "change", "changePercent"})
                        QVERIFY2(std::isfinite(found.value(key).toDouble()), key);
                };
                chart.setPeriod(4);
                for (int i = 0; i < daily.size(); ++i) {
                    chart.setCandles(daily[i]);
                    check(dailyKept[i]);
                }
                chart.setPeriod(0);
                for (int i = 0; i < intraday.size(); ++i) {
                    chart.setIntradayPoints(intraday[i]);
                    check(intradayKept[i]);
                }
            }
        }
        chart.setSize({1000, 500});
        QVERIFY(!chart.inspectAt(nan).value("valid").toBool());
    }

    void chartInspectsTheDailyBars() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setTimeZoneId("Asia/Shanghai");
        const auto bars = dailyBars(1000);
        chart.setCandles(bars);
        const QImage image = render(chart);

        // Past the right edge is still the newest bar.
        const QVariantMap last = chart.inspectAt(1000);
        QVERIFY(last.value("valid").toBool());
        QCOMPARE(last.value("index").toInt(), 999);
        QCOMPARE(last.value("timeText").toString(), QString("2026-09-26"));
        QCOMPARE(last.value("timestamp").toLongLong(), bars[999].timestamp);
        QCOMPARE(last.value("open").toDouble(), bars[999].open);
        QCOMPARE(last.value("high").toDouble(), bars[999].high);
        QCOMPARE(last.value("low").toDouble(), bars[999].low);
        QCOMPARE(last.value("close").toDouble(), bars[999].close);
        QCOMPARE(last.value("volume").toLongLong(), bars[999].volume);
        QCOMPARE(last.value("change").toDouble(), bars[999].close - bars[998].close);
        QCOMPARE(last.value("changePercent").toDouble(), (bars[999].close - bars[998].close) / bars[998].close * 100);

        // Only the newest bars that fit are shown, and the crosshair lands on them.
        const int oldest = chart.inspectAt(0).value("index").toInt();
        QVERIFY(oldest >= 880 && oldest <= 900);
        for (int x = 0; x < 932 - 8 * 8; x += 9) {
            const QVariantMap found = chart.inspectAt(x);
            const double snapX = found.value("snapX").toDouble();
            const double snapY = found.value("snapY").toDouble();
            QVERIFY(std::abs(snapX - x) <= 8);
            QVERIFY(snapY > found.value("plotTop").toDouble() && snapY < found.value("plotBottom").toDouble());
            QCOMPARE(chart.inspectAt(snapX).value("index"), found.value("index"));
            bool drawn = false;
            for (int y = int(snapY) - 1; y <= int(snapY) + 1; ++y)
                drawn |= image.pixelColor(int(snapX), y) != chart.backgroundColor();
            QVERIFY(drawn);
        }
    }

    void candlesAreSharpAtFractionalScales() {
        CandleChartItem chart;
        chart.setSize({1000, 480});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(1000));
        for (double ratio : {1.0, 1.25, 1.5, 1.6, 1.875, 2.0}) {
            chart.setPixelRatio(ratio);
            for (bool hollow : {false, true}) {
                chart.setHollowRises(hollow);
                chart.setBackgroundColor(hollow ? "#FFFFFF" : "#131313");
                chart.setUpColor(hollow ? "#2F2F2F" : "#B5B5B5");
                chart.setDownColor(hollow ? "#2F2F2F" : "#28579C");
                for (double zoom : {0.0, 3.0, -4.0, -14.0, 9.0}) {
                    chart.resetView();
                    chart.zoomAt(500, zoom);
                    const QString blur = blurIn(render(chart), panes(chart, {0, 0}), chart);
                    QVERIFY2(blur.isEmpty(), qPrintable(QString("%1x, zoom %2: %3").arg(ratio).arg(zoom).arg(blur)));
                }
            }
        }
        // Zooming all the way out at 1.6x fits over 700 bars with 1 px hairlines and
        // distinct rising/falling shades in light mode.
        chart.setPixelRatio(1.6);
        chart.setHollowRises(true);
        chart.setBackgroundColor("#FFFFFF");
        chart.setUpColor("#2F2F2F");
        chart.setDownColor("#2F2F2F");
        chart.resetView();
        chart.setRightMargin(1);
        chart.zoomAt(500, -25.0);
        const int firstIdx = chart.inspectAt(0)["index"].toInt();
        const int lastIdx = chart.inspectAt(1000)["index"].toInt();
        QVERIFY2(lastIdx - firstIdx + 1 >= 700, qPrintable(QString("visible=%1").arg(lastIdx - firstIdx + 1)));
        const QImage zoomed = render(chart);
        QVERIFY(blurIn(zoomed, panes(chart, {0, 0}), chart).isEmpty());
        const QColor lightHairline = over(QColor("#2F2F2F"), 0.52, QColor("#FFFFFF"));
        bool sawUp = false, sawDown = false;
        const QRect box = panes(chart, {0, 0});
        for (int y = box.top(); y <= box.bottom() && !(sawUp && sawDown); ++y) {
            for (int x = box.left(); x <= box.right(); ++x) {
                const QColor c = zoomed.pixelColor(x, y);
                if (c == lightHairline)
                    sawUp = true;
                else if (c == QColor("#2F2F2F"))
                    sawDown = true;
            }
        }
        QVERIFY(sawUp && sawDown);
        // Zooming back in from all the way out shows at once.
        const auto visible = [&] { return chart.inspectAt(1000)["index"].toInt() - chart.inspectAt(0)["index"].toInt() + 1; };
        for (double ratio : {1.6, 1.0}) {
            chart.setPixelRatio(ratio);
            chart.resetView();
            chart.zoomAt(500, -50.0);
            const int out = visible();
            chart.zoomAt(500, 2.0);
            QVERIFY2(visible() < out, qPrintable(QString("%1x: %2 of %3").arg(ratio).arg(visible()).arg(out)));
        }
    }

    void timeAxisStartsDaysAndHours() {
        const InLocale chinese("zh_CN");
        const QTimeZone hongKong("Asia/Hong_Kong");
        const QList<std::pair<QTime, int>> sessions{{QTime(9, 30), 150}, {QTime(13, 0), 180}};
        static const QRegularExpression natural("^(2026|[0-9]{1,2}月|[0-9]{1,2}|[0-9]{2}:(00|15|30|45))$");
        for (const auto &[period, minutes] : {std::pair{1, 5}, {2, 15}, {3, 60}}) {
            CandleChartItem chart;
            chart.setSize({1000, 500});
            chart.setTimeZoneId("Asia/Hong_Kong");
            chart.setPeriod(period);
            const auto bars = sessionBars(hongKong, minutes == 5 ? 30 : 120, minutes, sessions);
            chart.setCandles(bars);
            for (double zoom : {0.0, 3.0, 4.0, -12.0, 2.0}) {
                chart.zoomAt(500, zoom);
                for (int drag = 0; drag < 25; ++drag) {
                    // What stays in view while dragging stays labelled.
                    QMap<qsizetype, double> before;
                    for (const auto &tick : chart.timeTicks())
                        before[tick.index] = tick.left;
                    const int offset = chart.rightOffset();
                    chart.pan(37);
                    const QString wrong = crowded(chart);
                    QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
                    QSet<qsizetype> now;
                    for (const auto &tick : chart.timeTicks()) {
                        now << tick.index;
                        QVERIFY2(natural.match(tick.text).hasMatch(), qPrintable(tick.text));
                        // Only what is new: a date is where that day opens, and nowhere else.
                        const auto time = QDateTime::fromSecsSinceEpoch(bars[tick.index].timestamp, hongKong);
                        const QDate day = time.date();
                        const QDate last = QDateTime::fromSecsSinceEpoch(bars[tick.index - 1].timestamp, hongKong).date();
                        QCOMPARE(tick.text, day.year() != last.year()     ? QString::number(day.year())
                                            : day.month() != last.month() ? QString::number(day.month()) + "月"
                                            : day != last                 ? QString::number(day.day())
                                                                          : time.toString("HH:mm"));
                    }
                    const double moved = (chart.rightOffset() - offset) * std::max(2, qRound(chart.barStep()));
                    for (auto tick = before.cbegin(); tick != before.cend(); ++tick)
                        if (tick.value() + moved < 860)
                            QVERIFY(now.contains(tick.key()));
                }
                chart.pan(-1e6);
            }
        }

        // Every day in view is there at the usual zoom, with round hours between.
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setTimeZoneId("Asia/Hong_Kong");
        chart.setPeriod(1);
        chart.setCandles(sessionBars(hongKong, 5, 5, sessions));
        const QStringList texts = textsOf(chart.timeTicks());
        QVERIFY2(texts.contains("23") && texts.contains("13:00") && texts.contains("11:00"), qPrintable(texts.join(' ')));
        for (const QString &text : texts)
            QVERIFY2(!text.contains(':') || text.endsWith(":00"), qPrintable(texts.join(' ')));
        // Halves join them only when there is room for each, and make no hour bold.
        chart.zoomAt(1000, 4);
        QVERIFY(textsOf(chart.timeTicks()).contains("14:30"));
        for (const auto &tick : chart.timeTicks())
            QCOMPARE(tick.major, !tick.text.contains(':'));
        chart.resetView();
        // The readout still has it all.
        QCOMPARE(chart.inspectAt(1000)["timeText"].toString(), QString("01-23 15:55"));

        // A new year says so, by New York's calendar.
        const QTimeZone newYork("America/New_York");
        chart.setTimeZoneId("America/New_York");
        chart.setPeriod(3);
        chart.setCandles(sessionBars(newYork, 20, 60, {{QTime(9, 30), 390}}));
        chart.pan(150);
        const QString wrong = crowded(chart);
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
        QVERIFY2(textsOf(chart.timeTicks()).contains("2026"), qPrintable(textsOf(chart.timeTicks()).join(' ')));
        // With days this narrow there are only dates, and with wide ones times too.
        QVERIFY2(!textsOf(chart.timeTicks()).join(' ').contains(':'), qPrintable(textsOf(chart.timeTicks()).join(' ')));
        // Three of the day's seven candles on either side of a time are still too
        // few at 24 pixels, and no time out of sight makes the days bold.
        chart.zoomAt(500, 8);
        QVERIFY2(!textsOf(chart.timeTicks()).join(' ').contains(':'), qPrintable(textsOf(chart.timeTicks()).join(' ')));
        for (const auto &tick : chart.timeTicks())
            QCOMPARE(tick.major, tick.text == "2026");
        chart.zoomAt(500, 1);
        QVERIFY(textsOf(chart.timeTicks()).join(' ').contains(":30"));
    }

    void timeAxisOfADay() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setTimeZoneId("Asia/Shanghai");
        QVector<IntradayPoint> points;
        for (const auto &[open, length] : {std::pair{QTime(9, 30), 121}, {QTime(13, 0), 121}})
            for (int i = 0; i < length; ++i)
                points << IntradayPoint{QDateTime(QDate(2026, 1, 23), open.addSecs(i * 60), QTimeZone("Asia/Shanghai")).toSecsSinceEpoch(), 100, 100, 1, 1};
        chart.setIntradayPoints(points);
        QCOMPARE(crowded(chart), QString());
        const QStringList texts = textsOf(chart.timeTicks());
        for (const char *time : {"09:30", "10:00", "11:00", "13:00", "14:00", "15:00"})
            QVERIFY2(texts.contains(time), qPrintable(texts.join(' ')));
        QCOMPARE(majorsOf(chart.timeTicks()), QStringList());
        chart.setSize({300, 200});
        QCOMPARE(crowded(chart), QString());
        // It is the same from the first minute on.
        const QStringList narrow = textsOf(chart.timeTicks());
        chart.setIntradayPoints(points.mid(3, 1));
        QCOMPARE(textsOf(chart.timeTicks()), narrow);
    }

    void intradayPointsKeepTheirPlaces() {
        struct Exchange { const char *zone; QTime lunch; int morning; int minutes; QTime last; };
        for (const auto &[zone, lunch, morning, minutes, last] : {Exchange{"Asia/Shanghai", QTime(11, 30), 120, 241, QTime(15, 0)},
                                                                 {"Asia/Hong_Kong", QTime(12, 0), 150, 331, QTime(16, 0)},
                                                                 {"America/New_York", QTime(), 390, 390, QTime(15, 59)}}) {
            const auto at = [&, zone = zone](const QTime &time) { return QDateTime(QDate(2026, 12, 23), time, QTimeZone(zone)).toSecsSinceEpoch(); };
            QVector<IntradayPoint> all;
            for (int i = 0; i < minutes; ++i)
                all << IntradayPoint{(i < morning ? at(QTime(9, 30)) + i * 60 : at(QTime(13, 0)) + (i - morning) * 60), 100.0 + i % 7, 100, 1, 1};
            QCOMPARE(all.last().timestamp, at(last));

            CandleChartItem chart;
            chart.setSize({1000, 500});
            chart.setTimeZoneId(zone);
            chart.setIntradayPoints(all);
            const double width = chart.plotGeometry()["width"].toDouble();
            const auto place = [&](int i) { return (i + 0.5) * width / minutes; };
            const auto snapX = [&](double x) { return chart.inspectAt(x)["snapX"].toDouble(); };
            const QStringList labels = textsOf(chart.timeTicks());
            for (int count : {1, 20, morning, morning + 1, minutes}) {
                count = std::min(count, minutes);
                chart.setIntradayPoints(all.first(count));
                QCOMPARE(textsOf(chart.timeTicks()), labels);
                for (int i : {0, count / 2, count - 1}) {
                    QCOMPARE(chart.inspectAt(place(i))["index"].toInt(), i);
                    QVERIFY(std::abs(snapX(place(i)) - place(i)) < 1e-6);
                    QCOMPARE(chart.pointAt(place(i), 100)["timestamp"].toLongLong(), all[i].timestamp);
                }
                // What is still to come reads as the last there is.
                QCOMPARE(chart.inspectAt(width)["index"].toInt(), count - 1);
                QVERIFY(!render(chart).isNull());
            }
            // A minute without a trade leaves its place, and a half day's close at noon has one.
            QVector<IntradayPoint> gap = all.first(20);
            gap.remove(5, 3);
            chart.setIntradayPoints(gap);
            QVERIFY(std::abs(snapX(place(8)) - place(8)) < 1e-6);
            QCOMPARE(chart.inspectAt(place(6))["index"].toInt(), 4);
            if (lunch.isValid()) {
                chart.setIntradayPoints(all.first(morning) << IntradayPoint{at(lunch), 100, 100, 1, 1});
                QCOMPARE(chart.inspectAt(width)["index"].toInt(), morning);
                QVERIFY(std::abs(snapX(width) - place(morning)) < 1e-6);
            }
        }
    }

    void timeAxisStartsMonthsAndYears() {
        const InLocale chinese("zh_CN");
        const auto from = [](const QDate &first, int count, auto next) {
            QVector<CandleBar> bars;
            QDate day = first;
            for (int i = 0; i < count; ++i, day = next(day))
                bars << CandleBar{QDateTime(day, QTime(0, 0), QTimeZone("Asia/Shanghai")).toSecsSinceEpoch(), 10, 12, 9, 11, 100, 1};
            return bars;
        };
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setTimeZoneId("Asia/Shanghai");
        const auto check = [&](const char *pattern) {
            const QString wrong = crowded(chart);
            if (!wrong.isEmpty())
                return wrong;
            for (const QString &text : textsOf(chart.timeTicks()))
                if (!QRegularExpression(QRegularExpression::anchoredPattern(QString::fromUtf8(pattern))).match(text).hasMatch())
                    return text;
            return QString();
        };

        chart.setPeriod(int(ChartPeriod::Day));
        chart.setCandles(from(QDate(2025, 1, 2), 300, [](QDate day) { return day.addDays(day.dayOfWeek() == 5 ? 3 : 1); }));
        QCOMPARE(check("[0-9]{4}|[0-9]{1,2}月"), QString());
        QCOMPARE(textsOf(chart.timeTicks()), (QStringList{"10月", "11月", "12月", "2026", "2月"}));
        QCOMPARE(majorsOf(chart.timeTicks()), QStringList{"2026"});
        {
            const InLocale english("en_US");
            QCOMPARE(textsOf(chart.timeTicks()), (QStringList{"Oct", "Nov", "Dec", "2026", "Feb"}));
        }
        // Days come in when a week or so has room, five candles of 16 pixels apart
        // from the start of each month.
        chart.zoomAt(932, 5);
        QCOMPARE(check("[0-9]{4}|[0-9]{1,2}月|[0-9]{1,2}"), QString());
        QCOMPARE(textsOf(chart.timeTicks()), (QStringList{"15", "22", "2026", "8", "15", "22", "2月", "9", "16", "23"}));
        QCOMPARE(majorsOf(chart.timeTicks()), (QStringList{"2026", "2月"}));
        QCOMPARE(chart.inspectAt(1000)["timeText"].toString().size(), 10);

        chart.resetView();
        chart.setPeriod(int(ChartPeriod::Week));
        chart.setCandles(from(QDate(2022, 1, 3), 220, [](QDate day) { return day.addDays(7); }));
        QCOMPARE(check("[0-9]{4}|(4|7|10)月"), QString());
        QCOMPARE(majorsOf(chart.timeTicks()), (QStringList{"2025", "2026"}));
        chart.zoomAt(932, 3); // Every other month.
        QCOMPARE(check("[0-9]{4}|(3|5|7|9|11)月"), QString());
        QVERIFY(textsOf(chart.timeTicks()).contains("11月"));

        chart.resetView();
        chart.setPeriod(int(ChartPeriod::Month));
        chart.setCandles(from(QDate(2010, 1, 1), 197, [](QDate day) { return day.addMonths(1); }));
        QCOMPARE(check("[0-9]{4}"), QString());
        QVERIFY(textsOf(chart.timeTicks()).contains("2026"));
        QCOMPARE(majorsOf(chart.timeTicks()), QStringList());
        chart.zoomAt(932, 5);
        QCOMPARE(check("[0-9]{4}|7月"), QString());
        QVERIFY(textsOf(chart.timeTicks()).contains("7月"));
        QVERIFY(majorsOf(chart.timeTicks()).contains("2025") && !majorsOf(chart.timeTicks()).contains("7月"));

        // The Spring Festival leaves February 14 trading days, and March its label.
        chart.resetView();
        chart.setPeriod(int(ChartPeriod::Day));
        chart.setCandles(from(QDate(2025, 10, 1), 120, [](QDate day) {
            day = day.addDays(day.dayOfWeek() == 5 ? 3 : 1);
            return day == QDate(2026, 2, 16) ? QDate(2026, 2, 24) : day;
        }));
        chart.zoomAt(932, -2); // To 6 pixels, of which 14 candles just have enough.
        QCOMPARE(crowded(chart), QString());
        QCOMPARE(textsOf(chart.timeTicks()), (QStringList{"11月", "12月", "2026", "2月", "3月"}));
    }

    void timeAxisKeepsItsLabels() {
        const InLocale chinese("zh_CN");
        const QTimeZone hongKong("Asia/Hong_Kong");
        for (const auto &[period, minutes, zoom] : {std::tuple{2, 15, 0.0}, {3, 60, 0.0}, {3, 60, 5.0}, {4, 1440, 5.0}}) {
            const auto bars = sessionBars(hongKong, 200, minutes, {{QTime(9, 30), 150}, {QTime(13, 0), minutes == 1440 ? 0 : 180}});
            CandleChartItem chart;
            chart.setSize({1000, 500});
            chart.setTimeZoneId("Asia/Hong_Kong");
            chart.setPeriod(period);
            // Near the oldest loaded, as a pan is before more come in front.
            const qsizetype more = bars.size() / 2 + 3;
            chart.setCandles(bars.mid(more));
            chart.zoomAt(500, zoom);
            chart.pan(1e6);
            const auto labels = [&](qsizetype shift) {
                QMap<qsizetype, std::pair<QString, bool>> found;
                bool sure = false; // From the first month on, where the days start afresh.
                for (const auto &tick : chart.timeTicks()) {
                    sure = sure || tick.text.endsWith("月") || tick.text.size() == 4;
                    if (sure)
                        found[tick.index + shift] = {tick.text, tick.major};
                }
                return found;
            };
            while (labels(more).size() < 2 && chart.rightOffset() > 0)
                chart.pan(-40);
            const auto before = labels(more);
            QVERIFY2(before.size() >= 2, qPrintable(textsOf(chart.timeTicks()).join(' ')));
            chart.setCandles(bars);
            QCOMPARE(crowded(chart), QString());
            QVERIFY2(labels(0) == before, qPrintable(textsOf(chart.timeTicks()).join(' ')));
        }

        // The first candle of a day doesn't take the times off the days before.
        const auto bars = sessionBars(QTimeZone("Asia/Shanghai"), 4, 15, {{QTime(9, 30), 120}, {QTime(13, 0), 120}});
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setTimeZoneId("Asia/Shanghai");
        chart.setPeriod(2);
        chart.setCandles(bars.first(48));
        chart.zoomAt(1000, 2);
        const QStringList before = textsOf(chart.timeTicks());
        QVERIFY2(before.contains("13:00"), qPrintable(before.join(' ')));
        chart.setCandles(bars.first(49));
        const QStringList after = textsOf(chart.timeTicks());
        QCOMPARE(after.count("13:00"), before.count("13:00"));
    }

    void volumeStaysBehindThePrices() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        auto bars = dailyBars(100);
        // The lowest candle of all has the most volume, which reaches up to it.
        bars[99] = {bars[99].timestamp, 84, 85, 80, 81, 1000000, 1};
        for (bool hollow : {false, true}) {
            chart.setHollowRises(hollow);
            bars[99].close = hollow ? 84.5 : 81; // Rising, and so see-through, or falling.
            chart.setCandles(bars);
            const QImage image = render(chart);
            const QVariantMap last = chart.inspectAt(1000);
            const int x = int(last["snapX"].toDouble());
            const double bottom = last["plotBottom"].toDouble();
            QCOMPARE(bottom, 480.0); // Down to the time axis.
            // Up to its top, a solid bar without an outline.
            const QColor volume = image.pixelColor(x, int(bottom) - 1);
            QVERIFY(volume != chart.backgroundColor());
            for (int y = int(bottom - 0.2 * bottom); y < int(bottom); ++y)
                if (image.pixelColor(x, y) != chart.downColor() && image.pixelColor(x, y) != chart.upColor())
                    QCOMPARE(image.pixelColor(x, y), volume);
            QCOMPARE(image.pixelColor(x - 2, int(bottom) - 1), volume);
            QCOMPARE(image.pixelColor(x, int(bottom - 0.225 * bottom)) == volume, false);
            // The prices end above the room left for it, and the wick is over it.
            const double low = 0.83 * bottom;
            QCOMPARE(image.pixelColor(x, int(low) - 2), hollow ? chart.upColor() : chart.downColor());
        }
    }

    void chartKeepsItsPlace() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        const auto all = dailyBars(900);
        chart.setCandles(all.mid(300, 500));
        const auto seen = [&](double x) {
            const QVariantMap found = chart.inspectAt(x);
            return std::pair(found["timestamp"].toLongLong(), found["snapX"].toDouble());
        };
        // The newest candle stays in view while the view is of the newest.
        chart.setCandles(all.mid(300, 501));
        QCOMPARE(chart.rightOffset(), -8);
        QCOMPARE(seen(1000).first, all[800].timestamp);

        chart.pan(400);
        QCOMPARE(chart.rightOffset(), 42);
        const auto before = seen(400);
        chart.setCandles(all.first(801)); // 300 more in front.
        QCOMPARE(seen(400), before);
        chart.setCandles(all.first(803)); // And two at the end.
        QCOMPARE(seen(400), before);
        QCOMPARE(chart.rightOffset(), 44);

        // Zooming in and out again and again doesn't wander.
        for (int i = 0; i < 40; ++i)
            chart.zoomAt(400, i % 4 < 2 ? 0.7 : -0.7);
        QVERIFY(std::abs(seen(400).first - before.first) <= 86400);
        chart.zoomAt(400, 3);
        QVERIFY(std::abs(seen(400).first - before.first) <= 86400);

        // It stops at the oldest candle, and with the newest in the middle.
        chart.pan(1e6);
        QCOMPARE(chart.inspectAt(0)["index"].toInt(), 0);
        chart.pan(-1e6);
        QCOMPARE(seen(1000).first, all[802].timestamp);
        QVERIFY(std::abs(seen(1000).second - 466) <= 2 * chart.barStep());

        // A day of trading is always shown whole.
        chart.setPeriod(0);
        chart.setIntradayPoints(intradayPoints(240, 100, 100));
        const auto day = seen(400);
        chart.zoomAt(400, 5);
        chart.pan(300);
        QCOMPARE(seen(400), day);
    }

    void roomIsLeftBesideTheNewest() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        const auto newestX = [&] { return chart.inspectAt(1000)["snapX"].toDouble(); };
        // 932 pixels of 8 each. A new listing's few candles are at the right too.
        for (int count : {1, 10, 105, 108, 109, 116, 117, 500}) {
            chart.setCandles(dailyBars(count));
            for (double by : {0.0, -1e6, 1e6}) {
                chart.resetView();
                chart.pan(by);
                render(chart);
                const int first = chart.inspectAt(-10)["index"].toInt();
                QCOMPARE(chart.inspectAt(1000)["index"].toInt(), by > 0 && count > 116 ? 115 : count - 1);
                QCOMPARE(first, by > 0 ? 0 : std::max(0, count - (by < 0 ? 58 : 108)));
                QVERIFY(chart.inspectAt(-10)["snapX"].toDouble() > 0 && newestX() < 932);
                if (by == 0)
                    QVERIFY(std::abs(newestX() - (932 - 8 * 8 - 4)) <= 1);
            }
        }
        // In a pane for one or two candles there is still one.
        chart.setSize({78, 500});
        chart.resetView();
        QCOMPARE(chart.inspectAt(0)["index"].toInt(), 499);
        chart.setSize({1000, 500});

        // Zooming out never adds to it, wherever the pointer is.
        for (double x : {0.0, 400.0, 931.0}) {
            chart.resetView();
            for (int i = 0; i < 12; ++i) {
                chart.zoomAt(x, -1);
                const double step = std::max(2, qRound(chart.barStep()));
                QVERIFY(-chart.rightOffset() * step <= 932 * 0.07 + step);
            }
            chart.resetView();
            chart.pan(-160);
            QCOMPARE(chart.rightOffset(), -28);
            chart.zoomAt(x, -3);
            QVERIFY(chart.rightOffset() >= -28);
        }

        // Going back to the newest keeps the zoom and the price axis.
        chart.resetView();
        QVERIFY(!chart.awayFromLatest());
        chart.pan(-16);
        QVERIFY(!chart.awayFromLatest());
        chart.pan(-8);
        QVERIFY(chart.awayFromLatest());
        chart.resetView();
        chart.zoomAt(400, 3);
        chart.scalePriceAxis(50);
        chart.pan(500);
        QVERIFY(chart.awayFromLatest());
        const double step = chart.barStep();
        chart.jumpToLatest();
        QCOMPARE(chart.rightOffset(), restingOffset(chart));
        QCOMPARE(chart.barStep(), step);
        QVERIFY(!chart.autoScale() && !chart.awayFromLatest());
        chart.pan(500);
        chart.setPeriod(0);
        QVERIFY(!chart.awayFromLatest());
    }

    void priceAxisIsTheUsers() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(500));
        const auto height = [&] { return chart.mapHorizontal(100)["y"].toDouble() - chart.mapHorizontal(101)["y"].toDouble(); };
        const auto y = [&] { return chart.mapHorizontal(100)["y"].toDouble(); };
        for (bool log : {false, true}) {
            chart.setLogScale(log);
            QVERIFY(chart.autoScale());
            const double automatic = height();
            const double middle = chart.pointAt(100, 240)["price"].toDouble();
            // Automatic, it can't be dragged; and a wrong number is none.
            const double before = y();
            chart.pan(0, 30);
            chart.scalePriceAxis(std::numeric_limits<double>::quiet_NaN());
            QCOMPARE(y(), before);
            QVERIFY(chart.autoScale());

            chart.scalePriceAxis(100); // Down: flatter candles.
            QVERIFY(!chart.autoScale());
            QVERIFY(std::abs(height() / automatic - std::exp(-0.5)) < 0.1);
            QVERIFY(std::abs(chart.pointAt(100, 240)["price"].toDouble() - middle) < 1e-9);
            chart.scalePriceAxis(-200); // Up: taller ones.
            QVERIFY(std::abs(height() / automatic - std::exp(0.5)) < 0.1);

            // What was dragged stays under the pointer.
            const double at = y();
            const int offset = chart.rightOffset();
            chart.pan(80, 30);
            QVERIFY(std::abs(y() - at - 30) <= 1);
            QCOMPARE(chart.rightOffset(), offset + 10);
            chart.resetAutoScale();
            QVERIFY(chart.autoScale());
            chart.jumpToLatest();
            QCOMPARE(height(), automatic);

            // No drag is too long, either way.
            for (double by : {-1e9, 1e9, -1e9}) {
                chart.scalePriceAxis(by);
                render(chart);
                const double top = chart.pointAt(100, 0)["price"].toDouble();
                const double bottom = chart.pointAt(100, 479)["price"].toDouble();
                QVERIFY(std::isfinite(top) && std::isfinite(bottom) && top > bottom);
            }
            chart.resetView();
            QVERIFY(chart.autoScale());
            chart.scalePriceAxis(10); // The other axis then starts anew.
        }
        // The day's chart has no use for it.
        chart.setPeriod(0);
        chart.setIntradayPoints(intradayPoints(240, 100, 100));
        const QVariantMap day = chart.pointAt(400, 100);
        chart.scalePriceAxis(100);
        chart.pan(0, 50);
        QCOMPARE(chart.pointAt(400, 100), day);

        // Nor does another symbol or period.
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(4);
        CandleChartItem followed;
        followed.setSize({600, 400});
        followed.setController(backend.primaryChart());
        backend.start();
        for (const auto &change : QList<std::function<void()>>{[&] { backend.selectSymbol("AAPL.US"); }, [&] { backend.setChartPeriod(5); }}) {
            QTRY_VERIFY(followed.mapHorizontal(1)["valid"].toBool());
            followed.pan(200);
            followed.scalePriceAxis(40);
            QVERIFY(!followed.autoScale());
            change();
            QVERIFY(followed.autoScale());
            QCOMPARE(followed.rightOffset(), restingOffset(followed));
        }
    }

    void candlesStayInThePane() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setLabelPixelSize(11);
        auto bars = dailyBars(200);
        chart.setCandles(bars);
        const auto lineAt = [&](const QImage &image) {
            const QColor line = over(chart.mutedColor(), 0.5, chart.backgroundColor());
            // Beside the newest candle there is nothing else.
            for (int y = 0; y < 480; ++y)
                for (int x = 890; x < 900; ++x)
                    if (image.pixelColor(x, y) == line)
                        return y;
            return -1;
        };
        for (double ratio : {1.0, 1.6}) {
            chart.setPixelRatio(ratio);
            chart.resetView();
            chart.scalePriceAxis(-300);
            for (double by : {0.0, 200.0, -400.0}) {
                chart.pan(0, by);
                const QImage image = render(chart);
                // Nothing but labels under the panes, and none of them in a candle's color.
                for (int y = int(480 * ratio); y < image.height(); ++y)
                    for (int x = 0; x < int(932 * ratio); ++x)
                        QVERIFY(image.pixelColor(x, y) != chart.upColor() && image.pixelColor(x, y) != chart.downColor());
            }
        }
        // The last price's line is there as long as the price is, and never at the edge instead.
        chart.setPixelRatio(1);
        chart.resetView();
        const auto last = [&] { return chart.mapHorizontal(bars.last().close)["y"].toDouble(); };
        QVERIFY(std::abs(lineAt(render(chart)) - last()) <= 1);
        chart.scalePriceAxis(1);
        chart.pan(0, 470 - last());
        QVERIFY(std::abs(lineAt(render(chart)) - last()) <= 1);
        chart.pan(0, 30);
        QCOMPARE(lineAt(render(chart)), -1);
        chart.pan(0, -530);
        QCOMPARE(lineAt(render(chart)), -1);
    }

    void logScaleSkipsPricesItCannotShow() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        auto bars = dailyBars(100);
        for (int i = 0; i < 30; ++i)
            bars[i] = {bars[i].timestamp, double(i - 40), double(i - 28), double(i - 45), double(i - 35), 100, 1};
        chart.setCandles(bars);
        QVector<QVariantMap> linear;
        for (int x = 0; x < 932; x += 7)
            linear << chart.inspectAt(x);
        chart.setLogScale(true);
        render(chart);
        for (int i = 0; i < linear.size(); ++i) {
            const QVariantMap found = chart.inspectAt(i * 7);
            QCOMPARE(found["index"], linear[i]["index"]);
            QCOMPARE(found["snapX"], linear[i]["snapX"]);
            QVERIFY(std::isfinite(found["snapY"].toDouble()));
            QVERIFY(found["snapY"].toDouble() >= 0 && found["snapY"].toDouble() <= found["plotBottom"].toDouble());
        }
        // The same ratio is the same distance, wherever it is.
        QVector<CandleBar> doubling;
        for (int i = 0; i < 6; ++i)
            doubling << CandleBar{bars[i].timestamp, std::pow(2, i), std::pow(2, i), std::pow(2, i), std::pow(2, i), 1, 1};
        chart.setCandles(doubling);
        QVector<double> y;
        for (int i = 5; i >= 0; --i)
            y << chart.inspectAt(932 - (8 + i) * 8 - 4)["snapY"].toDouble();
        QVERIFY(y[0] - y[1] > 10);
        for (int i = 2; i < y.size(); ++i)
            QVERIFY(std::abs((y[i - 1] - y[i]) - (y[0] - y[1])) < 1e-6);
        // Nothing but such prices leaves an empty chart, not a broken one.
        chart.setCandles(bars.first(30));
        render(chart);
        QVERIFY(std::isfinite(chart.inspectAt(900)["snapY"].toDouble()));
    }

    void indicatorLinesAreTheSameInEveryFormat() {
        CandleChartItem chart;
        chart.setPixelRatio(1.6);
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(200));
        const QImage without = render(chart);
        QVector<double> values;
        for (int i = 0; i < 200; ++i)
            values << 100 + 8 * std::sin(i / 7.0);
        chart.setIndicators({{"a", "A", {}, {{IndicatorPlot::Kind::Line, "L", values, {}, 0, "#e05020", 2}}}});
        const QImage argb = render(chart);
        const QImage rgba = render(chart, QImage::Format_RGBA8888_Premultiplied);
        int worst = 0, inked = 0;
        for (int y = 0; y < argb.height(); ++y)
            for (int x = 0; x < argb.width(); ++x) {
                const QColor a = argb.pixelColor(x, y), b = rgba.pixelColor(x, y);
                worst = std::max({worst, std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                                  std::abs(a.blue() - b.blue()), std::abs(a.alpha() - b.alpha())});
                inked += a != without.pixelColor(x, y) && a.red() > a.blue() + 100;
            }
        QVERIFY2(worst <= 1, qPrintable(QString::number(worst)));
        QVERIFY(inked > 1000);
    }

    // As much ink as QPainter's own stroke, which other formats still get.
    void steepIndicatorLinesKeepTheirInk() {
        CandleChartItem chart;
        chart.setPixelRatio(1.6);
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setShowVolume(false);
        const auto bars = dailyBars(100);
        chart.setCandles(bars);
        const auto priceAt = [&](double y) { return chart.pointAt(0, y)["price"].toDouble(); };
        QVector<double> smooth, jumps, slopes;
        for (int i = 0; i < 100; ++i) {
            smooth << priceAt(240 + 60 * std::sin(i / 12.0));
            jumps << priceAt(i / 5 % 2 ? 280 : 200); // 80 px, within one bar.
            slopes << priceAt(120 + 30 * std::abs(i % 16 - 8)); // 75 degrees.
        }
        const auto ink = [&](const QVector<double> &values, double width, QImage::Format format) {
            chart.setIndicators({});
            const QImage without = render(chart, format);
            chart.setIndicators({{"a", "A", {}, {{IndicatorPlot::Kind::Line, "L", values, {}, 0, "#e05020", width}}}});
            const QImage with = render(chart, format);
            double sum = 0;
            for (int y = 0; y < with.height(); ++y)
                for (int x = 0; x < with.width(); ++x) {
                    const QColor a = with.pixelColor(x, y), b = without.pixelColor(x, y);
                    sum += std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue());
                }
            return sum;
        };
        for (double width : {1.0, 3.0})
            for (const auto &[name, values] : {std::pair{"smooth", smooth}, {"jumps", jumps}, {"slopes", slopes}}) {
                const double direct = ink(values, width, QImage::Format_RGBA8888_Premultiplied);
                const double stroked = ink(values, width, QImage::Format_ARGB32);
                QVERIFY(stroked > 0);
                QVERIFY(direct != stroked); // Or nothing was compared.
                QVERIFY2(std::abs(direct / stroked - 1) <= 0.05,
                         qPrintable(QString("%1 %2: %3").arg(name).arg(width).arg(direct / stroked)));
            }
    }

    void indicatorLinesStayInThePane() {
        CandleChartItem chart;
        chart.setPixelRatio(1.6);
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setCandles(dailyBars(1200));
        chart.pan(8 * 8); // To the right edge.
        chart.zoomAt(1000, -30);
        chart.scalePriceAxis(-300);
        QVERIFY(!chart.autoScale());
        const QImage without = render(chart, QImage::Format_RGBA8888_Premultiplied);
        const double top = chart.pointAt(0, 0)["price"].toDouble();
        const double bottom = chart.pointAt(0, 470)["price"].toDouble();
        QVector<double> values;
        for (int i = 0; i < 1200; ++i)
            values << (top + bottom) / 2 + (top - bottom) * std::sin(i / 9.0);
        values[1100] = 1e300; // A script may answer anything.
        chart.setIndicators({{"a", "A", {}, {{IndicatorPlot::Kind::Line, "L", values, {}, 0, "#e05020", 4}}}});
        const QImage with = render(chart, QImage::Format_RGBA8888_Premultiplied);
        const QVariantMap plot = chart.plotGeometry();
        const int right = qRound(plot["right"].toDouble() * 1.6), foot = qRound(plot["bottom"].toDouble() * 1.6);
        int outside = 0, first = 0, last = 0;
        for (int y = 0; y < with.height(); ++y)
            for (int x = 0; x < with.width(); ++x)
                if (with.pixel(x, y) != without.pixel(x, y)) {
                    outside += x >= right || y >= foot;
                    first += y == 0;
                    last += y == foot - 1;
                }
        QCOMPARE(outside, 0);
        QVERIFY(first > 0 && last > 0); // It does leave on both sides.
    }

    void indicatorsAreDrawnAndReadOut() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setPalette({"#ff0000", "#00ff00"});
        const auto bars = dailyBars(116); // As many as fit.
        chart.setCandles(bars);
        chart.pan(8 * 8);
        QCOMPARE(chart.inspectAt(0)["index"].toInt(), 0);
        QVERIFY(chart.indicatorLegend().isEmpty());
        QVERIFY(chart.inspectAt(100)["indicatorValues"].toList().isEmpty());
        const double price = chart.pointAt(0, 0)["price"].toDouble();
        const QImage without = render(chart);

        // Two lines with a gap in one, and a band that is only there for a while.
        IndicatorPlot red{IndicatorPlot::Kind::Line, "R", QVector<double>(116, 104), {}, 0, {}, 3};
        for (int i = 40; i < 60; ++i)
            red.values[i] = nan;
        const IndicatorPlot magenta{IndicatorPlot::Kind::Line, "M", QVector<double>(116, 96), {}, 0, "#ff00ff", 3};
        IndicatorPlot band{IndicatorPlot::Kind::Band, {}, QVector<double>(116, 108), QVector<double>(116, 92), 1, {}, 1};
        for (int i = 0; i < 80; ++i)
            (i % 2 ? band.values : band.values2)[i] = nan;
        const IndicatorPlot unfit{IndicatorPlot::Kind::Line, "U", {1, 2}, {}, 0, {}, 1};
        chart.setIndicators({{"a", "A", {}, {red, band}}, {"b", "B", "broken", {}}, {"c", "C", {}, {unfit, magenta}}});
        QCOMPARE(chart.pointAt(0, 0)["price"].toDouble(), price); // The axis stays.
        const QVariantList legend = chart.indicatorLegend();
        QCOMPARE(legend.size(), 3);
        QCOMPARE(legend[0].toMap()["series"].toList(), (QVariantList{QVariantMap{{"label", "R"}, {"colorIndex", 0}, {"color", QVariant()}, {"hidden", false}}}));
        QCOMPARE(legend[1].toMap()["error"].toString(), QString("broken"));
        QCOMPARE(legend[2].toMap()["series"].toList()[0].toMap()["color"].value<QColor>(), QColor("#ff00ff"));
        QCOMPARE(chart.inspectAt(4)["indicatorValues"].toList(), (QVariantList{104.0, 96.0}));
        QCOMPARE(chart.inspectAt(45 * 8)["indicatorValues"].toList(), (QVariantList{QVariant(), 96.0}));

        const auto pixel = [&](const QImage &image, int bar, double at) {
            return image.pixelColor(QPointF(chart.inspectAt(0)["snapX"].toDouble() + bar * 8 + 4, chart.mapHorizontal(at)["y"].toDouble()).toPoint());
        };
        const auto isRed = [](const QColor &c) { return c.red() > 200 && c.green() < 60 && c.blue() < 60; };
        const QImage with = render(chart);
        QVERIFY(isRed(pixel(with, 10, 104)));
        QVERIFY(!isRed(pixel(with, 50, 104)));
        QVERIFY(isRed(pixel(with, 70, 104)));
        const QColor other = pixel(with, 50, 96);
        QVERIFY(other.red() > 200 && other.green() < 60 && other.blue() > 200);
        // Green over the paper from the 80th bar on, where both edges are.
        const auto tinted = [&](const QImage &image, int bar) {
            const int x = int(chart.inspectAt(0)["snapX"].toDouble() + bar * 8 + 4);
            for (int y = 0; y < 400; ++y)
                if (const QColor c = image.pixelColor(x, y); c.green() > c.red() + 15 && c.green() > c.blue() + 15)
                    return true;
            return false;
        };
        QVERIFY(!tinted(with, 30));
        QVERIFY(tinted(with, 100));

        // Other colors change no value, only the picture.
        QSignalSpy data(&chart, &CandleChartItem::dataChanged);
        chart.setPalette({"#0000ff", "#00ff00"});
        QCOMPARE(data.size(), 0);
        QVERIFY(pixel(render(chart), 10, 104).blue() > 200);

        // On a logarithm there is no place for zero or less.
        for (int i = 0; i < 116; ++i) {
            if (i >= 20 && i < 30)
                red.values[i] = i % 2 ? 0 : -5;
            band.values[i] = 108;
            band.values2[i] = i < 60 ? -1 : 92;
        }
        chart.setPalette({"#ff0000", "#00ff00"});
        chart.setLogScale(true);
        chart.setIndicators({{"a", "A", {}, {red, band}}});
        const QImage log = render(chart);
        QVERIFY(isRed(pixel(log, 10, 104)));
        QVERIFY(!isRed(pixel(log, 25, 104)));
        QVERIFY(isRed(pixel(log, 34, 104)));
        QVERIFY(!tinted(log, 30));
        QVERIFY(tinted(log, 100));
        QCOMPARE(chart.inspectAt(24 * 8 + 8)["indicatorValues"].toList()[0].toDouble(), -5.0);

        // They are of the bars there were.
        chart.setLogScale(false);
        chart.setCandles(bars);
        QVERIFY(chart.indicatorLegend().isEmpty());
        QCOMPARE(render(chart), without);
        chart.setPeriod(0);
        chart.setIntradayPoints(intradayPoints(10, 100, 100));
        QVERIFY(!chart.inspectAt(100).contains("indicatorValues"));
    }

    void longestAverageReachesTheLeftEdge() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setChartPeriod(4);
        backend.indicators()->toggle("ma");
        backend.indicators()->setParam("ma", "periods", "250");
        CandleChartItem chart;
        chart.setSize({600, 400});
        chart.setController(backend.primaryChart());
        backend.start();
        // 120 are loaded at first, 66 of them visible.
        QTRY_VERIFY(!chart.empty());
        QTRY_VERIFY(chart.inspectAt(0)["index"].toInt() >= 250);
        QVERIFY(chart.inspectAt(0)["indicatorValues"].toList()[0].isValid());

        // The chart follows its own backend's indicators, and no other's.
        backend.indicators()->toggle("ma");
        QVERIFY(chart.indicatorLegend().isEmpty());
        Backend another(&source);
        chart.setController(another.primaryChart());
        backend.indicators()->toggle("ma");
        QVERIFY(chart.indicatorLegend().isEmpty());
    }

    void logScaleWithoutAnAxisHasNoPrices() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        auto bars = dailyBars(400);
        for (int i = 0; i < 200; ++i)
            bars[i] = {bars[i].timestamp, -2, 3, -3, 2, 100, 1}; // Averages of 2, but no candle to draw.
        chart.setCandles(bars);
        chart.setLogScale(true);
        const auto valid = [&] {
            return QList<bool>{chart.pointAt(300, 100)["valid"].toBool(), chart.mapHorizontal(2)["valid"].toBool(),
                               chart.mapTrend(bars[10].timestamp, 1.5, bars[50].timestamp, 2)["valid"].toBool()};
        };
        QCOMPARE(valid(), QList<bool>({true, true, true}));
        chart.pan(1e6);
        QCOMPARE(chart.inspectAt(0)["index"].toInt(), 0);
        QCOMPARE(valid(), QList<bool>({false, false, false}));
        const QImage without = render(chart);
        chart.setIndicators({{"a", "A", {}, {{IndicatorPlot::Kind::Line, "L", QVector<double>(400, 2), {}, 0, {}, 1},
                                             {IndicatorPlot::Kind::Band, {}, QVector<double>(400, 3), QVector<double>(400, 2), 0, {}, 1}}}});
        QCOMPARE(render(chart), without);
        // It can still be zoomed, and panned back to where there are prices.
        const double step = chart.barStep();
        chart.zoomAt(300, 1);
        QVERIFY(chart.barStep() > step);
        chart.pan(-1e6);
        QVERIFY(chart.rightOffset() < 0);
        QCOMPARE(valid(), QList<bool>({true, true, true}));
    }

    void drawingsMapToTheCandlesAndBack() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        QVERIFY(!chart.pointAt(10, 10)["valid"].toBool());
        QVERIFY(!chart.mapHorizontal(100)["valid"].toBool());
        const auto all = dailyBars(900);
        const auto bars = all.mid(300);
        chart.setCandles(bars);
        const QVariantMap plot = chart.plotGeometry();
        QVERIFY(plot["valid"].toBool());
        QCOMPARE(plot["right"].toDouble(), chart.inspectAt(0)["plotRight"].toDouble());
        QCOMPARE(plot["height"].toDouble(), chart.inspectAt(0)["plotBottom"].toDouble());

        for (double ratio : {1.0, 1.6}) {
            chart.setPixelRatio(ratio);
            for (bool log : {false, true}) {
                chart.setLogScale(log);
                const QVariantMap a = chart.pointAt(203, 120);
                const QVariantMap b = chart.pointAt(611, 301);
                QVERIFY(a["valid"].toBool() && a["inPlot"].toBool());
                QCOMPARE(a["snapX"], chart.inspectAt(203)["snapX"]);
                QCOMPARE(a["timestamp"], chart.inspectAt(203)["timestamp"]);
                // A horizontal line is on a whole device pixel, as the candles are.
                const double y = chart.mapHorizontal(a["price"].toDouble())["y"].toDouble();
                QVERIFY(std::abs(y - 120) <= 0.5 / ratio + 1e-6);
                QVERIFY(std::abs(y * ratio - std::round(y * ratio)) < 1e-6);
                const auto trend = [&] {
                    return chart.mapTrend(b["timestamp"].toLongLong(), b["price"].toDouble(), a["timestamp"].toLongLong(), a["price"].toDouble());
                };
                const QVariantMap line = trend(); // The later end first.
                QVERIFY(line["valid"].toBool());
                QVERIFY(std::abs(line["x1"].toDouble() - a["snapX"].toDouble()) < 1e-6);
                QVERIFY(std::abs(line["y1"].toDouble() - 120) < 1e-6);
                QVERIFY(std::abs(line["x2"].toDouble() - b["snapX"].toDouble()) < 1e-6);
                QVERIFY(std::abs(line["y2"].toDouble() - 301) < 1e-6);
                // On to the right edge, as steep as before.
                QCOMPARE(line["endX"].toDouble(), chart.plotGeometry()["right"].toDouble());
                const auto slope = [&](const char *x, const char *y) {
                    return (line[y].toDouble() - line["y1"].toDouble()) / (line["x1"].toDouble() - line[x].toDouble());
                };
                QVERIFY(std::abs(slope("endX", "endY") - slope("x2", "y2")) < 1e-9);

                // Older candles in front don't move it.
                chart.setCandles(all);
                QCOMPARE(trend(), line);
                chart.setCandles(bars);
            }
        }
        chart.setPixelRatio(1);
        const auto at = [&](int i) { return qint64(bars[i].timestamp); };
        // Logarithms of nothing.
        QVERIFY(!chart.mapHorizontal(0)["valid"].toBool());
        QVERIFY(!chart.mapTrend(at(1), -1, at(9), 5)["valid"].toBool());
        chart.setLogScale(false);
        QVERIFY(chart.mapTrend(at(1), -1, at(9), 5)["valid"].toBool());
        QVERIFY(!chart.mapHorizontal(std::numeric_limits<double>::quiet_NaN())["valid"].toBool());
        // Outside of what is loaded, or both on one candle.
        QVERIFY(!chart.mapTrend(at(0) - 1, 100, at(9), 100)["valid"].toBool());
        QVERIFY(!chart.mapTrend(at(9), 100, bars.last().timestamp + 86400LL * 5000, 100)["valid"].toBool()); // Too far ahead.
        QVERIFY(!chart.mapTrend(at(9), 100, at(9) + 5, 100)["valid"].toBool());
        // Between two candles is the first of them.
        QCOMPARE(chart.mapTrend(at(5) + 5, 100, at(9) + 5, 100), chart.mapTrend(at(5), 100, at(9), 100));
        QVERIFY(!chart.pointAt(990, 100)["inPlot"].toBool());
        QVERIFY(!chart.pointAt(100, 495)["inPlot"].toBool());

        // Whatever moves things says so.
        quint64 revision = chart.layoutRevision();
        const auto moved = [&] { return std::exchange(revision, chart.layoutRevision()) != chart.layoutRevision(); };
        chart.pan(80);
        QVERIFY(moved());
        chart.setLogScale(true);
        QVERIFY(moved());
        chart.setPixelRatio(2);
        QVERIFY(moved());
        chart.setLabelPixelSize(20);
        QVERIFY(moved());
        chart.setSize({800, 500});
        QVERIFY(moved());
        chart.setPalette({"#ff0000"});
        QVERIFY(!moved());
        chart.setPeriod(0);
        QVERIFY(moved());
        QVERIFY(!chart.pointAt(10, 10)["valid"].toBool());
        QVERIFY(!chart.mapHorizontal(100)["valid"].toBool());
        QVERIFY(!chart.mapTrend(at(1), 1, at(9), 5)["valid"].toBool());
    }

    void pointsSnapToPrices() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(4);
        chart.setTimeZoneId("Asia/Shanghai");
        auto bars = dailyBars(200);
        bars[150] = {bars[150].timestamp, 95, 110, 80, 105, 100, 1};
        chart.setCandles(bars);
        for (double ratio : {1.0, 1.6}) {
            chart.setPixelRatio(ratio);
            for (bool log : {false, true}) {
                chart.setLogScale(log);
                const double x = chart.mapRange(bars[150].timestamp, 1, bars[150].timestamp, 1)["x1"].toDouble();
                for (double price : {95.0, 110.0, 80.0, 105.0}) {
                    const double y = chart.mapTrend(bars[150].timestamp, price, bars[151].timestamp, price)["y1"].toDouble();
                    for (double off : {-15.0, 0.0, 15.0}) {
                        const QVariantMap found = chart.pointAt(x, y + off, true);
                        QVERIFY(found["snapped"].toBool());
                        QCOMPARE(found["price"].toDouble(), price);
                        QVERIFY(std::abs(found["y"].toDouble() - y) < 1e-6);
                        QCOMPARE(found["timeText"].toString(), chart.inspectAt(x)["timeText"].toString());
                        QVERIFY(!chart.pointAt(x, y + off)["snapped"].toBool());
                        QCOMPARE(chart.pointAt(x, y + off)["y"].toDouble(), y + off);
                    }
                }
                // Out of reach above the high, and off the plot.
                const double high = chart.mapHorizontal(110)["y"].toDouble();
                QVERIFY(!chart.pointAt(x, high - 18, true)["snapped"].toBool());
                QCOMPARE(chart.pointAt(x, high - 18, true), chart.pointAt(x, high - 18));
                QVERIFY(!chart.pointAt(990, high, true)["snapped"].toBool());
            }
        }

        // The day's chart has points too, which hold no candle to snap to.
        chart.setPeriod(0);
        const auto points = intradayPoints(240, 100, 100);
        chart.setIntradayPoints(points);
        const QVariantMap found = chart.pointAt(400, 200, true);
        QVERIFY(found["valid"].toBool() && found["inPlot"].toBool() && !found["snapped"].toBool());
        for (const char *key : {"timestamp", "timeText", "snapX"})
            QCOMPARE(found[key], chart.inspectAt(400)[key]);
        QCOMPARE(found["y"].toDouble(), 200.0);
        QVERIFY(chart.pointAt(400, 100)["price"].toDouble() > found["price"].toDouble());
        QVERIFY(!chart.pointAt(990, 200)["inPlot"].toBool());
    }

    void rangesAreMeasured() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(3);
        chart.setTimeZoneId("Asia/Hong_Kong");
        const auto bars = sessionBars(QTimeZone("Asia/Hong_Kong"), 20, 60, {{QTime(9, 30), 150}, {QTime(13, 0), 180}});
        chart.setCandles(bars); // Six a day, up to a Friday.
        const auto at = [&](qsizetype i) { return qint64(bars[i].timestamp); };
        const qsizetype last = bars.size() - 1;
        const QVariantMap one = chart.mapRange(at(last), 100, at(last), 110);
        QVERIFY(one["valid"].toBool());
        QCOMPARE(one["x1"], one["x2"]);
        QVERIFY(one["y1"].toDouble() > one["y2"].toDouble());
        QCOMPARE(one["bars"].toInt(), 0);
        QCOMPARE(one["days"].toInt(), 0);
        QCOMPARE(one["priceDiff"].toDouble(), 10.0);
        QCOMPARE(one["percent"].toDouble(), 10.0);
        // Backwards, from Friday's last hour over a weekend to the Thursday before.
        const QVariantMap back = chart.mapRange(at(last), 100, at(last - 36), 95);
        QCOMPARE(back["bars"].toInt(), 36);
        QCOMPARE(back["days"].toInt(), 8);
        QCOMPARE(back["percent"].toDouble(), -5.0);
        QVERIFY(back["x1"].toDouble() > back["x2"].toDouble());
        QCOMPARE(back["timeText1"].toString(), QString("01-23 15:00"));
        QCOMPARE(back["timeText2"].toString(), QString("01-15 15:00"));
        // Midnight counts, not the hours: from the last one of a day to the next day's first.
        QCOMPARE(chart.mapRange(at(last - 6), 1, at(last - 5), 1)["days"].toInt(), 1);
        // A trendline says it from the earlier end.
        QCOMPARE(chart.mapTrend(at(last), 100, at(last - 36), 95)["timeText1"].toString(), QString("01-15 15:00"));

        QVERIFY(!chart.mapRange(at(0) - 1, 1, at(3), 1)["valid"].toBool());
        QCOMPARE(chart.mapRange(at(3), 1, at(last) + 1, 1), chart.mapRange(at(3), 1, at(last), 1));
        QVERIFY(!chart.mapRange(at(3), std::numeric_limits<double>::infinity(), at(4), 1)["valid"].toBool());
        QCOMPARE(chart.mapRange(at(3), 0, at(4), 1)["percent"].toDouble(), 0.0);
        chart.setLogScale(true);
        QVERIFY(!chart.mapRange(at(3), 0, at(4), 1)["valid"].toBool());
        chart.setPeriod(0);
        QVERIFY(!chart.mapRange(at(3), 1, at(4), 1)["valid"].toBool());
    }

    void candlesToComeHaveTheirTimes() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        const auto next = [&](int count) { // Beside the newest, and that itself.
            QStringList times;
            const double x = chart.inspectAt(931)["snapX"].toDouble();
            for (int i = 0; i <= count; ++i) {
                const QVariantMap at = chart.pointAt(x + i * chart.barStep(), 100);
                times << at["timeText"].toString();
                // Where it says it is, also once it is only known by its time.
                const QVariantMap back = chart.mapRange(at["timestamp"].toLongLong(), 100, at["timestamp"].toLongLong(), 100);
                if (!back["valid"].toBool() || std::abs(back["x1"].toDouble() - x - i * chart.barStep()) > 1e-6)
                    times << "misplaced";
            }
            return times.join(", ");
        };
        const auto hourly = [](const char *zone, std::initializer_list<std::pair<QTime, int>> hours) { return sessionBars(QTimeZone(zone), 20, 60, hours); };
        chart.setPeriod(3);
        chart.setTimeZoneId("Asia/Hong_Kong"); // Up to a Friday.
        chart.setCandles(hourly("Asia/Hong_Kong", {{QTime(9, 30), 150}, {QTime(13, 0), 180}}));
        QCOMPARE(next(7), QString("01-23 15:00, 01-26 09:30, 01-26 10:30, 01-26 11:30, 01-26 13:00, 01-26 14:00, 01-26 15:00, 01-27 09:30"));
        chart.setTimeZoneId("Asia/Shanghai");
        chart.setCandles(hourly("Asia/Shanghai", {{QTime(9, 30), 120}, {QTime(13, 0), 120}}));
        QCOMPARE(next(5), QString("01-23 14:00, 01-26 09:30, 01-26 10:30, 01-26 13:00, 01-26 14:00, 01-27 09:30"));
        chart.setTimeZoneId("America/New_York");
        chart.setCandles(hourly("America/New_York", {{QTime(9, 30), 390}}));
        QCOMPARE(next(2), QString("01-23 15:30, 01-26 09:30, 01-26 10:30"));

        const auto from = [&](int period, const QDate &day) {
            chart.setPeriod(period);
            chart.setTimeZoneId("Asia/Shanghai");
            chart.setCandles({{QDateTime(day, QTime(0, 0), QTimeZone("Asia/Shanghai")).toSecsSinceEpoch(), 10, 12, 9, 11, 100, 1}});
            return next(3);
        };
        QCOMPARE(from(4, QDate(2026, 12, 24)), QString("2026-12-24, 2026-12-25, 2026-12-28, 2026-12-29"));
        QCOMPARE(from(5, QDate(2026, 12, 21)), QString("2026-12-21, 2026-12-28, 2027-01-04, 2027-01-11"));
        QCOMPARE(from(6, QDate(2026, 11, 1)), QString("2026-11, 2026-12, 2027-01, 2027-02"));

        // The candle that comes takes the place that was kept for it, and only what is there is read.
        chart.setPeriod(4);
        chart.setTimeZoneId({});
        auto bars = dailyBars(200);
        const CandleBar last = bars.takeLast();
        chart.setCandles(bars);
        QCOMPARE(chart.inspectAt(931)["index"].toInt(), 198);
        QVERIFY(!chart.pointAt(931, 100, true)["snapped"].toBool());
        const auto apart = [&] { return chart.mapRange(bars[150].timestamp, 1, last.timestamp + 86400, 1)["bars"].toInt(); };
        const int before = apart();
        bars << last;
        chart.setCandles(bars);
        QVERIFY(std::abs(apart() - before) <= 2); // These have weekends.
        chart.pan(400); // Away from the newest there is no such place.
        QCOMPARE(chart.pointAt(931, 100)["timestamp"], chart.inspectAt(931)["timestamp"]);
    }

    void drawingsKeepTheirShapeWhenMoved() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPeriod(3);
        chart.setTimeZoneId("Asia/Hong_Kong");
        const auto bars = sessionBars(QTimeZone("Asia/Hong_Kong"), 20, 60, {{QTime(9, 30), 150}, {QTime(13, 0), 180}});
        chart.setCandles(bars);
        const auto at = [&](qsizetype i) { return qint64(bars[i].timestamp); };
        for (double ratio : {1.0, 1.6}) {
            chart.setPixelRatio(ratio);
            for (bool log : {false, true}) {
                chart.setLogScale(log);
                const double step = std::round(8 * ratio) / ratio;
                const QVariantMap before = chart.mapTrend(at(60), 96, at(70), 104);
                // Over a night, a noon and a weekend, all by the same candles.
                const QVariantMap moved = chart.translateDrawing(false, at(60), 96, at(70), 104, 13 * step + 2, 40);
                QVERIFY(moved["valid"].toBool());
                QCOMPARE(moved["time1"].toLongLong(), at(73));
                QCOMPARE(moved["time2"].toLongLong(), at(83));
                const QVariantMap after = chart.mapTrend(moved["time1"].toLongLong(), moved["price1"].toDouble(),
                                                         moved["time2"].toLongLong(), moved["price2"].toDouble());
                for (const char *y : {"y1", "y2"})
                    QVERIFY(std::abs(after[y].toDouble() - before[y].toDouble() - 40) < 1e-6);
                for (const char *x : {"x1", "x2"})
                    QVERIFY(std::abs(after[x].toDouble() - before[x].toDouble() - 13 * step) < 1e-6);
            }
        }
        // The ends keep their distance at either end of what is loaded, in either order.
        const qsizetype last = bars.size() - 1;
        QVariantMap moved = chart.translateDrawing(false, at(70), 96, at(60), 104, 1e12, 0);
        QCOMPARE(chart.mapRange(at(last), 1, moved["time1"].toLongLong(), 1)["bars"].toInt(), 2000 / 6 * 6 + 6); // Whole days of candles to come.
        QCOMPARE(chart.mapRange(moved["time2"].toLongLong(), 1, moved["time1"].toLongLong(), 1)["bars"].toInt(), 10);
        moved = chart.translateDrawing(false, at(60), 96, at(70), 104, -1e12, 0);
        QCOMPARE(moved["time1"].toLongLong(), at(0));
        QCOMPARE(moved["time2"].toLongLong(), at(10));

        // A horizontal line has no times to be loaded.
        moved = chart.translateDrawing(true, 0, 100, 0, 0, 300, -25);
        QVERIFY(moved["valid"].toBool());
        QVERIFY(moved["price1"].toDouble() > 100);
        QCOMPARE(moved["time1"].toLongLong(), 0);
        QVERIFY(!chart.translateDrawing(false, 0, 100, at(5), 100, 0, 0)["valid"].toBool());
        QVERIFY(!chart.translateDrawing(true, 0, -1, 0, 0, 0, 5)["valid"].toBool()); // Of a logarithm.
        QVERIFY(!chart.translateDrawing(true, 0, 100, 0, 0, 0, std::numeric_limits<double>::quiet_NaN())["valid"].toBool());
    }

    void chartInspectsTheIntradayPoints() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setTimeZoneId("Asia/Shanghai");
        chart.setPrevClose(100);
        const auto points = intradayPoints(240, 101, 101.1);
        chart.setIntradayPoints(points);
        render(chart);

        const QVariantMap first = chart.inspectAt(-10);
        QCOMPARE(first.value("index").toInt(), 0);
        QCOMPARE(first.value("timeText").toString(), QString("09:30"));
        QCOMPARE(first.value("price").toDouble(), 101.0);
        QCOMPARE(first.value("avgPrice").toDouble(), 101.1);
        QCOMPARE(first.value("change").toDouble(), 1.0);
        QCOMPARE(first.value("changePercent").toDouble(), 1.0);
        QCOMPARE(first.value("volume").toLongLong(), 500);
        QCOMPARE(chart.inspectAt(1000).value("index").toInt(), 239);
        chart.setTimeZoneId("America/New_York");
        QCOMPARE(chart.inspectAt(0).value("timeText").toString(), QString("20:30"));
    }

    void intradayHasAnAxisForTheChange() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setTimeZoneId("Asia/Shanghai");
        chart.setIntradayPoints(intradayPoints(240, 101, 101.1));
        const auto left = [&] { return chart.plotGeometry()["left"].toDouble(); };
        QCOMPARE(left(), 0.0); // Nothing to compare with.
        const quint64 before = chart.layoutRevision();
        chart.setPrevClose(100);
        QVERIFY(chart.layoutRevision() != before);
        QVERIFY(left() > 0);
        QVERIFY(chart.inspectAt(0)["snapX"].toDouble() > left());
        QVERIFY(!chart.pointAt(left() - 1, 100)["inPlot"].toBool());
        QVERIFY(chart.pointAt(left() + 1, 100)["inPlot"].toBool());
        for (const auto &tick : chart.timeTicks())
            QVERIFY(tick.left >= left() - 1);
        // Round changes, each at the place of its price, and the previous close in the middle.
        chart.setShowVolume(false);
        auto points = intradayPoints(240, 100, 100);
        points[10].price = 105;
        points[20].price = 98;
        chart.setIntradayPoints(points);
        const auto ticks = chart.changeTicks();
        QStringList percents;
        for (const auto &tick : ticks) {
            percents << QString::number(tick.percent);
            QVERIFY(std::abs(tick.price - 100 - tick.percent) < 1e-9);
            QVERIFY(std::abs(chart.pointAt(500, tick.y)["price"].toDouble() - tick.price) < 1e-9);
        }
        QCOMPARE(percents, (QStringList{"-4", "-2", "0", "2", "4"}));
        QCOMPARE(ticks[2].y, 240.0);
        chart.setShowVolume(true);
        // From a fund that barely moves to a share that has multiplied.
        for (double price : {0.001, 99.999, 100.0, 5000.0}) {
            chart.setIntradayPoints(intradayPoints(240, price, price));
            QVERIFY(!render(chart).isNull());
        }
        chart.setPeriod(4);
        QCOMPARE(left(), 0.0);
    }

    void chartIgnoresTheAverageOfAnIndex() {
        CandleChartItem chart;
        chart.setSize({1000, 500});
        chart.setPrevClose(3588);
        chart.setIsIndex(true);
        chart.setIntradayPoints(intradayPoints(240, 3588, 0));
        const QImage without = render(chart);
        chart.setIntradayPoints(intradayPoints(240, 3588, 15.08));
        QCOMPARE(render(chart), without);
        QCOMPARE(chart.inspectAt(400).value("avgPrice").toDouble(), 0.0);

        double top = 1000, bottom = 0;
        for (int x = 0; x < 932; x += 4) {
            const double y = chart.inspectAt(x).value("snapY").toDouble();
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
        QVERIFY(bottom - top > 300);

        // A security's average is drawn.
        chart.setIsIndex(false);
        chart.setIntradayPoints(intradayPoints(240, 3588, 3590));
        QVERIFY(render(chart) != without);
    }

    void chartInspectsWithoutRepainting() {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import Omatick\nCandleChartItem { width: 1000; height: 500; period: 4; accentColor: \"red\" }", {});
        std::unique_ptr<QObject> created(component.create());
        auto *chart = qobject_cast<CandleChartItem *>(created.get());
        QVERIFY2(chart, qPrintable(component.errorString()));

        QQuickWindow window;
        window.resize(1000, 500);
        chart->setParentItem(window.contentItem());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTRY_VERIFY(chart->paintCount() > 0);
        chart->setIntradayPoints(intradayPoints(240, 100, 100));
        for (int period : {4, 0}) {
            int painted = chart->paintCount();
            chart->setPeriod(period);
            chart->setCandles(dailyBars(period ? 1000 : 10));
            QTRY_VERIFY(chart->paintCount() > painted);
            QTest::qWait(100);
            painted = chart->paintCount();
            for (int i = 0; i < 100; ++i) {
                QVERIFY(chart->inspectAt(i * 9).value("valid").toBool());
                QCoreApplication::processEvents();
            }
            QTest::qWait(100);
            QCOMPARE(chart->paintCount(), painted);
        }
    }

    void pricesHaveTheExchangesDecimals() {
        QCOMPARE(SymbolResolver::priceDecimals("700.HK", 612.5), 2);
        QCOMPARE(SymbolResolver::priceDecimals("1288.HK", 5.12), 3);
        QCOMPARE(SymbolResolver::priceDecimals("510300.SH", 4.012), 3);
        QCOMPARE(SymbolResolver::priceDecimals("159915.SZ", 2.244), 3);
        QCOMPARE(SymbolResolver::priceDecimals("000001.SZ", 12.03), 2);
        QCOMPARE(SymbolResolver::priceDecimals("AAPL.US", 5.0), 2);
    }

    void themeFollowsTheTextSize() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        Theme theme(dir.path());
        QCOMPARE(theme.textSize(), 12);
        QVERIFY(write(dir.path() + "/theme/shell.toml", "[bar]\nbase-size = 40\n[font]\nbase-size = 13\n"));
        QTRY_COMPARE(theme.textSize(), 13);
        QVERIFY(write(dir.path() + "/shell.toml", "[font]\nbase-size = 16 # mine\n"));
        QTRY_COMPARE(theme.textSize(), 16);
    }

    void searchFindsTheWatchlistByName() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        backend.querySymbolInput("茅台");
        QCOMPARE(backend.searchCandidates().size(), 1);
        QCOMPARE(backend.searchCandidates()[0].toMap()["symbol"].toString(), QString("600519.SH"));
        QCOMPARE(backend.searchCandidates()[0].toMap()["listed"].toBool(), true);
        QVERIFY(backend.searchHint().isEmpty());
        // Looked up and already listed is one candidate, not two.
        backend.querySymbolInput("700");
        QTRY_VERIFY(backend.searchHint().isEmpty());
        QCOMPARE(backend.searchCandidates().size(), 1);
        backend.querySymbolInput("");
        QVERIFY(backend.searchCandidates().isEmpty());
    }

    // Also run on its own with QT_SCALE_FACTOR=1.6, see CMakeLists.txt.
    void windowChartIsSharp() {
        for (const char *mode : {"dark", "light"}) {
            QTemporaryDir dir;
            QVERIFY(QDir(dir.path()).mkpath("theme"));
            QVERIFY(write(dir.path() + "/theme/colors.toml", QByteArray("mode = \"") + mode + "\"\nforeground = \"#808080\"\n"));
            Translator translator(dir.path() + "/language");
            Theme theme(dir.path());
            FakeQuoteSource source;
            Backend backend(&source);
            backend.setChartPeriod(4);
            backend.toggleShowOhlc(); // Which is written over the candles.
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("translator", &translator);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.load(QUrl("qrc:/Main.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(QTest::qWaitForWindowExposed(window));
            window->requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(window));
            backend.start();
            auto *chart = qobject_cast<CandleChartItem *>(item(window->contentItem(), "chart"));
            QTRY_VERIFY(!chart->empty());
            const double ratio = window->devicePixelRatio();
            QCOMPARE(chart->pixelRatio(), ratio);
            if (qEnvironmentVariableIsSet("QT_SCALE_FACTOR"))
                QCOMPARE(ratio, qEnvironmentVariable("QT_SCALE_FACTOR").toDouble());

            const auto blur = [&] {
                QTest::qWait(300);
                return flawIn(window->grabWindow(), *chart);
            };
            // The last sizes are ones a tiling window manager may well give.
            for (const QSize size : {QSize(1080, 680), QSize(983, 611), QSize(1005, 702)}) {
                window->resize(size);
                QString found = blur();
                QVERIFY2(found.isEmpty(), qPrintable(QString("%1 %2: %3").arg(mode).arg(size.width()).arg(found)));
                // Nor with what is beside the chart gone, and back again.
                for (const char key : {'[', ']', '[', ']'}) {
                    const double before = chart->mapToScene(QPointF(0, 0)).x();
                    QTest::keyClick(window, key);
                    found = blur();
                    QVERIFY(chart->mapToScene(QPointF(0, 0)).x() != before);
                    QVERIFY2(found.isEmpty(), qPrintable(QString("%1 %2 %3: %4").arg(mode).arg(size.width()).arg(key).arg(found)));
                }
            }
        }
    }

    // Two of them in a window of their own, which has no backend to look at.
    void chartPanesStandAlone() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        ChartController &day = *backend.primaryChart();
        day.setPeriod(int(ChartPeriod::Day));
        const auto group = backend.createGroup();
        group->select("AAPL.US");
        const auto hour = backend.createChart(group.get(), ChartPeriod::Min60);
        QStringList warnings;
        QQmlApplicationEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("dayChart", &day);
        engine.rootContext()->setContextProperty("hourChart", hour.get());
        engine.load(QUrl::fromLocalFile(QFINDTESTDATA("ChartPanes.qml")));
        QVERIFY2(!engine.rootObjects().isEmpty(), qPrintable(warnings.join('\n')));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        backend.start();
        auto *left = item(window->contentItem(), "left"), *right = item(window->contentItem(), "right");
        const auto chartOf = [](QQuickItem *pane) { return qobject_cast<CandleChartItem *>(item(pane, "chart")); };
        QTRY_VERIFY(!chartOf(left)->empty() && !chartOf(right)->empty());
        QTest::qWait(300);
        const auto click = [&](QQuickItem *pane, double x, double y, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(window, button, {}, chartOf(pane)->mapToScene(QPointF(x, y)).toPoint(), QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        };
        const auto tool = [&] { return window->property("drawTool").toString(); };
        const auto current = [&] { return window->property("current").value<QQuickItem *>(); };
        const auto begun = [](QQuickItem *pane) { return !pane->property("drawAnchor").isNull(); };
        QCOMPARE(item(left, "watermark")->property("text").toString(), day.name() + ", Day");
        QCOMPARE(item(right, "watermark")->property("text").toString(), hour->name() + ", 60m");

        // A line begun on one isn't finished on the other.
        window->setProperty("drawTool", "trend");
        click(right, 200, 200);
        QCOMPARE(current(), right);
        QVERIFY(begun(right) && !begun(left));
        click(left, 200, 200);
        QCOMPARE(current(), left);
        QVERIFY(begun(left) && !begun(right));
        QCOMPARE(tool(), QString("trend"));
        click(left, 300, 250);
        QCOMPARE(day.drawings().size(), 1);
        QVERIFY(hour->drawings().isEmpty());
        QCOMPARE(tool(), QString());

        // What is picked on one is let go of as the other is used.
        QTRY_VERIFY(item(left, "drawing0"));
        click(left, 250, 225);
        QCOMPARE(left->property("selectedDrawing").toInt(), 0);
        QVERIFY(!left->property("picked").isNull() && right->property("picked").isNull());
        click(right, 200, 200);
        QCOMPARE(left->property("selectedDrawing").toInt(), -1);

        // So is what was measured, or it would lie over what is drawn next.
        const auto on = [&](QQuickItem *pane, double x, double y) { return chartOf(pane)->mapToScene(QPointF(x, y)).toPoint(); };
        QTest::mousePress(window, Qt::LeftButton, Qt::ShiftModifier, on(left, 150, 150), 500);
        for (int x = 160; x <= 250; x += 10)
            QTest::mouseEvent(QTest::MouseMove, window, Qt::LeftButton, Qt::ShiftModifier, on(left, x, x));
        QTest::mouseRelease(window, Qt::LeftButton, Qt::ShiftModifier, on(left, 250, 250));
        QVERIFY(item(left, "ruler")->isVisible());
        click(right, 200, 200);
        QVERIFY(!item(left, "ruler")->isVisible());
        window->setProperty("drawTool", "trend");
        click(left, 200, 200);
        QVERIFY(begun(left) && left->property("measured").isNull());
        click(left, 200, 200, Qt::RightButton);
        QCOMPARE(tool(), QString());

        // An accessible action makes its chart the current one first, as a press does.
        backend.indicators()->toggle("ma");
        const auto act = [&](QQuickItem *pane, QQuickItem *part) {
            window->setProperty("current", QVariant::fromValue(pane == left ? right : left));
            auto *accessible = QAccessible::queryAccessibleInterface(part);
            if (!accessible || !accessible->actionInterface())
                return false;
            accessible->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
            return current() == pane;
        };
        QTRY_VERIFY(item(right, "legend-ma") && item(left, "legend-ma"));
        for (auto *pane : {right, left}) {
            QVERIFY(act(pane, item(pane, "indicatorsPick")));
            QCOMPARE(window->property("openedFor").value<QQuickItem *>(), pane);
            window->setProperty("openedFor", QVariant::fromValue<QQuickItem *>(nullptr));
            QVERIFY(act(pane, item(pane, "legend-ma")->childItems().first())); // Its name.
            QCOMPARE(window->property("openedFor").value<QQuickItem *>(), pane);
            chartOf(pane)->scalePriceAxis(20);
            QVERIFY(act(pane, item(pane, "autoScalePick")));
            QVERIFY(chartOf(pane)->autoScale());
            const bool hidden = chartOf(pane)->indicatorLegend()[0].toMap()["series"].toList()[0].toMap()["hidden"].toBool();
            QVERIFY(act(pane, item(pane, "series-ma-5")));
            QCOMPARE(chartOf(pane)->indicatorLegend()[0].toMap()["series"].toList()[0].toMap()["hidden"].toBool(), !hidden);
        }
        QVERIFY(act(right, item(right, "periods")->childItems().at(5)));
        QCOMPARE(hour->period(), int(ChartPeriod::Week));
        QCOMPARE(day.period(), int(ChartPeriod::Day));
        hour->setPeriod(int(ChartPeriod::Min60));
        QTRY_VERIFY(!chartOf(right)->empty());

        // Each has its own axis, and the switch for it.
        auto *log = item(right, "paneLogScale");
        QVERIFY(log && log->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, log->mapToScene(QPointF(log->width() / 2, log->height() / 2)).toPoint());
        QVERIFY(right->property("logScale").toBool() && !left->property("logScale").toBool());

        // The intraday chart leaves the tool alone, to either button.
        hour->setPeriod(int(ChartPeriod::Intraday));
        QTRY_VERIFY(!chartOf(right)->empty());
        window->setProperty("drawTool", "hline");
        QSignalSpy menus(right, SIGNAL(contextMenuRequested(QQuickItem*,QPointF)));
        QVERIFY(menus.isValid());
        click(right, 200, 200);
        click(right, 200, 200, Qt::RightButton);
        QCOMPARE(menus.size(), 1);
        QCOMPARE(tool(), QString("hline"));
        QVERIFY(!item(right, "preview")->isVisible() && !item(right, "drawPrompt")->isVisible());
        click(left, 200, 300);
        QCOMPARE(day.drawings().size(), 2);
        QCOMPARE(tool(), QString());
        window->setProperty("drawTool", "hline");
        click(left, 200, 300, Qt::RightButton);
        QCOMPARE(tool(), QString());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void dualChartPanesShareTheirSymbol() {
        ShownPair shown;
        QVERIFY(shown.show());
        FakeQuoteSource &source = shown.source;
        ChartController &day = shown.day, &hour = *shown.hour;
        const auto text = [](QQuickItem *pane, const char *name) { return item(pane, name)->property("text").toString(); };
        const auto shows = [&](QQuickItem *pane, const ChartController &chart) {
            const CandleChartItem *item = shown.chart(pane);
            const QVariantMap last = item->inspectAt(1000);
            return item->period() == chart.period() && last["timestamp"].toLongLong() == chart.candles().last().timestamp
                && last["close"].toDouble() == chart.candles().last().close;
        };
        source.candleRequests.clear();
        shown.backend.defaultGroup()->select("AAPL.US");
        QCOMPARE(hour.symbol(), QString("AAPL.US"));
        QCOMPARE(day.symbol(), QString("AAPL.US"));
        QVERIFY(shown.loaded());
        QVERIFY(shows(shown.left, day) && shows(shown.right, hour));
        QVERIFY(day.candles().last().timestamp != hour.candles().last().timestamp);
        QVERIFY(day.candles() != hour.candles());
        QCOMPARE(text(shown.left, "watermark"), day.name() + ", Day");
        QCOMPARE(text(shown.right, "watermark"), day.name() + ", 60m");
        source.candleRequests.sort();
        QCOMPARE(source.candleRequests, (QStringList{"candles:AAPL.US:3:0:1000", "candles:AAPL.US:4:0:1000"}));
        // Pushed once for each symbol on the list, whoever shows it.
        source.subscribed.sort();
        QCOMPARE(source.subscribed, (QStringList{"600519.SH", "700.HK", "AAPL.US"}));

        // A push moves both, and is told from the one quote.
        QuoteSnapshot push = source.snapshot("AAPL.US");
        push.lastPrice += 1;
        push.highPrice = std::max(push.highPrice, push.lastPrice);
        source.emitPush(push);
        QTRY_VERIFY(shows(shown.left, day) && shows(shown.right, hour));
        QCOMPARE(day.candles().last().close, push.lastPrice);
        QCOMPARE(hour.candles().last().close, push.lastPrice);

        // On the same period there is one request, and one copy of the candles.
        source.candleRequests.clear();
        source.historyRequests.clear();
        for (auto *pane : {shown.left, shown.right})
            shown.press(item(pane, "periods")->childItems().at(5));
        QCOMPARE(day.period(), int(ChartPeriod::Week));
        QCOMPARE(hour.period(), int(ChartPeriod::Week));
        QVERIFY(shown.loaded());
        // The first click loads the full series; the second hits the cache and only checks the tail.
        QCOMPARE(source.candleRequests, (QStringList{"candles:AAPL.US:5:0:1000", "candles:AAPL.US:5:0:2"}));
        QCOMPARE(day.candles().constData(), hour.candles().constData());
        QVERIFY(shows(shown.left, day) && shows(shown.right, hour));
        // Each page of older ones as well: 120, and then 119 more at a time.
        QCOMPARE(day.candles().size(), 120 + 119 * source.historyRequests.size());
        // Switching together on the same period coalesces into a single full request.
        source.candleRequests.clear();
        shown.backend.defaultGroup()->select("600519.SH");
        QVERIFY(shown.loaded());
        QCOMPARE(source.candleRequests, QStringList{"candles:600519.SH:5:0:1000"});
        QCOMPARE(day.candles().constData(), hour.candles().constData());
        QVERIFY(shows(shown.left, day) && shows(shown.right, hour));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void dualChartPanesAreIndependent() {
        ShownPair shown;
        QVERIFY(shown.show());
        ChartController &day = shown.day, &hour = *shown.hour;
        const auto view = [&](QQuickItem *pane) {
            const CandleChartItem *chart = shown.chart(pane);
            return std::tuple(chart->period(), chart->barStep(), chart->rightOffset(), chart->autoScale(), chart->logScale(),
                              chart->inspectAt(100)["timestamp"].toLongLong(), chart->inspectAt(100)["close"].toDouble());
        };

        // The view of either, by hand, at no repaint of the other.
        for (auto *pane : {shown.left, shown.right}) {
            auto *other = pane == shown.left ? shown.right : shown.left;
            CandleChartItem *chart = shown.chart(pane);
            const auto before = view(other);
            const int painted = shown.chart(other)->paintCount();
            const double step = chart->barStep();
            QTest::wheelEvent(shown.window, shown.at(pane, 200, 200), QPoint(0, 240));
            QVERIFY(chart->barStep() > step);
            const int offset = chart->rightOffset();
            shown.drag(shown.at(pane, 100, 200), shown.at(pane, 300, 200));
            QVERIFY(chart->rightOffset() > offset);
            const double axis = chart->plotGeometry()["right"].toDouble() + 20;
            shown.drag(shown.at(pane, axis, 150), shown.at(pane, axis, 200));
            QVERIFY(!chart->autoScale());
            shown.press(item(pane, "paneLogScale"));
            QVERIFY(chart->logScale());
            QTest::qWait(100);
            QVERIFY(view(other) == before);
            QCOMPARE(shown.chart(other)->paintCount(), painted);
            shown.press(item(pane, "paneLogScale"));
            chart->resetView();
            QTest::qWait(100);
        }

        // The period,
        const auto hours = view(shown.right);
        shown.press(item(shown.left, "periods")->childItems().at(5));
        QCOMPARE(day.period(), int(ChartPeriod::Week));
        QVERIFY(shown.loaded());
        QVERIFY(view(shown.right) == hours);
        QCOMPARE(hour.period(), int(ChartPeriod::Min60));
        shown.press(item(shown.left, "periods")->childItems().at(4));
        QVERIFY(shown.loaded());

        // and the adjustment: only the right one has the prices from before the split.
        const auto days = view(shown.left);
        const double close = shown.chart(shown.right)->inspectAt(100)["close"].toDouble();
        hour.setAdjustType(int(AdjustType::None));
        QVERIFY(shown.loaded());
        QCOMPARE(day.adjustType(), int(AdjustType::Forward));
        QVERIFY(view(shown.left) == days);
        QCOMPARE(item(shown.right, "adjustPick")->property("text").toString(), QString("Unadj."));
        QCOMPARE(item(shown.left, "adjustPick")->property("text").toString(), QString("Adj."));
        for (auto *pane : {shown.right, shown.left}) {
            QTest::mouseMove(shown.window, shown.at(pane, 100, 200));
            const auto read = [&] { return item(pane, "readout")->property("at").toMap()["close"].toDouble(); };
            QTRY_VERIFY(std::abs(read() - (pane == shown.right ? close * 1.25 : std::get<6>(days))) < 1e-9);
        }
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void dualChartPanesShareTheirDrawings() {
        ShownPair shown;
        QVERIFY(shown.show());
        ChartController &day = shown.day, &hour = *shown.hour;
        auto *left = shown.left, *right = shown.right;
        const auto ids = [](const ChartController &chart) {
            QList<int> all;
            for (const QVariant &each : chart.drawings())
                all << each.toMap()["index"].toInt();
            return all;
        };
        const auto price = [&] { return day.drawings().value(0).toMap()["price1"].toDouble(); };
        const auto yOf = [&](QQuickItem *pane) { return shown.chart(pane)->mapHorizontal(price())["y"].toDouble(); };
        // Where the first drawing of a pane is drawn, and what its axis says.
        const auto drawnAt = [&](QQuickItem *pane) { return item(pane, "drawing0")->property("at").toMap()["y1"].toDouble(); };
        const auto tagged = [&](QQuickItem *pane) {
            auto *tag = item(pane, "lineTag0");
            return tag->isVisible() && tag->property("text").toString().contains(QString::number(price(), 'f', 2));
        };
        const auto draw = [&](QQuickItem *pane, const char *tool, const QList<QPointF> &points) {
            shown.window->setProperty("drawTool", tool);
            for (const QPointF &point : points)
                shown.click(pane, point.x(), point.y());
        };

        // A horizontal line of the left one, at a price that is in sight on both.
        const double both = shown.chart(right)->pointAt(200, 200)["price"].toDouble();
        draw(left, "hline", {{200, shown.chart(left)->mapHorizontal(both)["y"].toDouble()}});
        QCOMPARE(ids(day), QList<int>{0});
        QTRY_VERIFY(item(left, "drawing0") && item(right, "drawing0"));
        QVERIFY(item(right, "drawing0")->isVisible());
        QTRY_VERIFY(tagged(left) && tagged(right));
        QCOMPARE(drawnAt(right), yOf(right));
        // Dragged on the right one, it follows on the left.
        const double before = price(), y = yOf(right);
        shown.click(right, 200, y);
        QCOMPARE(right->property("selectedDrawing").toInt(), 0);
        shown.drag(shown.at(right, 200, y), shown.at(right, 200, y + 40));
        QVERIFY(price() < before);
        QVERIFY(std::abs(yOf(right) - y - 40) <= 1);
        QTRY_VERIFY(tagged(left) && tagged(right));
        QCOMPARE(drawnAt(left), yOf(left));
        QCOMPARE(drawnAt(right), yOf(right));

        // A trendline is only on its own.
        draw(left, "trend", {{100, 100}, {250, 140}});
        QCOMPARE(ids(day), (QList<int>{0, 1}));
        QCOMPARE(ids(hour), QList<int>{0});
        QTRY_VERIFY(item(left, "drawing1"));
        QVERIFY(!item(right, "drawing1"));
        draw(right, "trend", {{100, 300}, {250, 340}});
        QCOMPARE(ids(day), (QList<int>{0, 1}));
        QCOMPARE(ids(hour), (QList<int>{0, 2}));
        QTRY_VERIFY(item(right, "drawing1"));
        QCOMPARE(item(left, "drawing1")->property("kind").toString(), QString("trend"));
        QVERIFY(item(left, "drawing1")->property("saved").toMap()["price1"] != item(right, "drawing1")->property("saved").toMap()["price1"]);

        // What is picked on the left stays that, whatever comes and goes on the right.
        shown.click(left, 175, 120);
        const auto picked = [&] { return left->property("picked").toMap()["index"].toInt(); };
        QCOMPARE(picked(), 1);
        hour.addTrendLine(1, 1, 2, 2);
        QCOMPARE(picked(), 1);
        hour.removeDrawing(2);
        QCOMPARE(picked(), 1);
        QCOMPARE(ids(hour), (QList<int>{0, 3}));
        // One before it on the same chart goes: nothing is picked rather than another.
        hour.removeDrawing(0);
        QCOMPARE(ids(day), QList<int>{1});
        QCOMPARE(left->property("selectedDrawing").toInt(), -1);
        hour.undoDrawing();
        hour.undoDrawing();
        QCOMPARE(ids(hour), (QList<int>{0, 2, 3}));

        // Undoing on the left takes back what it drew, and nothing of the right's.
        const QVariantList kept = hour.drawings();
        day.undoDrawing();
        QCOMPARE(ids(day), QList<int>{0});
        QVERIFY(!day.canUndoDrawing()); // The right one has moved the horizontal line since.
        QCOMPARE(hour.drawings(), kept);
        QTRY_VERIFY(!item(left, "drawing1") && item(right, "drawing2"));
        hour.undoDrawing();
        QCOMPARE(ids(hour), (QList<int>{0, 2}));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void dualChartPanesAreSharp() {
        ShownPair shown;
        QVERIFY(shown.show());
        shown.window->setProperty("bare", true);
        if (qEnvironmentVariableIsSet("QT_SCALE_FACTOR"))
            QCOMPARE(shown.window->devicePixelRatio(), qEnvironmentVariable("QT_SCALE_FACTOR").toDouble());
        for (const bool light : {false, true}) {
            shown.window->setProperty("light", light);
            for (const QSize size : {QSize(1080, 680), QSize(983, 611), QSize(1005, 702)}) {
                shown.window->resize(size);
                QTest::qWait(300);
                const QImage image = shown.window->grabWindow();
                for (auto *pane : {shown.left, shown.right}) {
                    QCOMPARE(shown.chart(pane)->pixelRatio(), shown.window->devicePixelRatio());
                    const QString flaw = flawIn(image, *shown.chart(pane));
                    QVERIFY2(flaw.isEmpty(), qPrintable(QString("%1 %2 %3: %4").arg(light ? "light" : "dark").arg(size.width()).arg(pane->objectName(), flaw)));
                }
            }
        }
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowDrawsOnTheCandles() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(4);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        backend.start();
        QQuickItem *root = window->contentItem();
        auto *chart = qobject_cast<CandleChartItem *>(item(root, "chart"));
        QTRY_VERIFY(!chart->empty());
        QTRY_VERIFY(chart->inspectAt(0)["index"].toInt() >= 250); // Has loaded all it wants.
        QTest::qWait(300);

        const auto on = [&](double x, double y) { return chart->mapToScene(QPointF(x, y)).toPoint(); };
        const auto click = [&](double x, double y, Qt::MouseButton button = Qt::LeftButton) {
            // Past the double click interval of the click before.
            QTest::mouseClick(window, button, {}, on(x, y), QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        };
        const auto press = [&](double x, double y) { QTest::mousePress(window, Qt::LeftButton, {}, on(x, y), 500); };
        const auto line = [&](int i) { return backend.currentDrawings().value(i).toMap(); };
        auto *pane = item(root, "chartPane");
        const auto selected = [&] { return pane->property("selectedDrawing").toInt(); };
        const auto tool = [&] { return window->property("drawTool").toString(); };
        const auto dragging = [&] { return pane->property("dragged").toMap(); };

        // The averages and what they are now.
        auto *legend = item(root, "legend");
        QVERIFY(item(root, "tools")->isVisible());
        QVERIFY(legend->isVisible() && !item(root, "legend-ma"));
        int painted = chart->paintCount();
        const double height = chart->height();
        QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
        QVERIFY(backend.indicators()->anyEnabled());
        auto *averages = item(root, "legend-ma");
        QVERIFY(averages && averages->isVisible());
        QCOMPARE(legend->property("values").toList(), chart->inspectAt(chart->width())["indicatorValues"].toList());
        QCOMPARE(legend->property("values").toList().size(), 4);
        QTRY_VERIFY(chart->paintCount() > painted);
        QTest::mouseMove(window, on(200, 100));
        QTRY_COMPARE(legend->property("values").toList(), chart->inspectAt(200)["indicatorValues"].toList());
        QCOMPARE(item(root, "legend-ma"), averages); // The same item, with other numbers.
        QVERIFY(item(root, "readout")->isVisible());
        QTest::qWait(200);

        // From here on nothing repaints the chart.
        painted = chart->paintCount();
        const int rightOffset = chart->rightOffset();
        QTest::keyClick(window, Qt::Key_H, Qt::AltModifier);
        QCOMPARE(tool(), QString("hline"));
        QVERIFY(!legend->isVisible());
        QVERIFY(!item(root, "readout")->isVisible());
        QTest::mouseMove(window, on(300, 150));
        QTRY_VERIFY(item(root, "preview")->isVisible());
        const double price = chart->pointAt(300, 150)["price"].toDouble();
        QTRY_VERIFY(item(root, "cursorPriceTag")->property("text").toString().contains(QString::number(price, 'f', 2)));
        // A drag doesn't pan now; the line goes where it ends.
        press(300, 150);
        for (int x = 0; x <= 100; x += 20)
            QTest::mouseMove(window, on(300 + x, 150));
        QCOMPARE(chart->rightOffset(), rightOffset);
        QVERIFY(backend.currentDrawings().isEmpty());
        QTest::mouseRelease(window, Qt::LeftButton, {}, on(400, 150));
        QCOMPARE(backend.currentDrawings().size(), 1);
        QCOMPARE(line(0)["price1"].toDouble(), price);
        QCOMPARE(tool(), QString());
        QCOMPARE(selected(), -1);
        // The axis isn't a place for a line, and a right click gives up.
        QTest::keyClick(window, Qt::Key_H, Qt::AltModifier);
        click(chart->width() - 10, 150);
        QCOMPARE(backend.currentDrawings().size(), 1);
        click(300, 150, Qt::RightButton);
        QCOMPARE(tool(), QString());
        QTest::keyClick(window, Qt::Key_H, Qt::AltModifier);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(tool(), QString());

        // A trendline takes two clicks on two candles, in either order.
        QTest::keyClick(window, Qt::Key_T, Qt::AltModifier);
        click(500, 250);
        QVERIFY(!pane->property("drawAnchor").isNull());
        click(500, 200);
        QCOMPARE(backend.currentDrawings().size(), 1);
        QTest::mouseMove(window, on(300, 300));
        QTRY_VERIFY(item(root, "preview")->isVisible());
        click(300, 300);
        QCOMPARE(backend.currentDrawings().size(), 2);
        QCOMPARE(line(1)["period"].toInt(), 4);
        QCOMPARE(line(1)["time1"].toLongLong(), chart->pointAt(300, 300)["timestamp"].toLongLong());
        QCOMPARE(line(1)["time2"].toLongLong(), chart->pointAt(500, 250)["timestamp"].toLongLong());
        QCOMPARE(tool(), QString());

        // Selecting: beside a line, on its extension, on nothing.
        const auto trend = [&] {
            const auto l = line(1);
            return chart->mapTrend(l["time1"].toLongLong(), l["price1"].toDouble(), l["time2"].toLongLong(), l["price2"].toDouble());
        };
        QTRY_VERIFY(item(root, "drawing1"));
        QTest::qWait(50);
        click(100, 154);
        QCOMPARE(selected(), 0);
        QVERIFY(item(root, "deletePick")->isEnabled());
        QCOMPARE(chart->height(), height);
        const auto at = trend();
        const double beyond = 600;
        const double middle = (at["y1"].toDouble() + at["y2"].toDouble()) / 2;
        const auto extended = [&] { click(beyond, at["y1"].toDouble() + (at["y2"].toDouble() - at["y1"].toDouble()) * (beyond - at["x1"].toDouble()) / (at["x2"].toDouble() - at["x1"].toDouble()) + 3); };
        extended();
        QCOMPARE(selected(), -1); // It ends where it was drawn to,
        click(400, middle);
        QCOMPARE(selected(), 1);
        backend.styleDrawing(1, {{"extendRight", true}});
        QVERIFY(line(1)["extendRight"].toBool());
        QCOMPARE(selected(), 1);
        click(200, 50);
        extended();
        QCOMPARE(selected(), 1); // unless it is a ray.
        click(200, 50);
        QCOMPARE(selected(), -1);

        // A selected horizontal line goes along, wherever the pointer goes, and
        // the chart stays. Sideways first is what would pan it.
        click(100, 151);
        QCOMPARE(selected(), 0);
        const auto before = line(0);
        press(100, 150);
        for (int i = 1; i <= 20; ++i) {
            QTest::mouseMove(window, on(100 + i * 10, 150 + i * 3));
            QCOMPARE(line(0), before); // Saved only at the end.
        }
        QCOMPARE(dragging()["price1"].toDouble(), chart->pointAt(300, 210)["price"].toDouble());
        QVERIFY(!item(root, "cursorLine")->isVisible());
        QTest::mouseRelease(window, Qt::LeftButton, {}, on(300, 210));
        QCOMPARE(line(0)["price1"].toDouble(), chart->pointAt(300, 210)["price"].toDouble());
        QVERIFY(pane->property("dragged").isNull());
        QCOMPARE(chart->rightOffset(), rightOffset);
        QCOMPARE(selected(), 0);
        // Straight sideways, and up and out of the plot.
        press(300, 210);
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(window, on(300 + i * 12, 210));
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(window, on(420, 210 - i * 23));
        QTest::mouseRelease(window, Qt::LeftButton, {}, on(420, -20));
        QCOMPARE(chart->rightOffset(), rightOffset);
        QCOMPARE(line(0)["price1"].toDouble(), chart->pointAt(420, 0)["price"].toDouble());
        // Escape gives a drag up.
        const auto kept = line(0);
        press(300, 1);
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(window, on(300, 1 + i * 10));
        QVERIFY(!dragging().isEmpty());
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::mouseMove(window, on(300, 140));
        QTest::mouseRelease(window, Qt::LeftButton, {}, on(300, 140));
        QCOMPARE(line(0), kept);
        QCOMPARE(selected(), -1);

        // An end of the trendline, past the other one, which stays.
        click(400, (at["y1"].toDouble() + at["y2"].toDouble()) / 2);
        QCOMPARE(selected(), 1);
        const auto was = line(1);
        press(at["x1"].toDouble(), at["y1"].toDouble());
        for (int i = 1; i <= 30; ++i) {
            QTest::mouseMove(window, on(at["x1"].toDouble() + i * 8, at["y1"].toDouble() + i));
            QCOMPARE(line(1), was);
        }
        const double endX = at["x1"].toDouble() + 240; // 30 candles on.
        const double endY = at["y1"].toDouble() + 30;
        QTest::mouseRelease(window, Qt::LeftButton, {}, on(endX, endY));
        QCOMPARE(line(1)["time1"], was["time2"]);
        QCOMPARE(line(1)["price1"], was["price2"]);
        QCOMPARE(line(1)["time2"].toLongLong(), chart->pointAt(endX, endY)["timestamp"].toLongLong());
        QVERIFY(std::abs(line(1)["price2"].toDouble() - chart->pointAt(endX, endY)["price"].toDouble()) < 1e-9);
        QCOMPARE(chart->rightOffset(), rightOffset);
        QCOMPARE(selected(), 1);

        QTest::qWait(300);
        QCOMPARE(chart->paintCount(), painted);

        // The keys take the drawing, and never the symbol.
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(backend.currentDrawings().size(), 1);
        QCOMPARE(selected(), -1);
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(backend.currentDrawings().size(), 1);
        click(100, 2);
        QCOMPARE(selected(), 0);
        QTest::keyClick(window, Qt::Key_Backspace);
        QVERIFY(backend.currentDrawings().isEmpty());
        QCOMPARE(backend.watchlist()->rowCount(), 3);
        QTest::keyClick(window, Qt::Key_H, Qt::AltModifier);
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(backend.watchlist()->rowCount(), 3);
        QTest::keyClick(window, Qt::Key_Escape);

        // Over a line that isn't selected the chart is panned, zoomed and read.
        backend.addHorizontalLine(chart->pointAt(300, 150)["price"].toDouble());
        QTest::qWait(50);
        QTest::mouseMove(window, on(299, 150));
        QTRY_VERIFY(item(root, "crosshair")->isVisible());
        const auto unmoved = line(0);
        press(300, 150);
        for (int x = 0; x <= 200; x += 20)
            QTest::mouseMove(window, on(300 + x, 150));
        QTest::mouseRelease(window, Qt::LeftButton, {}, on(500, 150));
        QVERIFY(chart->rightOffset() > rightOffset + 10);
        QCOMPARE(line(0), unmoved);
        QTest::keyClick(window, Qt::Key_R, Qt::AltModifier);
        const double step = chart->barStep();
        QTest::wheelEvent(window, on(300, chart->mapHorizontal(unmoved["price1"].toDouble())["y"].toDouble()), QPoint(0, 240));
        QTRY_VERIFY(chart->barStep() > step);
        QTest::keyClick(window, Qt::Key_R, Qt::AltModifier);

        // Another period or symbol ends what was going on.
        QTest::keyClick(window, Qt::Key_T, Qt::AltModifier);
        click(300, 250);
        QVERIFY(!pane->property("drawAnchor").isNull());
        QTest::keyClick(window, Qt::Key_6, Qt::AltModifier);
        QCOMPARE(tool(), QString());
        QVERIFY(pane->property("drawAnchor").isNull());
        QTRY_VERIFY(!chart->empty());
        pane->setProperty("selectedDrawing", 0);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(selected(), -1);
        QTest::keyClick(window, Qt::Key_H, Qt::AltModifier);
        QTest::keyClick(window, Qt::Key_1, Qt::AltModifier);
        QCOMPARE(tool(), QString());
        QVERIFY(!item(root, "tools")->isVisible());
        for (int key : {Qt::Key_H, Qt::Key_T, Qt::Key_B, Qt::Key_M})
            QTest::keyClick(window, Qt::Key(key), Qt::AltModifier);
        QCOMPARE(tool(), QString());
        QVERIFY(backend.indicators()->anyEnabled());

        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));
        QTest::keyClick(window, Qt::Key_Delete);
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(backend.watchlist()->rowCount(), 3);
        QTest::keyClick(window, Qt::Key_Backspace, Qt::AltModifier);
        QCOMPARE(backend.watchlist()->indexOf("AAPL.US"), -1);

        // The shortcuts fit the smallest window, and can all be scrolled to.
        window->resize(640, 420);
        QTest::keyClick(window, Qt::Key_5, Qt::AltModifier);
        QTRY_COMPARE(window->height(), 420);
        const auto right = [&](QQuickItem *of) { return of->mapToScene(QPointF(of->width(), 0)).x(); };
        QTRY_VERIFY(right(chart) <= 640 - 10);
        QVERIFY(item(root, "tools")->isVisible());
        // Nor is the end of the row above it cut off, or over the periods.
        QTRY_VERIFY(right(item(root, "indicatorsPick")) <= 640 - 10);
        QVERIFY(item(root, "adjustPick")->isVisible());
        QVERIFY(item(root, "adjustPick")->mapToScene(QPointF()).x() >= right(item(root, "periods")) + 10);
        QTest::keyClick(window, '?');
        auto *help = window->findChild<QObject *>("help");
        QTRY_VERIFY(help->property("opened").toBool());
        QTRY_COMPARE(window->height(), 420);
        QTRY_VERIFY(help->property("height").toDouble() <= 420);
        QVERIFY(help->property("width").toDouble() <= 640);
        QTRY_VERIFY(help->property("y").toDouble() >= 0);
        QVERIFY(help->property("x").toDouble() >= 0);
        auto *content = help->property("contentItem").value<QQuickItem *>();
        QVERIFY(content->property("contentHeight").toDouble() > content->height());
        QVERIFY(content->clip());
        int rows = 0;
        const std::function<void(QQuickItem *)> check = [&](QQuickItem *from) {
            for (auto *child : from->childItems()) {
                if (auto *keys = child->objectName() == "shortcutKeys" ? child : nullptr) {
                    ++rows;
                    auto *action = item(keys->parentItem(), "shortcutAction");
                    const QByteArray text = keys->property("text").toByteArray();
                    QVERIFY2(keys->property("contentWidth").toDouble() <= keys->width(), text + " " + QByteArray::number(keys->property("contentWidth").toDouble()) + " > " + QByteArray::number(keys->width()));
                    QVERIFY2(keys->x() + keys->width() <= action->x(), text);
                    QVERIFY2(action->x() + action->width() <= keys->parentItem()->width() + 0.5, text);
                }
                check(child);
            }
        };
        check(content);
        QCOMPARE(rows, 36);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowSetsTheIndicators() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        Theme theme(dir.path());
        FakeQuoteSource source;
        // Says how often it has run, and fails on demand.
        QVERIFY(QDir(dir.path()).mkpath("indicators"));
        QVERIFY(write(dir.filePath("indicators/runs.js"), "let runs = 0\ndefineIndicator({ name: 'Runs',\n params: [{ key: 'fail', label: 'Fail', type: 'enum', options: ['no', 'yes'], default: 'no' }],\n"
                      " compute(bars, p) { ++runs\n if (p.fail === 'yes') throw new Error('as asked')\n return [{ type: 'line', label: 'N' + runs, values: bars.close }] } })"));
        Backend backend(&source, {}, {}, dir.filePath("indicators"));
        backend.setDebounceInterval(10);
        backend.setChartPeriod(4);
        QStringList edited;
        backend.indicators()->setEditorLauncher([&](const QString &path) { edited << path; return true; });
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        backend.start();
        QQuickItem *root = window->contentItem();
        auto *chart = qobject_cast<CandleChartItem *>(item(root, "chart"));
        QTRY_VERIFY(!chart->empty());
        QTRY_VERIFY(chart->inspectAt(0)["index"].toInt() >= 250);
        QTest::qWait(300);
        QVERIFY(!backend.indicators()->isLoaded()); // Not until they are wanted.

        auto *popup = window->findChild<QObject *>("indicators");
        auto *content = popup->property("contentItem").value<QQuickItem *>();
        const auto press = [&](QQuickItem *on) {
            // Past the double click interval of the click before.
            QTest::mouseClick(window, Qt::LeftButton, {}, on->mapToScene(QPointF(on->width() / 2, on->height() / 2)).toPoint(),
                              QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        };
        const auto part = [&](const char *indicator, const char *name) {
            auto *of = item(content, QString("indicator-") + indicator);
            return of ? item(of, name) : nullptr;
        };
        const auto labels = [&](int indicator) {
            QStringList all;
            for (const QVariant &series : chart->indicatorLegend().value(indicator).toMap()["series"].toList())
                all << series.toMap()["label"].toString();
            return all;
        };

        press(item(root, "indicatorsPick"));
        QTRY_VERIFY(popup->property("opened").toBool());
        QTRY_VERIFY(part("runs", "toggle"));
        QVERIFY(window->property("busy").toBool());
        // The keys of the window are off, or Delete would take the symbol.
        const int symbols = backend.watchlist()->rowCount();
        for (int key : {Qt::Key_Delete, Qt::Key_M, Qt::Key_H, Qt::Key_1, Qt::Key_Down})
            for (Qt::KeyboardModifier modifier : {Qt::NoModifier, Qt::AltModifier})
                QTest::keyClick(window, Qt::Key(key), modifier);
        QTest::keyClick(window, '?');
        QCOMPARE(backend.watchlist()->rowCount(), symbols);
        QCOMPARE(backend.chartPeriod(), 4);
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));
        QCOMPARE(window->property("drawTool").toString(), QString());
        QVERIFY(!window->findChild<QObject *>("help")->property("visible").toBool());
        QVERIFY(!backend.indicators()->anyEnabled());

        // A change shows on the chart at once, and leaves what was pressed in place.
        press(part("ma", "toggle"));
        QCOMPARE(labels(0), (QStringList{"5", "10", "20", "60"}));
        press(part("ma", "expand"));
        QTRY_VERIFY(part("ma", "param-method"));
        QTest::qWait(50);
        auto *method = item(part("ma", "param-method"), "option1");
        press(method);
        QCOMPARE(labels(0), (QStringList{"E5", "E10", "E20", "E60"}));
        QCOMPARE(item(part("ma", "param-method"), "option1"), method);
        auto *periods = item(part("ma", "param-periods"), "text");
        press(periods);
        QVERIFY(periods->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        for (char c : {'9', ',', 'i'}) // The I is the field's as well.
            QTest::keyClick(window, c);
        QCOMPARE(periods->property("text").toString(), QString("9,i"));
        QTest::keyClick(window, Qt::Key_Backspace);
        for (char c : {'3', '0'})
            QTest::keyClick(window, c);
        QCOMPARE(labels(0).size(), 4);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(labels(0), (QStringList{"E9", "E30"}));
        QVERIFY(!periods->hasActiveFocus());
        QVERIFY(popup->property("visible").toBool());
        auto *width = part("ma", "param-width");
        for (int i = 0; i < 6; ++i)
            press(item(width, "more"));
        QCOMPARE(item(width, "number")->property("text").toString(), QString("3")); // Its most.
        press(item(width, "less"));
        QCOMPARE(item(width, "number")->property("text").toString(), QString("2.5"));
        auto *number = item(width, "number");
        press(number);
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(window, 'x');
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(number->property("text").toString(), QString("2.5"));
        const auto color = [&](int i) { return chart->indicatorLegend()[0].toMap()["series"].toList()[i].toMap()["colorIndex"].toInt(); };
        // A press on a color shows the others, and any can be entered by its code.
        auto *colors = part("ma", "param-colors");
        QVERIFY(!item(colors, "pickCode")->isVisible());
        QTRY_VERIFY(item(colors, "color1")->x() > item(colors, "color0")->x());
        press(item(colors, "color1"));
        QVERIFY(item(colors, "pickCode")->isVisible() && !item(colors, "pick0")->isVisible());
        QTest::qWait(50);
        press(item(colors, "pick5"));
        QCOMPARE(color(0), 0);
        QCOMPARE(color(1), 4);
        const auto enterCode = [&](const char *text) {
            press(item(colors, "pickCode"));
            item(colors, "pickCode")->setProperty("text", text);
            QTest::keyClick(window, Qt::Key_Return);
            return item(colors, "pickCode")->property("text").toString();
        };
        const auto custom = [&](int i) { return chart->indicatorLegend()[0].toMap()["series"].toList()[i].toMap()["color"].value<QColor>(); };
        QCOMPARE(enterCode("ff8800"), QString("#FF8800"));
        QCOMPARE(custom(1), QColor("#ff8800"));
        QVERIFY(!custom(0).isValid());
        QCOMPARE(enterCode("#ff88"), QString("#FF8800"));
        QCOMPARE(enterCode("orange"), QString("#FF8800"));
        press(item(colors, "color1"));
        QVERIFY(!item(colors, "pickCode")->isVisible());
        // There is one for each line, and those out of sight come back with theirs.
        const auto enterPeriods = [&](const char *text) {
            press(periods);
            periods->setProperty("text", text);
            QTest::keyClick(window, Qt::Key_Return);
            QTest::qWait(50); // Until they have their places.
        };
        const auto shownColors = [&] {
            int count = 0;
            while (QQuickItem *each = item(colors, ("color" + QByteArray::number(count)).constData()))
                count += each->isVisible() ? 1 : 1000;
            return count;
        };
        QCOMPARE(shownColors(), 2);
        enterPeriods("5,10,20,30,60,90,120,200,250");
        QCOMPARE(shownColors(), 9);
        QCOMPARE(color(4), 4);
        QCOMPARE(color(6), 0); // It starts over,
        press(item(colors, "color6")); // until it is given its own.
        QTest::qWait(50);
        press(item(colors, "pick3"));
        QCOMPARE(color(6), 2);
        QCOMPARE(color(0), 0);
        QCOMPARE(custom(1), QColor("#ff8800"));
        press(item(colors, "color8"));
        QTest::qWait(50);
        QCOMPARE(enterCode("123456"), QString("#123456"));
        QCOMPARE(custom(8), QColor("#123456"));
        enterPeriods("9,30");
        QCOMPARE(shownColors(), 2);
        press(item(colors, "color0"));
        QTest::qWait(50);
        press(item(colors, "pick6"));
        QCOMPARE(color(0), 5);
        enterPeriods("5,10,20,30,60,90,120,200,250");
        QCOMPARE(color(6), 2);
        QCOMPARE(custom(8), QColor("#123456"));
        enterPeriods("9,30");
        QTest::qWait(50);
        press(part("ma", "timeframe4"));
        QVERIFY(chart->indicatorLegend().isEmpty());
        press(part("ma", "reset"));
        QCOMPARE(labels(0), (QStringList{"5", "10", "20", "60"}));

        // Light or dark, no script runs again.
        press(part("runs", "toggle"));
        QTest::qWait(50);
        const QStringList runs = labels(1);
        QCOMPARE(runs.size(), 1);
        int painted = chart->paintCount();
        const QVariantList palette = chart->palette();
        backend.toggleAppearance(theme.light());
        QVERIFY(chart->palette() != palette);
        QTRY_VERIFY(chart->paintCount() > painted);
        QCOMPARE(labels(1), runs);

        // What is wrong is said in both places.
        press(part("runs", "expand"));
        QTRY_VERIFY(part("runs", "param-fail"));
        QTest::qWait(50);
        press(item(part("runs", "param-fail"), "option1"));
        QVERIFY(part("runs", "error")->isVisible());
        QVERIFY(part("runs", "error")->property("text").toString().contains("as asked (runs.js:5)"));
        QVERIFY(item(root, "error-runs")->isVisible());
        QVERIFY(item(root, "legend-ma")->isVisible());
        press(part("ma", "edit"));
        QCOMPARE(edited, QStringList{dir.filePath("indicators/ma.js")});
        QTRY_VERIFY(part("ma", "restore")->isVisible());

        // By the same key it closes, and in the smallest window it scrolls.
        QTest::keyClick(window, Qt::Key_I, Qt::AltModifier);
        QTRY_VERIFY(!popup->property("visible").toBool());

        // A name in the legend opens it at that indicator, and leaves the chart alone.
        chart->pan(80);
        const int offset = chart->rightOffset();
        for (int i = 0; i < 2; ++i) {
            popup->setProperty("expanded", "");
            auto *name = item(root, "legend-ma");
            QTest::mouseClick(window, Qt::LeftButton, {}, name->mapToScene(QPointF(5, 5)).toPoint(), 10);
            QTRY_VERIFY(popup->property("opened").toBool());
            QCOMPARE(popup->property("expanded").toString(), QString("ma"));
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!popup->property("visible").toBool());
        }
        QCOMPARE(chart->rightOffset(), offset);
        chart->resetView();

        // New prices and another view change the legend's numbers, not its items.
        QTest::mouseMove(window, QPoint(5, 300));
        QTRY_VERIFY(!item(root, "crosshair")->isVisible());
        QTRY_VERIFY(backend.selectedSubscribed());
        const QPointer<QQuickItem> averages = item(root, "legend-ma");
        const QPointer<QQuickItem> value = item(averages, "value");
        const QPointer<QQuickItem> failure = item(root, "error-runs");
        QVERIFY(averages && value && failure);
        QSignalSpy legends(chart, &CandleChartItem::indicatorLegendChanged);
        const auto shown = [&] { return value ? value->property("text").toString() : QString("gone"); };
        QString before = shown();
        QuoteSnapshot push = source.snapshot("700.HK");
        push.timestamp += 1;
        push.lastPrice *= 1.05;
        source.emitPush(push);
        QTRY_VERIFY(shown() != before);
        before = shown();
        chart->pan(200);
        QTRY_VERIFY(shown() != before);
        before = shown();
        chart->zoomAt(100, 3);
        chart->resetView();
        QTRY_VERIFY(shown() != before);
        QCOMPARE(legends.size(), 0);
        QVERIFY(averages && averages == item(root, "legend-ma"));
        QVERIFY(value && value == item(averages, "value"));
        QVERIFY(failure && failure == item(root, "error-runs"));
        backend.indicators()->setParam("ma", "periods", "5,10");
        QCOMPARE(legends.size(), 1);
        window->resize(640, 420);
        QTRY_COMPARE(window->height(), 420);
        QTest::keyClick(window, Qt::Key_I, Qt::AltModifier);
        QTRY_VERIFY(popup->property("opened").toBool());
        QVERIFY(popup->property("x").toDouble() >= 0);
        QVERIFY(popup->property("x").toDouble() + popup->property("width").toDouble() <= 640);
        QVERIFY(popup->property("y").toDouble() + popup->property("height").toDouble() <= 420);
        QTRY_VERIFY(content->property("contentHeight").toDouble() > content->height());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!popup->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }

    void windowFollowsTheBackend() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeQuoteSource source(FakeQuoteSource::Scenario::UsOvernight);
        Backend backend(&source);
        backend.setDebounceInterval(10);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        QQuickItem *root = window->contentItem();
        auto *chart = qobject_cast<CandleChartItem *>(item(root, "chart"));
        QVERIFY(chart);
        QVERIFY(chart->empty());
        backend.start();
        QTRY_VERIFY(!chart->empty());
        QCOMPARE(chart->controller(), backend.primaryChart());
        QCOMPARE(chart->period(), 4); // The daily candles come first.
        QCOMPARE(chart->timeZoneId(), QString("Asia/Hong_Kong"));
        QVERIFY(item(root, "selectedPrice")->property("text").toString().contains("612.50"));
        QVERIFY(!item(root, "banner")->isVisible());

        // Connected, and yet this symbol isn't live or its change isn't known.
        QTRY_VERIFY(backend.selectedSubscribed());
        QVERIFY(!item(root, "status")->isVisible());
        backend.quotes()->setSubscribed({"700.HK"}, false);
        QVERIFY(item(root, "status")->isVisible());
        QCOMPARE(item(root, "status")->property("text").toString(), QString("Not live"));
        backend.quotes()->setSubscribed({"700.HK"}, true);
        QVERIFY(item(root, "selectedChange")->property("text").toString().contains("%"));

        // Selecting, by key and by click.
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));
        QTRY_COMPARE(chart->timeZoneId(), QString("America/New_York"));
        QVERIFY(item(root, "extendedQuote")->property("text").toString().contains("Overnight"));
        auto *list = item(root, "watchlist");
        QTest::mouseClick(window, Qt::LeftButton, {}, list->mapToScene(QPointF(60, 20)).toPoint());
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));

        // The intraday chart is read by its change, with the price beside it.
        QVERIFY(!item(root, "cursorPercentTag")->isVisible());
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(chart->period(), 0);
        QTRY_VERIFY(!chart->empty());
        const double axis = chart->plotGeometry()["left"].toDouble();
        QVERIFY(axis > 0);
        QTest::mouseMove(window, chart->mapToScene(QPointF(300, 100)).toPoint());
        auto *percentTag = item(root, "cursorPercentTag");
        QTRY_VERIFY(percentTag->isVisible() && item(root, "cursorPriceTag")->isVisible());
        QVERIFY(percentTag->x() >= 0 && percentTag->x() + percentTag->width() <= axis);
        QCOMPARE(item(root, "cursorLine")->x(), axis);
        const double change = (chart->pointAt(300, 100)["price"].toDouble() / chart->prevClose() - 1) * 100;
        QVERIFY(percentTag->property("text").toString().contains(QString::number(change, 'f', 2) + "%"));

        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.chartPeriod(), 4);
        QCOMPARE(chart->period(), 4);
        QTRY_VERIFY(!chart->empty());

        // The crosshair follows the pointer, and new data, without a repaint
        // of its own.
        auto *readout = item(root, "readout");
        QTRY_VERIFY(chart->paintCount() > 0);
        QTest::qWait(300);
        const int painted = chart->paintCount();
        for (int x = 40; x < chart->width() - 100; x += 25) {
            QTest::mouseMove(window, chart->mapToScene(QPointF(x, 100)).toPoint());
            QTest::qWait(5);
        }
        QTRY_VERIFY(readout->isVisible());
        QTest::qWait(100);
        QCOMPARE(chart->paintCount(), painted);
        QTest::mouseMove(window, chart->mapToScene(QPointF(chart->width() - 72, 100)).toPoint());
        QTRY_COMPARE(readout->property("at").toMap()["close"].toDouble(), 612.5);
        QuoteSnapshot push = source.snapshot("700.HK");
        push.lastPrice = 613;
        source.emitPush(push);
        QTRY_COMPARE(readout->property("at").toMap()["close"].toDouble(), 613.0);
        QTRY_VERIFY(chart->paintCount() > painted);

        // A pointer at rest over the chart draws nothing.
        QTest::mouseMove(window, chart->mapToScene(QPointF(300, 100)).toPoint());
        QTest::qWait(400);
        QSignalSpy frames(window, &QQuickWindow::frameSwapped);
        QTest::qWait(500);
        QVERIFY2(frames.size() <= 2, qPrintable(QString::number(frames.size())));

        // The wheel zooms and a drag shows older candles, with the crosshair
        // still at the pointer.
        const auto middle = chart->mapToScene(QPointF(chart->width() / 2, 100)).toPoint();
        const double step = chart->barStep();
        QTest::mouseMove(window, middle);
        QTest::wheelEvent(window, middle, QPoint(0, 240));
        QTRY_VERIFY(chart->barStep() > step);
        QTest::keyClick(window, Qt::Key_R, Qt::AltModifier);
        QCOMPARE(chart->barStep(), step);
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));
        const auto follows = [&](const QPoint &pointer) {
            const QPointF at = chart->mapFromScene(pointer);
            const auto *across = item(root, "cursorLine");
            const auto *down = item(root, "crosshair");
            return across->isVisible() && down->isVisible() && std::abs(across->y() - chart->y() - at.y()) <= 1
                && std::abs(down->x() - chart->x() - chart->inspectAt(at.x())["snapX"].toDouble()) <= 1
                && item(root, "cursorTimeTag")->property("text") == chart->inspectAt(at.x())["timeText"]
                && readout->property("at").toMap()["timestamp"].toLongLong() == chart->inspectAt(at.x())["timestamp"].toLongLong();
        };
        QTest::mousePress(window, Qt::LeftButton, {}, middle);
        for (int x = 0; x <= 200; x += 20) {
            QTest::mouseMove(window, middle + QPoint(x, 0));
            QVERIFY2(follows(middle + QPoint(x, 0)), qPrintable(QString::number(x)));
        }
        QTRY_VERIFY(chart->rightOffset() > 10);
        // Straight down nothing is panned while the price axis is automatic.
        const int panned = chart->rightOffset();
        QTest::mouseMove(window, middle + QPoint(200, 60));
        QVERIFY(follows(middle + QPoint(200, 60)));
        QCOMPARE(chart->rightOffset(), panned);
        QTest::mouseRelease(window, Qt::LeftButton, {}, middle + QPoint(200, 60));
        QVERIFY(follows(middle + QPoint(200, 60)));
        QTest::qWait(50);
        QVERIFY(follows(middle + QPoint(200, 60)));
        // Which was near enough to the oldest loaded one to load more.
        QTRY_VERIFY(backend.currentCandles().size() > 120);
        // Let go of outside the chart, nothing is under the pointer.
        const QPoint outside = chart->mapToScene(QPointF(-40, 100)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, {}, middle);
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(window, middle + (outside - middle) * i / 10);
        QTest::mouseRelease(window, Qt::LeftButton, {}, outside);
        QVERIFY(!item(root, "crosshair")->isVisible() && !item(root, "cursorLine")->isVisible());
        QCOMPARE(readout->property("at").toMap()["timestamp"].toLongLong(), chart->inspectAt(chart->width())["timestamp"].toLongLong());
        QTest::mouseDClick(window, Qt::LeftButton, {}, middle);
        QTRY_COMPARE(chart->rightOffset(), restingOffset(*chart));

        // The theme here is dark. Its light text isn't left on the light window.
        QVERIFY(!chart->hollowRises());
        QTest::keyClick(window, Qt::Key_D, Qt::AltModifier);
        QCOMPARE(backend.appearanceMode(), 1);
        QVERIFY(chart->hollowRises());
        QCOMPARE(chart->backgroundColor(), QColor("#FFFFFF"));
        QCOMPARE(window->color(), QColor("#FFFFFF"));
        QCOMPARE(chart->foregroundColor(), QColor("#2F2F2F"));
        QCOMPARE(item(root, "selectedPrice")->property("color").value<QColor>(), QColor("#2F2F2F"));
        QTest::keyClick(window, Qt::Key_D, Qt::AltModifier);
        QCOMPARE(backend.appearanceMode(), 2);
        QCOMPARE(window->color(), QColor("#131313"));
        QTest::keyClick(window, Qt::Key_D, Qt::AltModifier);
        QTest::keyClick(window, Qt::Key_D, Qt::AltModifier | Qt::ShiftModifier);
        QCOMPARE(backend.appearanceMode(), 0);

        QTest::keyClick(window, Qt::Key_L, Qt::AltModifier);
        QVERIFY(!chart->logScale());
        QTest::keyClick(window, Qt::Key_L, Qt::AltModifier);
        QVERIFY(chart->logScale());
        QTest::keyClick(window, Qt::Key_3, Qt::AltModifier);
        QCOMPARE(backend.chartPeriod(), 2);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.chartPeriod(), 0);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.chartPeriod(), 2);
        QTest::keyClick(window, Qt::Key_5, Qt::AltModifier);

        // The symbol moves with its selection.
        QTest::keyClick(window, Qt::Key_Down, Qt::AltModifier);
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"AAPL.US", "700.HK", "600519.SH"}));
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));
        QTest::keyClick(window, Qt::Key_Up, Qt::AltModifier);
        QCOMPARE(backend.watchlist()->indexOf("700.HK"), 0);

        const double narrow = chart->width();
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QVERIFY(!item(root, "sidebar")->isVisible());
        QTRY_VERIFY(chart->width() > narrow + 200);
        QTest::keyClick(window, Qt::Key_BracketLeft);
        QTRY_COMPARE(chart->width(), narrow);

        // Typing in the search reaches the field and no shortcut.
        auto *search = window->findChild<QObject *>("search");
        const auto type = [&](const QString &text) {
            for (const QChar c : text)
                QTest::keyClick(window, c.toLatin1());
        };
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        type("tr/q 000001");
        auto *field = window->findChild<QQuickItem *>("searchField");
        QVERIFY(field);
        QCOMPARE(field->property("text").toString(), QString("tr/q 000001"));
        QCOMPARE(backend.chartPeriod(), 4);
        QCOMPARE(backend.appearanceMode(), 0);
        field->setProperty("text", "920047");
        QVERIFY(backend.searchHint().contains("Beijing"));
        // The second of the two 000001s: plain Enter views without adding to the watchlist.
        const QStringList beforeSearch = backend.watchlist()->symbols();
        field->setProperty("text", "000001");
        QTRY_COMPARE(backend.searchCandidates().size(), 2);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.selectedSymbol(), QString("000001.SZ"));
        QCOMPARE(backend.watchlist()->symbols(), beforeSearch);
        QVERIFY(!backend.watchlists()->contains("000001.SZ"));
        QVERIFY(!backend.selectedInActiveGroup());
        QTRY_VERIFY(!search->property("visible").toBool());
        // Enter before the lookup has answered opens what was typed without adding it.
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        type("300750");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QCOMPARE(backend.watchlist()->symbols(), beforeSearch);
        QVERIFY(!backend.watchlists()->contains("300750.SZ"));
        QVERIFY(!backend.selectedInActiveGroup());
        QTRY_VERIFY(!search->property("visible").toBool());
        // Ctrl+Enter adds to the active group and opens it; Alt+Backspace removes it.
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        type("300750");
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_VERIFY(backend.selectedInActiveGroup());
        QCOMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QCOMPARE(backend.watchlist()->indexOf("300750.SZ"), 3);
        QTRY_VERIFY(!search->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Backspace, Qt::AltModifier);
        QCOMPARE(backend.watchlist()->indexOf("300750.SZ"), -1);
        QVERIFY(!backend.watchlists()->contains("300750.SZ"));
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!search->property("visible").toBool());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: "opened" drops at once, "visible" after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        // The banner says what is missing.
        source.setScenario(FakeQuoteSource::Scenario::MissingCredentials);
        QTest::keyClick(window, Qt::Key_R, Qt::ControlModifier);
        QTRY_VERIFY(item(root, "banner")->isVisible());

        // A window nobody sees isn't redrawn.
        window->hide();
        QSignalSpy redraws(&backend, &Backend::chartDataChanged);
        push.lastPrice = 614;
        backend.selectSymbol("700.HK");
        source.emitPush(push);
        QTest::qWait(300);
        QCOMPARE(redraws.size(), 0);

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void windowSearchRowsAreReused() {
        QTemporaryDir dir;
        QVector<CatalogEntry> entries;
        for (int i = 0; i < 20; ++i)
            entries.append({QString("3001%1.SZ").arg(i, 2, 10, QChar('0')), QString("Reused %1").arg(i)});
        QVERIFY(SecurityCatalog::writeCatalogFile(dir.filePath("catalog.tsv"), entries, QDateTime::currentSecsSinceEpoch()));
        FakeQuoteSource source;
        Backend backend(&source, dir.path()); // Outlives the window that shows it.
        Shown shown;
        QVERIFY(shown.show());
        shown.engine.rootContext()->setContextProperty("backend", &backend);
        backend.setDebounceInterval(10);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());

        shown.type("3001");
        auto *field = shown.window->findChild<QQuickItem *>("searchField");
        auto *results = shown.window->findChild<QQuickItem *>("searchResults");
        const auto count = [&] { return results->property("count").toInt(); };
        const auto scrolled = [&] { return results->property("contentY").toDouble() - results->property("originY").toDouble(); };
        // The first row's code, and it is where the list begins.
        const auto top = [&] {
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(results, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, 0));
            return row && scrolled() == 0 ? row->property("found").toMap()["symbol"].toString() : QString();
        };
        QTRY_COMPARE(count(), 20);
        QTRY_COMPARE(top(), QString("300100.SZ"));

        // Scrolled by the wheel or the keys, what is typed next shows its first row.
        for (bool keys : {false, true}) {
            if (keys) {
                for (int i = 0; i < 15; ++i)
                    shown.key(Qt::Key_Down);
                QCOMPARE(results->property("currentIndex").toInt(), 9);
            } else {
                QMetaObject::invokeMethod(results, "positionViewAtEnd");
            }
            QTRY_VERIFY(scrolled() > 0);
            field->setProperty("text", keys ? "3001" : "30011"); // Fewer, and more again.
            QTRY_COMPARE(count(), keys ? 20 : 10);
            QCOMPARE(results->property("currentIndex").toInt(), 0);
            QTRY_COMPARE(top(), QString(keys ? "300100.SZ" : "300110.SZ"));
            QTest::qWait(300); // Nothing still scrolls it away.
            QCOMPARE(top(), QString(keys ? "300100.SZ" : "300110.SZ"));
        }
        // As many as before, but others.
        field->setProperty("text", "30011");
        QTRY_COMPARE(top(), QString("300110.SZ"));
        QMetaObject::invokeMethod(results, "positionViewAtEnd");
        QTRY_VERIFY(scrolled() > 0);
        field->setProperty("text", "30010");
        QCOMPARE(count(), 10);
        QTRY_COMPARE(top(), QString("300100.SZ"));
        QCOMPARE(results->property("currentIndex").toInt(), 0);
        // None, and some again.
        field->setProperty("text", "zzzzzzz");
        QTRY_COMPARE(count(), 0);
        field->setProperty("text", "3001");
        QTRY_COMPARE(top(), QString("300100.SZ"));
        QCOMPARE(results->property("currentIndex").toInt(), 0);
        shown.key(Qt::Key_Escape);
        QTRY_VERIFY(!shown.popup("search")->property("visible").toBool());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowSearchesAsOneTypes() {
        Shown shown;
        QVERIFY(shown.show());
        Backend &backend = shown.backend;
        QObject *search = shown.popup("search");
        auto *field = shown.window->findChild<QQuickItem *>("searchField");
        const auto command = [&] { return shown.window->findChild<QQuickItem *>("periodCommand")->isVisible(); };
        const auto closed = [&] { return QTest::qWaitFor([&] { return !search->property("visible").toBool() && shown.part("content")->hasActiveFocus(); }); };

        // Not a key is lost, however fast.
        shown.type("tsla");
        QVERIFY(search->property("visible").toBool());
        QCOMPARE(field->property("text").toString(), QString("tsla"));
        QVERIFY(!command());
        shown.key(Qt::Key_Escape);
        QVERIFY(closed());
        QTest::keyClick(shown.window, Qt::Key_N, Qt::ShiftModifier);
        QCOMPARE(field->property("text").toString().toUpper(), QString("N"));
        shown.key(Qt::Key_Escape);
        QVERIFY(closed());
        // The others are no text to search for.
        for (int key : {Qt::Key_Comma, Qt::Key_Tab})
            shown.key(key);
        QTest::keyClick(shown.window, Qt::Key_X, Qt::ControlModifier);
        QVERIFY(!search->property("visible").toBool());

        // A period first, and the securities below it.
        const QList<std::pair<const char *, int>> commands{{"0", 0}, {"5", 1}, {"5m", 1}, {"15", 2}, {"15m", 2}, {"60", 3}, {"60m", 3}, {"1h", 3}, {"1d", 4}, {"1w", 5}, {"1M", 6}};
        for (const auto &[text, period] : commands) {
            backend.setChartPeriod(period == 4 ? 5 : 4);
            shown.type(text);
            QVERIFY2(command(), text);
            shown.key(Qt::Key_Return);
            QCOMPARE(backend.chartPeriod(), period);
            QVERIFY(closed());
        }
        QCOMPARE(backend.watchlist()->rowCount(), 3);
        shown.type("1m");
        QVERIFY(!command());
        shown.key(Qt::Key_Escape);
        QVERIFY(closed());

        backend.setChartPeriod(4);
        shown.type("5");
        QVERIFY(!backend.searchCandidates().isEmpty()); // 600519, which is listed.
        shown.key(Qt::Key_Down);
        shown.key(Qt::Key_Up);
        shown.key(Qt::Key_Return); // Back on the period.
        QCOMPARE(backend.chartPeriod(), 1);
        QVERIFY(closed());
        shown.type("5");
        shown.key(Qt::Key_Down);
        shown.key(Qt::Key_Return);
        QTRY_COMPARE(backend.selectedSymbol(), QString("600519.SH"));
        QCOMPARE(backend.chartPeriod(), 1);
        QVERIFY(closed());
        // And more of a code is no period any more.
        backend.selectSymbol("700.HK");
        for (const auto &[text, symbol] : {std::pair{"600519", "600519.SH"}, {"00700", "700.HK"}}) {
            shown.type(text);
            QVERIFY(!command());
            shown.key(Qt::Key_Return);
            QTRY_COMPARE(backend.selectedSymbol(), QString(symbol));
            QCOMPARE(backend.chartPeriod(), 1);
            QVERIFY(closed());
        }

        // The row that was picked stays so when the lookup puts another before it.
        backend.addAndSelectSymbol("000001.SZ");
        QTRY_COMPARE(backend.selectedSymbol(), QString("000001.SZ"));
        backend.selectSymbol("700.HK");
        shown.type("000001");
        QCOMPARE(backend.searchCandidates().size(), 1);
        shown.key(Qt::Key_Down);
        QTRY_COMPARE(backend.searchCandidates().size(), 2);
        QCOMPARE(backend.searchCandidates()[0].toMap()["symbol"].toString(), QString("000001.SH"));
        QCOMPARE(shown.window->findChild<QQuickItem *>("searchResults")->property("currentIndex").toInt(), 1);
        shown.key(Qt::Key_Return);
        QTRY_COMPARE(backend.selectedSymbol(), QString("000001.SZ"));
        QVERIFY(closed());

        for (int i = 0; i < 7; ++i) {
            shown.key(Qt::Key_1 + i, Qt::AltModifier);
            QCOMPARE(backend.chartPeriod(), i);
        }
        QVERIFY(!search->property("visible").toBool());
        // Q alone is a letter like the others.
        shown.key(Qt::Key_Q);
        QTRY_VERIFY(search->property("opened").toBool());
        QVERIFY(shown.window->isVisible());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowReadsWhatIsUnderTheCrosshair() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        shown.key(Qt::Key_1, Qt::AltModifier);
        QTRY_VERIFY(!chart->empty());
        // The previous close is late, and the axis it brings moves all points.
        const double close = chart->prevClose();
        chart->setPrevClose(0);
        shown.move(300, 100);
        const auto read = [&] { return shown.part("readout")->property("at").toMap()["timestamp"].toLongLong(); };
        const qint64 before = read();
        QCOMPARE(before, chart->inspectAt(300)["timestamp"].toLongLong());
        chart->setPrevClose(close);
        QVERIFY(chart->inspectAt(300)["timestamp"].toLongLong() != before);
        QCOMPARE(read(), chart->inspectAt(300)["timestamp"].toLongLong());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowReadsAndScalesTheChart() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        const double right = chart->plotGeometry()["right"].toDouble();
        const auto number = [](double value) { return QString::number(value, 'f', 2); };

        // The pointer's own price, on the axis and across, at no repaint.
        shown.move(200, 100);
        QTest::qWait(200);
        const int painted = chart->paintCount();
        for (int y = 60; y < 300; y += 24) {
            shown.move(200 + y, y);
            QVERIFY(shown.visible("crosshair") && shown.visible("cursorLine"));
            QVERIFY(std::abs(shown.part("cursorLine")->y() - y) <= 1);
            QVERIFY(shown.text("cursorPriceTag").contains(number(chart->pointAt(200 + y, y)["price"].toDouble())));
            QCOMPARE(shown.text("cursorTimeTag"), chart->inspectAt(200 + y)["timeText"].toString());
        }
        auto *price = shown.part("cursorPriceTag");
        QVERIFY(price->x() >= right && price->x() + price->width() <= chart->width());
        for (double x : {1.0, right - 1}) {
            shown.move(x, 100);
            auto *time = shown.part("cursorTimeTag");
            QVERIFY(time->isVisible() && time->x() >= 0 && time->x() + time->width() <= right);
        }
        shown.move(right + 20, 100);
        QVERIFY(!shown.visible("cursorLine") && !shown.visible("crosshair") && !shown.visible("cursorPriceTag"));
        // Without the pointer it is the last candle's.
        QVERIFY(shown.visible("readout"));
        QVERIFY(shown.text("readout").contains("612.50"));
        shown.key(Qt::Key_O, Qt::AltModifier);
        QVERIFY(!shown.visible("readout") && !shown.backend.showOhlc());
        shown.key(Qt::Key_O, Qt::AltModifier);
        QVERIFY(shown.visible("readout"));
        QTest::qWait(200);
        QCOMPARE(chart->paintCount(), painted);

        // Dragging the axis scales it, and then the chart goes anywhere.
        QVERIFY(!shown.visible("autoScalePick") && !shown.visible("latestPick"));
        shown.drag({400, 200}, {400, 260});
        QVERIFY(chart->autoScale());
        const auto height = [&] { return chart->mapHorizontal(600)["y"].toDouble() - chart->mapHorizontal(610)["y"].toDouble(); };
        const double automatic = height();
        shown.drag({right + 30, 200}, {right + 30, 300});
        QVERIFY(!chart->autoScale());
        QVERIFY(height() < automatic);
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));
        const double before = chart->mapHorizontal(600)["y"].toDouble();
        shown.drag({300, 200}, {500, 260});
        QVERIFY(std::abs(chart->mapHorizontal(600)["y"].toDouble() - before - 60) <= 12); // Less what starts a drag.
        QVERIFY(chart->rightOffset() > 10);
        QTRY_VERIFY(shown.visible("autoScalePick") && shown.visible("latestPick"));

        // Back to the newest, and nothing else.
        chart->zoomAt(300, 3);
        const double step = chart->barStep();
        shown.press("latestPick");
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));
        QCOMPARE(chart->barStep(), step);
        QVERIFY(!chart->autoScale());
        QTRY_VERIFY(!shown.visible("latestPick"));
        // A double click on the axis is only the axis's.
        chart->pan(300);
        const int offset = chart->rightOffset();
        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
        QTest::mouseDClick(shown.window, Qt::LeftButton, {}, shown.at(right + 30, 200));
        QVERIFY(chart->autoScale());
        QCOMPARE(chart->rightOffset(), offset);
        QCOMPARE(chart->barStep(), step);
        chart->scalePriceAxis(40);
        QTest::qWait(50);
        shown.press("autoScalePick");
        QVERIFY(chart->autoScale());
        QCOMPARE(chart->rightOffset(), offset);
        chart->scalePriceAxis(40);
        shown.key(Qt::Key_R, Qt::AltModifier);
        QVERIFY(chart->autoScale() && !chart->awayFromLatest() && chart->barStep() < step);

        // The day's chart is read the same way, but its axis is its own.
        shown.key(Qt::Key_1, Qt::AltModifier);
        QTRY_VERIFY(!chart->empty());
        shown.move(300, 120);
        QVERIFY(shown.visible("cursorLine") && shown.visible("readout") && !shown.visible("legend"));
        QTRY_VERIFY(shown.text("cursorPriceTag").contains(number(chart->pointAt(300, 120)["price"].toDouble())));
        QCOMPARE(shown.text("cursorTimeTag"), chart->inspectAt(300)["timeText"].toString());
        shown.drag({right + 30, 200}, {right + 30, 300});
        QVERIFY(chart->autoScale());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowMeasures() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        const int offset = chart->rightOffset();
        shown.move(300, 300);
        QTest::qWait(200);
        const int painted = chart->paintCount();
        shown.hold({300, 300}, {460, 180}, Qt::ShiftModifier);
        QVERIFY(shown.visible("ruler"));
        QVERIFY(!shown.visible("cursorLine"));
        // Without Shift it goes on, and stays when let go.
        shown.move(500, 160, {}, Qt::LeftButton);
        shown.release({500, 160});
        const QVariantMap range = shown.part("ruler")->property("at").toMap();
        QCOMPARE(range["x1"], chart->pointAt(300, 300)["snapX"]);
        QCOMPARE(range["x2"], chart->pointAt(500, 160)["snapX"]);
        QVERIFY(std::abs(range["y2"].toDouble() - 160) < 1e-6);
        QCOMPARE(range["bars"].toInt(), 25);
        QVERIFY2(shown.text("rulerText").contains("25 candles") && shown.text("rulerText").contains("+"), qPrintable(shown.text("rulerText")));
        QVERIFY(shown.visible("priceSpan") && shown.visible("timeSpan"));
        QVERIFY(std::abs(shown.part("timeSpan")->width() - 200) <= 8);
        QVERIFY(std::abs(shown.part("priceSpan")->height() - 140) <= 1);
        QCOMPARE(chart->rightOffset(), offset);
        QTest::qWait(200);
        QCOMPARE(chart->paintCount(), painted);
        QVERIFY(shown.backend.currentDrawings().isEmpty() && !shown.backend.canUndoDrawing());
        shown.click(200, 200);
        QVERIFY(!shown.visible("ruler") && !shown.visible("timeSpan"));

        // One candle's height, and Escape first of all clears it.
        shown.backend.addHorizontalLine(chart->pointAt(300, 100)["price"].toDouble());
        QTRY_VERIFY(shown.part("drawing0"));
        shown.click(300, 100);
        QCOMPARE(shown.selected(), 0);
        shown.drag({400, 300}, {400, 200}, Qt::ShiftModifier);
        QVERIFY(shown.visible("ruler") && shown.part("ruler")->width() >= 8);
        QVERIFY(shown.text("rulerText").contains("0 candles"));
        shown.key(Qt::Key_Escape);
        QVERIFY(!shown.visible("ruler"));
        QCOMPARE(shown.selected(), 0);
        shown.key(Qt::Key_Escape);
        QCOMPARE(shown.selected(), -1);
        // Nor does it outlive its candles.
        shown.drag({400, 300}, {500, 200}, Qt::ShiftModifier);
        shown.key(Qt::Key_Down);
        QVERIFY(!shown.visible("ruler"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowMeasuresByClicks() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        const auto at = [&](const char *key) { return shown.part("ruler")->property("at").toMap()[key].toDouble(); };
        const auto snapX = [&](double x) { return chart->pointAt(x, 200)["snapX"].toDouble(); };
        const auto quickClick = [&](double x, double y) { QTest::mouseClick(shown.window, Qt::LeftButton, {}, shown.at(x, y)); };

        // Shift may be let go of before the button, and then neither is needed.
        shown.move(300, 300);
        QTest::mousePress(shown.window, Qt::LeftButton, Qt::ShiftModifier, shown.at(300, 300), 500);
        shown.release({300, 300});
        QVERIFY(shown.visible("ruler"));
        shown.move(400, 200);
        shown.move(500, 160);
        QCOMPARE(at("x1"), snapX(300));
        QCOMPARE(at("x2"), snapX(500));
        QVERIFY(std::abs(at("y1") - 300) < 1e-6 && std::abs(at("y2") - 160) < 1e-6);
        QVERIFY(!shown.visible("cursorLine"));
        // The end stays under the pointer as the chart moves.
        chart->pan(80);
        QCOMPARE(at("x2"), snapX(500));
        QVERIFY(at("x1") > snapX(300));
        chart->pan(-80);

        // A slip of the next click, with Shift still down, leaves its start alone.
        shown.drag({420, 180}, {450, 200}, Qt::ShiftModifier);
        QCOMPARE(at("x1"), snapX(300));
        QVERIFY(shown.part("chartPane")->property("measuring").toBool());
        shown.move(500, 160);

        // The next click ends it, and one more clears it, however soon.
        const int offset = chart->rightOffset();
        chart->pan(160);
        const int panned = chart->rightOffset();
        QVERIFY(panned != offset);
        shown.click(500, 160);
        shown.move(600, 250);
        QCOMPARE(at("x2"), snapX(500));
        QVERIFY(shown.visible("ruler") && shown.visible("cursorLine"));
        shown.move(500, 160);
        shown.click(500, 160, Qt::ShiftModifier); // Or starts another.
        QCOMPARE(at("x1"), snapX(500));
        shown.move(560, 200);
        shown.click(560, 200);
        quickClick(560, 200);
        QVERIFY(!shown.visible("ruler"));
        QCOMPARE(chart->rightOffset(), panned);

        // Escape and the right button give it up, the latter without its menu.
        shown.click(300, 300, Qt::ShiftModifier);
        QVERIFY(shown.visible("ruler"));
        shown.key(Qt::Key_Escape);
        shown.move(350, 250);
        QVERIFY(!shown.visible("ruler"));
        shown.click(300, 300, Qt::ShiftModifier);
        QTest::mouseClick(shown.window, Qt::RightButton, {}, shown.at(300, 300));
        QVERIFY(!shown.visible("ruler") && !shown.window->property("busy").toBool());
        shown.click(300, 300, Qt::ShiftModifier);
        shown.key(Qt::Key_Down);
        shown.move(360, 250);
        QVERIFY(!shown.visible("ruler"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowEditsTheDrawings() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        Backend &backend = shown.backend;
        const auto count = [&] { return backend.currentDrawings().size(); };
        const auto placed = [&](int i) {
            const auto d = shown.drawing(i);
            return chart->mapTrend(d["time1"].toLongLong(), d["price1"].toDouble(), d["time2"].toLongLong(), d["price2"].toDouble());
        };
        const auto near = [](const QVariant &a, double b, double by = 1) { return std::abs(a.toDouble() - b) <= by; };
        shown.move(300, 300);
        QTest::qWait(200);
        int painted = chart->paintCount();

        // With Ctrl the ends are on the candle's own prices.
        const auto highAt = [&](double x) {
            const auto bar = chart->inspectAt(x);
            return std::pair(bar["high"].toDouble(), chart->mapHorizontal(bar["high"].toDouble())["y"].toDouble());
        };
        const auto [high1, y1] = highAt(240);
        const auto [high2, y2] = highAt(400);
        shown.key(Qt::Key_T, Qt::AltModifier);
        shown.move(240, y1 - 6);
        QVERIFY(!shown.visible("snapRing"));
        shown.move(240, y1 - 5, Qt::ControlModifier);
        QVERIFY(shown.visible("snapRing"));
        shown.click(240, y1 - 6, Qt::ControlModifier);
        shown.move(400, y2 - 6, Qt::ControlModifier);
        QVERIFY(shown.visible("preview") && shown.visible("priceSpan"));
        shown.click(400, y2 - 6, Qt::ControlModifier);
        QCOMPARE(count(), 1);
        QCOMPARE(shown.drawing(0)["price1"].toDouble(), high1);
        QCOMPARE(shown.drawing(0)["price2"].toDouble(), high2);
        QVERIFY(!shown.drawing(0)["extendRight"].toBool());
        QTRY_VERIFY(shown.part("drawing0"));

        // All of it moves as one,
        const auto start = placed(0);
        const QPointF middle((start["x1"].toDouble() + start["x2"].toDouble()) / 2, (start["y1"].toDouble() + start["y2"].toDouble()) / 2);
        shown.click(middle.x(), middle.y());
        QCOMPARE(shown.selected(), 0);
        QVERIFY(shown.visible("timeSpan") && shown.part("stylePick")->isEnabled());
        shown.drag(middle, middle + QPointF(80, 40));
        QVERIFY(near(placed(0)["x1"], start["x1"].toDouble() + 80) && near(placed(0)["x2"], start["x2"].toDouble() + 80));
        QVERIFY(near(placed(0)["y1"], start["y1"].toDouble() + 40) && near(placed(0)["y2"], start["y2"].toDouble() + 40));
        // an end with Shift stays level with the other, and with Ctrl snaps,
        const auto moved = placed(0);
        const QPointF end(moved["x2"].toDouble(), moved["y2"].toDouble());
        shown.drag(end, end + QPointF(40, 50), Qt::ShiftModifier);
        QCOMPARE(shown.drawing(0)["price2"], shown.drawing(0)["price1"]);
        QVERIFY(!shown.visible("ruler"));
        const QPointF level(placed(0)["x2"].toDouble(), placed(0)["y2"].toDouble());
        const auto [high3, y3] = highAt(560);
        shown.hold(level, {560, y3 - 7}, Qt::ControlModifier);
        QVERIFY(shown.visible("snapRing"));
        shown.release({560, y3 - 7}, Qt::ControlModifier);
        QCOMPARE(shown.drawing(0)["price2"].toDouble(), high3);
        QVERIFY(!shown.visible("snapRing"));
        QCOMPARE(count(), 1);
        // and with Ctrl its body leaves a copy, once let go.
        toggleExtend(backend, 0);
        const auto kept = shown.drawing(0);
        const auto from = placed(0);
        const QPointF body((from["x1"].toDouble() + from["x2"].toDouble()) / 2, (from["y1"].toDouble() + from["y2"].toDouble()) / 2);
        shown.hold(body, body + QPointF(-40, 60), Qt::ControlModifier);
        QVERIFY(shown.visible("copy"));
        QCOMPARE(count(), 1);
        shown.release(body + QPointF(-40, 60), Qt::ControlModifier);
        QTRY_COMPARE(count(), 2);
        QVERIFY(!shown.visible("copy"));
        QCOMPARE(shown.drawing(0), kept);
        QVERIFY(shown.drawing(1)["extendRight"].toBool());
        QVERIFY(near(placed(1)["y1"], from["y1"].toDouble() + 60) && near(placed(1)["x1"], from["x1"].toDouble() - 40));
        // Escape makes none.
        QTRY_VERIFY(shown.part("drawing1"));
        shown.click(body.x(), body.y());
        QCOMPARE(shown.selected(), 0);
        shown.hold(body, body + QPointF(-40, 90), Qt::ControlModifier);
        shown.key(Qt::Key_Escape);
        shown.release(body + QPointF(-40, 90), Qt::ControlModifier);
        QTest::qWait(50);
        QCOMPARE(count(), 2);

        QTest::qWait(200);
        QCOMPARE(chart->paintCount(), painted); // All of that beside the chart.

        // Nothing is undone in the middle of a drag, whatever is being dragged.
        shown.key(Qt::Key_Escape);
        const double axis = chart->plotGeometry()["right"].toDouble() + 30;
        for (const auto &[from, to, modifiers] : {std::tuple(QPointF(300, 440), QPointF(360, 440), Qt::NoModifier),
                                                 {QPointF(300, 440), QPointF(360, 400), Qt::ShiftModifier},
                                                 {QPointF(axis, 200), QPointF(axis, 260), Qt::NoModifier}}) {
            const int offset = chart->rightOffset();
            shown.hold(from, to, modifiers);
            QVERIFY(chart->rightOffset() != offset || shown.visible("ruler") || !chart->autoScale()); // It is one.
            shown.key(Qt::Key_Z, Qt::ControlModifier);
            QCOMPARE(count(), 2);
            shown.release(to, modifiers);
            shown.key(Qt::Key_Escape);
            chart->resetView();
        }

        // Undone one by one, to the start and no further.
        shown.click(body.x(), body.y());
        shown.key(Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 1);
        QCOMPARE(shown.selected(), -1);
        for (int i = 0; i < 4; ++i)
            shown.key(Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(shown.drawing(0)["price2"].toDouble(), high2);
        shown.key(Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 0);
        shown.key(Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 0);

        QTest::qWait(200);
        painted = chart->paintCount();
        // A rectangle is held by its edges, and what is in it is the chart's.
        shown.key(Qt::Key_B, Qt::AltModifier);
        shown.click(500, 300);
        shown.click(300, 150);
        QCOMPARE(count(), 1);
        QCOMPARE(shown.drawing(0)["kind"].toString(), QString("rect"));
        QTRY_VERIFY(shown.part("drawing0"));
        shown.click(400, 225);
        QCOMPARE(shown.selected(), -1);
        for (const QPointF &edge : {QPointF(400, 152), QPointF(400, 298), QPointF(placed(0)["x1"].toDouble() + 2, 220), QPointF(placed(0)["x2"].toDouble() - 2, 220)}) {
            shown.click(edge.x(), edge.y());
            QCOMPARE(shown.selected(), shown.drawing(0)["index"].toInt());
            shown.click(400, 225);
            QCOMPARE(shown.selected(), -1);
        }
        shown.click(400, 150);
        QVERIFY(shown.part("deletePick")->isEnabled());
        const auto box = placed(0);
        shown.drag({400, 150}, {440, 170});
        QVERIFY(near(placed(0)["x1"], box["x1"].toDouble() + 40) && near(placed(0)["y2"], box["y2"].toDouble() + 20));
        QVERIFY(near(placed(0)["x2"], box["x2"].toDouble() + 40) && near(placed(0)["y1"], box["y1"].toDouble() + 20));
        shown.drag({440, 170}, {440, 100}, Qt::ControlModifier);
        QTRY_COMPARE(count(), 2);
        QCOMPARE(shown.drawing(1)["kind"].toString(), QString("rect"));
        QTest::qWait(200);
        QCOMPARE(chart->paintCount(), painted); // All of that beside the chart.
        QTRY_VERIFY(shown.part("drawing1"));
        shown.click(440, 170);
        QCOMPARE(shown.selected(), shown.drawing(0)["index"].toInt());
        const int offset = chart->rightOffset();
        shown.drag({400, 240}, {480, 240}); // Inside.
        QVERIFY(chart->rightOffset() > offset);

        // A horizontal line says its price on the axis, as long as it is in sight.
        chart->resetView();
        shown.key(Qt::Key_H, Qt::AltModifier);
        shown.click(300, 60);
        QCOMPARE(count(), 3);
        QTRY_VERIFY(shown.visible("lineTag2"));
        auto *tag = shown.part("lineTag2");
        QVERIFY(tag->x() >= chart->plotGeometry()["right"].toDouble());
        QVERIFY(tag->property("text").toString().contains(QString::number(shown.drawing(2)["price1"].toDouble(), 'f', 2)));
        QVERIFY(!shown.visible("lineTag0"));
        const double price = shown.drawing(2)["price1"].toDouble();
        shown.click(300, 60);
        shown.drag({300, 60}, {300, 90}, Qt::ControlModifier);
        QTRY_COMPARE(count(), 4);
        QCOMPARE(shown.drawing(2)["price1"].toDouble(), price);
        QVERIFY(near(chart->mapHorizontal(shown.drawing(3)["price1"].toDouble())["y"], 90));
        chart->scalePriceAxis(-200);
        chart->pan(0, -400);
        QTRY_VERIFY(!shown.visible("lineTag2"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowDrawsFromTheRail() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        Backend &backend = shown.backend;
        const auto count = [&] { return backend.currentDrawings().size(); };
        const auto tool = [&] { return shown.window->property("drawTool").toString(); };
        const auto priceAt = [&](double x, double y) { return chart->pointAt(x, y)["price"].toDouble(); };
        QVERIFY(shown.visible("toolRail"));
        shown.move(300, 300);
        QTest::qWait(200);
        const int painted = chart->paintCount();

        // A vertical line, which says its time on the axis and only moves sideways.
        shown.press("vlinePick");
        QCOMPARE(tool(), QString("vline"));
        shown.click(200, 200);
        QCOMPARE(tool(), QString());
        QCOMPARE(count(), 1);
        QCOMPARE(shown.drawing(0)["time1"].toLongLong(), chart->pointAt(200, 200)["timestamp"].toLongLong());
        QTRY_VERIFY(shown.visible("timeTag0"));
        QCOMPARE(shown.text("timeTag0"), chart->pointAt(200, 200)["timeText"].toString());
        QVERIFY(!shown.visible("lineTag0"));
        const auto upright = shown.drawing(0);
        shown.click(chart->pointAt(200, 0)["snapX"].toDouble() + 2, 350);
        QCOMPARE(shown.selected(), 0);
        QVERIFY(shown.part("deletePick")->isEnabled());
        shown.drag({200, 350}, {280, 250});
        QVERIFY(std::abs(chart->mapRange(shown.drawing(0)["time1"].toLongLong(), 1, upright["time1"].toLongLong(), 1)["bars"].toInt() - 10) <= 1);
        QCOMPARE(shown.drawing(0)["price1"], upright["price1"]);

        // A channel: the ends of one line, and then how far off the other is.
        shown.press("channelPick");
        shown.click(320, 300);
        shown.click(480, 260);
        QCOMPARE(count(), 1);
        shown.move(400, 200);
        QVERIFY(shown.visible("preview"));
        shown.click(400, 200);
        QCOMPARE(count(), 2);
        const auto near = [](double a, double b) { return std::abs(a - b) < 0.02 * std::abs(b); };
        QCOMPARE(shown.drawing(1)["kind"].toString(), QString("channel"));
        QVERIFY2(near(shown.drawing(1)["offset"].toDouble(), priceAt(0, 200) - priceAt(0, 280)), qPrintable(shown.drawing(1)["offset"].toString()));
        // Held by either line but not in between, and widened by the handle on the other one.
        QTRY_VERIFY(shown.part("drawing1"));
        shown.click(400, 240);
        QCOMPARE(shown.selected(), -1);
        shown.click(360, 290);
        QCOMPARE(shown.selected(), 1);
        shown.click(400, 240);
        shown.click(360, 210);
        QCOMPARE(shown.selected(), 1);
        QVERIFY(shown.part("stylePick")->isEnabled());
        const auto narrow = shown.drawing(1);
        shown.drag({400, 200}, {400, 160});
        QVERIFY2(near(shown.drawing(1)["offset"].toDouble(), priceAt(0, 160) - priceAt(0, 280)), qPrintable(shown.drawing(1)["offset"].toString()));
        QCOMPARE(shown.drawing(1)["price1"], narrow["price1"]);
        QCOMPARE(shown.drawing(1)["time2"], narrow["time2"]);

        // A retracement goes on to the right, and a ray is a trendline that does.
        shown.key(Qt::Key_F, Qt::AltModifier);
        shown.click(520, 380);
        shown.click(620, 180);
        QCOMPARE(shown.drawing(2)["kind"].toString(), QString("fib"));
        QVERIFY(shown.drawing(2)["extendRight"].toBool());
        QTRY_VERIFY(shown.part("drawing2"));
        shown.click(700, 280); // Half way.
        QCOMPARE(shown.selected(), 2);
        shown.press("rayPick");
        shown.click(100, 100);
        shown.click(180, 60);
        QCOMPARE(shown.drawing(3)["kind"].toString(), QString("trend"));
        QVERIFY(shown.drawing(3)["extendRight"].toBool());

        // Hidden ones can't be picked, until one is drawn again.
        shown.press("hidePick");
        QVERIFY(!shown.visible("drawing2") && !shown.visible("timeTag0"));
        shown.click(700, 280);
        QCOMPARE(shown.selected(), -1);
        // The tool stays when it is told to.
        shown.press("stayPick");
        shown.press("hlinePick");
        QVERIFY(shown.visible("drawing2"));
        shown.click(300, 100);
        shown.click(300, 130);
        QCOMPARE(count(), 6);
        QCOMPARE(tool(), QString("hline"));
        shown.key(Qt::Key_Escape);
        QCOMPARE(tool(), QString());
        shown.press("stayPick");

        // With the magnet it takes Ctrl not to snap.
        const auto bar = chart->inspectAt(240);
        const double high = bar["high"].toDouble();
        const double y = chart->mapHorizontal(high)["y"].toDouble() - 5;
        shown.press("magnetPick");
        QVERIFY(backend.drawingMagnet());
        for (const auto modifiers : {Qt::NoModifier, Qt::ControlModifier}) {
            shown.key(Qt::Key_H, Qt::AltModifier);
            shown.click(240, y, modifiers);
            QCOMPARE(backend.currentDrawings().last().toMap()["price1"].toDouble() == high, modifiers == Qt::NoModifier);
        }
        QTest::qWait(200);
        QCOMPARE(chart->paintCount(), painted); // All of that beside the chart.

        QTest::mouseClick(shown.window, Qt::RightButton, {}, shown.at(100, 200), 500);
        QTRY_VERIFY(shown.popup("chartMenu")->property("opened").toBool());
        auto *clear = shown.window->findChild<QQuickItem *>("clearMenuItem");
        QTest::mouseClick(shown.window, Qt::LeftButton, {}, clear->mapToScene(QPointF(20, 10)).toPoint(), 500);
        QTRY_VERIFY(!shown.popup("chartMenu")->property("visible").toBool());
        QCOMPARE(count(), 0);
        shown.key(Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 8);

        // There but off beside the day's chart, and gone when it isn't wanted.
        const double left = chart->mapToScene(QPointF(0, 0)).x();
        shown.key(Qt::Key_1, Qt::AltModifier);
        QVERIFY(shown.visible("toolRail") && !shown.part("toolRail")->isEnabled());
        QCOMPARE(chart->mapToScene(QPointF(0, 0)).x(), left);
        // It begins under the periods, which stay where they are without it.
        const auto periods = [&] { return shown.part("periods")->mapRectToScene(shown.part("periods")->boundingRect()); };
        const QRectF above = periods();
        const QRectF rail = shown.part("toolRail")->mapRectToScene(shown.part("toolRail")->boundingRect());
        QVERIFY(rail.top() >= above.bottom() && rail.left() <= above.left() && rail.right() <= left);
        shown.key(Qt::Key_BracketRight);
        QVERIFY(!shown.visible("toolRail"));
        QTRY_VERIFY(chart->mapToScene(QPointF(0, 0)).x() < left);
        QCOMPARE(periods(), above);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowStylesTheDrawings() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        QObject *popup = shown.popup("drawingStyle");
        const auto open = [&] { return popup->property("opened").toBool(); };
        const auto part = [&](const char *name) { return item(popup->property("contentItem").value<QQuickItem *>(), name); };
        const auto style = [&](int i) { return shown.drawing(i)["style"].toMap(); };
        const auto press = [&](QQuickItem *on) {
            QTest::qWait(50);
            QTest::mouseClick(shown.window, Qt::LeftButton, {}, on->mapToScene(QPointF(on->width() / 2, on->height() / 2)).toPoint(), 500);
        };
        const auto doubleClick = [&](double x, double y) {
            QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
            QTest::mouseDClick(shown.window, Qt::LeftButton, {}, shown.at(x, y));
        };
        const auto close = [&] {
            shown.key(Qt::Key_Escape);
            return QTest::qWaitFor([&] { return !popup->property("visible").toBool(); });
        };
        shown.move(300, 300);
        QTest::qWait(200);
        const int painted = chart->paintCount();
        const int height = int(chart->height());

        shown.key(Qt::Key_B, Qt::AltModifier);
        shown.click(200, 150);
        shown.click(400, 300);
        QTRY_VERIFY(shown.part("drawing0"));
        shown.click(300, 150);
        QVERIFY(shown.part("stylePick")->isEnabled() && shown.part("deletePick")->isEnabled());
        QCOMPARE(int(chart->height()), height);
        shown.press("stylePick");
        QTRY_VERIFY(open());
        QVERIFY(part("fillSwitch")->isVisible() && !part("extendSwitch")->isVisible() && !part("resetLevels")->isVisible());
        press(part("color3"));
        press(part("width3"));
        press(part("dashedPick"));
        QCOMPARE(style(0)["color"].toInt(), 2);
        press(part("colorCode"));
        part("colorCode")->setProperty("text", "#12aB34");
        shown.key(Qt::Key_Return);
        QCOMPARE(style(0)["color"].toString(), QString("#12ab34"));
        QCOMPARE(part("colorCode")->property("text").toString(), QString("#12AB34"));
        QCOMPARE(shown.part("drawing0")->property("tone").value<QColor>(), QColor("#12ab34"));
        QVERIFY(open());
        // It can be kept, is there to pick again, and goes without changing what has it.
        press(part("colorKeep"));
        press(part("colorKeep"));
        QCOMPARE(shown.backend.ownColors(), QStringList{"#12AB34"});
        press(part("color3"));
        press(part("colorKeep")); // One of the palette's needs no other place.
        QCOMPARE(shown.backend.ownColors().size(), 1);
        press(part("colorOwn0"));
        QCOMPARE(style(0)["color"].toString(), QString("#12ab34"));
        QVERIFY(part("colorOwn0")->property("chosen").toBool());
        // Typed and kept at once, it is also taken.
        press(part("colorCode"));
        part("colorCode")->setProperty("text", "abcdef");
        press(part("colorKeep"));
        QCOMPARE(style(0)["color"].toString(), QString("#abcdef"));
        QCOMPARE(shown.backend.ownColors().size(), 2);
        {
            auto *slot = part("colorOwn1");
            QTest::qWait(50); // Until it has its place.
            QTest::mouseClick(shown.window, Qt::RightButton, {}, slot->mapToScene(QPointF(9, 9)).toPoint());
        }
        QTRY_COMPARE(shown.backend.ownColors(), QStringList{"#12AB34"});
        QCOMPARE(style(0)["color"].toString(), QString("#abcdef"));
        QVERIFY(!shown.popup("chartMenu")->property("visible").toBool()); // The chart below isn't told.
        // A press elsewhere takes what was typed.
        press(part("colorCode"));
        part("colorCode")->setProperty("text", "#111111");
        press(part("width3"));
        QCOMPARE(style(0)["color"].toString(), QString("#111111"));
        press(part("color3"));
        QCOMPARE(style(0)["color"].toInt(), 2);
        QCOMPARE(style(0)["width"].toInt(), 3);
        QVERIFY(style(0)["dashed"].toBool());
        press(part("fillSwitch"));
        QVERIFY(!style(0)["fill"].toBool() && style(0)["border"].toBool());
        press(part("borderSwitch"));
        QVERIFY(style(0)["fill"].toBool() && !style(0)["border"].toBool());
        QVERIFY(close());
        QCOMPARE(shown.selected(), 0);

        // A retracement's levels, by a double click on it, which doesn't reset the view.
        chart->pan(80);
        const int offset = chart->rightOffset();
        shown.key(Qt::Key_F, Qt::AltModifier);
        shown.click(420, 350);
        shown.click(520, 150);
        QTRY_VERIFY(shown.part("drawing1"));
        doubleClick(600, 250);
        QTRY_VERIFY(open());
        QCOMPARE(chart->rightOffset(), offset);
        const auto level = [&](int i) { return style(1)["levels"].toList()[i].toMap(); };
        press(item(part("level3"), "shown"));
        QVERIFY(!level(3)["shown"].toBool());
        press(item(part("level9"), "ratio"));
        shown.key(Qt::Key_A, Qt::ControlModifier);
        shown.type("4.236");
        shown.key(Qt::Key_Return);
        QCOMPARE(level(9)["ratio"].toDouble(), 4.236);
        QVERIFY(level(9)["shown"].toBool());
        press(item(part("level9"), "ratio"));
        shown.key(Qt::Key_A, Qt::ControlModifier);
        shown.type("x");
        shown.key(Qt::Key_Return);
        QCOMPARE(level(9)["ratio"].toDouble(), 4.236); // No number.
        // What the lines say, and whether the points are joined.
        const std::function<QString(QQuickItem *)> labelIn = [&](QQuickItem *of) {
            QString text = of->property("text").toString();
            for (auto *child : of->childItems())
                if (!text.contains("0.618") && !text.contains("61.8"))
                    text = labelIn(child);
            return text;
        };
        const auto label = [&] { return labelIn(shown.part("drawing1")); };
        QVERIFY2(label().startsWith("0.618  "), qPrintable(label()));
        press(part("percentsPick"));
        press(part("ratiosPick"));
        QVERIFY2(label().startsWith("61.8%  "), qPrintable(label()));
        press(part("pricesPick"));
        QCOMPARE(label(), QString("61.8%"));
        press(part("joinedSwitch"));
        QVERIFY(!style(1)["joined"].toBool());
        press(part("extendSwitch"));
        QVERIFY(!shown.drawing(1)["extendRight"].toBool());
        QVERIFY(close());

        // The next one is the same.
        shown.key(Qt::Key_F, Qt::AltModifier);
        shown.click(560, 350);
        shown.click(660, 150);
        QTRY_VERIFY(shown.part("drawing2"));
        QCOMPARE(style(2), style(1));
        QVERIFY(!shown.drawing(2)["extendRight"].toBool());
        shown.click(600, 150);
        shown.press("stylePick");
        QTRY_VERIFY(open());
        press(part("resetLevels"));
        QCOMPARE(style(2)["levels"].toList()[9].toMap()["ratio"].toDouble(), 2.618);
        press(part("resetStyle"));
        QVERIFY(shown.drawing(2)["extendRight"].toBool());
        QVERIFY(close());
        QTest::qWait(200);
        QVERIFY(chart->paintCount() <= painted + 2); // For the pan alone.

        // On nothing it still does.
        doubleClick(100, 60);
        QTRY_VERIFY(chart->rightOffset() < 0);
        QVERIFY(!open());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowRemembersTheLogarithmicAxis() {
        QTemporaryDir dir;
        {
            Backend backend(nullptr, dir.path());
            QVERIFY(backend.logScale()); // As it is at first.
            backend.setLogScale(false);
        }
        QVERIFY(!Backend(nullptr, dir.path()).logScale());

        Shown shown;
        shown.log = true;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        QVERIFY(chart->logScale());

        // Both lines of a channel are as steep, drawn in either order and wherever it is taken.
        const auto slopes = [&] {
            const auto d = shown.drawing(0);
            const double early = d["price1"].toDouble();
            const auto slope = [&](double times) {
                const auto at = chart->mapTrend(d["time1"].toLongLong(), early * times, d["time2"].toLongLong(), d["price2"].toDouble() * times);
                return at["y2"].toDouble() - at["y1"].toDouble();
            };
            return std::pair(slope(1), slope(1 + d["offset"].toDouble() / early));
        };
        shown.press("channelPick");
        shown.click(480, 180);
        shown.click(320, 340);
        shown.click(400, 200);
        QCOMPARE(shown.backend.currentDrawings().size(), 1);
        QTRY_VERIFY(shown.part("drawing0"));
        QVERIFY(std::abs(slopes().first - slopes().second) < 1e-6);
        const auto handle = [&](const char *name) {
            auto *anchor = item(shown.part("drawing0"), name);
            return chart->mapFromItem(anchor, QPointF(anchor->width() / 2, anchor->height() / 2));
        };
        shown.click(360, 300);
        QCOMPARE(shown.selected(), 0);
        QVERIFY2(std::abs(handle("anchor3").y() - 200) < 6, qPrintable(QString::number(handle("anchor3").y()))); // Where the third click was.
        const auto apart = [&] { return handle("anchor3").y() - (handle("anchor1").y() + handle("anchor2").y()) / 2; };
        const double before = apart();
        shown.drag(handle("anchor1"), handle("anchor1") + QPointF(0, 40));
        QVERIFY(std::abs(apart() - before) < 1);

        // A level under zero has no place on it, nor a line at the top instead.
        const double price = chart->pointAt(300, 200)["price"].toDouble();
        const auto day = [&](double x) { return chart->pointAt(x, 200)["timestamp"].toLongLong(); };
        shown.backend.addShape("fib", day(500), price / 2, day(600), price);
        QTRY_VERIFY(shown.part("drawing1"));
        QVariantList levels = shown.drawing(1)["style"].toMap()["levels"].toList();
        levels[9] = QVariantMap{{"ratio", 2.618}, {"shown", true}};
        shown.backend.styleDrawing(1, {{"levels", levels}});
        const auto lines = [&] { return shown.part("drawing1")->property("at").toMap()["levels"].toList().size(); };
        QCOMPARE(lines(), 7);

        shown.key(Qt::Key_L, Qt::AltModifier);
        QCOMPARE(lines(), 8);
        QVERIFY(!chart->logScale() && !shown.backend.logScale());
        shown.press("paneLogScale");
        QVERIFY(chart->logScale() && shown.backend.logScale());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowDrawsPastTheNewest() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        chart->pan(-160); // Room for 28.
        const double newest = chart->inspectAt(chart->width())["snapX"].toDouble();
        const double x = newest + 120;
        QVERIFY(x < chart->plotGeometry()["right"].toDouble());
        shown.key(Qt::Key_T, Qt::AltModifier);
        shown.click(300, 300);
        shown.move(x, 200);
        QVERIFY(shown.visible("crosshair") && std::abs(shown.part("crosshair")->x() - x) <= chart->barStep());
        QCOMPARE(shown.text("cursorTimeTag"), chart->pointAt(x, 200)["timeText"].toString());
        shown.click(x, 200);
        QTRY_VERIFY(shown.part("drawing0"));
        const auto placed = [&](const char *key) {
            const auto d = shown.drawing(0);
            return chart->mapTrend(d["time1"].toLongLong(), d["price1"].toDouble(), d["time2"].toLongLong(), d["price2"].toDouble())[key].toDouble();
        };
        QVERIFY(std::abs(placed("x2") - x) <= chart->barStep());
        QCOMPARE(chart->rightOffset(), restingOffset(*chart) - 20);
        // Its end can be taken further, and all of it past the newest.
        shown.click(x, 200);
        QCOMPARE(shown.selected(), 0);
        shown.drag({placed("x2"), placed("y2")}, {placed("x2") + 40, 150});
        QVERIFY(std::abs(placed("x2") - x - 40) <= chart->barStep());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowWeighsRiskAndReward() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        const auto priceAt = [&](double y) { return chart->pointAt(300, y)["price"].toDouble(); };
        const auto near = [](double a, double b) { return std::abs(a - b) < 0.002 * std::abs(b); };
        const auto count = [&] { return shown.backend.currentDrawings().size(); };
        const auto text = [&](const char *drawing, const char *name) { return item(shown.part(drawing), name)->property("text").toString(); };

        // Long: the stop is under the entry, right below it.
        shown.key(Qt::Key_P, Qt::AltModifier);
        QCOMPARE(shown.window->property("drawTool").toString(), QString("ratio"));
        shown.click(300, 250);
        shown.move(300, 300);
        QVERIFY(shown.visible("preview"));
        shown.click(300, 300);
        shown.click(300, 330); // The target can't be there.
        QCOMPARE(count(), 0);
        shown.move(300, 150);
        QVERIFY(item(shown.part("preview"), "reward")->isVisible());
        shown.click(300, 150);
        QCOMPARE(count(), 1);
        QTRY_VERIFY(shown.part("drawing0"));
        const QVariantMap first = shown.drawing(0);
        QVERIFY(near(first["price1"].toDouble(), priceAt(250)) && near(first["price2"].toDouble(), priceAt(300)));
        QVERIFY(near(first["price1"].toDouble() + first["offset"].toDouble(), priceAt(150)));
        QVERIFY(first["time2"].toLongLong() > first["time1"].toLongLong());
        QVERIFY2(text("drawing0", "reward").endsWith("\u200e2.00"), qPrintable(text("drawing0", "reward")));
        QVERIFY(text("drawing0", "gain").contains('+') && text("drawing0", "loss").contains('-'));

        // Each price is moved on its own, and none past the entry.
        shown.click(350, 150);
        QCOMPARE(shown.selected(), 0);
        // Its tag stays beside it as the axis changes.
        const auto tagged = [&] {
            auto *tag = shown.part("entryTag");
            return tag->isVisible() && std::abs(tag->y() + tag->height() / 2 - chart->mapHorizontal(first["price1"].toDouble())["y"].toDouble()) <= 1;
        };
        QVERIFY(tagged());
        chart->scalePriceAxis(60);
        QVERIFY(tagged());
        chart->setLogScale(true);
        QVERIFY(tagged());
        // The prices count, not how far they are to see.
        QVERIFY2(text("drawing0", "reward").endsWith("2.00"), qPrintable(text("drawing0", "reward")));
        chart->setLogScale(false);
        chart->resetAutoScale();
        const double left = chart->mapRange(first["time1"].toLongLong(), 1, first["time2"].toLongLong(), 1)["x1"].toDouble();
        const double right = chart->mapRange(first["time1"].toLongLong(), 1, first["time2"].toLongLong(), 1)["x2"].toDouble();
        shown.drag({(left + right) / 2, 150}, {(left + right) / 2, 100});
        QVERIFY2(text("drawing0", "reward").endsWith("3.00"), qPrintable(text("drawing0", "reward")));
        shown.drag({left, 250}, {left, 200});
        const QVariantMap entered = shown.drawing(0);
        QVERIFY(near(entered["price1"].toDouble(), priceAt(200)));
        QVERIFY(near(entered["price1"].toDouble() + entered["offset"].toDouble(), priceAt(100)));
        QCOMPARE(entered["price2"], first["price2"]);
        QVERIFY2(text("drawing0", "reward").endsWith("1.00"), qPrintable(text("drawing0", "reward")));
        shown.drag({right, 300}, {right, 140});
        QVERIFY(shown.drawing(0)["price2"].toDouble() < entered["price1"].toDouble());
        shown.key(Qt::Key_Escape);

        // Short is the other way round.
        shown.press("ratioPick");
        shown.click(500, 200);
        shown.click(600, 150);
        shown.click(600, 300);
        QCOMPARE(count(), 2);
        QTRY_VERIFY(shown.part("drawing1"));
        QVERIFY2(text("drawing1", "reward").endsWith("2.00"), qPrintable(text("drawing1", "reward")));
        QVERIFY(text("drawing1", "gain").contains('-') && text("drawing1", "loss").contains('+'));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowDragsTheAxes() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        const double right = chart->plotGeometry()["right"].toDouble();
        const double bottom = chart->plotGeometry()["bottom"].toDouble();
        const auto wheel = [&](double x, double y, const QPoint &angle, const QPoint &pixels = {}) {
            const QPointF at = chart->mapToScene(QPointF(x, y));
            QWheelEvent event(at, shown.window->mapToGlobal(at), pixels, angle, Qt::NoButton, Qt::NoModifier,
                              pixels.isNull() ? Qt::NoScrollPhase : Qt::ScrollUpdate, false);
            QCoreApplication::sendEvent(shown.window, &event);
        };
        // Of a price, not rounded to pixels.
        const auto height = [&] { return 1 / (chart->pointAt(100, 0)["price"].toDouble() - chart->pointAt(100, 400)["price"].toDouble()); };
        const double step = chart->barStep();

        // Sideways first, as a hand does, and still the axis's.
        const double automatic = height();
        shown.drag({right + 30, 200}, {right - 60, 260});
        QVERIFY(!chart->autoScale());
        QVERIFY(height() < automatic);
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));
        shown.key(Qt::Key_R, Qt::AltModifier);
        // The wheel, a mouse's or a touchpad's, does the same and doesn't zoom.
        wheel(right + 30, 200, {0, 120});
        QVERIFY(!chart->autoScale());
        const double taller = height();
        QVERIFY(taller > automatic * 1.1);
        wheel(right + 30, 200, {0, -30}, {0, -10});
        QVERIFY(height() < taller);
        QCOMPARE(chart->barStep(), step);

        // To the left wider, to the right narrower, from the right edge.
        const double manual = chart->pointAt(100, 100)["price"].toDouble();
        shown.hold({400, bottom + 10}, {280, bottom - 60}); // Aslant, too.
        QVERIFY(!shown.visible("cursorLine"));
        shown.release({280, bottom - 60});
        const double wide = chart->barStep();
        QVERIFY(wide > step * 1.4);
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));
        shown.drag({300, bottom + 10}, {500, bottom + 10});
        QVERIFY(chart->barStep() < step);
        QVERIFY(chart->rightOffset() >= restingOffset(*chart));
        chart->pan(300);
        const auto twice = [&](double x, double y) {
            QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
            QTest::mouseDClick(shown.window, Qt::LeftButton, {}, shown.at(x, y));
        };
        twice(400, bottom + 10);
        QCOMPARE(chart->barStep(), step);
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));
        QVERIFY(!chart->autoScale());
        QCOMPARE(chart->pointAt(100, 100)["price"].toDouble(), manual);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowOffersAMenu() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        Backend &backend = shown.backend;
        QObject *menu = shown.popup("chartMenu");
        const auto open = [&] {
            QTest::mouseClick(shown.window, Qt::RightButton, {}, shown.at(200, 100), 500);
            return QTest::qWaitFor([&] { return menu->property("opened").toBool(); });
        };
        const auto closed = [&] { return QTest::qWaitFor([&] { return !menu->property("visible").toBool() && shown.part("content")->hasActiveFocus(); }); };
        const auto entry = [&](const char *name) { return shown.window->findChild<QQuickItem *>(name); };
        const auto chosen = [&](const char *name) { return entry(name)->property("chosen").toBool(); };
        const auto press = [&](const char *name) {
            auto *of = entry(name);
            QTest::mouseClick(shown.window, Qt::LeftButton, {}, of->mapToScene(QPointF(of->width() / 2, of->height() / 2)).toPoint(), 500);
        };
        const auto pick = [&](const char *name) {
            if (!open())
                return false;
            press(name);
            return closed();
        };
        QObject *adjustMenu = shown.popup("adjustMenu");
        const auto adjust = [&](const char *name) {
            shown.press("adjustPick");
            if (!QTest::qWaitFor([&] { return adjustMenu->property("opened").toBool(); }))
                return false;
            press(name);
            return QTest::qWaitFor([&] { return !adjustMenu->property("visible").toBool() && shown.part("content")->hasActiveFocus(); });
        };

        // While drawing the right button gives that up, and nothing else.
        shown.key(Qt::Key_H, Qt::AltModifier);
        QTest::mouseClick(shown.window, Qt::RightButton, {}, shown.at(200, 100), 500);
        QCOMPARE(shown.window->property("drawTool").toString(), QString());
        QTest::qWait(50);
        QVERIFY(!menu->property("visible").toBool());

        QVERIFY(open());
        QVERIFY(!entry("autoScaleMenuItem")->isEnabled() && entry("resetViewMenuItem")->isEnabled());
        // The window's keys rest meanwhile.
        shown.key(Qt::Key_V, Qt::AltModifier);
        QVERIFY(backend.showVolume());
        shown.key(Qt::Key_Escape);
        QVERIFY(closed());

        // Other prices: what was measured or selected goes, the drawings stay.
        backend.addHorizontalLine(chart->pointAt(300, 200)["price"].toDouble());
        QTRY_VERIFY(shown.part("drawing0"));
        chart->pan(320);
        const int offset = chart->rightOffset();
        shown.click(300, chart->mapHorizontal(shown.drawing(0)["price1"].toDouble())["y"].toDouble());
        QCOMPARE(shown.selected(), 0);
        shown.drag({400, 300}, {500, 250}, Qt::ShiftModifier);
        QVERIFY(shown.visible("ruler"));
        QVERIFY(shown.part("deletePick")->isEnabled() && shown.visible("adjustPick") && shown.visible("paneLogScale"));
        backend.setAdjustType(1);
        QVERIFY(!shown.visible("ruler"));
        QCOMPARE(shown.selected(), -1);
        QCOMPARE(backend.currentDrawings().size(), 1);
        QTRY_COMPARE(chart->rightOffset(), offset);
        QTRY_VERIFY(shown.visible("adjustPick"));
        QCOMPARE(shown.text("adjustPick"), QString("Unadj."));
        // Picked again it is still chosen.
        QVERIFY(adjust("adjustNoneItem"));
        QCOMPARE(backend.adjustType(), 1);
        QVERIFY(chosen("adjustNoneItem") && !chosen("adjustForwardItem"));
        QVERIFY(adjust("adjustForwardItem"));
        QCOMPARE(backend.adjustType(), 0);
        QVERIFY(chosen("adjustForwardItem") && !chosen("adjustNoneItem"));
        QCOMPARE(shown.text("adjustPick"), QString("Adj."));
        shown.press("paneLogScale");
        QVERIFY(chart->logScale());
        chart->scalePriceAxis(50);
        QVERIFY(pick("autoScaleMenuItem"));
        QVERIFY(chart->autoScale());
        chart->zoomAt(300, 3);
        QVERIFY(pick("resetViewMenuItem"));
        QCOMPARE(chart->rightOffset(), restingOffset(*chart));

        // What it opens has the keys once the menu is gone.
        for (const auto &[from, to] : {std::pair{"indicatorsMenuItem", "indicators"}, std::pair{"settingsMenuItem", "settings"}}) {
            QVERIFY(open());
            press(from);
            QObject *popup = shown.popup(to);
            QTRY_VERIFY(popup->property("opened").toBool() && !menu->property("visible").toBool());
            shown.key(Qt::Key_Escape);
            QTRY_VERIFY2(!popup->property("visible").toBool(), to);
            QVERIFY(closed());
        }

        // Of the day's chart only some make sense.
        shown.key(Qt::Key_1, Qt::AltModifier);
        QVERIFY(open());
        for (const char *name : {"autoScaleMenuItem", "resetViewMenuItem", "indicatorsMenuItem"})
            QVERIFY2(!entry(name)->isEnabled(), name);
        QVERIFY(entry("settingsMenuItem")->isEnabled());
        shown.key(Qt::Key_Escape);
        QVERIFY(closed());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowKeepsTheSettings() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        Backend &backend = shown.backend;
        QObject *settings = shown.popup("settings");
        auto *content = settings->property("contentItem").value<QQuickItem *>();
        const auto on = [&](const char *name) { return item(content, name)->property("on").toBool(); };
        const auto chosen = [&](const char *name) { return item(content, name)->property("chosen").toBool(); };
        const auto press = [&](const char *name) {
            auto *of = item(content, name);
            QTest::mouseClick(shown.window, Qt::LeftButton, {}, of->mapToScene(QPointF(of->width() / 2, of->height() / 2)).toPoint(), 500);
        };
        const auto close = [&] {
            shown.key(Qt::Key_Escape);
            return QTest::qWaitFor([&] { return !settings->property("visible").toBool() && shown.part("content")->hasActiveFocus(); });
        };
        const auto pick = [&](const char *name) {
            shown.key(Qt::Key_Comma, Qt::ControlModifier);
            if (!QTest::qWaitFor([&] { return settings->property("opened").toBool(); }))
                return false;
            press(name);
            return close();
        };

        // Each applies at once, and the panel stays for the next one.
        shown.press("settingsPick");
        QTRY_VERIFY(settings->property("opened").toBool());
        QVERIFY(settings->property("x").toDouble() > chart->mapToScene(QPointF(0, 0)).x()); // At its right.
        QVERIFY(chosen("systemPick") && !chosen("lightPick") && !chosen("darkPick"));
        press("lightPick");
        QCOMPARE(backend.appearanceMode(), 1);
        QCOMPARE(shown.window->color(), QColor("#FFFFFF"));
        press("darkPick");
        QCOMPARE(backend.appearanceMode(), 2);
        QVERIFY(chosen("darkPick") && !chosen("lightPick"));
        press("systemPick");
        QCOMPARE(backend.appearanceMode(), 0);
        QVERIFY(on("volumeSwitch") && on("ohlcSwitch") && on("lastPriceLineSwitch") && on("toolsSwitch"));
        press("volumeSwitch");
        QVERIFY(!backend.showVolume() && !chart->showVolume() && !on("volumeSwitch"));
        press("volumeSwitch");
        QVERIFY(chart->showVolume() && on("volumeSwitch"));
        press("ohlcSwitch");
        QVERIFY(!backend.showOhlc() && !shown.visible("readout"));
        press("ohlcSwitch");
        press("lastPriceLineSwitch");
        QVERIFY(!chart->showLastPriceLine() && !on("lastPriceLineSwitch"));
        press("lastPriceLineSwitch");
        QVERIFY(chart->showLastPriceLine());
        press("toolsSwitch");
        QVERIFY(!shown.visible("toolRail"));
        // What is typed is kept within bounds, and what is no number is not taken.
        const auto enter = [&](const char *name, const char *text) {
            press(name);
            item(content, name)->setProperty("text", text);
            shown.key(Qt::Key_Return);
            return item(content, name)->property("text").toString();
        };
        QCOMPARE(enter("rightMargin", "20"), QString("20"));
        QCOMPARE(chart->rightMargin(), 20);
        press("rightMargin");
        item(content, "rightMargin")->setProperty("text", "25");
        press("verticalMargin"); // On to the next field takes it as well,
        QCOMPARE(chart->rightMargin(), 25);
        item(content, "verticalMargin")->setProperty("text", "12");
        press("volumeSwitch"); // and so does what is no field.
        QCOMPARE(chart->verticalMargin(), 12);
        press("volumeSwitch");
        enter("rightMargin", "20");
        QCOMPARE(enter("rightMargin", "x"), QString("20"));
        QCOMPARE(enter("rightMargin", "7"), QString("7"));
        QCOMPARE(enter("verticalMargin", "90"), QString("30"));
        QCOMPARE(chart->verticalMargin(), 30);
        QCOMPARE(enter("verticalMargin", "8"), QString("8"));
        press("toolsSwitch");
        QVERIFY(shown.visible("toolRail") && settings->property("opened").toBool());
        shown.key(Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(!settings->property("visible").toBool());

        // Without the crosshair the candle under the pointer is still read, and
        // drawing has it all the same.
        QVERIFY(on("crosshairSwitch") && !on("watermarkSwitch"));
        shown.move(300, 120);
        QTRY_VERIFY(shown.visible("crosshair"));
        QVERIFY(pick("crosshairSwitch"));
        QVERIFY(!backend.showCrosshair() && !on("crosshairSwitch"));
        shown.move(300, 120);
        for (const char *name : {"crosshair", "cursorLine", "cursorPriceTag", "cursorTimeTag"})
            QVERIFY2(!shown.visible(name), name);
        QCOMPARE(shown.part("readout")->property("at").toMap()["timestamp"].toLongLong(), chart->inspectAt(300)["timestamp"].toLongLong());
        shown.key(Qt::Key_H, Qt::AltModifier);
        for (const char *name : {"crosshair", "cursorLine", "cursorPriceTag", "cursorTimeTag"})
            QVERIFY2(shown.visible(name), name);
        shown.key(Qt::Key_Escape);
        QVERIFY(!shown.visible("crosshair"));
        QVERIFY(pick("crosshairSwitch"));
        shown.move(300, 120);
        QVERIFY(shown.visible("crosshair"));

        QVERIFY(!shown.visible("watermark"));
        QVERIFY(pick("watermarkSwitch"));
        QVERIFY(on("watermarkSwitch") && shown.visible("watermark"));
        QCOMPARE(shown.text("watermark"), shown.text("selectedName") + ", " + shown.window->property("periods").toStringList().value(4));
        QVERIFY(pick("watermarkSwitch"));
        QVERIFY(!shown.visible("watermark"));

        // On the smallest window all of it is in reach.
        shown.window->resize(640, 420);
        QTRY_COMPARE(shown.window->height(), 420);
        shown.key(Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(settings->property("opened").toBool());
        QVERIFY(settings->property("x").toDouble() + settings->property("width").toDouble() <= 640);
        QVERIFY(settings->property("y").toDouble() + settings->property("height").toDouble() <= 420);
        QVERIFY(close());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowHidesLinesFromTheLegend() {
        Shown shown;
        QVERIFY(shown.show());
        CandleChartItem *chart = shown.chart;
        shown.backend.indicators()->toggle("ma");
        QTRY_VERIFY(shown.part("series-ma-10"));
        const QPointer<QQuickItem> ten = shown.part("series-ma-10");
        const auto value = [&](const char *name) { return item(shown.part(name), "value"); };
        QVERIFY(value("series-ma-10")->isVisible());
        const int selected = shown.selected();
        shown.press("series-ma-10");
        QVERIFY(ten && ten == shown.part("series-ma-10")); // Still there, to be shown again.
        QVERIFY(ten->isVisible() && !value("series-ma-10")->isVisible());
        QVERIFY(item(ten, "label")->property("font").value<QFont>().strikeOut());
        QVERIFY(chart->indicatorLegend()[0].toMap()["series"].toList()[1].toMap()["hidden"].toBool());
        QVERIFY(!shown.popup("indicators")->property("visible").toBool());
        QCOMPARE(shown.selected(), selected);
        // The others keep their own values.
        QVERIFY(value("series-ma-20")->property("text").toString().contains(
            QString::number(chart->inspectAt(chart->width())["indicatorValues"].toList()[2].toDouble(), 'f', 2)));
        shown.press("series-ma-10");
        QVERIFY(value("series-ma-10")->isVisible());

        // Where there is no value yet a dash holds the place.
        QTRY_VERIFY(shown.backend.currentCandles().size() >= 350);
        QTest::qWait(100);
        for (int i = 0; i < 5 && chart->inspectAt(0)["index"].toInt() > 0; ++i) {
            chart->pan(1e6);
            QTest::qWait(100);
        }
        QCOMPARE(chart->inspectAt(0)["index"].toInt(), 0);
        shown.move(60, 300); // The eighth candle or so: there is an average of 5, and none of 60.
        QTRY_COMPARE(value("series-ma-60")->property("text").toString(), QString("—"));
        QVERIFY(value("series-ma-5")->property("text").toString() != "—");

        // In a narrow window more of them go on a second line.
        shown.backend.indicators()->toggle("boll");
        shown.window->resize(640, 420);
        QTRY_COMPARE(shown.window->height(), 420);
        QTRY_VERIFY(shown.part("legend-boll")->y() > shown.part("legend-ma")->y());
        // And so do the many lines of one, which can all be reached.
        shown.backend.indicators()->toggle("boll");
        shown.backend.indicators()->setParam("ma", "periods", "5,10,20,30,60,120,250");
        chart->resetView();
        QTRY_VERIFY(shown.part("series-ma-250"));
        QTest::qWait(50);
        const auto within = [&] {
            auto *last = shown.part("series-ma-250");
            const QRectF place = chart->mapRectFromItem(last, QRectF(0, 0, last->width(), last->height()));
            return last->isVisible() && place.width() > 0 && place.left() >= 0 && place.right() <= chart->plotGeometry()["right"].toDouble();
        };
        QVERIFY(within());
        QVERIFY(shown.part("series-ma-250")->y() > shown.part("series-ma-5")->y());
        shown.press("series-ma-250");
        QVERIFY(chart->indicatorLegend()[0].toMap()["series"].toList()[6].toMap()["hidden"].toBool());
        QTest::qWait(50);
        QVERIFY(within());
        shown.press("series-ma-250");
        QVERIFY(!chart->indicatorLegend()[0].toMap()["series"].toList()[6].toMap()["hidden"].toBool());
        // With room again they are back on one.
        shown.window->resize(1300, 680);
        QTRY_COMPARE(shown.part("series-ma-250")->y(), shown.part("series-ma-5")->y());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void pinyinInitials_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("initials");
        const QList<std::pair<QString, QString>> rows{
            {"平安银行", "payh"}, {"长江电力", "cjdl"}, {"厦门钨业", "xmwy"}, {"重庆啤酒", "cqpj"},
            {"西藏矿业", "xzky"}, {"中国重工", "zgzg"}, {"万 科Ａ", "wka"}, {"腾讯控股", "txkg"},
            {"贵州茅台", "gzmt"}, {"中国长城", "zgcc"}, {"长安汽车", "caqc"}, {"中国重汽", "zgzq"},
            {"重药控股", "zykg"}, {"藏格矿业", "zgky"}, {"宝藏", "bz"}, {"ST宁科", "stnk"},
            {"*ST某某", "stmm"}, {"沪深300ETF", "hs300etf"}, {"哈空调", "hkt"}, {"乐普医疗", "lpyl"},
            // The same characters, read the other way.
            {"网易云音乐", "wyyyy"}, {"行动教育", "xdjy"}, {"招商成长", "zscz"}, {"亚厦股份", "ysgf"},
            {"苏泊尔", "sbe"}, {"天晟新材", "tsxc"}, {"大参林", "dsl"}, {"东阿阿胶", "deej"},
            // The table's two ends, and characters without a reading.
            {QString(QChar(0x4E00)), "y"}, {QString(QChar(0x9FFF)), "x"}, {QString(QChar(0x9FFD)), ""}, {"—·（）", ""}, {"", ""},
        };
        for (const auto &[name, initials] : rows)
            QTest::addRow("%s", qPrintable(name.isEmpty() ? QString("empty") : name)) << name << initials;
    }

    void pinyinInitials() {
        QFETCH(QString, name);
        QTEST(SecurityCatalog::computePinyinInitials(name), "initials");
    }

    void hongKongDerivativesAreFiltered() {
        for (const char *symbol : {"10000.HK", "11234.HK", "29999.HK", "47000.HK", "48999.HK", "49500.HK",
                                   "56789.HK", "61234.HK", "69999.HK", "89200.HK", "89599.HK"})
            QVERIFY2(SecurityCatalog::isFilteredHkDerivative(symbol, "腾讯法兴六乙购A"), symbol);
        for (const char *symbol : {"700.HK", "00700.HK", "9988.HK", "2800.HK", "3033.HK", "9999.HK", "1810.HK",
                                   "30000.HK", "41500.HK", "49499.HK", "70000.HK", "80700.HK", "82800.HK",
                                   "89199.HK", "89600.HK", "HSI.HK", "600519.SH", "000001.SZ", "AAPL.US"})
            QVERIFY2(!SecurityCatalog::isFilteredHkDerivative(symbol, "牛熊证"), symbol);
    }

    void catalogRoundTripAndSearch() {
        QTemporaryDir dir;
        const QString path = dir.filePath("cache/securities.tsv");
        QVERIFY(SecurityCatalog::writeCatalogFile(path,
                                                  {{"600519.SH", "贵州茅台"},
                                                   {"000002.SZ", "万 科Ａ"},
                                                   {"000700.SZ", "模塑科技"},
                                                   {"688700.SH", "东威科技"},
                                                   {"7000.HK", "Seven\tThousand\n"},
                                                   {"700.HK", "腾讯控股"},
                                                   {"1.HK", "长和"},
                                                   {"000001.SZ", "平安银行"},
                                                   {"AAPL.US", "Apple Inc."},
                                                   {".DJI.US", "道琼斯指数"},
                                                   {"nonsense", "Skipped"}},
                                                  1000));
        QVERIFY(read(path).startsWith("# version=1 updated=1000\n600519.SH\t贵州茅台\tgzmt\tSH\n"));
        QCOMPARE(lines(path), 11);

        SecurityCatalog catalog;
        QVERIFY(!catalog.isLoaded());
        QVERIFY(catalog.needsRefresh(1000));
        QVERIFY(!catalog.loadFromFile(dir.filePath("missing.tsv")));
        QVERIFY(catalog.search("700", {}).isEmpty());
        QVERIFY(catalog.loadFromFile(path));
        QVERIFY(catalog.isLoaded());
        QCOMPARE(catalog.updatedAt(), 1000);
        QVERIFY(!catalog.needsRefresh(1000 + 7 * 86400 - 1));
        QVERIFY(catalog.needsRefresh(1000 + 7 * 86400));
        QVERIFY(catalog.needsRefresh(999));

        const auto found = [&](const QString &query, const QSet<QString> &watchlist = {}, int limit = 25) {
            QStringList symbols;
            for (const SymbolCandidate &candidate : catalog.search(query, watchlist, limit))
                symbols << candidate.symbol;
            return symbols;
        };
        // Exact, then prefix, then contains; the watchlist's before all but exact.
        QCOMPARE(found("700"), QStringList({"700.HK", "7000.HK", "000700.SZ", "688700.SH"}));
        QCOMPARE(found("700", {"688700.SH"}), QStringList({"700.HK", "688700.SH", "7000.HK", "000700.SZ"}));
        QCOMPARE(found("700", {}, 2), QStringList({"700.HK", "7000.HK"}));
        QCOMPARE(found("700", {}, 0), QStringList());
        QCOMPARE(found("00700.hk"), QStringList({"700.HK"}));
        QCOMPARE(found("00700").first(), QString("700.HK"));
        QCOMPARE(found("000001"), QStringList({"000001.SZ"}));
        QCOMPARE(found("600519"), QStringList({"600519.SH"}));
        QCOMPARE(found("600519.sh"), QStringList({"600519.SH"}));
        QCOMPARE(found("茅台"), QStringList({"600519.SH"}));
        QCOMPARE(found("GZMT"), QStringList({"600519.SH"}));
        QCOMPARE(found("yh"), QStringList({"000001.SZ"}));
        QCOMPARE(found("万科 Ａ"), QStringList({"000002.SZ"}));
        QCOMPARE(found("apple inc"), QStringList({"AAPL.US"}));
        QCOMPARE(found("dji"), QStringList({".DJI.US"}));
        QCOMPARE(found(".DJI"), QStringList({".DJI.US"}));
        QCOMPARE(found("  "), QStringList());
        QCOMPARE(found("zzzz"), QStringList());
        QCOMPARE(catalog.search("7000", {}).first().name, QString("Seven Thousand"));

        // Neither a failed fetch nor a damaged file loses what is there.
        const QByteArray before = read(path);
        QVERIFY(!SecurityCatalog::writeCatalogFile(path, {}, 2000));
        QCOMPARE(read(path), before);
        QVERIFY(write(dir.filePath("damaged.tsv"), "<html>\n"));
        QVERIFY(!catalog.loadFromFile(dir.filePath("damaged.tsv")));
        QCOMPARE(found("茅台"), QStringList({"600519.SH"}));

        catalog.unload();
        QVERIFY(!catalog.isLoaded());
        QCOMPARE(catalog.updatedAt(), 1000);
        QVERIFY(catalog.search("700", {}).isEmpty());
    }

    void catalogSearchIsFast() {
        QTemporaryDir dir;
        const QString path = dir.filePath("securities.tsv");
        QVector<CatalogEntry> entries;
        for (int i = 0; i < 40000; ++i)
            entries.append({QString("%1.SZ").arg(i, 6, 10, QChar('0')), QString("模拟证券科技股份%1").arg(i)});
        QVERIFY(SecurityCatalog::writeCatalogFile(path, entries, 1000));
        SecurityCatalog catalog;
        QVERIFY(catalog.loadFromFile(path));
        // Many matches, one match at the very end, and none.
        const QList<std::pair<QString, int>> queries{{"科技", 25}, {"mnzq", 25}, {"039999", 1}, {"mnzqx", 0}};
        for (const auto &[query, count] : queries) {
            // The best of five, so a busy machine doesn't fail it.
            double best = std::numeric_limits<double>::max();
            for (int run = 0; run < 5; ++run) {
                QElapsedTimer timer;
                timer.start();
                const auto found = catalog.search(query, {"000001.SZ"});
                best = std::min(best, double(timer.nsecsElapsed()) / 1e6);
                QCOMPARE(found.size(), count);
            }
            qInfo("40000 securities, \"%s\": %.2f ms", qPrintable(query), best);
            QVERIFY2(best < 10, qPrintable(QString::number(best)));
        }
        catalog.unload();
        QVERIFY(!catalog.isLoaded());
    }

    void watchlistLeadsPastTheLimit() {
        QTemporaryDir dir;
        const QString path = dir.filePath("catalog.tsv");
        QVector<CatalogEntry> entries;
        for (int i = 0; i < 40; ++i)
            entries.append({QString("%1.SZ").arg(i, 6, 10, QChar('0')), QString("模拟科技%1").arg(i)});
        entries.append({"600999.SH", QString("末尾科技")});
        QVERIFY(SecurityCatalog::writeCatalogFile(path, entries, 1000));
        SecurityCatalog catalog;
        QVERIFY(catalog.loadFromFile(path));
        for (const char *query : {"科技", "kj"}) { // By name and by initials.
            const auto found = catalog.search(query, {"600999.SH"});
            QCOMPARE(found.size(), 25);
            QCOMPARE(found[0].symbol, QString("600999.SH"));
            QCOMPARE(found[1].symbol, QString("000000.SZ"));
            QCOMPARE(found[24].symbol, QString("000023.SZ"));
            QCOMPARE(catalog.search(query, {})[0].symbol, QString("000000.SZ"));
        }
    }

    void searchLoadsTheCatalogOnlyWhileOpen() {
        QTemporaryDir dir;
        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        backend.setDebounceInterval(10);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        QCOMPARE(source.catalogRequests, 0);
        const auto found = [&](const QString &query) {
            backend.querySymbolInput(query);
            QStringList symbols;
            for (const QVariant &candidate : backend.searchCandidates())
                symbols << candidate.toMap()["symbol"].toString();
            return symbols;
        };

        // The first time there is none yet. What was typed meanwhile is searched
        // for again when it comes.
        backend.openSearch();
        QVERIFY(!backend.isCatalogLoaded());
        QCOMPARE(found("长江"), QStringList());
        QVERIFY(backend.searchHint().contains("loading"));
        backend.openSearch();
        QCOMPARE(source.catalogRequests, 1);
        QTRY_VERIFY(backend.isCatalogLoaded());
        QCOMPARE(backend.searchCandidates().size(), 1);
        QCOMPARE(backend.searchCandidates()[0].toMap()["symbol"].toString(), QString("600900.SH"));
        QVERIFY(backend.searchHint().isEmpty());

        QCOMPARE(found("茅台"), QStringList{"600519.SH"});
        QVERIFY(backend.searchCandidates()[0].toMap()["listed"].toBool());
        QCOMPARE(found("payh"), QStringList{"000001.SZ"});
        QCOMPARE(found("txkg"), QStringList{"700.HK"});
        QCOMPARE(found("000001"), (QStringList{"000001.SH", "000001.SZ"}));
        QVERIFY(backend.searchHint().isEmpty());
        QCOMPARE(found("没有这个"), QStringList());
        QVERIFY(backend.searchHint().contains("No security"));
        QCOMPARE(found("920047"), QStringList());
        QVERIFY(backend.searchHint().contains("Beijing"));

        // What the catalog doesn't know about an index comes with the static info.
        found("上证");
        backend.addAndSelectSymbol("000001.SH");
        QCOMPARE(backend.selectedSymbol(), QString("000001.SH"));
        QTRY_VERIFY(backend.selectedIsIndex());
        QTRY_VERIFY(backend.selectedHasChange());

        backend.closeSearch();
        QVERIFY(!backend.isCatalogLoaded());
        QVERIFY(backend.searchCandidates().isEmpty());
        // Fresh, so opening again only reads it.
        backend.openSearch();
        QVERIFY(backend.isCatalogLoaded());
        QCOMPARE(source.catalogRequests, 1);
        backend.closeSearch();
    }

    void catalogRefreshNeverLosesTheOldOne() {
        QTemporaryDir dir;
        const QString path = dir.filePath("catalog.tsv");
        FakeQuoteSource source;
        source.setFailCatalog(true);
        Backend backend(&source, dir.path());
        backend.setDebounceInterval(10);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote());
        QSignalSpy ready(&source, &QuoteSource::securityCatalogReady);

        // Without any catalog an exact code still works.
        backend.openSearch();
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(!backend.isCatalogLoaded());
        backend.querySymbolInput("300750");
        QTRY_COMPARE(backend.searchCandidates().size(), 1);
        QVERIFY(backend.searchHint().isEmpty());
        backend.closeSearch();

        // An old one is used and refreshed, and stays when that fails.
        QVERIFY(SecurityCatalog::writeCatalogFile(path, {{"600900.SH", "长江电力"}}, 1000));
        const QByteArray old = read(path);
        backend.openSearch();
        QVERIFY(backend.isCatalogLoaded());
        QTRY_COMPARE(ready.size(), 2);
        QCOMPARE(read(path), old);
        backend.querySymbolInput("cjdl");
        QCOMPARE(backend.searchCandidates().size(), 1);
        // A code it lacks is looked up all the same.
        backend.querySymbolInput("300750");
        QTRY_COMPARE(backend.searchCandidates().size(), 1);

        // One that arrives after closing isn't loaded.
        backend.closeSearch();
        source.setFailCatalog(false);
        backend.openSearch();
        backend.closeSearch();
        QTRY_COMPARE(ready.size(), 3);
        QVERIFY(!backend.isCatalogLoaded());
        QVERIFY(read(path) != old);
    }

    void theCompanyLeadsWhatIsNamedAfterIt() {
        QTemporaryDir dir;
        QVERIFY(SecurityCatalog::writeCatalogFile(dir.filePath("catalog.tsv"),
                                                  {{"000847.SH", "腾讯济安"}, {"80700.HK", "腾讯控股-R"}, {"700.HK", "腾讯控股"},
                                                   {"AAPD.US", "苹果每日 1 倍做空 ETF"}, {"AAPL.US", "苹果"},
                                                   {"510300.SH", "沪深300ETF"}, {"000300.SH", "沪深300"}}, 1000));
        SecurityCatalog catalog;
        QVERIFY(catalog.loadFromFile(dir.filePath("catalog.tsv")));
        const auto first = [&](const QString &query) { return catalog.search(query, {}).value(0).symbol; };
        QCOMPARE(first("腾讯"), QString("700.HK"));
        QCOMPARE(first("txkg"), QString("700.HK"));
        QCOMPARE(first("苹果"), QString("AAPL.US"));
        QCOMPARE(first("沪深300"), QString("000300.SH"));
    }

    void exactCodeLeadsTheWatchlist() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("symbols.json"), "[\"688700.SH\"]"));
        QVERIFY(SecurityCatalog::writeCatalogFile(dir.filePath("catalog.tsv"),
                                                  {{"688700.SH", "东威科技"}, {"700.HK", "腾讯控股"}, {"A B-W.US", "Odd"}},
                                                  QDateTime::currentSecsSinceEpoch()));
        Backend backend(nullptr, dir.path());
        backend.openSearch();
        backend.querySymbolInput("700");
        QCOMPARE(backend.searchCandidates().size(), 2);
        QCOMPARE(backend.searchCandidates()[0].toMap()["symbol"].toString(), QString("700.HK"));
        // Offline too, and even a symbol that can't be typed.
        backend.querySymbolInput("odd");
        backend.addAndSelectSymbol("A B-W.US");
        QCOMPARE(backend.selectedSymbol(), QString("A B-W.US"));
    }

    void quoteStoreLifecycleAndNotifications() {
        QuoteStore store;
        QVERIFY(!store.ensure({}));
        QVERIFY(store.ensure("700.HK"));
        QVERIFY(!store.ensure("700.HK"));
        QVERIFY(store.ensure("AAPL.US"));
        QVERIFY(store.ensure("600519.SH"));
        QVERIFY(store.contains("700.HK"));
        QCOMPARE(store.symbols().size(), 3);

        // applyInfo updates name and isIndex; unknown symbols are ignored.
        QSignalSpy changed(&store, &QuoteStore::symbolChanged);
        store.applyInfo({"UNKNOWN.US", "Ghost", "NASD", "USD", "USMain", false});
        QCOMPARE(changed.size(), 0);
        store.applyInfo({"700.HK", "腾讯控股", "SEHK", "HKD", "HKEquity", false});
        QCOMPARE(store.value("700.HK", QuoteStore::NameRole).toString(), QString("腾讯控股"));
        QCOMPARE(store.value("700.HK", QuoteStore::IsIndexRole).toBool(), false);
        QCOMPARE(changed.size(), 1);

        // applySnapshot populates quote fields and preserves name when snapshot omits it.
        const qint64 day1 = QDateTime(QDate(2026, 12, 22), QTime(15, 0), QTimeZone("America/New_York")).toSecsSinceEpoch();
        const qint64 day2 = QDateTime(QDate(2026, 12, 23), QTime(10, 0), QTimeZone("America/New_York")).toSecsSinceEpoch();
        store.applyInfo({"AAPL.US", "苹果", "NASD", "USD", "USMain", false});
        QuoteSnapshot snap;
        snap.symbol = "AAPL.US";
        snap.lastPrice = 200.0;
        snap.prevClose = 190.0;
        snap.timestamp = day1;
        snap.hasValidQuote = true;
        store.applySnapshot(snap);
        QCOMPARE(store.value("AAPL.US", QuoteStore::NameRole).toString(), QString("苹果"));
        QCOMPARE(store.value("AAPL.US", QuoteStore::LastPriceRole).toDouble(), 200.0);
        QCOMPARE(store.value("AAPL.US", QuoteStore::HasChangeRole).toBool(), true);
        QCOMPARE(store.value("AAPL.US", QuoteStore::ChangeRole).toDouble(), 10.0);

        // Extended push sets session label; late extended push is ignored; regular push on new day clears prevClose.
        QuoteSnapshot ext;
        ext.symbol = "AAPL.US";
        ext.session = ext.extendedSession = TradeSession::PostMarket;
        ext.hasExtendedQuote = true;
        ext.extendedPrice = 204.0;
        ext.extendedTimestamp = day1 + 3600;
        store.applyPush(ext);
        QCOMPARE(store.value("AAPL.US", QuoteStore::HasExtendedRole).toBool(), true);
        QCOMPARE(store.value("AAPL.US", QuoteStore::SessionRole).toInt(), int(TradeSession::PostMarket));
        QCOMPARE(store.value("AAPL.US", QuoteStore::SessionLabelRole).toString(), QString("After hours"));
        QCOMPARE(store.value("AAPL.US", QuoteStore::ExtendedPriceRole).toDouble(), 204.0);

        // Older same-day snapshot only fills prevClose without clobbering newer extended quote.
        QuoteSnapshot olderSnap = snap;
        olderSnap.timestamp = day1 - 60;
        olderSnap.prevClose = 195.0;
        store.applySnapshot(olderSnap);
        QCOMPARE(store.value("AAPL.US", QuoteStore::PrevCloseRole).toDouble(), 195.0);
        QCOMPARE(store.value("AAPL.US", QuoteStore::HasExtendedRole).toBool(), true);

        // New-day regular push clears prevClose and extended quote; stale extended push stays ignored.
        QuoteSnapshot regPush;
        regPush.symbol = "AAPL.US";
        regPush.session = TradeSession::Regular;
        regPush.lastPrice = 205.0;
        regPush.timestamp = day2;
        store.applyPush(regPush);
        QCOMPARE(store.value("AAPL.US", QuoteStore::PrevCloseRole).toDouble(), 0.0);
        QCOMPARE(store.value("AAPL.US", QuoteStore::HasChangeRole).toBool(), false);
        QCOMPARE(store.value("AAPL.US", QuoteStore::HasExtendedRole).toBool(), false);
        QuoteSnapshot staleExt = ext;
        staleExt.extendedTimestamp = day2;
        store.applyPush(staleExt);
        QCOMPARE(store.value("AAPL.US", QuoteStore::HasExtendedRole).toBool(), false);

        // retranslate() refreshes SessionLabelRole immediately when unpaused and batches when paused.
        changed.clear();
        store.retranslate();
        QCOMPARE(changed.size(), 3);
        for (const QList<QVariant> &sig : std::as_const(changed))
            QCOMPARE(sig[1].value<QList<int>>(), QList<int>{QuoteStore::SessionLabelRole});

        // remove & prune clean entries and dirty roles.
        store.setNotificationsPaused(true);
        store.setSubscribed({"700.HK", "AAPL.US", "600519.SH"}, true);
        store.retranslate();
        QVERIFY(store.remove("600519.SH"));
        QVERIFY(!store.remove("600519.SH"));
        store.prune({"700.HK", "AAPL.US"});
        QVERIFY(!store.contains("600519.SH"));
        changed.clear();
        store.setNotificationsPaused(false);
        QCOMPARE(changed.size(), 2);

        // Reentrant remove of a pending symbol and reentrant pause during resume.
        QVERIFY(store.ensure("600519.SH"));
        store.setSubscribed({"600519.SH"}, true);
        store.setNotificationsPaused(true);
        store.setSubscribed({"700.HK", "AAPL.US", "600519.SH"}, false);
        QStringList seen;
        QString removedPeer;
        QMetaObject::Connection conn = connect(&store, &QuoteStore::symbolChanged, this, [&](const QString &sym) {
            seen << sym;
            if (seen.size() == 1) {
                for (const QString &candidate : QStringList{"700.HK", "AAPL.US", "600519.SH"}) {
                    if (candidate != sym) {
                        removedPeer = candidate;
                        store.remove(candidate);
                        break;
                    }
                }
                store.setNotificationsPaused(true);
            }
        });
        store.setNotificationsPaused(false);
        QCOMPARE(seen.size(), 1);
        store.setNotificationsPaused(false);
        disconnect(conn);
        QCOMPARE(seen.size(), 2);
        QVERIFY(!seen.contains(removedPeer));
    }

    void watchlistStoreAndModelGroups() {
        // v1 array loads transparently without rewriting disk.
        {
            QTemporaryDir dir;
            const QByteArray v1 = "[\"700.HK\", \"AAPL.US\", \"700.HK\"]";
            QVERIFY(write(dir.filePath("symbols.json"), v1));
            WatchlistStore store;
            store.load(dir.path());
            QCOMPARE(store.groupCount(), 1);
            QCOMPARE(store.activeGroupId(), QString("default"));
            QCOMPARE(store.activeSymbols(), (QStringList{"700.HK", "AAPL.US"}));
            QVERIFY(store.storageError().isEmpty());
            QCOMPARE(read(dir.filePath("symbols.json")), v1);
        }

        // Broken symbols.json is set aside and defaults are loaded.
        {
            QTemporaryDir dir;
            QVERIFY(write(dir.filePath("symbols.json"), "{\"version\":2,\"groups\":[]}"));
            WatchlistStore store;
            store.load(dir.path());
            QVERIFY(!store.storageError().isEmpty());
            QCOMPARE(store.activeSymbols(), (QStringList{"700.HK", "AAPL.US", "600519.SH"}));
            QCOMPARE(QDir(dir.path()).entryList({"symbols.json.broken-*"}).size(), 1);
        }

        // Over-500 unique symbols across groups truncates and disables saving; shared symbols don't double-count.
        {
            QTemporaryDir dir;
            QJsonArray g1, g2;
            for (int i = 0; i < 300; ++i)
                g1 << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
            for (int i = 0; i < 50; ++i) // Shared with g1: must not count twice.
                g2 << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
            for (int i = 300; i < 502; ++i)
                g2 << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
            const QByteArray raw = QJsonDocument(QJsonObject{
                {"version", 2},
                {"activeGroupId", "g2"},
                {"groups", QJsonArray{
                    QJsonObject{{"id", "g1"}, {"name", "One"}, {"symbols", g1}},
                    QJsonObject{{"id", "g2"}, {"name", "Two"}, {"symbols", g2}},
                }},
            }).toJson();
            QVERIFY(write(dir.filePath("symbols.json"), raw));
            WatchlistStore store;
            store.load(dir.path());
            QCOMPARE(store.uniqueSymbolCount(), kMaxWatchlistSize);
            QCOMPARE(store.symbolsInGroup("g1").size(), 300);
            QCOMPARE(store.symbolsInGroup("g2").size(), 250); // 50 shared + 200 unique = 500 total unique.
            QVERIFY(store.storageError().contains("500"));
            QVERIFY(!store.save());
            QCOMPARE(read(dir.filePath("symbols.json")), raw);
        }

        // Shared symbol can be added to a second group even when at 500/500 unique quota.
        {
            WatchlistStore store;
            QStringList batch;
            for (int i = 0; i < kMaxWatchlistSize; ++i)
                batch << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
            QCOMPARE(store.addSymbols(batch), kMaxWatchlistSize);
            QCOMPARE(store.uniqueSymbolCount(), kMaxWatchlistSize);
            QCOMPARE(store.remainingCapacity(), 0);
            const QString second = store.createGroup("Second", false);
            QVERIFY(!store.addSymbol("700.HK", second));
            QVERIFY(store.addSymbol("600000.SH", second));
            QCOMPARE(store.uniqueSymbolCount(), kMaxWatchlistSize);
            QCOMPARE(store.groupsForSymbol("600000.SH"), (QStringList{"default", second}));
        }

        // Full group CRUD, symbol ops, persistence, and WatchlistModel (active vs pinned).
        QTemporaryDir dir;
        QString gTech, gHk;
        {
            WatchlistStore store;
            QuoteStore quotes;
            store.load(dir.path());
            for (const QString &sym : store.allSymbols())
                quotes.ensure(sym);

            WatchlistModel activeModel(&store, &quotes);
            WatchlistModel pinnedModel(&store, &quotes);

            // Cannot delete the sole remaining group.
            QVERIFY(!store.deleteGroup("default"));
            QVERIFY(store.createGroup("   ").isEmpty());

            gTech = store.createGroup("Tech", true);
            QVERIFY(!gTech.isEmpty());
            QCOMPARE(store.activeGroupId(), gTech);
            QCOMPARE(activeModel.rowCount(), 0);

            gHk = store.createGroup("HK", false);
            QCOMPARE(store.groupCount(), 3);
            QCOMPARE(store.activeGroupId(), gTech);

            // Pin second model to gTech; switching active group leaves pinnedModel untouched.
            pinnedModel.setGroupId(gTech);
            QCOMPARE(store.addSymbols({"AAPL.US", "NVDA.US", "700.HK", "300750.SZ"}, gTech), 4);
            QCOMPARE(activeModel.symbols(), (QStringList{"AAPL.US", "NVDA.US", "700.HK", "300750.SZ"}));
            QCOMPARE(pinnedModel.symbols(), activeModel.symbols());

            // Move to top, up, down, arbitrary drop, and all at once.
            QVERIFY(store.moveSymbol("300750.SZ", 0, gTech));
            QCOMPARE(pinnedModel.symbols(), (QStringList{"300750.SZ", "AAPL.US", "NVDA.US", "700.HK"}));
            QVERIFY(store.moveSymbol("NVDA.US", 1, gTech));
            QCOMPARE(pinnedModel.symbols(), (QStringList{"300750.SZ", "NVDA.US", "AAPL.US", "700.HK"}));
            QVERIFY(store.moveSymbol("NVDA.US", 2, gTech));
            QCOMPARE(pinnedModel.symbols(), (QStringList{"300750.SZ", "AAPL.US", "NVDA.US", "700.HK"}));
            QVERIFY(!store.setGroupSymbols({{gTech, {"AAPL.US", "AAPL.US"}}}));
            QVERIFY(!store.setGroupSymbols({{gTech, {"AAPL.US"}}, {"gone", {}}}));
            QCOMPARE(pinnedModel.rowCount(), 4);
            QVERIFY(store.setGroupSymbols({{gTech, {"700.HK", "NVDA.US", "AAPL.US", "300750.SZ"}}}));
            QCOMPARE(pinnedModel.symbols(), (QStringList{"700.HK", "NVDA.US", "AAPL.US", "300750.SZ"}));

            // setSymbolGroups assigns across multiple groups and removes from omitted ones.
            QVERIFY(store.setSymbolGroups("NVDA.US", {gTech, gHk}));
            QCOMPARE(store.groupsForSymbol("NVDA.US"), (QStringList{gTech, gHk}));
            QVERIFY(store.removeSymbol("NVDA.US", gTech));
            QVERIFY(store.contains("NVDA.US")); // Still in gHk.

            // Rename, moveGroup, selectGroupOffset, active vs pinned model.
            QVERIFY(!store.renameGroup(gHk, ""));
            QVERIFY(store.renameGroup(gHk, "Hong Kong"));
            QVERIFY(store.moveGroup(gHk, 0));
            QCOMPARE(store.groups()[0].toMap()["id"].toString(), gHk);
            QVERIFY(store.selectGroupOffset(-1));
            QCOMPARE(store.activeGroupId(), QString("default"));
            QCOMPARE(activeModel.symbols(), (QStringList{"700.HK", "AAPL.US", "600519.SH"}));
            QCOMPARE(pinnedModel.symbols(), (QStringList{"700.HK", "AAPL.US", "300750.SZ"}));
            QVERIFY(store.selectGroupOffset(-1));
            QCOMPARE(store.activeGroupId(), gHk);
            QVERIFY(!store.selectGroupOffset(-1)); // Already at start.
            QCOMPARE(activeModel.symbols(), QStringList{"NVDA.US"});

            // Delete active group switches to adjacent group; deleting pinned group clears pinnedModel.
            QVERIFY(store.setActiveGroup(gTech));
            QVERIFY(store.deleteGroup(gTech));
            QCOMPARE(store.activeGroupId(), QString("default"));
            QCOMPARE(pinnedModel.rowCount(), 0);
            QCOMPARE(store.groupCount(), 2);
            QVERIFY(!store.contains("300750.SZ"));
            QVERIFY(store.contains("NVDA.US"));
        }

        // Restart restores v2 groups, names, activeGroupId, and symbol order.
        WatchlistStore restored;
        restored.load(dir.path());
        QCOMPARE(restored.groupCount(), 2);
        QCOMPARE(restored.activeGroupId(), QString("default"));
        QCOMPARE(restored.groups()[0].toMap()["id"].toString(), gHk);
        QCOMPARE(restored.groups()[0].toMap()["name"].toString(), QString("Hong Kong"));
        QCOMPARE(restored.symbolsInGroup(gHk), QStringList{"NVDA.US"});
        QCOMPARE(restored.activeSymbols(), (QStringList{"700.HK", "AAPL.US", "600519.SH"}));
    }

    void temporarySymbolLifecycleAndDrawings() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setChartPeriod(int(ChartPeriod::Day));
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed());

        // Open a non-watchlisted symbol: receives info, snapshot, push, candles, intraday, without entering watchlist.
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QVERIFY(!backend.watchlists()->contains("300750.SZ"));
        QVERIFY(!backend.selectedInActiveGroup());
        QVERIFY(!backend.selectedInWatchlist());
        QVERIFY(backend.isTracked("300750.SZ"));
        QCOMPARE(backend.selectedName(), QString("宁德时代"));
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed());
        QCOMPARE(backend.selectedPrice(), 378.5);
        QTRY_COMPARE(backend.currentCandles().size(), 120);

        // Live push updates the temporary symbol's quote.
        QuoteSnapshot push = source.snapshot("300750.SZ");
        push.lastPrice = 381.25;
        ++push.timestamp;
        source.emitPush(push);
        QCOMPARE(backend.selectedPrice(), 381.25);

        // Intraday loads for the temporary symbol as well.
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        QTRY_COMPARE(backend.currentIntraday().size(), 180);

        // Drawings on a temporary symbol survive after leaving it.
        backend.setChartPeriod(int(ChartPeriod::Day));
        backend.addHorizontalLine(380.0);
        QCOMPARE(backend.currentDrawings().size(), 1);

        // Switching to another temporary symbol unsubscribes and cleans up the old one.
        backend.openSymbolInput("NVDA");
        QTRY_COMPARE(backend.selectedSymbol(), QString("NVDA.US"));
        QVERIFY(!backend.watchlists()->contains("NVDA.US"));
        QVERIFY(!source.subscribed.contains("300750.SZ"));
        QVERIFY(!backend.isTracked("300750.SZ"));
        QTRY_VERIFY(backend.selectedSubscribed());

        // Switching back to a watchlisted symbol cleans up NVDA.US too.
        backend.selectSymbol("700.HK");
        QVERIFY(!source.subscribed.contains("NVDA.US"));
        QVERIFY(!backend.isTracked("NVDA.US"));

        // Re-opening 300750.SZ fetches fresh candles/intraday (caches were purged), while drawings stayed.
        source.candleRequests.clear();
        source.intradayRequests.clear();
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(source.candleRequests.contains("candles:300750.SZ:4:0:1000"));
        QCOMPARE(backend.currentDrawings().size(), 1);
        QCOMPARE(backend.currentDrawings()[0].toMap()["price1"].toDouble(), 380.0);
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        QTRY_VERIFY(source.intradayRequests.contains("300750.SZ"));
        QTRY_COMPARE(backend.currentIntraday().size(), 180);
    }

    void nonActiveGroupSymbolsStayLiveAndCounted() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);

        const QString second = backend.watchlists()->createGroup("Other", false);
        QVERIFY(backend.watchlists()->addSymbol("300750.SZ", second));
        QCOMPARE(backend.watchlists()->activeGroupId(), QString("default"));
        QCOMPARE(backend.watchlist()->indexOf("300750.SZ"), -1);
        QVERIFY(backend.watchlists()->contains("300750.SZ"));
        QCOMPARE(backend.watchlists()->uniqueSymbolCount(), 4);

        backend.start();
        QTRY_VERIFY(source.subscribed.contains("300750.SZ"));
        QTRY_VERIFY(backend.security("300750.SZ", WatchlistModel::HasValidQuoteRole).toBool());

        // Live pushes update a symbol that only belongs to a non-active group.
        QuoteSnapshot push = source.snapshot("300750.SZ");
        push.lastPrice = 399.0;
        ++push.timestamp;
        source.emitPush(push);
        QCOMPARE(backend.security("300750.SZ", WatchlistModel::LastPriceRole).toDouble(), 399.0);

        // Candle and intraday replies for it are not dropped.
        const auto group = backend.createGroup();
        group->select("300750.SZ");
        const auto day = backend.createChart(group.get(), ChartPeriod::Day);
        const auto intra = backend.createChart(group.get(), ChartPeriod::Intraday);
        QTRY_COMPARE(day->candles().size(), 120);
        QTRY_COMPARE(intra->intraday().size(), 180);

        // Search marks it as listed == true && inActiveGroup == false.
        backend.querySymbolInput("300750");
        QTRY_VERIFY(!backend.searchCandidates().isEmpty());
        const QVariantMap cand = backend.searchCandidates()[0].toMap();
        QCOMPARE(cand["symbol"].toString(), QString("300750.SZ"));
        QCOMPARE(cand["listed"].toBool(), true);
        QCOMPARE(cand["inActiveGroup"].toBool(), false);

        // 500 quota counts unique symbols across all groups.
        QStringList filler;
        for (int i = 0; i < kMaxWatchlistSize - 4; ++i)
            filler << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QCOMPARE(backend.watchlists()->addSymbols(filler, second), kMaxWatchlistSize - 4);
        QCOMPARE(backend.watchlists()->uniqueSymbolCount(), kMaxWatchlistSize);
        QVERIFY(!backend.watchlists()->addSymbol("NVDA.US"));
    }

    void temporarySymbolBeyondSubscriptionLimit() {
        QTemporaryDir dir;
        QJsonArray symbols;
        for (int i = 0; i < kMaxWatchlistSize; ++i)
            symbols << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QVERIFY(write(dir.filePath("symbols.json"), QJsonDocument(QJsonObject{
            {"version", 2},
            {"activeGroupId", "default"},
            {"groups", QJsonArray{QJsonObject{{"id", "default"}, {"name", ""}, {"symbols", symbols}}}},
        }).toJson()));

        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        backend.setDebounceInterval(10);
        backend.setRetryDelays({20});
        backend.setChartPeriod(int(ChartPeriod::Day));
        backend.start();
        QTRY_COMPARE(source.subscribed.size(), kMaxWatchlistSize);
        QVERIFY(backend.errorMessage().isEmpty());

        // Open a 501st temporary symbol: the 500 watchlist symbols keep priority, no retry error loop,
        // and the 501st still fetches snapshot, candles, and intraday.
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QVERIFY(!backend.watchlists()->contains("300750.SZ"));
        QTRY_VERIFY(backend.selectedHasQuote());
        QCOMPARE(backend.selectedName(), QString("宁德时代"));
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        backend.setChartPeriod(int(ChartPeriod::Intraday));
        QTRY_COMPARE(backend.currentIntraday().size(), 180);

        QTest::qWait(80);
        QCOMPARE(source.subscribed.size(), kMaxWatchlistSize);
        QVERIFY(!source.subscribed.contains("300750.SZ"));
        QVERIFY(!backend.selectedSubscribed());
        QVERIFY(backend.errorMessage().isEmpty());

        // Removing one watchlist symbol frees a subscription slot for the viewed temporary symbol.
        backend.removeSymbol("600000.SH");
        QTRY_VERIFY(backend.selectedSubscribed());
        QCOMPARE(source.subscribed.size(), kMaxWatchlistSize);
        QVERIFY(source.subscribed.contains("300750.SZ"));
        QVERIFY(backend.errorMessage().isEmpty());
    }

    void removalNavigationAndStarSemantics() {
        Backend backend; // 700.HK, AAPL.US, 600519.SH.
        const auto other = backend.createGroup();
        other->select("AAPL.US");

        // Star toggle removes from active group without moving the chart.
        backend.selectSymbol("AAPL.US");
        QVERIFY(backend.selectedInActiveGroup());
        backend.toggleSelectedInActiveGroup();
        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));
        QVERIFY(!backend.selectedInActiveGroup());
        QVERIFY(!backend.selectedInWatchlist());
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"700.HK", "600519.SH"}));

        // When selected is outside the active group: move/remove are no-ops, Next -> 0, Previous -> last.
        backend.moveSelected(-1);
        backend.moveSelected(1);
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"700.HK", "600519.SH"}));
        backend.removeSelectedFromActiveGroup();
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"700.HK", "600519.SH"}));
        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));

        backend.selectNext();
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));

        backend.selectSymbol("AAPL.US"); // Still tracked via `other`.
        backend.selectPrevious();
        QCOMPARE(backend.selectedSymbol(), QString("600519.SH"));

        // Star toggle re-adds a viewed symbol into the active group.
        backend.selectSymbol("AAPL.US");
        backend.toggleSelectedInActiveGroup();
        QVERIFY(backend.selectedInActiveGroup());
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"700.HK", "600519.SH", "AAPL.US"}));

        // removeSelectedFromActiveGroup moves only defaultGroup; emptying stays on last symbol.
        backend.removeSelectedFromActiveGroup();
        QCOMPARE(backend.selectedSymbol(), QString("600519.SH"));
        QCOMPARE(other->symbol(), QString("AAPL.US"));
        backend.removeSelectedFromActiveGroup();
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));
        backend.removeSelectedFromActiveGroup();
        QCOMPARE(backend.watchlist()->rowCount(), 0);
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));
        QVERIFY(!backend.selectedInActiveGroup());
        QCOMPARE(other->symbol(), QString("AAPL.US"));
    }

    void sortActiveGroupAndUndo() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.watchlists()->addSymbol("NVDA.US");
        backend.watchlists()->addSymbol("9998.HK"); // No quote -> HasChangeRole is false.
        backend.start();
        QTRY_VERIFY(backend.security("NVDA.US", WatchlistModel::HasChangeRole).toBool()
                    && backend.security("700.HK", WatchlistModel::HasChangeRole).toBool()
                    && backend.security("AAPL.US", WatchlistModel::HasChangeRole).toBool()
                    && backend.security("600519.SH", WatchlistModel::HasChangeRole).toBool());
        QVERIFY(!backend.security("9998.HK", WatchlistModel::HasChangeRole).toBool());

        const QStringList original = backend.watchlist()->symbols();
        QCOMPARE(original, (QStringList{"700.HK", "AAPL.US", "600519.SH", "NVDA.US", "9998.HK"}));
        QVERIFY(!backend.canUndoGroupEdit());

        // Sort by symbol ascending & undo.
        backend.sortActiveGroup("symbol", true);
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"600519.SH", "700.HK", "9998.HK", "AAPL.US", "NVDA.US"}));
        QVERIFY(backend.canUndoGroupEdit());
        backend.undoGroupEdit();
        QCOMPARE(backend.watchlist()->symbols(), original);
        QVERIFY(!backend.canUndoGroupEdit());

        // Sort by symbol descending.
        backend.sortActiveGroup("symbol", false);
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"NVDA.US", "AAPL.US", "9998.HK", "700.HK", "600519.SH"}));

        // Sort by changePercent descending & ascending: no-change symbol always stays last.
        // Changes: NVDA +3.01%, 700 +1.41%, AAPL +1.05%, 600519 -0.12%, 9998 (no quote).
        backend.sortActiveGroup("changePercent", false);
        const QStringList desc = {"NVDA.US", "700.HK", "AAPL.US", "600519.SH", "9998.HK"};
        QCOMPARE(backend.watchlist()->symbols(), desc);
        backend.sortActiveGroup("changePercent", true);
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"600519.SH", "AAPL.US", "700.HK", "NVDA.US", "9998.HK"}));
        QVERIFY(backend.canUndoGroupEdit());
        backend.undoGroupEdit();
        QCOMPARE(backend.watchlist()->symbols(), desc);
        QVERIFY(!backend.canUndoGroupEdit());

        // Manual move, add, and remove each invalidate canUndoGroupEdit.
        backend.sortActiveGroup("symbol", true);
        QVERIFY(backend.canUndoGroupEdit());
        backend.watchlists()->moveSymbol("700.HK", 0);
        QVERIFY(!backend.canUndoGroupEdit());

        backend.sortActiveGroup("symbol", true);
        QVERIFY(backend.canUndoGroupEdit());
        backend.watchlists()->addSymbol("300750.SZ");
        QVERIFY(!backend.canUndoGroupEdit());

        backend.sortActiveGroup("symbol", false);
        QVERIFY(backend.canUndoGroupEdit());
        backend.watchlists()->removeSymbol("300750.SZ");
        QVERIFY(!backend.canUndoGroupEdit());
    }

    void symbolResolverExternalAndImportParsing() {
        // External broker/Yahoo/TradingView prefixes & suffixes.
        QCOMPARE(SymbolResolver::resolve("SH600519").symbols, QStringList{"600519.SH"});
        QCOMPARE(SymbolResolver::resolve("SH.600519").symbols, QStringList{"600519.SH"});
        QCOMPARE(SymbolResolver::resolve("SZ300750").symbols, QStringList{"300750.SZ"});
        QCOMPARE(SymbolResolver::resolve("HK00700").symbols, QStringList{"700.HK"});
        QCOMPARE(SymbolResolver::resolve("US.AAPL").symbols, QStringList{"AAPL.US"});
        QCOMPARE(SymbolResolver::resolve("NASDAQ:AAPL").symbols, QStringList{"AAPL.US"});
        QCOMPARE(SymbolResolver::resolve("NYSE:BRK.B").symbols, QStringList{"BRK.B.US"});
        QCOMPARE(SymbolResolver::resolve("600519.SS").symbols, QStringList{"600519.SH"});
        const auto bj = SymbolResolver::resolve("BJ832566");
        QVERIFY(bj.beijing && bj.symbols.isEmpty());
        // Plain US tickers SH and HK are not misread as exchange prefixes.
        QCOMPARE(SymbolResolver::resolve("SH").symbols, QStringList{"SH.US"});
        QCOMPARE(SymbolResolver::resolve("HK").symbols, QStringList{"HK.US"});

        const auto flattened = [](const SymbolResolver::ImportParseResult &parsed) {
            QStringList out;
            for (const auto &c : parsed.candidates)
                out << c.symbols.join('|');
            return out;
        };

        // Plain code list with mixed separators, wrappers, duplicates, and unsupported BJ.
        const auto plain = SymbolResolver::parseImportText("SH600519, (00700)、NASDAQ:AAPL\nBJ832566\n600519.SH; 000001");
        QCOMPARE(flattened(plain), (QStringList{"600519.SH", "700.HK", "AAPL.US", "000001.SH|000001.SZ"}));
        QCOMPARE(plain.unsupported, QStringList{"BJ832566"});

        // JSON v1 array, v2 object, and object array.
        const auto v1 = SymbolResolver::parseImportText("[\"700.HK\", \"SH600519\", \"BJ832566\"]");
        QCOMPARE(flattened(v1), (QStringList{"700.HK", "600519.SH"}));
        QCOMPARE(v1.unsupported, QStringList{"BJ832566"});

        const auto v2 = SymbolResolver::parseImportText(
            "{\"version\":2,\"groups\":[{\"id\":\"g1\",\"symbols\":[\"AAPL.US\"]},{\"id\":\"g2\",\"symbols\":[\"SZ300750\",\"AAPL.US\"]}]}");
        QCOMPARE(flattened(v2), (QStringList{"AAPL.US", "300750.SZ"}));

        const auto objArr = SymbolResolver::parseImportText(
            "[{\"code\":\"sh600519\"},{\"symbol\":\"NVDA.US\"},{\"ticker\":\"HK00700\"}]");
        QCOMPARE(flattened(objArr), (QStringList{"600519.SH", "NVDA.US", "700.HK"}));

        // Table paste ignores headers, prices (1700 / 612.50), volumes (600000 / 14820300), Chinese names, percentages.
        const auto table = SymbolResolver::parseImportText(
            "Code\tName\tPrice\tVolume\tChange\n"
            "600519\t贵州茅台\t1700\t600000\t+1.50%\n"
            "腾讯控股\t00700\t612.50\t14820300\t-0.12%\n");
        QCOMPARE(flattened(table), (QStringList{"600519.SH", "700.HK"}));
        QVERIFY(table.unsupported.isEmpty());
        QVERIFY(table.skippedTokens > 0);
    }

    void batchImportOnlineVerification() {
        FakeQuoteSource source;
        Backend backend(&source);

        // Offline: refuses immediately with a hint.
        backend.previewImportText("300750, NVDA");
        QVERIFY(!backend.importLoading());
        QVERIFY(backend.importPreview().isEmpty());
        QCOMPARE(backend.importReadyCount(), 0);
        QVERIFY(backend.importSummary().contains("Connect"));

        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed());

        // Online: verifies via fetchStaticInfo; marks duplicate/notFound/unsupported/ambiguous accurately.
        backend.previewImportText("700.HK, 300750, ZZZZ, 000001, NVDA, BJ832566");
        QVERIFY(backend.importLoading());
        QTRY_VERIFY(!backend.importLoading());
        const QVariantList rows = backend.importPreview();
        QCOMPARE(rows.size(), 6);
        QCOMPARE(rows[0].toMap()["status"].toString(), QString("duplicate"));
        QCOMPARE(rows[1].toMap()["symbol"].toString(), QString("300750.SZ"));
        QCOMPARE(rows[1].toMap()["status"].toString(), QString("ready"));
        QCOMPARE(rows[2].toMap()["status"].toString(), QString("notFound"));
        QCOMPARE(rows[3].toMap()["symbol"].toString(), QString("000001.SZ"));
        QCOMPARE(rows[3].toMap()["status"].toString(), QString("ready"));
        QCOMPARE(rows[3].toMap()["ambiguous"].toBool(), true);
        QCOMPARE(rows[3].toMap()["alternatives"].toList().size(), 2);
        QCOMPARE(rows[4].toMap()["symbol"].toString(), QString("NVDA.US"));
        QCOMPARE(rows[4].toMap()["status"].toString(), QString("ready"));
        QCOMPARE(rows[5].toMap()["status"].toString(), QString("unsupported"));
        QCOMPARE(backend.importReadyCount(), 3);

        // Switch ambiguous 000001 from .SZ to .SH.
        backend.chooseImportAlternative(3, "000001.SH");
        QCOMPARE(backend.importPreview()[3].toMap()["symbol"].toString(), QString("000001.SH"));
        QCOMPARE(backend.importPreview()[3].toMap()["isIndex"].toBool(), true);

        // Commit into active group: bad codes never enter watchlist or subscriptions.
        QCOMPARE(backend.commitImport(), 3);
        QVERIFY(backend.watchlist()->indexOf("300750.SZ") >= 0);
        QVERIFY(backend.watchlist()->indexOf("000001.SH") >= 0);
        QVERIFY(backend.watchlist()->indexOf("NVDA.US") >= 0);
        QVERIFY(!backend.watchlists()->contains("ZZZZ.US"));
        QTRY_VERIFY(source.subscribed.contains("300750.SZ") && source.subscribed.contains("000001.SH") && source.subscribed.contains("NVDA.US"));
        QVERIFY(!source.subscribed.contains("ZZZZ.US"));
        QVERIFY(backend.importPreview().isEmpty());

        // Commit into a newly created group (existing symbols from other groups are ready, not duplicate).
        backend.previewImportText("700.HK, 9988.HK, 600900.SH", {}, true);
        QTRY_VERIFY(!backend.importLoading());
        QCOMPARE(backend.importReadyCount(), 3);
        QCOMPARE(backend.commitImport({}, "Fresh"), 3);
        QCOMPARE(backend.watchlists()->activeGroupName(), QString("Fresh"));
        QCOMPARE(backend.watchlist()->symbols(), (QStringList{"700.HK", "9988.HK", "600900.SH"}));

        // Over-limit marking: existing unique symbol doesn't consume remaining quota, excess marks overLimit.
        QTemporaryDir dir;
        QJsonArray nearlyFull;
        for (int i = 0; i < kMaxWatchlistSize - 1; ++i)
            nearlyFull << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QVERIFY(write(dir.filePath("symbols.json"), QJsonDocument(QJsonObject{
            {"version", 2},
            {"activeGroupId", "g1"},
            {"groups", QJsonArray{
                QJsonObject{{"id", "g1"}, {"name", "Full"}, {"symbols", nearlyFull}},
                QJsonObject{{"id", "g2"}, {"name", "Target"}, {"symbols", QJsonArray{}}},
            }},
        }).toJson()));
        FakeQuoteSource limitSource;
        Backend limited(&limitSource, dir.path());
        limited.start();
        QTRY_COMPARE(limited.connectionState(), int(ConnectionState::Connected));
        // 600519.SH is already among 600000..600498? No, 519 >= 499! Use 600900 vs existing: put 700.HK in g1?
        // Easier: add 700.HK is NOT in nearlyFull, replace 600000.SH with 600519.SH so FakeQuoteSource recognizes it!
        limited.watchlists()->removeSymbol("600000.SH", "g1");
        QVERIFY(limited.watchlists()->addSymbol("600519.SH", "g1"));
        QCOMPARE(limited.watchlists()->uniqueSymbolCount(), kMaxWatchlistSize - 1);

        limited.previewImportText("600519.SH, 700.HK, AAPL.US", "g2", false);
        QTRY_VERIFY(!limited.importLoading());
        const QVariantList limitRows = limited.importPreview();
        QCOMPARE(limitRows.size(), 3);
        QCOMPARE(limitRows[0].toMap()["status"].toString(), QString("ready"));     // Already in store -> free.
        QCOMPARE(limitRows[1].toMap()["status"].toString(), QString("ready"));     // Takes 500th slot.
        QCOMPARE(limitRows[2].toMap()["status"].toString(), QString("overLimit")); // 501st -> blocked.
        QCOMPARE(limited.importReadyCount(), 2);
        QCOMPARE(limited.commitImport("g2"), 2);
        QCOMPARE(limited.watchlists()->uniqueSymbolCount(), kMaxWatchlistSize);
        QCOMPARE(limited.watchlists()->symbolsInGroup("g2"), (QStringList{"600519.SH", "700.HK"}));
    }

    void windowWatchlistGroupsSearchAndImport() {
        Shown shown;
        QVERIFY(shown.show());
        Backend &backend = shown.backend;
        QQuickWindow *window = shown.window;
        const auto clickItem = [&](QQuickItem *target) {
            QVERIFY(target);
            QTest::qWait(50);
            const QPoint pt = target->mapToScene(QPointF(target->width() / 2, target->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, {}, pt, QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        };
        const auto closed = [&](QObject *popup) {
            return QTest::qWaitFor([&] { return !popup->property("visible").toBool() && !window->property("busy").toBool(); });
        };

        // 1) Search: plain Return views without adding; inline star toggles in place; Ctrl+Return adds & opens.
        QObject *search = shown.popup("search");
        auto *searchField = window->findChild<QQuickItem *>("searchField");
        const QStringList initialList = backend.watchlist()->symbols();

        shown.key(Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        QVERIFY(window->property("busy").toBool());
        searchField->setProperty("text", "300750");
        QTRY_COMPARE(backend.searchCandidates().size(), 1);
        shown.key(Qt::Key_Return);
        QCOMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QCOMPARE(backend.watchlist()->symbols(), initialList);
        QVERIFY(!backend.watchlists()->contains("300750.SZ"));
        QVERIFY(closed(search));

        shown.key(Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        searchField->setProperty("text", "300750");
        QTRY_COMPARE(backend.searchCandidates().size(), 1);
        auto *searchContent = search->property("contentItem").value<QQuickItem *>();
        QQuickItem *searchStar = nullptr;
        QTRY_VERIFY((searchStar = item(searchContent, "searchStar-0")) != nullptr);
        clickItem(searchStar);
        QVERIFY(backend.watchlists()->containsInGroup("300750.SZ"));
        QVERIFY(search->property("visible").toBool()); // Stays open on inline star click.
        clickItem(searchStar);
        QVERIFY(!backend.watchlists()->containsInGroup("300750.SZ"));
        QVERIFY(search->property("visible").toBool());
        shown.key(Qt::Key_Escape);
        QVERIFY(closed(search));

        shown.key(Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        searchField->setProperty("text", "NVDA");
        QTRY_COMPARE(backend.searchCandidates().size(), 1);
        shown.key(Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(backend.selectedSymbol(), QString("NVDA.US"));
        QVERIFY(backend.selectedInActiveGroup());
        QVERIFY(closed(search));

        // 2) Titlebar star click, Alt+S, and Alt+Backspace.
        clickItem(shown.part("watchlistStar"));
        QVERIFY(!backend.selectedInActiveGroup());
        QCOMPARE(backend.selectedSymbol(), QString("NVDA.US"));
        shown.key(Qt::Key_S, Qt::AltModifier);
        QVERIFY(backend.selectedInActiveGroup());
        QCOMPARE(backend.selectedSymbol(), QString("NVDA.US"));
        shown.key(Qt::Key_Backspace, Qt::AltModifier);
        QVERIFY(!backend.watchlists()->contains("NVDA.US"));
        QCOMPARE(backend.selectedSymbol(), QString("600519.SH"));

        // 3) Group management popup: busy state, create, rename, reorder, delete (empty + non-empty confirm).
        QObject *groupPopup = shown.popup("watchlistGroups");
        QVERIFY(groupPopup);
        QMetaObject::invokeMethod(groupPopup, "open");
        QTRY_VERIFY(groupPopup->property("opened").toBool());
        QVERIFY(window->property("busy").toBool());
        auto *groupContent = groupPopup->property("contentItem").value<QQuickItem *>();

        auto *newGroupInput = item(groupContent, "newGroupInput");
        QVERIFY(newGroupInput);
        clickItem(newGroupInput);
        newGroupInput->setProperty("text", "Tech");
        shown.key(Qt::Key_Return);
        QCOMPARE(backend.watchlists()->groupCount(), 2);
        QCOMPARE(backend.watchlists()->activeGroupName(), QString("Tech"));

        clickItem(newGroupInput);
        newGroupInput->setProperty("text", "HK");
        clickItem(item(groupContent, "createGroupButton"));
        QCOMPARE(backend.watchlists()->groupCount(), 3);
        QCOMPARE(backend.watchlists()->activeGroupName(), QString("HK"));

        // Rename group 2 ("HK" -> "China").
        clickItem(item(groupContent, "renameGroupButton-2"));
        auto *row2 = item(groupContent, "groupRow-2");
        QVERIFY(row2);
        auto *renameInput = item(row2, "renameGroupInput");
        QTRY_VERIFY(renameInput && renameInput->isVisible() && renameInput->hasActiveFocus());
        renameInput->setProperty("text", "China");
        shown.key(Qt::Key_Return);
        QCOMPARE(backend.watchlists()->activeGroupName(), QString("China"));

        // Reorder group 2 up to index 1.
        clickItem(item(groupContent, "moveGroupUpButton-2"));
        QCOMPARE(backend.watchlists()->groups()[1].toMap()["name"].toString(), QString("China"));

        // Delete empty group at index 1 ("China") immediately.
        clickItem(item(groupContent, "deleteGroupButton-1"));
        QCOMPARE(backend.watchlists()->groupCount(), 2);

        // Delete non-empty group ("Tech" at index 1) requires confirmation.
        const QString techId = backend.watchlists()->groups()[1].toMap()["id"].toString();
        QVERIFY(backend.watchlists()->addSymbol("700.HK", techId));
        clickItem(item(groupContent, "deleteGroupButton-1"));
        auto *confirmDel = item(groupContent, "confirmDeleteGroupButton-1");
        QTRY_VERIFY(confirmDel && confirmDel->isVisible());
        clickItem(confirmDel);
        QCOMPARE(backend.watchlists()->groupCount(), 1);

        // Create "Extra" so we can test Alt+Left / Alt+Right and Import popup.
        clickItem(newGroupInput);
        newGroupInput->setProperty("text", "Extra");
        shown.key(Qt::Key_Return);
        QCOMPARE(backend.watchlists()->groupCount(), 2);
        shown.key(Qt::Key_Escape);
        QVERIFY(closed(groupPopup));

        // 4) Alt+Left / Alt+Right switches groups.
        QCOMPARE(backend.watchlists()->activeGroupName(), QString("Extra"));
        shown.key(Qt::Key_Left, Qt::AltModifier);
        QCOMPARE(backend.watchlists()->activeGroupId(), QString("default"));
        shown.key(Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(backend.watchlists()->activeGroupName(), QString("Extra"));

        // 5) Import popup: busy state, paste preview, confirm import.
        QObject *importPopup = shown.popup("watchlistImport");
        QVERIFY(importPopup);
        const QString extraId = backend.watchlists()->activeGroupId();
        QMetaObject::invokeMethod(importPopup, "openForGroup", Q_ARG(QVariant, extraId));
        QTRY_VERIFY(importPopup->property("opened").toBool());
        QVERIFY(window->property("busy").toBool());
        auto *importContent = importPopup->property("contentItem").value<QQuickItem *>();
        auto *importEdit = item(importContent, "importTextEdit");
        QVERIFY(importEdit);
        importEdit->setProperty("text", "300750, 9988.HK, ZZZZ");
        QTRY_VERIFY(!backend.importLoading() && backend.importReadyCount() == 2);
        auto *confirmImport = item(importContent, "confirmImportButton");
        QTRY_VERIFY(confirmImport && confirmImport->isEnabled());
        clickItem(confirmImport);
        QVERIFY(closed(importPopup));
        QCOMPARE(backend.watchlists()->symbolsInGroup(extraId), (QStringList{"300750.SZ", "9988.HK"}));

        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    // H2: Pure-integer tables with headers never misread price/volume columns as symbols.
    void importParsingIntegerTables() {
        const auto flattened = [](const SymbolResolver::ImportParseResult &parsed) {
            QStringList out;
            for (const auto &c : parsed.candidates)
                out << c.symbols.join('|');
            return out;
        };

        // Tab-separated pure-integer table with code in column 0.
        const auto tabTable = SymbolResolver::parseImportText(
            "Code\tPrice\tVolume\n"
            "600519\t700\t600000\n"
            "AAPL\t200\t500000\n");
        QCOMPARE(flattened(tabTable), (QStringList{"600519.SH", "AAPL.US"}));
        QVERIFY(tabTable.unsupported.isEmpty());
        QVERIFY(tabTable.skippedTokens > 0);

        // Comma-separated pure-integer table where code column is not column 0.
        const auto shiftedTable = SymbolResolver::parseImportText(
            "Price,Code,Volume\n"
            "700,600519,600000\n");
        QCOMPARE(flattened(shiftedTable), QStringList{"600519.SH"});
        QVERIFY(shiftedTable.unsupported.isEmpty());
        QVERIFY(shiftedTable.skippedTokens > 0);

        // Non-symbol summary row under an integer-table header never falls back to Price/Volume columns.
        const auto summaryRow = SymbolResolver::parseImportText(
            "Code\tPrice\tVolume\n"
            "合计\t700\t600000\n");
        QVERIFY(flattened(summaryRow).isEmpty());
        QVERIFY(summaryRow.unsupported.isEmpty());

        // An empty cell, a space in a name or a quoted comma never shifts a price or volume into the code's column.
        const auto codesOf = [&](const char *text) { return flattened(SymbolResolver::parseImportText(QString::fromUtf8(text))); };
        QCOMPARE(codesOf("Price,Code,Volume\n,600519,600000\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Price\tCode\tVolume\n\t600519\t600000\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Price,Code,Volume\n\"1,700\",600519,600000\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Code,Price,Volume\n,700,600000\n"), QStringList());
        QCOMPARE(codesOf("Code,Price\n,700\n"), QStringList());
        QCOMPARE(codesOf("Code,Name,Price\n-,Apple,200\n"), QStringList());
        QCOMPARE(codesOf("Stock Name,Stock Code,Last Price\nTencent Holdings,700,612\n"), QStringList{"700.HK"});
        QCOMPARE(codesOf("代码,现价\n600519 贵州茅台,1408\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Code Price Volume\n600519 700 600000\n"), QStringList{"600519.SH"});

        // Columns nobody foresaw don't turn a table into a list, and one without codes has none.
        QCOMPARE(codesOf("Code,Price,Volume,Rank\n600519,700,600000,1\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Rank,Code\n1,600519\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Code Price Volume Rank\n600519 700 600000 1\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("序号,基金代码,数量\n1,510300,700\n"), QStringList{"510300.SH"});
        QCOMPARE(codesOf("Price,Volume\n700,600000\n"), QStringList());
        QCOMPARE(codesOf("Price,Volume,Rank\n700,600000,1\n"), QStringList());
        QCOMPARE(codesOf("市场代码,证券代码,证券名称,现价\n1,600519,贵州茅台,1408\n1,600000,浦发银行,12\n"), (QStringList{"600519.SH", "600000.SH"}));
        QCOMPARE(codesOf("Market Code,Stock Code,Price\n1,600519,700\n"), QStringList{"600519.SH"});
        QCOMPARE(codesOf("Stock,Code,Price\nTencent,700,612\n"), QStringList{"700.HK"});
        QCOMPARE(codesOf("Stock,Price\nAAPL,200\n"), QStringList{"AAPL.US"});
        QCOMPARE(codesOf("AAPL,COST,LOW\n"), (QStringList{"AAPL.US", "COST.US", "LOW.US"}));
        QCOMPARE(codesOf("AAPL, NVDA\n700, 600519\n"), (QStringList{"AAPL.US", "NVDA.US", "700.HK", "600519.SH"}));

        // Control: headerless comma-separated code list still resolves every item.
        const auto plainList = SymbolResolver::parseImportText("700.HK, AAPL, 600519");
        QCOMPARE(flattened(plainList), (QStringList{"700.HK", "AAPL.US", "600519.SH"}));
        QVERIFY(plainList.unsupported.isEmpty());
    }

    // M1: Static-info verification failure reports verification failure instead of marking symbols notFound.
    void batchImportStaticInfoFailure() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed() && !backend.currentCandles().isEmpty());
        QTest::qWait(30);

        QSignalSpy failedSpy(&source, &QuoteSource::requestFailed);
        source.setFailNextFetch(true);
        backend.previewImportText("300750, NVDA");
        QVERIFY(backend.importLoading());
        QTRY_VERIFY(!backend.importLoading());

        QCOMPARE(failedSpy.size(), 1);
        QVERIFY(failedSpy.first()[0].toString().startsWith("staticInfo:"));
        QVERIFY(backend.importPreview().isEmpty());
        QCOMPARE(backend.importReadyCount(), 0);
        QCOMPARE(backend.importSummary(), QString("Import verification failed, try again"));
        QVERIFY(backend.errorMessage().isEmpty());
        QCOMPARE(backend.commitImport(), 0);

        // A subsequent retry succeeds normally.
        backend.previewImportText("300750, NVDA");
        QTRY_VERIFY(!backend.importLoading());
        QCOMPARE(backend.importReadyCount(), 2);
    }

    // A symbol wanted again before its failed unsubscription is retried is live, and said to be.
    void lingeringSymbolIsLiveWhenWantedAgain() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setRetryDelays({300});
        backend.start();
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(backend.selectedSubscribed());

        QSignalSpy failed(&source, &QuoteSource::requestFailed);
        source.setFailNextUnsubscribe(true);
        backend.selectSymbol("700.HK");
        QTRY_COMPARE(failed.size(), 1);
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(backend.selectedSubscribed());
        QTest::qWait(400); // The retry must leave it alone.
        QVERIFY(backend.selectedSubscribed());
        QVERIFY(source.subscribed.contains("300750.SZ"));
    }

    void failingUnsubscriptionBacksOff() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setDebounceInterval(10);
        backend.setRetryDelays({10, 10, 10, 60000});
        backend.start();
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(backend.selectedSubscribed());

        QSignalSpy failed(&source, &QuoteSource::requestFailed);
        connect(&source, &QuoteSource::requestFailed, &source, [&] { source.setFailNextUnsubscribe(true); });
        source.setFailNextUnsubscribe(true);
        backend.selectSymbol("700.HK");
        QTRY_COMPARE(failed.size(), 4);
        QTest::qWait(200);
        QCOMPARE(failed.size(), 4);
    }

    // M2: Unsubscribe failure at the 500-symbol cap retries and converges cleanly.
    void unsubscribeFailureRecoversAtSubscriptionLimit() {
        QTemporaryDir dir;
        QJsonArray initial;
        for (int i = 0; i < kMaxWatchlistSize - 1; ++i)
            initial << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QVERIFY(write(dir.filePath("symbols.json"), QJsonDocument(QJsonObject{
            {"version", 2},
            {"activeGroupId", "default"},
            {"groups", QJsonArray{QJsonObject{{"id", "default"}, {"name", ""}, {"symbols", initial}}}},
        }).toJson()));

        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        backend.setDebounceInterval(10);
        backend.setRetryDelays({15});
        backend.start();
        QTRY_COMPARE(source.subscribed.size(), kMaxWatchlistSize - 1);

        // Open a temporary symbol to occupy the 500th subscription slot.
        backend.openSymbolInput("300750");
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(backend.selectedSubscribed());
        QCOMPARE(source.subscribed.size(), kMaxWatchlistSize);
        QVERIFY(source.subscribed.contains("300750.SZ"));
        QVERIFY(backend.errorMessage().isEmpty());

        // Case 1: Unsubscribe fails once when the 500th watchlist symbol is added.
        QSignalSpy failedSpy(&source, &QuoteSource::requestFailed);
        source.setFailNextUnsubscribe(true);
        QVERIFY(backend.watchlists()->addSymbol("NVDA.US"));
        QTRY_VERIFY(!failedSpy.isEmpty());
        QCOMPARE(failedSpy.first()[0].toString(), QString("unsubscribe:300750.SZ"));

        QTRY_VERIFY(source.subscribed.size() == kMaxWatchlistSize
                    && !source.subscribed.contains("300750.SZ")
                    && source.subscribed.contains("NVDA.US"));
        const QStringList allWatchlist = backend.watchlists()->allSymbols();
        QCOMPARE(allWatchlist.size(), kMaxWatchlistSize);
        QCOMPARE(QSet<QString>(source.subscribed.cbegin(), source.subscribed.cend()),
                 QSet<QString>(allWatchlist.cbegin(), allWatchlist.cend()));
        QVERIFY(backend.errorMessage().isEmpty());

        // Case 2: Unsubscribe fails AND the concurrent subscribe fails because the 500 cap is still full;
        // once the retry frees the temporary slot, subscription succeeds and errorMessage clears.
        QVERIFY(backend.watchlists()->removeSymbol("NVDA.US"));
        QTRY_VERIFY(source.subscribed.size() == kMaxWatchlistSize && source.subscribed.contains("300750.SZ"));

        failedSpy.clear();
        source.setFailNextUnsubscribe(true);
        source.refused = {"NVDA.US"};
        QMetaObject::Connection releaseRefusal = connect(&source, &QuoteSource::requestFailed, this, [&](const QString &ctx) {
            if (ctx == "subscribe:NVDA.US")
                source.refused.clear();
        });
        QVERIFY(backend.watchlists()->addSymbol("NVDA.US"));
        QTRY_VERIFY(failedSpy.size() >= 2);
        QTRY_VERIFY(source.subscribed.size() == kMaxWatchlistSize
                    && !source.subscribed.contains("300750.SZ")
                    && source.subscribed.contains("NVDA.US")
                    && backend.errorMessage().isEmpty());
        disconnect(releaseRefusal);
        QCOMPARE(QSet<QString>(source.subscribed.cbegin(), source.subscribed.cend()),
                 QSet<QString>(allWatchlist.cbegin(), allWatchlist.cend()));
    }

    // M4 (unit): Deleted target group invalidates preview, group IDs are never reused, and stale commit is rejected.
    void importInvalidatesWhenTargetGroupDeletedAndIdsDoNotReuse() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.start();
        QTRY_VERIFY(backend.selectedHasQuote() && backend.selectedSubscribed());

        const QString g1 = backend.watchlists()->createGroup("G1", false);
        QVERIFY(!g1.isEmpty());
        backend.previewImportText("300750, NVDA", g1, false);
        QTRY_VERIFY(!backend.importLoading() && backend.importReadyCount() == 2);

        // Delete G1 and immediately create G2: ID must not be reused and preview must invalidate.
        QVERIFY(backend.watchlists()->deleteGroup(g1));
        QCOMPARE(backend.importReadyCount(), 0);
        QVERIFY(backend.importPreview().isEmpty());
        QVERIFY(backend.importSummary().contains("The selected group no longer exists"));

        const QString g2 = backend.watchlists()->createGroup("G2", false);
        QVERIFY(!g2.isEmpty());
        QVERIFY(g2 != g1);

        const QStringList defaultBefore = backend.watchlists()->symbolsInGroup("default");
        QCOMPARE(backend.commitImport(g1, ""), 0);
        QCOMPARE(backend.commitImport(g2, ""), 0);
        QCOMPARE(backend.watchlists()->symbolsInGroup("default"), defaultBefore);
        QVERIFY(backend.watchlists()->symbolsInGroup(g2).isEmpty());

        // Also verify an in-flight (loading) preview invalidates when its target group is deleted.
        const QString g3 = backend.watchlists()->createGroup("G3", false);
        QVERIFY(g3 != g1 && g3 != g2);
        source.setHoldStaticInfo(true);
        backend.previewImportText("300750", g3, false);
        QVERIFY(backend.importLoading());
        QVERIFY(backend.watchlists()->deleteGroup(g3));
        QVERIFY(!backend.importLoading());
        QCOMPARE(backend.importReadyCount(), 0);
        QVERIFY(backend.importSummary().contains("The selected group no longer exists"));
        source.releaseStaticInfo(0);
        QTest::qWait(20);
        QCOMPARE(backend.importReadyCount(), 0);
        QVERIFY(backend.importPreview().isEmpty());
        source.setHoldStaticInfo(false);
    }

    // M5: Watchlist full-limit error clears automatically as soon as unique capacity is freed.
    void watchlistLimitErrorClearsWhenCapacityFreed() {
        Backend backend; // 3 defaults: 700.HK, AAPL.US, 600519.SH.
        QStringList filler;
        for (int i = 0; i < kMaxWatchlistSize - 3; ++i)
            filler << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QCOMPARE(backend.watchlists()->addSymbols(filler), kMaxWatchlistSize - 3);
        QCOMPARE(backend.watchlists()->uniqueSymbolCount(), kMaxWatchlistSize);
        QVERIFY(backend.errorMessage().isEmpty());

        const QString other = backend.watchlists()->createGroup("Other", false);
        QVERIFY(backend.watchlists()->addSymbol("700.HK", other)); // Shared symbol: still 500 unique.

        backend.toggleSymbolInActiveGroup("NEW999.US");
        QVERIFY(!backend.errorMessage().isEmpty());
        QVERIFY(backend.errorMessage().contains("500"));

        // Removing a shared symbol from only one group does not free unique capacity yet.
        backend.removeSymbol("700.HK", "default");
        QCOMPARE(backend.watchlists()->uniqueSymbolCount(), kMaxWatchlistSize);
        QVERIFY(backend.errorMessage().contains("500"));

        // Removing the last copy drops unique count below 500 and clears the error banner immediately.
        backend.removeSymbol("700.HK", other);
        QCOMPARE(backend.watchlists()->uniqueSymbolCount(), kMaxWatchlistSize - 1);
        QCOMPARE(backend.errorMessage(), QString());
    }

    // H1: Right-click deleting a non-empty group requires confirmation and leaves disk untouched until confirmed;
    // empty groups still delete directly.
    void windowGroupContextMenuDeleteConfirmation() {
        Shown shown(true);
        QVERIFY(shown.show());
        Backend &backend = shown.backend;
        QQuickWindow *window = shown.window;
        const QString symbolsPath = shown.dataDir.filePath("symbols.json");

        const QString techId = backend.watchlists()->createGroup("Tech", false);
        QVERIFY(!techId.isEmpty());
        QVERIFY(backend.watchlists()->addSymbol("300750.SZ", techId));
        QCOMPARE(backend.watchlists()->groupCount(), 2);

        const QByteArray diskBefore = read(symbolsPath);
        QVERIFY(!diskBefore.isEmpty());
        QVERIFY(diskBefore.contains(techId.toUtf8()));
        QVERIFY(diskBefore.contains("300750.SZ"));

        QQuickItem *tab1 = nullptr;
        QTRY_VERIFY((tab1 = shown.part("groupTab-1")) != nullptr && tab1->width() > 0);
        QTest::qWait(50);
        QTest::mouseClick(window, Qt::RightButton, {},
                          tab1->mapToScene(QPointF(tab1->width() / 2, tab1->height() / 2)).toPoint(),
                          QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);

        QObject *groupMenu = shown.popup("watchlistGroupMenu");
        QTRY_VERIFY(groupMenu && groupMenu->property("opened").toBool());
        auto *deleteItem = window->findChild<QQuickItem *>("groupDeleteMenuItem");
        QVERIFY(deleteItem);
        QTest::mouseClick(window, Qt::LeftButton, {},
                          deleteItem->mapToScene(QPointF(deleteItem->width() / 2, deleteItem->height() / 2)).toPoint(), 500);

        // Before confirmation: group remains in model and on disk, popup is open in confirmation state.
        QObject *groupPopup = shown.popup("watchlistGroups");
        QTRY_VERIFY(groupPopup && groupPopup->property("opened").toBool());
        QCOMPARE(groupPopup->property("confirmingDeleteId").toString(), techId);
        QVERIFY(backend.watchlists()->hasGroup(techId));
        QCOMPARE(backend.watchlists()->groupCount(), 2);
        QCOMPARE(read(symbolsPath), diskBefore);

        // Confirm deletion inside the popup.
        auto *groupContent = groupPopup->property("contentItem").value<QQuickItem *>();
        QQuickItem *confirmBtn = nullptr;
        QTRY_VERIFY((confirmBtn = item(groupContent, "confirmDeleteGroupButton-1")) != nullptr && confirmBtn->isVisible());
        QTest::qWait(50);
        QTest::mouseClick(window, Qt::LeftButton, {},
                          confirmBtn->mapToScene(QPointF(confirmBtn->width() / 2, confirmBtn->height() / 2)).toPoint(),
                          QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        QTRY_VERIFY(!backend.watchlists()->hasGroup(techId));
        QCOMPARE(backend.watchlists()->groupCount(), 1);
        QVERIFY(!read(symbolsPath).contains(techId.toUtf8()));

        shown.key(Qt::Key_Escape);
        QTRY_VERIFY(!groupPopup->property("visible").toBool());

        // Empty group via the same right-click menu item deletes directly without confirmation popup.
        const QString emptyId = backend.watchlists()->createGroup("Empty", false);
        QCOMPARE(backend.watchlists()->groupCount(), 2);
        tab1 = nullptr;
        QTRY_VERIFY((tab1 = shown.part("groupTab-1")) != nullptr && tab1->width() > 0);
        QTest::qWait(50);
        QTest::mouseClick(window, Qt::RightButton, {},
                          tab1->mapToScene(QPointF(tab1->width() / 2, tab1->height() / 2)).toPoint(),
                          QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        QTRY_VERIFY(groupMenu->property("opened").toBool());
        QTest::mouseClick(window, Qt::LeftButton, {},
                          deleteItem->mapToScene(QPointF(deleteItem->width() / 2, deleteItem->height() / 2)).toPoint(), 500);
        QTRY_VERIFY(!backend.watchlists()->hasGroup(emptyId));
        QCOMPARE(backend.watchlists()->groupCount(), 1);
        QVERIFY(!groupPopup->property("visible").toBool());

        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    // H3 + M4 (window) + M6: Import debounce blocks stale commits, deleted/failed commit does not silently close,
    // and import button foreground tracks theme.accentForeground in system-follow mode.
    void windowImportDebounceTargetInvalidationAndContrast() {
        Shown shown;
        QVERIFY(shown.show());
        Backend &backend = shown.backend;
        QQuickWindow *window = shown.window;
        const auto clickItem = [&](QQuickItem *target) {
            QVERIFY(target);
            QTest::qWait(50);
            const QPoint pt = target->mapToScene(QPointF(target->width() / 2, target->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, {}, pt, QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        };

        QObject *importPopup = shown.popup("watchlistImport");
        QVERIFY(importPopup);

        // M6: System-follow mode matches theme.accentForeground; opposite appearance falls back to paper.
        QCOMPARE(backend.appearanceMode(), 0);
        QCOMPARE(importPopup->property("accentForeground").value<QColor>(), shown.theme.accentForeground());
        backend.toggleAppearance(shown.theme.light());
        QCOMPARE(importPopup->property("accentForeground").value<QColor>(), window->property("paper").value<QColor>());
        backend.resetAppearanceToAuto();
        QCOMPARE(importPopup->property("accentForeground").value<QColor>(), shown.theme.accentForeground());

        // H3: Editing during debounce immediately clears stale preview and blocks accidental commit of AAPL.
        const QString targetId = backend.watchlists()->createGroup("ImportDebounce", true);
        QMetaObject::invokeMethod(importPopup, "openForGroup", Q_ARG(QVariant, targetId));
        QTRY_VERIFY(importPopup->property("opened").toBool());
        auto *importContent = importPopup->property("contentItem").value<QQuickItem *>();
        auto *importEdit = item(importContent, "importTextEdit");
        auto *confirmImport = item(importContent, "confirmImportButton");
        QVERIFY(importEdit && confirmImport);

        importEdit->setProperty("text", "AAPL");
        QTRY_VERIFY(!backend.importLoading() && backend.importReadyCount() == 1 && confirmImport->isEnabled());

        // Immediately replace with "NVDA" without waiting for the 250ms debounce timer.
        importEdit->setProperty("text", "NVDA");
        QVERIFY(!confirmImport->isEnabled());
        QCOMPARE(backend.importReadyCount(), 0);
        QCOMPARE(backend.commitImport(targetId, ""), 0);
        QVERIFY(!backend.watchlists()->containsInGroup("AAPL.US", targetId));

        // Clear text: old preview remains cleared and commitImport returns 0 without importing AAPL.
        importEdit->setProperty("text", "");
        QVERIFY(!confirmImport->isEnabled());
        QCOMPARE(backend.importReadyCount(), 0);
        QCOMPARE(backend.commitImport(targetId, ""), 0);
        QVERIFY(!backend.watchlists()->containsInGroup("AAPL.US", targetId));

        // Enter "NVDA" again, wait for debounce + verification, then submit NVDA.US only.
        importEdit->setProperty("text", "NVDA");
        QVERIFY(!confirmImport->isEnabled());
        QCOMPARE(backend.importReadyCount(), 0);
        QTRY_VERIFY(!backend.importLoading() && backend.importReadyCount() == 1 && confirmImport->isEnabled());
        clickItem(confirmImport);
        QTRY_VERIFY(!importPopup->property("visible").toBool());
        QCOMPARE(backend.watchlists()->symbolsInGroup(targetId), QStringList{"NVDA.US"});

        // M4 (window): Deleting target group invalidates preview and ID is not reused;
        // when commitImport returns 0, the popup does not silently close.
        const QString g1 = backend.watchlists()->createGroup("TempG1", false);
        QMetaObject::invokeMethod(importPopup, "openForGroup", Q_ARG(QVariant, g1));
        QTRY_VERIFY(importPopup->property("opened").toBool());
        importEdit->setProperty("text", "300750");
        QTRY_VERIFY(!backend.importLoading() && backend.importReadyCount() == 1 && confirmImport->isEnabled());

        QVERIFY(backend.watchlists()->deleteGroup(g1));
        const QString g2 = backend.watchlists()->createGroup("TempG2", false);
        QVERIFY(g2 != g1);
        QCOMPARE(backend.importReadyCount(), 0);
        QVERIFY(backend.importSummary().contains("The selected group no longer exists"));
        QVERIFY(!confirmImport->isEnabled());
        QVERIFY(importPopup->property("visible").toBool());
        QCOMPARE(backend.commitImport(g1, ""), 0);
        QVERIFY(backend.watchlists()->symbolsInGroup(g2).isEmpty());

        // Reopen for g2, preview 300750, then add 300750.SZ to g2 so clicking Import makes commitImport return 0.
        QMetaObject::invokeMethod(importPopup, "close");
        QTRY_VERIFY(!importPopup->property("visible").toBool());
        QMetaObject::invokeMethod(importPopup, "openForGroup", Q_ARG(QVariant, g2));
        QTRY_VERIFY(importPopup->property("opened").toBool());
        importEdit->setProperty("text", "300750");
        QTRY_VERIFY(!backend.importLoading() && backend.importReadyCount() == 1 && confirmImport->isEnabled());
        QVERIFY(backend.watchlists()->addSymbol("300750.SZ", g2));
        QVERIFY(confirmImport->isEnabled());
        clickItem(confirmImport);
        QTest::qWait(80);
        // Must not silently close when commitImport returns 0. While fading out it is still visible, but not opened.
        QVERIFY(importPopup->property("opened").toBool());

        shown.key(Qt::Key_Escape);
        QTRY_VERIFY(!importPopup->property("visible").toBool());
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    // M3: After scrolling the watchlist, drag dropIndicator tracks the visible target boundary and drops accurately.
    void windowScrolledDragDropIndicatorAndTarget() {
        Shown shown;
        QVERIFY(shown.show());
        Backend &backend = shown.backend;
        QQuickWindow *window = shown.window;

        QStringList extra;
        for (int i = 1; i <= 22; ++i)
            extra << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QCOMPARE(backend.watchlists()->addSymbols(extra), 22);
        QCOMPARE(backend.watchlist()->rowCount(), 25);

        QQuickItem *sidebar = shown.part("sidebar");
        QQuickItem *list = shown.part("watchlist");
        QQuickItem *dropIndicator = shown.part("dropIndicator");
        QVERIFY(sidebar && list && dropIndicator);

        QTRY_VERIFY(list->property("contentHeight").toDouble() > list->height() + 200.0);
        list->setProperty("contentY", 180.0);
        QTest::qWait(80);
        const double scrolledY = list->property("contentY").toDouble();
        QVERIFY2(scrolledY >= 150.0, qPrintable(QString("Expected scrolled list, contentY=%1").arg(scrolledY)));

        const auto rowAt = [&](int idx) {
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, idx));
            return row;
        };

        const double listTopScene = list->mapToScene(QPointF(0, 0)).y();
        const double listBottomScene = listTopScene + list->height();
        int fromIdx = -1;
        for (int i = 0; i < backend.watchlist()->rowCount(); ++i) {
            QQuickItem *row = rowAt(i);
            if (!row)
                continue;
            const double top = row->mapToScene(QPointF(0, 0)).y();
            const double bottom = top + row->height();
            if (top >= listTopScene + 8.0 && bottom <= listBottomScene - 8.0) {
                fromIdx = i;
                break;
            }
        }
        QVERIFY(fromIdx >= 2);
        const int targetIdx = fromIdx + 3;
        QQuickItem *fromRow = rowAt(fromIdx);
        QQuickItem *targetRow = rowAt(targetIdx);
        QVERIFY(fromRow && targetRow);
        QVERIFY(targetRow->mapToScene(QPointF(0, 0)).y() + targetRow->height() <= listBottomScene - 4.0);

        const QStringList beforeSymbols = backend.watchlist()->symbols();
        const QString draggedSymbol = beforeSymbols.at(fromIdx);
        const QString targetSymbol = beforeSymbols.at(targetIdx);

        const QPoint fromPt = fromRow->mapToScene(QPointF(fromRow->width() / 2, fromRow->height() / 2)).toPoint();
        const QPoint toPt = targetRow->mapToScene(QPointF(targetRow->width() / 2, targetRow->height() * 0.2)).toPoint();
        const double expectedIndicatorY = targetRow->mapToScene(QPointF(0, 0)).y() - 1.0;

        QTest::mousePress(window, Qt::LeftButton, {}, fromPt, 500);
        // Move in small initial steps so WatchlistRow claims the drag before ListView flicks.
        for (int dy : {3, 7, 12})
            QTest::mouseEvent(QTest::MouseMove, window, Qt::LeftButton, {}, fromPt + QPoint(0, dy));
        const QPoint afterStart = fromPt + QPoint(0, 12);
        for (int step = 1; step <= 20; ++step) {
            const QPoint p = afterStart + (toPt - afterStart) * step / 20;
            QTest::mouseEvent(QTest::MouseMove, window, Qt::LeftButton, {}, p);
        }

        QTRY_VERIFY(dropIndicator->isVisible());
        QCOMPARE(sidebar->property("dropIndex").toInt(), targetIdx);
        const double actualIndicatorY = dropIndicator->mapToScene(QPointF(0, 0)).y();
        QVERIFY2(std::abs(actualIndicatorY - expectedIndicatorY) <= 6.0,
                 qPrintable(QString("dropIndicator sceneY=%1 expected=%2 contentY=%3")
                                .arg(actualIndicatorY)
                                .arg(expectedIndicatorY)
                                .arg(list->property("contentY").toDouble())));

        QTest::mouseRelease(window, Qt::LeftButton, {}, toPt);
        QTRY_VERIFY(!dropIndicator->isVisible());

        const QStringList afterSymbols = backend.watchlist()->symbols();
        QCOMPARE(afterSymbols.indexOf(draggedSymbol), targetIdx - 1);
        QCOMPARE(afterSymbols.indexOf(targetSymbol), targetIdx);
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void severalSymbolsAtOnce() {
        QTemporaryDir dir;
        FakeQuoteSource source;
        Backend backend(&source, dir.path());
        WatchlistStore &store = *backend.watchlists();
        const QString home = store.activeGroupId();
        const QString other = store.createGroup("Other", false);
        store.addSymbols({"NVDA.US", "300750.SZ"});
        store.addSymbol("NVDA.US", other);
        const QStringList all{"700.HK", "AAPL.US", "600519.SH", "NVDA.US", "300750.SZ"};
        QCOMPARE(store.activeSymbols(), all);
        backend.start();
        QTRY_COMPARE(source.subscribed.size(), 5);

        // Moved in the list's order, whatever order they were picked in, and once.
        QCOMPARE(backend.moveToGroup({"300750.SZ", "NVDA.US", "AAPL.US", "9999.HK"}, other), 3);
        QCOMPARE(store.activeSymbols(), (QStringList{"700.HK", "600519.SH"}));
        QCOMPARE(store.symbolsInGroup(other), (QStringList{"NVDA.US", "AAPL.US", "300750.SZ"}));
        QCOMPARE(backend.watchlist()->symbols(), store.activeSymbols());
        backend.undoGroupEdit();
        QCOMPARE(store.activeSymbols(), all);
        QCOMPARE(store.symbolsInGroup(other), QStringList{"NVDA.US"});
        QVERIFY(!backend.canUndoGroupEdit());

        QCOMPARE(backend.copyToGroup({"NVDA.US", "700.HK"}, other), 1);
        QCOMPARE(store.symbolsInGroup(other), (QStringList{"NVDA.US", "700.HK"}));
        QCOMPARE(store.activeSymbols(), all);
        QVERIFY(backend.canUndoGroupEdit()); // From where it was copied.
        backend.undoGroupEdit();
        QCOMPARE(store.symbolsInGroup(other), QStringList{"NVDA.US"});
        QCOMPARE(backend.copyToGroup({"NVDA.US"}, other), 0);
        QCOMPARE(backend.moveToGroup({"NVDA.US"}, home), 0);
        QCOMPARE(backend.moveToGroup({"NVDA.US"}, "gone"), 0);
        QVERIFY(!backend.canUndoGroupEdit());

        QCOMPARE(backend.moveToTop({"300750.SZ", "600519.SH"}), 2);
        QCOMPARE(store.activeSymbols(), (QStringList{"600519.SH", "300750.SZ", "700.HK", "AAPL.US", "NVDA.US"}));
        backend.undoGroupEdit();
        QCOMPARE(store.activeSymbols(), all);

        // The chart stays on what was removed; the rest is let go of, and comes back live.
        QCOMPARE(backend.removeFromActiveGroup({"700.HK", "AAPL.US", "NVDA.US"}), 3);
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));
        QVERIFY(!backend.selectedInWatchlist());
        QTRY_VERIFY(!source.subscribed.contains("AAPL.US"));
        QVERIFY(source.subscribed.contains("NVDA.US")); // Also in the other group.
        QCOMPARE(Backend(nullptr, dir.path()).watchlist()->symbols(), (QStringList{"600519.SH", "300750.SZ"}));
        backend.undoGroupEdit();
        QCOMPARE(store.activeSymbols(), all);
        QTRY_VERIFY(backend.security("AAPL.US", WatchlistModel::SubscribedRole).toBool()
                    && backend.security("AAPL.US", WatchlistModel::HasValidQuoteRole).toBool());

        // Not for a group that is out of sight, nor after any other change.
        backend.removeFromActiveGroup({"AAPL.US"});
        store.setActiveGroup(other);
        QVERIFY(!backend.canUndoGroupEdit());
        store.setActiveGroup(home);
        QVERIFY(backend.canUndoGroupEdit());
        store.addSymbol("9988.HK", other);
        QVERIFY(!backend.canUndoGroupEdit());
        backend.moveToGroup({"600519.SH"}, other);
        QVERIFY(backend.canUndoGroupEdit());
        QVERIFY(store.deleteGroup(other));
        QVERIFY(!backend.canUndoGroupEdit());
    }

    void menusShowTheirTextsInFull() {
        Shown shown;
        QVERIFY(shown.show());
        shown.backend.watchlists()->createGroup("Semiconductors", false);
        shown.backend.sortActiveGroup("symbol", false); // For the entry that takes it back.
        const std::function<QStringList(QQuickItem *)> cutOff = [&](QQuickItem *from) {
            QStringList texts;
            if (from->property("truncated").toBool())
                texts << from->property("text").toString();
            for (QQuickItem *child : from->childItems())
                texts << cutOff(child);
            return texts;
        };
        for (const char *name : {"watchlistRowMenu", "watchlistGroupMenu", "watchlistActionsMenu", "selectionTargetMenu", "starGroupMenu", "chartMenu", "adjustMenu"}) {
            QObject *menu = shown.popup(name);
            QVERIFY2(menu, name);
            QMetaObject::invokeMethod(menu, "open");
            QTRY_VERIFY(menu->property("opened").toBool());
            auto *content = menu->property("contentItem").value<QQuickItem *>();
            QVERIFY2(content->height() > 0, name);
            QVERIFY2(cutOff(content).isEmpty(), qPrintable(QString(name) + ": " + cutOff(content).join(", ")));
            QMetaObject::invokeMethod(menu, "close");
            QTRY_VERIFY(!menu->property("visible").toBool());
        }
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }

    void windowEditsSeveralRows() {
        Shown shown;
        QVERIFY(shown.show());
        Backend &backend = shown.backend;
        WatchlistStore &store = *backend.watchlists();
        QStringList extra;
        for (int i = 1; i <= 27; ++i)
            extra << QString("600%1.SH").arg(i, 3, 10, QChar('0'));
        QCOMPARE(store.addSymbols(extra), 27);
        const QStringList all = store.activeSymbols();
        QQuickItem *pane = shown.part("sidebar"), *list = shown.part("watchlist");
        const auto checked = [&] { return pane->property("checkedSymbols").toStringList(); };
        const auto clickRow = [&](int index, Qt::KeyboardModifiers modifiers = {}, Qt::MouseButton button = Qt::LeftButton) {
            QTest::qWait(50);
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, index));
            QVERIFY(row);
            QTest::mouseClick(shown.window, button, modifiers, row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint(),
                              QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
        };
        const auto clickMenu = [&](const char *name, const char *menu = "selectionTargetMenu") {
            auto *entry = shown.window->findChild<QQuickItem *>(name);
            QVERIFY(entry);
            QTRY_VERIFY(shown.popup(menu)->property("opened").toBool());
            QTest::mouseClick(shown.window, Qt::LeftButton, {}, entry->mapToScene(QPointF(entry->width() / 2, entry->height() / 2)).toPoint(), 500);
        };

        // Ctrl+click begins, a click then checks, Shift+click goes on from it. None moves the chart.
        QVERIFY(!shown.visible("selectionBar"));
        clickRow(1, Qt::ControlModifier);
        QVERIFY(shown.visible("selectionBar"));
        clickRow(3);
        clickRow(5, Qt::ShiftModifier);
        QCOMPARE(checked(), (QStringList{all[1], all[3], all[4], all[5]}));
        QCOMPARE(backend.selectedSymbol(), all[0]);
        clickRow(4);
        QCOMPARE(checked(), (QStringList{all[1], all[3], all[5]}));
        clickRow(3, {}, Qt::RightButton);
        QVERIFY(!shown.popup("watchlistRowMenu")->property("visible").toBool());

        // Both keys that remove take the checked ones, not the chart's.
        shown.key(Qt::Key_Backspace, Qt::AltModifier);
        QCOMPARE(store.activeSymbols().size(), all.size() - 3);
        QVERIFY(store.activeSymbols().contains(all[0]));
        QCOMPARE(shown.text("selectionStatus"), QString("3 removed"));
        shown.press("selectionUndo");
        QCOMPARE(store.activeSymbols(), all);

        // Whatever is taken out in another way isn't checked any more.
        clickRow(0);
        shown.key(Qt::Key_S, Qt::AltModifier);
        QCOMPARE(checked(), QStringList());
        shown.key(Qt::Key_S, Qt::AltModifier); // At the end again.
        const QStringList now = store.activeSymbols();

        // The list stays where it was scrolled to.
        list->setProperty("contentY", 400.0);
        const int middle = 12;
        clickRow(middle);
        shown.key(Qt::Key_Delete);
        QCOMPARE(store.activeSymbols().size(), now.size() - 1);
        QTest::qWait(50);
        QCOMPARE(list->property("contentY").toDouble(), 400.0);
        shown.press("selectionUndo");
        QTest::qWait(50);
        QCOMPARE(list->property("contentY").toDouble(), 400.0);

        // A new group's name goes in its field, not in the search.
        clickRow(middle);
        shown.press("selectionMove");
        clickMenu("targetNewGroupItem");
        QTRY_VERIFY(shown.part("selectionGroupName")->hasActiveFocus());
        QTest::qWait(300); // Past the menu's way out.
        shown.type("Tech");
        QVERIFY(!shown.popup("search")->property("visible").toBool());
        shown.key(Qt::Key_Return);
        QCOMPARE(store.groupCount(), 2);
        const QString tech = store.groups().at(1).toMap()["id"].toString();
        QCOMPARE(store.groups().at(1).toMap()["name"].toString(), QString("Tech"));
        QCOMPARE(store.symbolsInGroup(tech), QStringList{now[middle]});
        QVERIFY(!store.activeSymbols().contains(now[middle]));

        // Copied, it stays in both.
        const QString next = store.activeSymbols().at(middle);
        clickRow(middle);
        shown.press("selectionCopy");
        clickMenu("targetGroup-0");
        QTRY_COMPARE(store.symbolsInGroup(tech), (QStringList{now[middle], next}));
        QVERIFY(store.activeSymbols().contains(next));
        QCOMPARE(shown.text("selectionStatus"), QString("1 copied"));
        QTRY_VERIFY(!shown.popup("selectionTargetMenu")->property("visible").toBool());

        // Undo is offered only beside what it would take back.
        QVERIFY(shown.visible("selectionUndo"));
        clickRow(middle);
        shown.press("selectionCopy");
        clickMenu("targetGroup-0");
        QTRY_COMPARE(shown.text("selectionStatus"), QString("Already in that group"));
        QVERIFY(backend.canUndoGroupEdit());
        QVERIFY(!shown.visible("selectionUndo"));
        QTRY_VERIFY(!shown.popup("selectionTargetMenu")->property("visible").toBool());
        clickRow(middle);
        shown.key(Qt::Key_Delete);
        QVERIFY(shown.visible("selectionUndo"));
        backend.sortActiveGroup("symbol", false);
        QCOMPARE(shown.text("selectionStatus"), QString("0 selected"));
        QVERIFY(!shown.visible("selectionUndo"));
        backend.undoGroupEdit();
        backend.watchlists()->addSymbol(next);

        // The other menus with groups close as well.
        QTest::qWait(50);
        auto *star = shown.part("watchlistStar");
        QTest::mouseClick(shown.window, Qt::RightButton, {}, star->mapToScene(QPointF(star->width() / 2, star->height() / 2)).toPoint(), 500);
        clickMenu("starGroup-1", "starGroupMenu");
        QTRY_VERIFY(store.containsInGroup(backend.selectedSymbol(), tech));
        QTRY_VERIFY(!shown.popup("starGroupMenu")->property("visible").toBool());

        shown.key(Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(checked().size(), store.activeSymbols().size());

        // A selected drawing has Esc and Delete before the list does.
        backend.addHorizontalLine(600);
        shown.part("chartPane")->setProperty("selectedDrawing", backend.currentDrawings().last().toMap()["index"]);
        shown.key(Qt::Key_Delete);
        QVERIFY(backend.currentDrawings().isEmpty());
        QCOMPARE(checked().size(), store.activeSymbols().size());
        shown.key(Qt::Key_Escape);
        QVERIFY(!shown.visible("selectionBar"));
        QCOMPARE(checked(), QStringList());

        // Another group ends it too.
        clickRow(9, Qt::ControlModifier);
        store.renameGroup(store.activeGroupId(), "Mine");
        QVERIFY(shown.visible("selectionBar"));
        shown.key(Qt::Key_Right, Qt::AltModifier);
        QVERIFY(!shown.visible("selectionBar"));
        QVERIFY2(shown.warnings.isEmpty(), qPrintable(shown.warnings.join('\n')));
    }
};

QTEST_MAIN(OmatickTests)
#include "omatick_tests.moc"
