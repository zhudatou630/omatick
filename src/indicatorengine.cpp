#include "indicatorengine.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <limits>

#include "jsonfile.h"

using namespace omatick;

namespace {

constexpr double none = std::numeric_limits<double>::quiet_NaN();
constexpr int paletteSize = 6;

const char *const scriptTemplate = R"(// Saved changes show on the chart at once.
//
// bars: open, high, low, close, volume and time (Unix seconds), oldest first.
// p:    the parameters below. Types: "number", "string", "enum" (with options),
//       "color" (0 to 5 of the palette, or "#RRGGBB") and "colors".
// ta:   sma(values, n), ema(values, n), stdev(values, n)
//
// Return a list of { type: "line", label, values, color, width } and
// { type: "band", values, values2, color }. Every list has one value for each
// bar; use NaN, not null, where there is none.
defineIndicator({
    name: "Custom",
    params: [
        { key: "period", label: "Period", type: "number", min: 1, max: 500, step: 1, default: 20 },
        { key: "color", label: "Color", type: "color", default: 4 }
    ],
    compute(bars, p, ta) {
        return [{ type: "line", label: "C" + p.period, values: ta.ema(bars.close, p.period), color: p.color }]
    }
})
)";

// The parameters of ma.js and boll.js, to be kept the same as theirs.
QJsonArray builtinParams(const QString &id) {
    return QJsonDocument::fromJson(id == "ma" ? R"([
        { "key": "method", "label": "Method", "type": "enum", "options": ["SMA", "EMA"], "default": "SMA" },
        { "key": "periods", "label": "Periods", "type": "string", "default": "5,10,20,60" },
        { "key": "width", "label": "Width", "type": "number", "min": 1, "max": 3, "step": 0.5, "default": 1 },
        { "key": "colors", "label": "Colors", "type": "colors", "default": [0, 1, 2, 3] }
    ])" : R"([
        { "key": "period", "label": "Period", "type": "number", "min": 2, "max": 200, "step": 1, "default": 20 },
        { "key": "multiplier", "label": "Multiplier", "type": "number", "min": 0.5, "max": 5, "step": 0.5, "default": 2 },
        { "key": "width", "label": "Width", "type": "number", "min": 1, "max": 3, "step": 0.5, "default": 1 },
        { "key": "color", "label": "Color", "type": "color", "default": 1 }
    ])").array();
}

QColor hexColor(const QString &text) {
    static const QRegularExpression hex("^#[0-9a-fA-F]{6}$");
    return hex.match(text).hasMatch() ? QColor(text) : QColor();
}

bool isColor(const QJsonValue &value) {
    const double index = value.toDouble(-1);
    return hexColor(value.toString()).isValid() || (index >= 0 && index < paletteSize && index == std::floor(index));
}

bool accepts(const QJsonObject &param, const QJsonValue &value) {
    const QString type = param["type"].toString();
    if (type == "enum")
        return value.isString() && param["options"].toArray().contains(value);
    if (type == "string")
        return value.isString();
    if (type == "number")
        return value.isDouble() && value.toDouble() >= param["min"].toDouble(-HUGE_VAL) && value.toDouble() <= param["max"].toDouble(HUGE_VAL);
    if (type == "color")
        return isColor(value);
    const QJsonArray colors = value.toArray();
    return type == "colors" && !colors.isEmpty() && std::all_of(colors.begin(), colors.end(), isColor);
}

bool isWhole(const QJsonValue &value) {
    return value.isDouble() && value.toDouble() == std::floor(value.toDouble());
}

// The value as the parameter takes it, or undefined. One that goes in whole
// steps is made whole and brought within its limits, as `ta` would cut off the
// rest unseen.
QJsonValue settled(const QJsonObject &param, const QJsonValue &value) {
    if (param["type"] == "number" && value.isDouble() && isWhole(param["step"]) && isWhole(param["default"])
        && (!param.contains("min") || isWhole(param["min"])))
        return std::clamp(std::nearbyint(value.toDouble()), param["min"].toDouble(-HUGE_VAL), std::floor(param["max"].toDouble(HUGE_VAL)));
    return accepts(param, value) ? value : QJsonValue(QJsonValue::Undefined);
}

// With the line of the script, when it is known.
QString describe(const QJSValue &error, const QString &id) {
    const int line = error.property("lineNumber").toInt();
    return line > 0 ? QString("%1 (%2.js:%3)").arg(error.toString(), id, QString::number(line)) : error.toString();
}

// Reads a script's list, only when it has one value for each bar. What `ta`
// answers, and each of the bars' lists, is no Array to JavaScript.
bool readValues(const QJSValue &list, qsizetype size, QVector<double> &values) {
    if (!list.isArray()) {
        const QVariant sequence = list.toVariant();
        if (sequence.metaType() != QMetaType::fromType<QList<double>>())
            return false;
        values = sequence.value<QList<double>>();
        return values.size() == size;
    }
    if (list.property("length").toNumber() != double(size))
        return false;
    values.resize(size);
    for (qsizetype i = 0; i < size; ++i) {
        const QJSValue value = list.property(quint32(i));
        values[i] = value.isNumber() ? value.toNumber() : none; // A null would count as 0.
    }
    return true;
}

// Below, `at` answers the value at an index, and the period is 1 or more.

template <typename At>
QList<double> smaOf(qsizetype size, At at, int period) {
    QList<double> averages(size, none);
    double sum = 0;
    qsizetype count = 0;
    for (qsizetype i = 0; i < size; ++i) {
        const double value = at(i);
        if (!std::isfinite(value)) {
            sum = 0;
            count = 0;
            continue;
        }
        sum += value;
        if (++count > period)
            sum -= at(i - period);
        if (count >= period)
            averages[i] = sum / period;
    }
    return averages;
}

template <typename At>
QList<double> emaOf(qsizetype size, At at, int period) {
    QList<double> averages(size, none);
    const double weight = 2.0 / (period + 1.0);
    double sum = 0;
    double last = 0;
    qsizetype count = 0;
    for (qsizetype i = 0; i < size; ++i) {
        const double value = at(i);
        if (!std::isfinite(value)) {
            sum = 0;
            count = 0;
            continue;
        }
        if (++count <= period)
            sum += value;
        if (count < period)
            continue;
        last = count == period ? sum / period : last + weight * (value - last);
        averages[i] = last;
    }
    return averages;
}

// Slides sums of the distances to an anchor, the mean of the window they were
// last summed over. They are summed again every so often, and once the spread is
// small against what went through the sums, whose rounding would show in it.
template <typename At>
QList<double> stdevOf(qsizetype size, At at, int period) {
    QList<double> deviations(size, none);
    const int maxAge = std::max(period, 256);
    double anchor = 0;
    double sum = 0;
    double squares = 0;
    double peak = 0; // Of the squares since they were summed.
    qsizetype count = 0;
    int age = 0;
    const auto spread = [&] { return squares - sum * sum / period; };
    const auto sumAgain = [&](qsizetype first, qsizetype last) {
        // From the first value, so that equal ones have exactly it as their mean.
        const double base = at(first);
        double offset = 0;
        for (qsizetype i = first; i <= last; ++i)
            offset += at(i) - base;
        anchor = base + offset / period;
        sum = 0;
        squares = 0;
        for (qsizetype i = first; i <= last; ++i) {
            const double distance = at(i) - anchor;
            sum += distance;
            squares += distance * distance;
        }
        peak = squares;
        age = 0;
    };
    for (qsizetype i = 0; i < size; ++i) {
        const double value = at(i);
        if (!std::isfinite(value)) {
            count = 0;
            continue;
        }
        if (++count < period)
            continue;
        if (count > period) {
            const double in = value - anchor;
            const double out = at(i - period) - anchor;
            sum += in - out;
            squares += in * in;
            peak = std::max(peak, squares);
            squares -= out * out;
        }
        // Negated, to be true of a NaN as well.
        if (count == period || ++age >= maxAge || !(spread() * 64 >= peak))
            sumAgain(i - period + 1, i);
        deviations[i] = std::sqrt(std::max(0.0, spread()) / period);
    }
    return deviations;
}

// Reads the periods of ma.js, or answers what is wrong with them.
QString readPeriods(const QString &text, QList<int> &periods) {
    // What \s is to JavaScript, which is more than it is to QRegularExpression.
    static const QRegularExpression separators(
        QStringLiteral(R"([\t-\r \x{A0}\x{1680}\x{2000}-\x{200A}\x{2028}\x{2029}\x{202F}\x{205F}\x{3000}\x{FEFF},，]+)"));
    static const QRegularExpression digits("^[0-9]+$");
    for (const QString &each : text.split(separators, Qt::SkipEmptyParts)) {
        const int period = digits.match(each).hasMatch() ? each.toInt() : 0; // 0 as well when it is too long.
        if (period < 1 || period > 500)
            return QString("\"%1\" is not a period between 1 and 500").arg(each);
        periods << period;
    }
    return periods.isEmpty() ? "Enter periods between 1 and 500" : QString();
}

void hidePlots(QVector<IndicatorPlot> &plots, const QJsonArray &hidden) {
    const auto labelled = [](const IndicatorPlot &plot) { return !plot.label.isEmpty(); };
    for (IndicatorPlot &plot : plots)
        plot.hidden = labelled(plot) && hidden.contains(plot.label);
    // A band has no label to hide it by, so it goes with the last of the lines.
    if (std::any_of(plots.cbegin(), plots.cend(), labelled)
        && std::all_of(plots.cbegin(), plots.cend(), [&](const IndicatorPlot &plot) { return !labelled(plot) || plot.hidden; }))
        for (IndicatorPlot &plot : plots)
            plot.hidden = plot.hidden || plot.kind == IndicatorPlot::Kind::Band;
}

bool launchEditor(const QString &path) {
    const QString editor = QStandardPaths::findExecutable("omarchy-launch-editor");
    return (!editor.isEmpty() && QProcess::startDetached(editor, {path})) || QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

} // namespace

// ---- What scripts compute with ----

bool TaLibrary::usable(int period) {
    if (period < 1 && m_engine)
        m_engine->throwError(QJSValue::RangeError, "The period must be 1 or more");
    return period >= 1;
}

QList<double> TaLibrary::sma(const QList<double> &src, int period) {
    return usable(period) ? smaOf(src.size(), [&](qsizetype i) { return src[i]; }, period) : QList<double>();
}

QList<double> TaLibrary::ema(const QList<double> &src, int period) {
    return usable(period) ? emaOf(src.size(), [&](qsizetype i) { return src[i]; }, period) : QList<double>();
}

QList<double> TaLibrary::stdev(const QList<double> &src, int period) {
    return usable(period) ? stdevOf(src.size(), [&](qsizetype i) { return src[i]; }, period) : QList<double>();
}

// ---- Scripts ----

IndicatorEngine::IndicatorEngine(const QString &statePath, const QString &userDirectory, QObject *parent)
    : QObject(parent), m_statePath(statePath), m_userDirectory(userDirectory), m_launchEditor(launchEditor) {
    // Or the engine would delete it along with itself.
    QJSEngine::setObjectOwnership(&m_ta, QJSEngine::CppOwnership);
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &IndicatorEngine::reloadScripts);
    loadState();
    reloadScripts();
}

// Finds the scripts again and forgets what was loaded. They are read when next
// needed, which is after they are watched, so no change in between is missed.
void IndicatorEngine::reloadScripts() {
    m_indicators.clear();
    m_engine.reset();
    m_loaded = false;
    if (const auto paths = m_watcher.files() + m_watcher.directories(); !paths.isEmpty())
        m_watcher.removePaths(paths);

    for (const char *id : {"ma", "boll"}) {
        Indicator indicator;
        indicator.id = id;
        indicator.path = QString(":/indicators/%1.js").arg(id);
        indicator.builtin = true;
        m_indicators << indicator;
    }
    if (!m_userDirectory.isEmpty()) {
        QDir().mkpath(m_userDirectory);
        m_watcher.addPath(m_userDirectory);
        for (const QFileInfo &file : QDir(m_userDirectory).entryInfoList({"*.js"}, QDir::Files, QDir::Name)) {
            m_watcher.addPath(file.filePath());
            const QString id = file.completeBaseName();
            auto indicator = std::find_if(m_indicators.begin(), m_indicators.end(), [&](const Indicator &i) { return i.id == id; });
            if (indicator == m_indicators.end())
                indicator = m_indicators.insert(m_indicators.end(), Indicator());
            indicator->id = id;
            indicator->path = file.filePath();
            indicator->user = true;
        }
    }
    emit changed();
}

void IndicatorEngine::ensureLoaded() {
    if (m_loaded)
        return;
    m_loaded = true;
    for (Indicator &indicator : m_indicators) {
        if (!indicator.user) {
            indicator.name = indicator.id.toUpper();
            indicator.params = builtinParams(indicator.id);
            continue;
        }
        if (!m_engine) {
            m_engine = std::make_unique<QJSEngine>();
            m_ta.setEngine(m_engine.get());
        }
        load(indicator);
    }
}

void IndicatorEngine::load(Indicator &indicator) {
    indicator.name = indicator.id;
    QFile file(indicator.path);
    if (!file.open(QIODevice::ReadOnly)) {
        indicator.error = file.errorString();
        return;
    }
    // On the script's own first line, to keep its line numbers, and closed on
    // one after its last, which may be a comment.
    const QString wrapped = "(function(defineIndicator){\"use strict\";" + QString::fromUtf8(file.readAll()) + "\n})";
    const QJSValue script = m_engine->evaluate(wrapped, indicator.path);
    if (script.isError()) {
        indicator.error = describe(script, indicator.id);
        return;
    }
    QJSValue box = m_engine->newObject();
    const QJSValue define = m_engine->evaluate("(box => definition => { box.definition = definition })").call({box});
    if (const QJSValue result = script.call({define}); result.isError()) {
        indicator.error = describe(result, indicator.id);
        return;
    }
    const QJSValue definition = box.property("definition");
    if (!definition.property("compute").isCallable()) {
        indicator.error = "The script has to call defineIndicator() with a compute function";
        return;
    }
    if (const QJSValue name = definition.property("name"); name.isString() && !name.toString().isEmpty())
        indicator.name = name.toString();
    const QJsonArray params = m_engine->fromScriptValue<QJsonValue>(definition.property("params")).toArray();
    for (const QJsonValue &entry : params) {
        const QJsonObject param = entry.toObject();
        if (param["key"].toString().isEmpty() || !accepts(param, param["default"])) {
            indicator.error = QString("Parameter \"%1\" needs a key, a known type and a default that fits it").arg(param["key"].toString());
            return;
        }
    }
    indicator.params = params;
    indicator.compute = definition.property("compute");
}

const IndicatorEngine::Indicator *IndicatorEngine::find(const QString &id) const {
    const auto found = std::find_if(m_indicators.cbegin(), m_indicators.cend(), [&](const Indicator &i) { return i.id == id; });
    return found == m_indicators.cend() ? nullptr : &*found;
}

QVariantList IndicatorEngine::items() {
    ensureLoaded();
    QVariantList items;
    for (const Indicator &indicator : std::as_const(m_indicators)) {
        QVariantList params;
        for (const QJsonValue &entry : indicator.params) {
            QVariantMap param = entry.toObject().toVariantMap();
            param["value"] = value(indicator.id, entry.toObject()).toVariant();
            params << param;
        }
        items << QVariantMap{{"id", indicator.id}, {"name", indicator.name}, {"error", indicator.error},
                             {"enabled", enabled(indicator.id)}, {"custom", indicator.user},
                             {"overridden", indicator.builtin && indicator.user},
                             {"timeframes", timeframes(indicator.id).toVariantList()}, {"params", params}};
    }
    return items;
}

bool IndicatorEngine::anyEnabled() const {
    return std::any_of(m_indicators.begin(), m_indicators.end(), [this](const Indicator &i) { return enabled(i.id); });
}

QVector<IndicatorOutput> IndicatorEngine::evaluate(const QVector<CandleBar> &bars, ChartPeriod period) {
    const auto wanted = [&](const Indicator &i) { return enabled(i.id) && timeframesContains(i.id, period); };
    if (bars.isEmpty() || std::none_of(m_indicators.cbegin(), m_indicators.cend(), wanted))
        return {};
    ensureLoaded();
    QHash<QString, QList<double>> columns;
    if (std::any_of(m_indicators.cbegin(), m_indicators.cend(), [&](const Indicator &i) { return i.user && wanted(i); })) {
        const auto column = [&](const char *name, auto field) {
            QList<double> &values = columns[name];
            values.reserve(bars.size());
            for (const CandleBar &bar : bars)
                values << double(bar.*field);
        };
        column("open", &CandleBar::open);
        column("high", &CandleBar::high);
        column("low", &CandleBar::low);
        column("close", &CandleBar::close);
        column("volume", &CandleBar::volume);
        column("time", &CandleBar::timestamp);
    }
    QVector<IndicatorOutput> outputs;
    for (const Indicator &indicator : std::as_const(m_indicators)) {
        if (!wanted(indicator))
            continue;
        outputs << (indicator.user ? run(indicator, columns, bars.size()) : runBuiltin(indicator, bars));
        // The engine doesn't see how much memory the lists it holds take.
        if (indicator.user && ++m_jsRuns % 32 == 0)
            m_engine->collectGarbage();
    }
    return outputs;
}

QJsonObject IndicatorEngine::values(const Indicator &indicator) const {
    QJsonObject values;
    for (const QJsonValue &entry : indicator.params)
        values[entry["key"].toString()] = value(indicator.id, entry.toObject());
    return values;
}

IndicatorOutput IndicatorEngine::runBuiltin(const Indicator &indicator, const QVector<CandleBar> &bars) const {
    IndicatorOutput output{indicator.id, indicator.name, {}, {}};
    const QJsonObject params = values(indicator);
    const auto close = [&](qsizetype i) { return bars[i].close; };
    const auto add = [&](const QString &label, const QList<double> &values, const QJsonValue &color) -> IndicatorPlot & {
        IndicatorPlot plot;
        plot.label = label;
        plot.values = values;
        if (color.isDouble())
            plot.colorIndex = color.toInt();
        else
            plot.color = hexColor(color.toString());
        plot.width = params["width"].toDouble();
        output.plots << plot;
        return output.plots.last();
    };
    if (indicator.id == "ma") {
        QList<int> periods;
        output.error = readPeriods(params["periods"].toString(), periods);
        if (!output.error.isEmpty())
            return output;
        const bool exponential = params["method"] == "EMA";
        const QJsonArray colors = params["colors"].toArray();
        for (qsizetype i = 0; i < periods.size(); ++i)
            add((exponential ? "E" : "") + QString::number(periods[i]),
                exponential ? emaOf(bars.size(), close, periods[i]) : smaOf(bars.size(), close, periods[i]), colors[i % colors.size()]);
    } else {
        const int period = params["period"].toInt();
        const double multiplier = params["multiplier"].toDouble();
        const QJsonValue color = params["color"];
        const QList<double> mid = smaOf(bars.size(), close, period);
        QList<double> upper = stdevOf(bars.size(), close, period);
        QList<double> lower(bars.size());
        for (qsizetype i = 0; i < bars.size(); ++i) {
            const double distance = multiplier * upper[i];
            upper[i] = mid[i] + distance;
            lower[i] = mid[i] - distance;
        }
        IndicatorPlot &band = add({}, upper, color);
        band.kind = IndicatorPlot::Kind::Band;
        band.values2 = lower;
        band.width = IndicatorPlot().width; // boll.js gives it none.
        add("UP", upper, color);
        add("MB", mid, color);
        add("DN", lower, color);
    }
    hidePlots(output.plots, m_state[indicator.id]["hiddenSeries"].toArray());
    return output;
}

IndicatorOutput IndicatorEngine::run(const Indicator &indicator, const QHash<QString, QList<double>> &columns, qsizetype size) {
    IndicatorOutput output{indicator.id, indicator.name, indicator.error, {}};
    if (!output.error.isEmpty())
        return output;
    // Each script gets its own, as it may write to them.
    QJSValue bars = m_engine->newObject();
    for (auto column = columns.begin(); column != columns.end(); ++column)
        bars.setProperty(column.key(), m_engine->toScriptValue(column.value()));

    const auto fail = [&](const QString &error) {
        output.error = error;
        output.plots.clear();
        return output;
    };
    const QJSValue result = indicator.compute.call({bars, m_engine->toScriptValue(values(indicator)), m_engine->newQObject(&m_ta)});
    if (result.isError())
        return fail(describe(result, indicator.id));
    if (!result.isArray())
        return fail("compute() has to return an array");
    const quint32 count = result.property("length").toUInt();
    for (quint32 i = 0; i < count; ++i) {
        const QJSValue entry = result.property(i);
        const QString type = entry.property("type").toString();
        IndicatorPlot plot;
        if (type != "line" && type != "band")
            return fail(QString("Plot %1: the type has to be \"line\" or \"band\"").arg(i));
        plot.kind = type == "band" ? IndicatorPlot::Kind::Band : IndicatorPlot::Kind::Line;
        if (!readValues(entry.property("values"), size, plot.values))
            return fail(QString("Plot %1: values has to be an array of %2, one for each bar").arg(i).arg(size));
        if (plot.kind == IndicatorPlot::Kind::Band && !readValues(entry.property("values2"), size, plot.values2))
            return fail(QString("Plot %1: values2 has to be an array of %2, one for each bar").arg(i).arg(size));
        if (const QJSValue label = entry.property("label"); !label.isUndefined() && !label.isNull())
            plot.label = label.toString();
        const QJSValue color = entry.property("color");
        if (color.isNumber())
            plot.colorIndex = ((color.toInt() % paletteSize) + paletteSize) % paletteSize;
        else if (plot.color = hexColor(color.toString()); !plot.color.isValid())
            plot.colorIndex = int(i % paletteSize);
        if (const double width = entry.property("width").toNumber(); std::isfinite(width))
            plot.width = std::clamp(width, 0.5, 4.0);
        output.plots << plot;
    }
    hidePlots(output.plots, std::as_const(m_state)[indicator.id]["hiddenSeries"].toArray());
    return output;
}

bool IndicatorEngine::writeScript(const QString &path, const QByteArray &source) {
    QDir().mkpath(m_userDirectory);
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(source) >= 0 && file.commit()) {
        reloadScripts();
        return true;
    }
    setScriptError(tr("The script can't be saved: %1").arg(file.errorString()));
    return false;
}

bool IndicatorEngine::openScript(const QString &path) {
    const bool opened = m_launchEditor(path);
    setScriptError(opened ? QString() : tr("No editor could be started for %1").arg(path));
    return opened;
}

bool IndicatorEngine::editScript(const QString &id) {
    const Indicator *indicator = find(id);
    if (!indicator || m_userDirectory.isEmpty())
        return false;
    const QString path = userPath(id);
    if (!indicator->user) {
        QFile builtin(indicator->path);
        // Not yet noticed, when the file is there after all.
        if (!QFileInfo::exists(path) && (!builtin.open(QIODevice::ReadOnly) || !writeScript(path, builtin.readAll())))
            return false;
    }
    return openScript(path);
}

void IndicatorEngine::resetScript(const QString &id) {
    const Indicator *indicator = find(id);
    if (!indicator || !indicator->builtin || !indicator->user)
        return;
    const QString path = indicator->path;
    // Qt says it did when it could only copy the file there, not remove it.
    const bool moved = QFile::moveToTrash(path) && !QFileInfo::exists(path);
    setScriptError(moved ? QString() : tr("%1 can't be moved to the trash").arg(path));
    if (moved)
        reloadScripts();
}

QString IndicatorEngine::newScript() {
    if (m_userDirectory.isEmpty())
        return {};
    QString id = "custom";
    for (int i = 2; QFileInfo::exists(userPath(id)); ++i)
        id = "custom-" + QString::number(i);
    if (!writeScript(userPath(id), scriptTemplate))
        return {};
    openScript(userPath(id));
    return id;
}

// ---- Settings ----

QJsonArray IndicatorEngine::timeframes(const QString &id) const {
    const QJsonValue saved = m_state[id]["timeframes"];
    if (saved.isArray())
        return saved.toArray();
    QJsonArray all;
    for (int period = int(ChartPeriod::Min5); period <= int(ChartPeriod::Month); ++period)
        all << period;
    return all;
}

QJsonValue IndicatorEngine::value(const QString &id, const QJsonObject &param) const {
    const QJsonValue saved = settled(param, m_state[id]["params"][param["key"].toString()]);
    return saved.isUndefined() ? param["default"] : saved;
}

void IndicatorEngine::toggle(const QString &id) {
    if (!find(id))
        return;
    QJsonObject state = m_state[id].toObject();
    state["enabled"] = !enabled(id);
    update(id, state);
}

void IndicatorEngine::toggleTimeframe(const QString &id, int period) {
    if (!find(id) || period < int(ChartPeriod::Min5) || period > int(ChartPeriod::Month))
        return;
    const QJsonArray before = timeframes(id);
    QJsonArray after;
    for (int each = int(ChartPeriod::Min5); each <= int(ChartPeriod::Month); ++each)
        if (before.contains(each) != (each == period))
            after << each;
    QJsonObject state = m_state[id].toObject();
    state["timeframes"] = after;
    update(id, state);
}

void IndicatorEngine::setParam(const QString &id, const QString &key, const QJsonValue &wanted) {
    ensureLoaded();
    const Indicator *indicator = find(id);
    if (!indicator)
        return;
    for (const QJsonValue &entry : indicator->params) {
        const QJsonObject param = entry.toObject();
        const QJsonValue value = settled(param, wanted);
        if (param["key"] != key || value.isUndefined() || value == this->value(id, param))
            continue;
        QJsonObject state = m_state[id].toObject();
        QJsonObject params = state["params"].toObject();
        if (value == param["default"])
            params.remove(key);
        else
            params[key] = value;
        state["params"] = params;
        update(id, state);
        return;
    }
}

void IndicatorEngine::toggleSeries(const QString &id, const QString &label) {
    if (!find(id) || label.isEmpty())
        return;
    QJsonObject state = m_state[id].toObject();
    QJsonArray hidden = state["hiddenSeries"].toArray();
    const auto found = std::find(hidden.begin(), hidden.end(), QJsonValue(label));
    if (found == hidden.end())
        hidden << label;
    else
        hidden.erase(found);
    state["hiddenSeries"] = hidden;
    update(id, state);
}

void IndicatorEngine::resetParams(const QString &id) {
    if (!find(id))
        return;
    QJsonObject state = m_state[id].toObject();
    state.remove("params");
    state.remove("timeframes");
    state.remove("hiddenSeries");
    update(id, state);
}

void IndicatorEngine::loadState() {
    QFile file(m_statePath);
    if (m_statePath.isEmpty() || !file.exists())
        return;
    const bool opened = file.open(QIODevice::ReadOnly);
    const QJsonDocument saved = QJsonDocument::fromJson(opened ? file.readAll() : QByteArray());
    file.close();
    if (saved.isObject()) {
        m_state = saved.object();
        return;
    }
    // Set aside like a broken watchlist; if even that fails, nothing is saved.
    if (!file.rename(m_statePath + ".broken-" + QString::number(QDateTime::currentSecsSinceEpoch())))
        m_statePath.clear();
    setStorageError(tr("The saved indicator settings can't be read"));
}

void IndicatorEngine::update(const QString &id, const QJsonObject &state) {
    m_state[id] = state;
    if (!m_statePath.isEmpty()) {
        QSaveFile file(m_statePath);
        setStorageError(saveJson(file, m_state) ? QString() : tr("The indicator settings can't be saved: %1").arg(file.errorString()));
    }
    emit changed();
}

void IndicatorEngine::setStorageError(const QString &error) {
    if (error == m_storageError)
        return;
    m_storageError = error;
    emit storageErrorChanged("indicators", error);
}
