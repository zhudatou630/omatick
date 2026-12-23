#include <QDir>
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
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>
#include <limits>

#include "backend.h"
#include "candlechartitem.h"
#include "fakequotesource.h"
#include "longbridgequotesource.h"
#include "symbolresolver.h"
#include "theme.h"
#include "translator.h"

using namespace omatick;

namespace {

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

QImage render(CandleChartItem &chart) {
    QImage image(1000, 500, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    chart.paint(&painter);
    return image;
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

// A minute apart from 09:30 on 2024-01-02 in Shanghai.
QVector<omatick::IntradayPoint> intradayPoints(int count, double price, double average) {
    QVector<omatick::IntradayPoint> points;
    for (int i = 0; i < count; ++i)
        points.append({1704159000 + i * 60LL, price * (1 + 0.004 * std::sin(i / 25.0)), average, 500 + i % 11 * 90, 1e4});
    return points;
}

} // namespace

class OmatickTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qmlRegisterType<CandleChartItem>("Omatick", 1, 0, "CandleChartItem");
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
        QCOMPARE(QJsonDocument::fromJson(read(dir.filePath("symbols.json"))).array(), QJsonArray{"600519.SH"});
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
        backend.setChartMode(1);
        backend.selectSymbol("AAPL.US");
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        const CandleBar before = backend.currentCandles().last();
        QCOMPARE(source.dailyRequests, QStringList{"AAPL.US"});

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
        QCOMPARE(source.dailyRequests.size(), 1);

        // Before the open there is no open price, and no new bar to ask for.
        const int quoteRequests = source.quoteRequests.size();
        push.timestamp = QDateTime::fromString("2026-12-23T14:31:00Z", Qt::ISODate).toSecsSinceEpoch();
        push.openPrice = 0;
        source.emitPush(push);
        QCOMPARE(source.dailyRequests.size(), 1);

        // The next day's regular session: a new bar and a new previous close.
        push.openPrice = 299;
        source.emitPush(push);
        QCOMPARE(source.dailyRequests.size(), 2);
        QTRY_COMPARE(source.quoteRequests.size(), quoteRequests + 1);
        QCOMPARE(source.quoteRequests.last(), QStringList{"AAPL.US"});
        QVERIFY(!backend.selectedHasExtended());
        // Still without the new bar, the server isn't asked on every push.
        QTest::qWait(20);
        ++push.timestamp;
        source.emitPush(push);
        QCOMPARE(source.dailyRequests.size(), 2);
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
        backend.setChartMode(1);
        backend.start();
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        source.dailyRequests.clear();
        for (const char *symbol : {"AAPL.US", "600519.SH", "700.HK", "AAPL.US", "600519.SH"}) {
            backend.selectSymbol(symbol);
            QCOMPARE(backend.selectedSymbol(), QString(symbol));
        }
        QVERIFY(backend.selectedHasQuote());
        QVERIFY(source.dailyRequests.isEmpty());
        QTRY_COMPARE(backend.currentCandles().size(), 120);
        QCOMPARE(source.dailyRequests, QStringList{"600519.SH"});
        // Loaded once per session.
        backend.selectSymbol("700.HK");
        QCOMPARE(backend.currentCandles().size(), 120);
        QTest::qWait(120);
        QCOMPARE(source.dailyRequests.size(), 1);
    }

    void pushesRedrawTheChartInBatches() {
        FakeQuoteSource source;
        Backend backend(&source);
        backend.setChartMode(1);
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
                chart.setChartMode(1);
                for (int i = 0; i < daily.size(); ++i) {
                    chart.setDailyCandles(daily[i]);
                    check(dailyKept[i]);
                }
                chart.setChartMode(0);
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
        chart.setChartMode(1);
        chart.setTimeZoneId("Asia/Shanghai");
        const auto bars = dailyBars(1000);
        chart.setDailyCandles(bars);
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
        QVERIFY(oldest >= 870 && oldest <= 890);
        for (int x = 0; x < 932; x += 9) {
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
        component.setData("import Omatick\nCandleChartItem { width: 1000; height: 500; chartMode: 1; accentColor: \"red\" }", {});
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
        for (int mode : {1, 0}) {
            int painted = chart->paintCount();
            chart->setChartMode(mode);
            chart->setDailyCandles(dailyBars(mode ? 1000 : 10));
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
        QCOMPARE(chart->backend(), &backend);
        QCOMPARE(chart->chartMode(), 0);
        QCOMPARE(chart->timeZoneId(), QString("Asia/Hong_Kong"));
        QVERIFY(item(root, "selectedPrice")->property("text").toString().contains("612.50"));
        QVERIFY(!item(root, "banner")->isVisible());

        // Connected, and yet this symbol isn't live or its change isn't known.
        QTRY_VERIFY(backend.selectedSubscribed());
        QCOMPARE(item(root, "status")->property("text").toString(), QString("Connected"));
        backend.watchlist()->setSubscribed({"700.HK"}, false);
        QCOMPARE(item(root, "status")->property("text").toString(), QString("Not live"));
        backend.watchlist()->setSubscribed({"700.HK"}, true);
        QVERIFY(item(root, "selectedChange")->property("text").toString().contains("%"));

        // Selecting, by key and by click.
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(backend.selectedSymbol(), QString("AAPL.US"));
        QTRY_COMPARE(chart->timeZoneId(), QString("America/New_York"));
        QVERIFY(item(root, "extendedQuote")->property("text").toString().contains("Overnight"));
        auto *list = item(root, "watchlist");
        QTest::mouseClick(window, Qt::LeftButton, {}, list->mapToScene(QPointF(60, 20)).toPoint());
        QCOMPARE(backend.selectedSymbol(), QString("700.HK"));

        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.chartMode(), 1);
        QCOMPARE(chart->chartMode(), 1);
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

        // Typing in the search reaches the field and no shortcut.
        auto *search = window->findChild<QObject *>("search");
        const auto type = [&](const QString &text) {
            for (const QChar c : text)
                QTest::keyClick(window, c.toLatin1());
        };
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        type("r/q 000001");
        auto *field = window->findChild<QQuickItem *>("searchField");
        QVERIFY(field);
        QCOMPARE(field->property("text").toString(), QString("r/q 000001"));
        QCOMPARE(backend.chartMode(), 1);
        field->setProperty("text", "920047");
        QVERIFY(backend.searchHint().contains("Beijing"));
        // The second of the two 000001s.
        field->setProperty("text", "000001");
        QTRY_COMPARE(backend.searchCandidates().size(), 2);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.selectedSymbol(), QString("000001.SZ"));
        QTRY_VERIFY(!search->property("visible").toBool());
        // Enter before the lookup has answered still adds what was typed.
        QTest::keyClick(window, Qt::Key_Slash);
        QTRY_VERIFY(search->property("opened").toBool());
        type("300750");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.selectedSymbol(), QString("300750.SZ"));
        QTRY_VERIFY(!search->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(backend.watchlist()->indexOf("300750.SZ"), -1);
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
        QTest::keyClick(window, Qt::Key_R);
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
};

QTEST_MAIN(OmatickTests)
#include "omatick_tests.moc"
