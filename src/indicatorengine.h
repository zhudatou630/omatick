#pragma once

#include <QFileSystemWatcher>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVector>
#include <functional>
#include <memory>

#include "markettypes.h"

// The `ta` a script computes with. The answers are as long as the source, NaN
// where there is no value yet, and a gap in the source starts them over.
class TaLibrary : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    // Where a period below 1 is thrown as a RangeError.
    void setEngine(QJSEngine *engine) { m_engine = engine; }

    Q_INVOKABLE QList<double> sma(const QList<double> &src, int period);
    // Begins with the plain average of the first `period` values.
    Q_INVOKABLE QList<double> ema(const QList<double> &src, int period);
    // Of the population: divided by N.
    Q_INVOKABLE QList<double> stdev(const QList<double> &src, int period);

private:
    bool usable(int period);

    QJSEngine *m_engine = nullptr;
};

// Runs the indicator scripts, the built-in ones and the user's, and keeps which
// are on and with what parameters. The built-in ones are computed natively until
// the user has a copy, so without scripts of the user's there is no QJSEngine. A script says what to draw; the chart knows
// lines and bands, and no indicator by name.
//
// shortcut: scripts run on the main thread with no time limit, so an endless
// loop in one freezes the app; upgrade to a watchdog calling setInterrupted()
// if scripts are ever shared.
class IndicatorEngine : public QObject {
    Q_OBJECT
    // For the panel: {id, name, error, enabled, custom, overridden, timeframes,
    // params}, each parameter as its script declares it plus its `value`.
    // Reading it loads the scripts.
    Q_PROPERTY(QVariantList items READ items NOTIFY changed)
    Q_PROPERTY(bool anyEnabled READ anyEnabled NOTIFY changed)

public:
    // Without a state path the settings live in memory only, and without a user
    // directory there are just the built-in scripts.
    explicit IndicatorEngine(const QString &statePath, const QString &userDirectory, QObject *parent = nullptr);

    QVariantList items();
    bool anyEnabled() const;
    // What the indicators that are on make of the bars on this period.
    QVector<omatick::IndicatorOutput> evaluate(const QVector<omatick::CandleBar> &bars, omatick::ChartPeriod period);
    // Not before an indicator is on, or the list is asked for.
    bool isLoaded() const { return m_loaded; }
    // Why the settings can't be read or saved, or nothing. For what went wrong
    // before anyone could listen to storageErrorChanged().
    QString storageError() const { return m_storageError; }

    Q_INVOKABLE void toggle(const QString &id);
    Q_INVOKABLE void toggleTimeframe(const QString &id, int period);
    // Ignores a value the script's parameter doesn't take.
    Q_INVOKABLE void setParam(const QString &id, const QString &key, const QJsonValue &value);
    // Hides one of its lines, by the label in the legend, or shows it again.
    Q_INVOKABLE void toggleSeries(const QString &id, const QString &label);
    // The timeframes too, and nothing stays hidden.
    Q_INVOKABLE void resetParams(const QString &id);
    // Opens the user's copy, which for a built-in script is made first.
    Q_INVOKABLE bool editScript(const QString &id);
    // Moves the user's copy of a built-in script to the trash.
    Q_INVOKABLE void resetScript(const QString &id);
    // Starts one from a template and opens it. Answers its id, or nothing.
    Q_INVOKABLE QString newScript();

    // For tests, instead of starting a real editor.
    void setEditorLauncher(std::function<bool(const QString &path)> launcher) { m_launchEditor = std::move(launcher); }

signals:
    void changed();
    // The source is "indicators" for the settings and "indicatorScript" for what
    // is done to a script's file; an empty message says that it works again.
    void storageErrorChanged(const QString &source, const QString &message);

private:
    struct Indicator {
        QString id;
        QString path;
        bool builtin = false;
        bool user = false; // The path is the user's.
        QString name;
        QString error;
        QJsonArray params; // As declared, checked.
        QJSValue compute;
    };

    void reloadScripts();
    void ensureLoaded();
    void load(Indicator &indicator);
    const Indicator *find(const QString &id) const;
    bool enabled(const QString &id) const { return m_state[id]["enabled"].toBool(); }
    QJsonArray timeframes(const QString &id) const;
    bool timeframesContains(const QString &id, omatick::ChartPeriod period) const { return timeframes(id).contains(int(period)); }
    QJsonValue value(const QString &id, const QJsonObject &param) const;
    QJsonObject values(const Indicator &indicator) const;
    // What the built-in script would answer.
    omatick::IndicatorOutput runBuiltin(const Indicator &indicator, const QVector<omatick::CandleBar> &bars) const;
    omatick::IndicatorOutput run(const Indicator &indicator, const QHash<QString, QList<double>> &columns, qsizetype size);
    QString userPath(const QString &id) const { return m_userDirectory + "/" + id + ".js"; }
    bool writeScript(const QString &path, const QByteArray &source);
    bool openScript(const QString &path);
    void setScriptError(const QString &error) { emit storageErrorChanged("indicatorScript", error); }

    void loadState();
    // Also tells that something changed.
    void update(const QString &id, const QJsonObject &state);
    void setStorageError(const QString &error);

    QString m_statePath;
    QString m_userDirectory;
    // By id, as saved: also what belongs to scripts that are gone or broken
    // now, and parameters they no longer have.
    QJsonObject m_state;
    QString m_storageError;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    std::function<bool(const QString &)> m_launchEditor;
    bool m_loaded = false;
    quint32 m_jsRuns = 0;
    // In this order, so that what belongs to the engine goes before it.
    TaLibrary m_ta;
    std::unique_ptr<QJSEngine> m_engine; // Only while there are scripts of the user's.
    QVector<Indicator> m_indicators;
};
