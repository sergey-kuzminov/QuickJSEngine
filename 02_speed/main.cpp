// QJSEngine (Qt V4) vs QQuickJSEngine (quickjs-ng) benchmark.
//
// Methodology (validated on x86 desktop / x86 office / ARM64 1GB / ARMv7 512MB):
//  - fresh engines per test: bounds peak RSS, isolates tests
//  - interleaved samples (A,B / B,A): thermal drift hits both engines equally
//  - one untimed warm-up per test: JIT compilation stays out of measurements
//  - time-calibrated tests: per-engine iteration count targeting ~400 ms samples
//  - bridge method calls are hoisted ("const m = obj.method" before the loop):
//    QJSEngine allocates a Heap::QObjectMethod (~97 B) on every method property
//    lookup, never collected by automatic GC (OOM on low-RAM boards); hoisting
//    removes it and speeds calls up ~1.9x. Same pattern for both engines.
//  - per-sample memory peaks: RSS sampling thread (5 ms) around each sample
//  - median of N runs; spread = (max-min)/median

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QDebug>
#include <QObject>
#include <QSysInfo>
#include <QVector>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QHash>
#include <QList>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QProcessEnvironment>
#include <QDateTime>
#include <functional>
#include <cmath>
#include <algorithm>
#include <vector>
#include <chrono>
#include <thread>
#include <atomic>
#include <memory>

#ifndef SKIP_QT_BENCHMARK
#include <QJSEngine>
#include <QJSValue>
#endif

#ifdef __linux__
#include <malloc.h>
#include <fstream>
#include <string>
#endif

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

#define BENCH_STRINGIFY2(x) #x
#define BENCH_STRINGIFY(x) BENCH_STRINGIFY2(x)
#if defined(__clang__)
#define BENCH_COMPILER "Clang " BENCH_STRINGIFY(__clang_major__) "." BENCH_STRINGIFY(__clang_minor__)
#elif defined(__GNUC__)
#define BENCH_COMPILER "GCC " BENCH_STRINGIFY(__GNUC__) "." BENCH_STRINGIFY(__GNUC_MINOR__)
#elif defined(_MSC_VER)
#define BENCH_COMPILER "MSVC " BENCH_STRINGIFY(_MSC_VER)
#else
#define BENCH_COMPILER "unknown compiler"
#endif

#include "QuickJSEngine.h"

// =================================================================================
// Configuration (CLI-overridable)
// =================================================================================

static int g_runs = 5;             // timed samples per test
static bool g_verbose = false;     // per-sample debug rows in the CSV
static bool g_runQt = true;
static bool g_runQuick = true;

static int g_scriptErrorsQt = 0;
static int g_scriptErrorsQuick = 0;

static const double kCalibTargetMs = 400.0;   // target sample duration for calibrated tests

// =================================================================================
// Memory helpers
// =================================================================================

static size_t currentRSSKB()
{
#ifdef __linux__
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            size_t pos = line.find_first_of("0123456789");
            if (pos != std::string::npos) return std::stoul(line.substr(pos));
        }
    }
    return 0;
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return pmc.WorkingSetSize / 1024;
    return 0;
#else
    return 0;
#endif
}

static void trimMemory()
{
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

static void quietPeriod(int ms = 150)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// Samples process RSS every 5 ms while running; reports the maximum seen.
// Gives true per-sample peaks (RSS snapshots and process-lifetime HWM cannot).
class MemoryMonitor
{
public:
    MemoryMonitor() = default;
    ~MemoryMonitor() { stop(); }
    MemoryMonitor(const MemoryMonitor&) = delete;
    MemoryMonitor& operator=(const MemoryMonitor&) = delete;

    void start()
    {
        if (m_running.exchange(true))
            return;
        m_maxKB.store(0);
        m_stop.store(false);
        m_thread = std::thread([this] {
            while (!m_stop.load(std::memory_order_relaxed)) {
                const size_t kb = currentRSSKB();
                size_t prev = m_maxKB.load(std::memory_order_relaxed);
                while (kb > prev && !m_maxKB.compare_exchange_weak(prev, kb)) {}
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
    }

    size_t stop()
    {
        if (!m_running.exchange(false))
            return m_maxKB.load();
        m_stop.store(true);
        if (m_thread.joinable())
            m_thread.join();
        return m_maxKB.load();
    }

private:
    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stop{false};
    std::atomic<size_t> m_maxKB{0};
};

// =================================================================================
// Test objects
// =================================================================================

class TestObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(int value READ value WRITE setValue NOTIFY valueChanged)
    Q_PROPERTY(QString rusName READ rusName WRITE setRusName NOTIFY rusNameChanged)
public:
    explicit TestObject(QObject* parent = nullptr) : QObject(parent), m_value(0), m_child(nullptr) {
        if (!parent) m_child = new TestObject(this);
    }
    int value() const { return m_value; }
    void setValue(int val) { if (m_value != val) { m_value = val; emit valueChanged(val); } }
    const QString& rusName() const { return m_rusName; }
    // NOTIFY guard (r5): the property-write benchmark stores a constant, so
    // the setter body must not emit on every call (value/setValue already
    // had this guard; rusName did not).
    void setRusName(const QString& val) { if (m_rusName == val) return; m_rusName = val; emit rusNameChanged(); }

    Q_INVOKABLE int add(int a, int b) { return a + b; }
    // Same-name overloads for the dispatch benchmark: one int, one double,
    // one string parameter.
    Q_INVOKABLE int pick(int v) { return v + 1; }
    Q_INVOKABLE int pick(double v) { return static_cast<int>(v) + 2; }
    Q_INVOKABLE int pick(const QString& v) { return v.size() + 3; }
    // Direction decomposition (r5): sinkVariant measures the JS -> QVariant
    // argument conversion (empty body, nothing returned); the getVariant*
    // sources measure the QVariant -> JS return conversion from prebuilt
    // members (return-by-value is a cheap refcount bump, like getList32).
    // The old round-trip cases (echoVariant) mixed both directions in one
    // number and hid where the cost sits.
    Q_INVOKABLE void sinkVariant(QVariant v) { Q_UNUSED(v); }
    // Typed sink (r6): the StringList JS->C++ case passes a real JS array
    // into a QStringList parameter, so the measured work is the typed
    // argument conversion rather than the QVariant bridge.
    Q_INVOKABLE void sinkStringList(QStringList l) { Q_UNUSED(l); }
    // Typed container sinks (r21): QJSEngine hands a JS object or array to a
    // QVariant-typed parameter as QVariant(QJSValue) - a wrap, not a
    // conversion (qtdeclarative fe6d4eb). The "consume" rows force both
    // engines to build the real container; the "(wrap)" rows stay
    // informational, like the StringList C++ -> JS pair.
    Q_INVOKABLE void sinkVariantMap(QVariantMap m) { Q_UNUSED(m); }
    Q_INVOKABLE void sinkVariantList(QVariantList l) { Q_UNUSED(l); }
    Q_INVOKABLE QVariant getVariantString() const { return m_variantString; }
    Q_INVOKABLE QVariant getVariantMap() const { return m_variantMap; }
    Q_INVOKABLE QVariant getVariantList() const { return m_variantList; }
    Q_INVOKABLE QObject* getChild() const { return m_child; }
    // QObject argument sink: the "QObject* arg" row passes the child's
    // wrapper, so the measured work is the JS wrapper -> QObject* conversion.
    Q_INVOKABLE int sinkObject(QObject* o) { return o ? 1 : 0; }
    // Prebuilt lists: measure the C++ -> JS conversion only, no per-call
    // list construction (return-by-value is a cheap refcount bump).
    Q_INVOKABLE QVariantList getList32() const { return m_list32; }
    Q_INVOKABLE QStringList getStrList16() const { return m_strList16; }

signals:
    void valueChanged(int newValue);
    void rusNameChanged();

private:
    int m_value = 0;
    QString m_rusName = "Привет, мир! Это тестовая строка на русском языке.";
    TestObject* m_child;
    // Payloads mirrored by the JS literals in the QVariant direction cases,
    // so JS->C++ and C++->JS rows measure the same data shape.
    QString m_variantString = QStringLiteral("test string");
    QVariantMap m_variantMap = {
        {QStringLiteral("userId"), 42},
        {QStringLiteral("userName"), QStringLiteral("ivan")},
        {QStringLiteral("active"), true},
        {QStringLiteral("score"), 3.5},
    };
    QVariantList m_variantList = { 1, 2, 3, 4, 5, 6, 7, 8 };
    QVariantList m_list32 = QVariantList{
        0, 1, QStringLiteral("two"), 3.5, true, 5, QStringLiteral("six"), 7,
        8, 9, QStringLiteral("ten"), 11.5, false, 13, QStringLiteral("fourteen"), 15,
        16, 17, QStringLiteral("eighteen"), 19.5, true, 21, QStringLiteral("twenty-two"), 23,
        24, 25, QStringLiteral("twenty-six"), 27.5, false, 29, QStringLiteral("thirty"), 31 };
    QStringList m_strList16 = {
        QStringLiteral("alpha"), QStringLiteral("beta"), QStringLiteral("gamma"), QStringLiteral("delta"),
        QStringLiteral("epsilon"), QStringLiteral("zeta"), QStringLiteral("eta"), QStringLiteral("theta"),
        QStringLiteral("iota"), QStringLiteral("kappa"), QStringLiteral("lambda"), QStringLiteral("mu"),
        QStringLiteral("nu"), QStringLiteral("xi"), QStringLiteral("omicron"), QStringLiteral("pi") };
};

class HeavyTestObject : public QObject {
    Q_OBJECT
public:
    explicit HeavyTestObject(QObject* parent = nullptr) : QObject(parent) {}

#define HEAVY_PROP(i) \
    Q_PROPERTY(int prop##i READ getProp##i WRITE setProp##i) \
        int m_prop##i = 0; \
        int getProp##i() const { return m_prop##i; } \
        void setProp##i(int v) { m_prop##i = v; }

    HEAVY_PROP(0) HEAVY_PROP(1) HEAVY_PROP(2) HEAVY_PROP(3) HEAVY_PROP(4)
        HEAVY_PROP(5) HEAVY_PROP(6) HEAVY_PROP(7) HEAVY_PROP(8) HEAVY_PROP(9)
        HEAVY_PROP(10) HEAVY_PROP(11) HEAVY_PROP(12) HEAVY_PROP(13) HEAVY_PROP(14)
        HEAVY_PROP(15) HEAVY_PROP(16) HEAVY_PROP(17) HEAVY_PROP(18) HEAVY_PROP(19)
        HEAVY_PROP(20) HEAVY_PROP(21) HEAVY_PROP(22) HEAVY_PROP(23) HEAVY_PROP(24)
        HEAVY_PROP(25) HEAVY_PROP(26) HEAVY_PROP(27) HEAVY_PROP(28) HEAVY_PROP(29)
        HEAVY_PROP(30) HEAVY_PROP(31) HEAVY_PROP(32) HEAVY_PROP(33) HEAVY_PROP(34)
        HEAVY_PROP(35) HEAVY_PROP(36) HEAVY_PROP(37) HEAVY_PROP(38) HEAVY_PROP(39)

#define HEAVY_METHOD(i) \
        Q_INVOKABLE int method##i(int v) { return v + i; }

    HEAVY_METHOD(0) HEAVY_METHOD(1) HEAVY_METHOD(2) HEAVY_METHOD(3) HEAVY_METHOD(4)
        HEAVY_METHOD(5) HEAVY_METHOD(6) HEAVY_METHOD(7) HEAVY_METHOD(8) HEAVY_METHOD(9)
        HEAVY_METHOD(10) HEAVY_METHOD(11) HEAVY_METHOD(12) HEAVY_METHOD(13) HEAVY_METHOD(14)
        HEAVY_METHOD(15) HEAVY_METHOD(16) HEAVY_METHOD(17) HEAVY_METHOD(18) HEAVY_METHOD(19)
        HEAVY_METHOD(20) HEAVY_METHOD(21) HEAVY_METHOD(22) HEAVY_METHOD(23) HEAVY_METHOD(24)
        HEAVY_METHOD(25) HEAVY_METHOD(26) HEAVY_METHOD(27) HEAVY_METHOD(28) HEAVY_METHOD(29)
        HEAVY_METHOD(30) HEAVY_METHOD(31) HEAVY_METHOD(32) HEAVY_METHOD(33) HEAVY_METHOD(34)
        HEAVY_METHOD(35) HEAVY_METHOD(36) HEAVY_METHOD(37) HEAVY_METHOD(38) HEAVY_METHOD(39)
};

// =================================================================================
// Results
// =================================================================================

struct BenchResult {
    QString name;
    int weight = 0;
    bool calibrated = false;
    int iterations = 0;
    std::vector<double> samples;        // ms
    std::vector<double> samplePeaksMB;  // process RSS max during each sample
    double medianMs = 0;
    double spreadPct = 0;
    double peakMB = 0;                  // max over samples
    double retentionMB = 0;             // RSS delta after engines destroyed (process level)
    bool valid = false;
    double nsPerOp() const { return (valid && iterations > 0) ? medianMs * 1e6 / iterations : 0; }
};

class ResultsCollector {
public:
    void add(const QString& name, std::vector<double> samples, std::vector<double> peaks,
             int iterations, int weight, bool calibrated)
    {
        BenchResult r;
        r.name = name;
        r.weight = weight;
        r.calibrated = calibrated;
        r.iterations = iterations;
        r.samples = std::move(samples);
        r.samplePeaksMB = std::move(peaks);
        if (r.samples.empty()) { m_results.append(r); return; }
        std::vector<double> s = r.samples;
        std::sort(s.begin(), s.end());
        const size_t n = s.size();
        r.medianMs = (n % 2 == 1) ? s[n / 2] : (s[n / 2 - 1] + s[n / 2]) / 2.0;
        const double mn = s.front(), mx = s.back();
        r.medianMs = (r.medianMs > 0) ? r.medianMs : 1e-9;
        r.spreadPct = (mx - mn) / r.medianMs * 100.0;
        for (double p : r.samplePeaksMB) r.peakMB = std::max(r.peakMB, p);
        r.valid = true;
        m_results.append(r);
    }
    const QVector<BenchResult>& results() const { return m_results; }
    BenchResult& last() { return m_results.last(); }
private:
    QVector<BenchResult> m_results;
};

static QString fmtPerOp(double ns)
{
    if (ns <= 0) return QStringLiteral("N/A");
    if (ns < 1000.0) return QString::number(ns, 'f', 1) + QStringLiteral(" ns");
    if (ns < 1e6) return QString::number(ns / 1e3, 'f', 2) + QStringLiteral(" us");
    if (ns < 1e9) return QString::number(ns / 1e6, 'f', 2) + QStringLiteral(" ms");
    return QString::number(ns / 1e9, 'f', 2) + QStringLiteral(" s");
}

static QString joinDoubles(const std::vector<double>& v)
{
    QString out;
    for (double x : v) out += (out.isEmpty() ? QString() : QStringLiteral("|")) + QString::number(x, 'f', 1);
    return out;
}

// =================================================================================
// Engine adapters
// =================================================================================

struct BenchEngine {
    virtual ~BenchEngine() = default;
    virtual bool evaluate(const QString& script) = 0;
    virtual void registerGlobal(const QString& name, QObject* obj) = 0;
    virtual void wrap(QObject* obj) = 0;
    virtual void prepareCall() = 0;
    virtual double callOnce() = 0;
    virtual void collectGarbage() = 0;
    // Constructs and destroys n same-flavor engines: the constructor benchmark.
    // Configured like the owning adapter so the per-instance work matches.
    virtual void constructCycle(int n) = 0;
    // Eval-cache tuning for the cold/thrash cases; a no-op on engines without
    // a bytecode cache (Qt V4 always compiles, so warm == cold there).
    virtual void setEvalCacheEnabled(bool) {}
    virtual void setEvalCacheLimit(int) {}
    // C++ -> JS call with another argument count (prepareCall()/callOnce()
    // cover the two-argument shape); the function sums its int parameters.
    virtual void prepareCallN(int) {}
    virtual double callOnceN() { return 0; }
    // Property access from C++ on the global `obj` wrapper (int property).
    virtual void preparePropApi() {}
    virtual double readPropOnce() { return 0; }
    virtual void writePropOnce(int) {}
    // Cold method lookup: wrap a fresh 40-method object as the global `o` and
    // call every method once through the script function t(o) that
    // prepareManyMethods() installs; cleanupManyMethods() releases the objects.
    virtual void prepareManyMethods() {}
    virtual void coldLookupOnce() {}
    virtual void cleanupManyMethods() {}
};

// (function(p0, ..) { return p0 + p1 + .. }) with argc int parameters.
static QString makeCallScript(int argc)
{
    if (argc == 0) return QStringLiteral("(function() { return 3; })");
    QStringList params, terms;
    for (int i = 0; i < argc; ++i) {
        params << QStringLiteral("p%1").arg(i);
        terms << QStringLiteral("p%1").arg(i);
    }
    return QStringLiteral("(function(%1) { return %2; })").arg(params.join(QLatin1Char(',')), terms.join(QLatin1Char('+')));
}

#ifndef SKIP_QT_BENCHMARK
class QtBenchEngine : public BenchEngine {
public:
    QJSEngine engine;
    bool evaluate(const QString& script) override {
        QJSValue r = engine.evaluate(script);
        if (r.isError()) {
            ++g_scriptErrorsQt;
            qDebug().noquote() << "  >>> Qt SCRIPT ERROR:" << r.toString();
            return false;
        }
        return true;
    }
    void registerGlobal(const QString& name, QObject* obj) override {
        engine.globalObject().setProperty(name, engine.newQObject(obj));
        QJSEngine::setObjectOwnership(obj, QJSEngine::CppOwnership);
    }
    void wrap(QObject* obj) override { engine.newQObject(obj); }
    void prepareCall() override {
        m_fn = engine.evaluate(QStringLiteral("(function(a, b) { return a + b; })"));
        m_args = QJSValueList() << 1 << 2;
    }
    double callOnce() override { return m_fn.call(m_args).toNumber(); }
    void collectGarbage() override { engine.collectGarbage(); }
    void constructCycle(int n) override {
        for (int i = 0; i < n; ++i) { QJSEngine e; }
    }
    void prepareCallN(int argc) override {
        m_fnN = engine.evaluate(makeCallScript(argc));
        m_argsN.clear();
        for (int i = 0; i < argc; ++i) m_argsN << QJSValue(i + 1);
    }
    double callOnceN() override { return m_fnN.call(m_argsN).toNumber(); }
    void preparePropApi() override { m_objVal = engine.globalObject().property(QStringLiteral("obj")); }
    double readPropOnce() override { return m_objVal.property(QStringLiteral("value")).toNumber(); }
    void writePropOnce(int v) override { m_objVal.setProperty(QStringLiteral("value"), QJSValue(v)); }
    void prepareManyMethods() override {
        m_coldParent = std::make_unique<QObject>();
        evaluate(QStringLiteral("function t(o) { o.method0(1); o.method1(1); o.method2(1); o.method3(1); o.method4(1);"
                                " o.method5(1); o.method6(1); o.method7(1); o.method8(1); o.method9(1);"
                                " o.method10(1); o.method11(1); o.method12(1); o.method13(1); o.method14(1);"
                                " o.method15(1); o.method16(1); o.method17(1); o.method18(1); o.method19(1);"
                                " o.method20(1); o.method21(1); o.method22(1); o.method23(1); o.method24(1);"
                                " o.method25(1); o.method26(1); o.method27(1); o.method28(1); o.method29(1);"
                                " o.method30(1); o.method31(1); o.method32(1); o.method33(1); o.method34(1);"
                                " o.method35(1); o.method36(1); o.method37(1); o.method38(1); o.method39(1); } 1;"));
    }
    void coldLookupOnce() override {
        auto* o = new HeavyTestObject(m_coldParent.get());
        engine.globalObject().setProperty(QStringLiteral("o"), engine.newQObject(o));
        QJSEngine::setObjectOwnership(o, QJSEngine::CppOwnership);
        evaluate(QStringLiteral("t(o)"));
    }
    void cleanupManyMethods() override {
        m_coldParent.reset();
        evaluate(QStringLiteral("o = undefined; 1;"));
    }
private:
    QJSValue m_fn;
    QJSValueList m_args;
    QJSValue m_fnN;
    QJSValueList m_argsN;
    QJSValue m_objVal;
    std::unique_ptr<QObject> m_coldParent;
};
#endif

class QuickBenchEngine : public BenchEngine {
public:
    QQuickJSEngine engine;
    QuickBenchEngine() {
        engine.setMemoryLimit(0);
        engine.setMaxStackSize(0);
        engine.setExecutionTimeoutMs(0);
    }
    // Before member destruction, so the args release JSValues on a live engine.
    ~QuickBenchEngine() override { delete m_callArgs; delete m_callArgsN; }
    bool evaluate(const QString& script) override {
        QQuickJSValue r = engine.evaluate(script);
        if (r.isError()) {
            ++g_scriptErrorsQuick;
            qDebug().noquote() << "  >>> QuickJS SCRIPT ERROR:" << r.toString();
            return false;
        }
        return true;
    }
    void registerGlobal(const QString& name, QObject* obj) override {
        engine.globalObject().setProperty(name, engine.newQObject(obj));
    }
    void wrap(QObject* obj) override { engine.newQObject(obj); }
    void prepareCall() override {
        m_fn = engine.evaluate(QStringLiteral("(function(a, b) { return a + b; })"));
        delete m_callArgs;
        QQuickJSValue arg1(&engine, engine.toJSValue(QVariant(1)), true);
        QQuickJSValue arg2(&engine, engine.toJSValue(QVariant(2)), true);
        m_callArgs = new QList<QQuickJSValue>{arg1, arg2};
    }
    double callOnce() override { return m_fn.call(*m_callArgs).toDouble(); }
    void collectGarbage() override { engine.collectGarbage(); }
    void prepareCallN(int argc) override {
        m_fnN = engine.evaluate(makeCallScript(argc));
        delete m_callArgsN;
        m_callArgsN = new QList<QQuickJSValue>;
        for (int i = 0; i < argc; ++i)
            m_callArgsN->append(QQuickJSValue(&engine, engine.toJSValue(QVariant(i + 1)), true));
    }
    double callOnceN() override { return m_fnN.call(*m_callArgsN).toDouble(); }
    void preparePropApi() override { m_objVal = engine.globalObject().property(QStringLiteral("obj")); }
    double readPropOnce() override { return m_objVal.property(QStringLiteral("value")).toDouble(); }
    void writePropOnce(int v) override { m_objVal.setProperty(QStringLiteral("value"), QVariant(v)); }
    void prepareManyMethods() override {
        m_coldParent = std::make_unique<QObject>();
        evaluate(QStringLiteral("function t(o) { o.method0(1); o.method1(1); o.method2(1); o.method3(1); o.method4(1);"
                                " o.method5(1); o.method6(1); o.method7(1); o.method8(1); o.method9(1);"
                                " o.method10(1); o.method11(1); o.method12(1); o.method13(1); o.method14(1);"
                                " o.method15(1); o.method16(1); o.method17(1); o.method18(1); o.method19(1);"
                                " o.method20(1); o.method21(1); o.method22(1); o.method23(1); o.method24(1);"
                                " o.method25(1); o.method26(1); o.method27(1); o.method28(1); o.method29(1);"
                                " o.method30(1); o.method31(1); o.method32(1); o.method33(1); o.method34(1);"
                                " o.method35(1); o.method36(1); o.method37(1); o.method38(1); o.method39(1); } 1;"));
    }
    void coldLookupOnce() override {
        auto* o = new HeavyTestObject(m_coldParent.get());
        engine.globalObject().setProperty(QStringLiteral("o"), engine.newQObject(o));
        evaluate(QStringLiteral("t(o)"));
    }
    void cleanupManyMethods() override {
        m_coldParent.reset();
        evaluate(QStringLiteral("o = undefined; 1;"));
    }
    void setEvalCacheEnabled(bool enabled) override { engine.setEvalCacheEnabled(enabled); }
    void setEvalCacheLimit(int limit) override { engine.setEvalCacheLimit(limit); }
    void constructCycle(int n) override {
        // Same configuration as this adapter's constructor. The stack-guard
        // calibration is warm by the time any benchmark runs (the adapter
        // engines were built first and the calibration is cached per
        // process), so this measures the steady-state multi-engine cost the
        // cache exists for - not the one-time probe.
        for (int i = 0; i < n; ++i) {
            QQuickJSEngine e;
            e.setMemoryLimit(0);
            e.setMaxStackSize(0);
            e.setExecutionTimeoutMs(0);
        }
    }
private:
    QQuickJSValue m_fn;
    QList<QQuickJSValue>* m_callArgs = nullptr;
    QQuickJSValue m_fnN;
    QList<QQuickJSValue>* m_callArgsN = nullptr;
    QQuickJSValue m_objVal;
    std::unique_ptr<QObject> m_coldParent;
};

// =================================================================================
// Bench cases
// =================================================================================

struct BenchCase {
    const char* name;
    // 0 = informational/diagnostic: the row is printed and exported to the
    // CSV, but excluded from BOTH aggregates (relative score and throughput
    // index). Reserve it for rare or synthetic scenarios tracked only for
    // regressions (engine ctor+dtor, eval-cache thrash); realistic cases
    // carry a real weight.
    int weight;
    int defaultN;
    bool calibrated;                                  // per-engine n targeting ~400 ms
    std::function<void(BenchEngine&, int n)> body;
    std::function<void(BenchEngine&)> setup;          // per-sample setup (may be null)
    std::function<void(BenchEngine&)> cleanup;        // per-sample cleanup (may be null)
};

// Per-engine iteration count for ~targetMs per sample; two probe runs double
// as warm-up. Floor of defaultN/10 keeps samples long enough for stable timing.
static int calibrateOps(BenchEngine& eng, const BenchCase& tc, double targetMs)
{
    const int probe = std::max(1, tc.defaultN / 100);
    tc.body(eng, probe);
    QElapsedTimer t;
    t.start();
    tc.body(eng, probe);
    const double ms = t.nsecsElapsed() / 1e6;
    if (ms <= 0.01) return tc.defaultN;
    const int scaled = static_cast<int>(std::min(probe * targetMs / ms, 20000000.0));
    const int floorN = std::max(probe, tc.defaultN / 10);
    return std::max(floorN, scaled);
}

// One timed sample with a memory monitor; returns process RSS peak in KB.
static size_t sampleOnce(BenchEngine* active, BenchEngine* idle,
                         const BenchCase& tc, int n, std::vector<double>& samples)
{
    if (!active) return 0;
    if (idle && tc.cleanup) tc.cleanup(*idle);
    if (tc.setup) tc.setup(*active);
    quietPeriod();
    MemoryMonitor monitor;
    monitor.start();
    QElapsedTimer t;
    t.start();
    tc.body(*active, n);
    samples.push_back(t.nsecsElapsed() / 1e6);
    return monitor.stop();
}

static void printEngineLine(const char* label, const BenchResult& r)
{
    if (!r.valid) {
        qDebug().noquote() << QString("  %1: N/A").arg(label, -8);
        return;
    }
    qDebug().noquote() << QString("  %1: %2/op  (%3 ms @ n=%4, spread %5%, peak %6 MB)  [%7]")
                              .arg(label, -8).arg(fmtPerOp(r.nsPerOp()), -10).arg(r.medianMs, 0, 'f', 2)
                              .arg(r.iterations).arg(r.spreadPct, 0, 'f', 1)
                              .arg(r.peakMB, 0, 'f', 1).arg(joinDoubles(r.samples));
}

static void runCase(const BenchCase& tc,
                    BenchEngine* a, ResultsCollector& colA, const char* labelA,
                    BenchEngine* b, ResultsCollector* colB, const char* labelB)
{
    int nA = tc.calibrated && a ? calibrateOps(*a, tc, kCalibTargetMs) : tc.defaultN;
    int nB = tc.calibrated && b ? calibrateOps(*b, tc, kCalibTargetMs) : tc.defaultN;

    // Untimed warm-up for non-calibrated tests (calibrated ones warm up in probes).
    if (!tc.calibrated) {
        if (a) {
            if (tc.setup) tc.setup(*a);
            tc.body(*a, nA);
            if (tc.cleanup) tc.cleanup(*a);
        }
        if (b) {
            if (tc.setup) tc.setup(*b);
            tc.body(*b, nB);
            if (tc.cleanup) tc.cleanup(*b);
        }
    }

    std::vector<double> sA, sB, pA, pB;
    for (int run = 0; run < g_runs; ++run) {
        if (run % 2 == 0) {
            pA.push_back(sampleOnce(a, b, tc, nA, sA) / 1024.0);
            pB.push_back(sampleOnce(b, a, tc, nB, sB) / 1024.0);
        } else {
            pB.push_back(sampleOnce(b, a, tc, nB, sB) / 1024.0);
            pA.push_back(sampleOnce(a, b, tc, nA, sA) / 1024.0);
        }
    }

    if (tc.cleanup) {
        if (a) tc.cleanup(*a);
        if (b) tc.cleanup(*b);
    }

    const QString name = QString::fromLatin1(tc.name);
    if (a) colA.add(name, std::move(sA), std::move(pA), nA, tc.weight, tc.calibrated);
    if (b && colB) colB->add(name, std::move(sB), std::move(pB), nB, tc.weight, tc.calibrated);

    qDebug().noquote() << "";
    qDebug().noquote() << tc.name << (tc.calibrated ? "[calibrated]" : "");
    if (a) printEngineLine(labelA, colA.last());
    if (b && colB) printEngineLine(labelB, colB->last());
}

static QVector<BenchCase> buildCases(TestObject& obj)
{
    QVector<BenchCase> cases;

    // Sloppy-mode implicit globals: QJSEngine may not define `globalThis`.
    // Every setup disconnects all known callbacks first - no accumulation between samples.
    const QString sigCleanup = QStringLiteral(
        "try { obj.valueChanged.disconnect(__sigA); } catch(e) {}"
        "try { obj.valueChanged.disconnect(__sigB); } catch(e) {}"
        "try { obj.valueChanged.disconnect(__sigC); } catch(e) {}"
        "try { obj.valueChanged.disconnect(__sigD); } catch(e) {}");
    auto sigCleanFn = [sigCleanup](BenchEngine& e) { e.evaluate(sigCleanup); };
    auto gcHook = [](BenchEngine& e) { e.collectGarbage(); };

    auto add = [&](const char* name, int weight, int defaultN, bool calibrated,
                   std::function<void(BenchEngine&, int)> body,
                   std::function<void(BenchEngine&)> setup,
                   std::function<void(BenchEngine&)> cleanup)
    {
        BenchCase tc;
        tc.name = name;
        tc.weight = weight;
        tc.defaultN = defaultN;
        tc.calibrated = calibrated;
        tc.body = std::move(body);
        tc.setup = std::move(setup);
        tc.cleanup = std::move(cleanup);
        cases.append(tc);
    };

    // ---- Pure JS ----
    add("Math loop", 15, 10000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s=0; for(let i=0;i<%1;i++){ s+=i*2-1; } return s; } f();").arg(n));
        }, nullptr, nullptr);

    add("Function call overhead", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ return 1; } function g(){ let s=0; for(let i=0;i<%1;i++){ s+=f(); } return s; } g();").arg(n));
        }, nullptr, nullptr);

    add("Fibonacci (fib 30)", 5, 1, false,
        [](BenchEngine& e, int) {
            e.evaluate(QStringLiteral("function fib(n){ if(n<=1) return n; return fib(n-1)+fib(n-2); } fib(10); fib(30);"));
        }, nullptr, nullptr);

    add("Object creation", 10, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let o; for(let i=0;i<%1;i++){ o = {a:i, b:i+1}; } return o; } f();").arg(n));
        }, gcHook, gcHook);

    add("Array access", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let a=[]; for(let i=0;i<%1;i++) a.push(i); let s=0; for(let i=0;i<%2;i++) s+=a[i]; return s; } f();").arg(n).arg(n));
        }, gcHook, gcHook);

    // ---- Pure JS: monitoring workload (r5). Log parsing, JSON telemetry and
    // string munging are frequent operations for the embedding scenario and
    // were previously unmeasured (JSON only appeared in the leakgate
    // workload, untimed). ----
    // r7: the original r5 pattern was one ident group short for the two-dash
    // CLF line ("host - - [ts]"), so it never matched and the row measured
    // the anchored NO-match path - where the V4 Yarr JIT fails in ~96 ns
    // (anchor honored, one attempt) while quickjs-ng walks the start-position
    // retry loop (~1.3 us, 14x). The pattern below adds the authuser group
    // (9 result elements) and really matches; the post-loop check makes a
    // future silent regression to a non-matching pattern fail loudly through
    // the script_errors counter instead of skewing the table.
    add("Regex (log-line match)", 5, 200000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral(
                "function f(){"
                " const re = /^(\\S+) (\\S+) (\\S+) \\[(.+)\\] \"(\\w+) (\\S+) [^\"]*\" (\\d{3}) (\\d+)/;"
                " const line = '10.14.2.201 - - [12/Nov/2026:10:34:58 +0300] \"GET /api/v1/stats HTTP/1.1\" 200 5123';"
                " let r;"
                " for(let i=0;i<%1;i++){ r = re.exec(line); }"
                " if (!r || r.length !== 9) throw new Error('regex case no longer matches its line');"
                " return r; } f();").arg(n));
        }, gcHook, gcHook);

    add("JSON.parse (small)", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral(
                "function f(){"
                " const s = '{\"userId\":42,\"userName\":\"ivan\",\"active\":true,\"score\":3.5,\"tags\":[\"a\",\"b\"]}';"
                " let r;"
                " for(let i=0;i<%1;i++){ r = JSON.parse(s); }"
                " return r; } f();").arg(n));
        }, gcHook, gcHook);

    add("JSON.stringify (small)", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral(
                "function f(){"
                " const o = {userId:42, userName:'ivan', active:true, score:3.5, tags:['a','b']};"
                " let r;"
                " for(let i=0;i<%1;i++){ r = JSON.stringify(o); }"
                " return r; } f();").arg(n));
        }, gcHook, gcHook);

    add("String ops (split+join)", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral(
                "function f(){"
                " const s = '10.14.2.201 - - [12/Nov/2026:10:34:58 +0300] \"GET /api/v1/stats HTTP/1.1\" 200 5123';"
                " let r;"
                " for(let i=0;i<%1;i++){ r = s.split(' ').slice(0, 6).join('|'); }"
                " return r; } f();").arg(n));
        }, gcHook, gcHook);

    // ---- Bridge (hoisted method calls) ----
    add("C++ -> JS call", 15, 1000000, false,
        [](BenchEngine& e, int n) {
            for (int i = 0; i < n; ++i) e.callOnce();
        },
        [](BenchEngine& e) { e.prepareCall(); },
        nullptr);

    // The same call with other argument counts: the per-argument cost of the
    // C++ -> JS argument plumbing (the two-argument shape is the row above).
    static const QByteArray callNames[] = {"C++ -> JS call (0 args)", "C++ -> JS call (1 arg)",
                                           "C++ -> JS call (5 args)", "C++ -> JS call (10 args)"};
    const int callArgcs[] = {0, 1, 5, 10};
    for (int k = 0; k < 4; ++k) {
        const int argc = callArgcs[k];
        add(callNames[k].constData(), 5, 1000000, false,
            [](BenchEngine& e, int n) {
                for (int i = 0; i < n; ++i) e.callOnceN();
            },
            [argc](BenchEngine& e) { e.prepareCallN(argc); },
            nullptr);
    }

    add("JS -> C++ method (hoisted)", 15, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.add; let s=0; for(let i=0;i<%1;i++){ s+=m(i, i+1); } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // Same call without hoisting: every iteration pays the wrapper property
    // lookup again. The (hoisted) - (inline) delta is the per-call lookup
    // cost per engine; ad-hoc scripts usually sit closer to this row. The
    // old "Method cache" case was a near-duplicate of the hoisted row
    // (same body, different constants) and was removed in its favor.
    add("JS -> C++ method (inline)", 10, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s=0; for(let i=0;i<%1;i++){ s+=obj.add(i, i+1); } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // A QObject wrapper as a method argument, next to the other JS -> C++
    // method rows. The wrapper is hoisted, so the row is the JS -> QObject*
    // conversion alone; Identity (below) creates the same wrapper.
    add("JS -> C++ method (QObject* arg)", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const c = obj.getChild(); const m = obj.sinkObject; let s=0; for(let i=0;i<%1;i++){ s+=m(c); } return s; } f();").arg(n));
        }, nullptr, nullptr);

    add("Wrapper cache (newQObject)", 5, 5000000, false,
        [&obj](BenchEngine& e, int n) {
            for (int i = 0; i < n; ++i) e.wrap(&obj);
        }, nullptr, nullptr);

    add("Identity (getChild)", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getChild; let r; for(let i=0;i<%1;i++){ r=m(); } return r; } f();").arg(n));
        }, nullptr, nullptr);
    // ---- Signals ----
    add("Signal emit, no listeners", 2, 5000000, false,
        [&obj](BenchEngine&, int n) {
            for (int i = 0; i < n; ++i) obj.setValue(i);
        }, sigCleanFn, sigCleanFn);

    add("Signal emit, 1 JS callback", 5, 1000000, false,
        [&obj](BenchEngine&, int n) {
            for (int i = 0; i < n; ++i) obj.setValue(i);
        },
        [sigCleanup](BenchEngine& e) {
            e.evaluate(sigCleanup + QStringLiteral("__sigA = function(v){}; obj.valueChanged.connect(__sigA);"));
        },
        sigCleanFn);

    add("Signal emit, 3 JS callbacks", 5, 1000000, false,
        [&obj](BenchEngine&, int n) {
            for (int i = 0; i < n; ++i) obj.setValue(i);
        },
        [sigCleanup](BenchEngine& e) {
            e.evaluate(sigCleanup + QStringLiteral(
                           "__sigB = function(v){}; __sigC = function(v){}; __sigD = function(v){};"
                           "obj.valueChanged.connect(__sigB);"
                           "obj.valueChanged.connect(__sigC);"
                           "obj.valueChanged.connect(__sigD);"));
        },
        sigCleanFn);

    // 90000 stays below the wrapper's 100k microtask drain limit per evaluate().
    add("Promise microtasks", 5, 90000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ for(let i=0;i<%1;i++){ Promise.resolve().then(v=>v); } } f();").arg(n));
        }, gcHook, gcHook);

    // ---- QVariant bridge, split by direction (r5; calibrated) ----
    // JS -> C++ (sink): the JS -> QVariant argument conversion is the call's
    // only variable work. The argument is built once per script, not per
    // iteration, so the sample is not diluted by JS object allocation.
    add("QVariant: String JS->C++", 5, 1000000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.sinkVariant; const a = 'test string'; for(let i=0;i<%1;i++){ m(a); } } f();").arg(n));
        }, gcHook, gcHook);

    // Container rows come in pairs (r21): through a QVariant parameter
    // QJSEngine wraps the JS value instead of converting it, so that row is
    // weight-0 information; the "consume" twin passes a typed parameter and
    // both engines convert.
    add("QVariant: Map JS->C++ (wrap)", 0, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.sinkVariant; const a = {userId: 42, userName: 'ivan', active: true, score: 3.5}; for(let i=0;i<%1;i++){ m(a); } } f();").arg(n));
        }, gcHook, gcHook);

    add("QVariant: Map JS->C++ consume", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.sinkVariantMap; const a = {userId: 42, userName: 'ivan', active: true, score: 3.5}; for(let i=0;i<%1;i++){ m(a); } } f();").arg(n));
        }, gcHook, gcHook);

    add("QVariant: List JS->C++ (wrap)", 0, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.sinkVariant; const a = [1,2,3,4,5,6,7,8]; for(let i=0;i<%1;i++){ m(a); } } f();").arg(n));
        }, gcHook, gcHook);

    add("QVariant: List JS->C++ consume", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.sinkVariantList; const a = [1,2,3,4,5,6,7,8]; for(let i=0;i<%1;i++){ m(a); } } f();").arg(n));
        }, gcHook, gcHook);

    // C++ -> JS (source): a prebuilt member returned as QVariant - the
    // QVariant -> JS conversion is the call's only variable work.
    add("QVariant: String C++->JS", 5, 1000000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getVariantString; let r; for(let i=0;i<%1;i++){ r=m(); } return r; } f();").arg(n));
        }, gcHook, gcHook);

    add("QVariant: Map C++->JS", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getVariantMap; let r; for(let i=0;i<%1;i++){ r=m(); } return r; } f();").arg(n));
        }, gcHook, gcHook);

    add("QVariant: List C++->JS", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getVariantList; let r; for(let i=0;i<%1;i++){ r=m(); } return r; } f();").arg(n));
        }, gcHook, gcHook);

    // Typed returns (listToJSArray / stringListToJSArray): the invokable
    // returns a prebuilt list, conversion is the call's only work.
    add("QVariant: List 32 C++ -> JS", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getList32; let r; for(let i=0;i<%1;i++){ r=m(); } return r; } f();").arg(n));
        }, gcHook, gcHook);

    // StringList split by consumption (r6). QJSEngine converts a
    // QStringList lazily: the value comes back as a QV4::Sequence wrapper
    // (one heap object sharing the QList; the elements are not touched),
    // and every r[j] materializes one element (a QVariant plus a V4
    // string). This wrapper converts eagerly: 16 JS strings plus the array
    // on every call. A wrap-only loop therefore measures "16 string
    // copies" against "one wrapper allocation" and flatters the lazy
    // converter; it stays as a weight-0 diagnostic that decomposes
    // conversion cost from access cost. The consume row is the realistic
    // pattern - the caller walks the list - and forces the lazy side to
    // materialize every element it reads.
    add("QVariant: StringList 16 C++ -> JS (wrap)", 0, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getStrList16; let r; for(let i=0;i<%1;i++){ r=m(); } return r; } f();").arg(n));
        }, gcHook, gcHook);

    add("QVariant: StringList 16 C++ -> JS consume", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.getStrList16; let s=0; for(let i=0;i<%1;i++){ const r=m(); for(let j=0;j<16;j++){ s+=r[j].length; } } return s; } f();").arg(n));
        }, gcHook, gcHook);

    // The same type in the other direction: a real JS array passed into a
    // QStringList parameter (the payload mirrors m_strList16). QV4
    // converts each element with a shallow QString copy; this wrapper
    // routes through the generic QVariant path (JS array -> QVariantList
    // -> QMetaType::convert), which deep-copies every string.
    add("QVariant: StringList 16 JS->C++", 5, 400000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = obj.sinkStringList; const a = ['alpha','beta','gamma','delta','epsilon','zeta','eta','theta','iota','kappa','lambda','mu','nu','xi','omicron','pi']; for(let i=0;i<%1;i++){ m(a); } } f();").arg(n));
        }, gcHook, gcHook);

    add("Property cache", 10, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s=0; for(let i=0;i<%1;i++){ s+=obj.value; } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // ---- Property writes (r5): the WRITE path was unmeasured. A constant
    // value keeps the NOTIFY guard silent after the first assignment, so the
    // sample is coercion + WriteProperty metacall, not signal emission (the
    // emit path is covered by the signal cases above). ----
    add("Property write (int)", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ for(let i=0;i<%1;i++){ obj.value = 42; } } f();").arg(n));
        }, nullptr, nullptr);

    // The same int property through the C++ API (QQuickJSValue::property /
    // setProperty on the wrapper). Weight 0 on the read: the JS-side rows above
    // already carry the property machinery; this line isolates the C++ entry.
    add("C++ property read (int)", 0, 1000000, false,
        [](BenchEngine& e, int n) {
            double sink = 0;
            for (int i = 0; i < n; ++i) sink += e.readPropOnce();
            if (sink < 0) qDebug() << sink;   // keeps the reads from being optimized away
        },
        [](BenchEngine& e) { e.preparePropApi(); },
        nullptr);

    add("C++ property write (int)", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            for (int i = 0; i < n; ++i) e.writePropOnce(i);
        },
        [](BenchEngine& e) { e.preparePropApi(); },
        nullptr);

    add("Property write (UTF string)", 5, 200000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const s = obj.rusName; for(let i=0;i<%1;i++){ obj.rusName = s; } } f();").arg(n));
        }, nullptr, nullptr);

    add("Negative cache", 5, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s; for(let i=0;i<%1;i++){ s=obj.nonExistentProp; } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // ---- Eval warm/cold pair (r5): the old single case measured only the
    // cache hit; the README scenario (dynamically generated strings) is a
    // permanent miss, where the QuickJS advantage shrinks to the compiler
    // race. Same script in both rows; Qt recompiles on every evaluate()
    // (no eval cache), so its warm and cold rows coincide by construction
    // and calibration bounds them. ----
    add("Eval warm (cache hit)", 5, 100000, true,
        [](BenchEngine& e, int n) {
            for (int i = 0; i < n; ++i) e.evaluate(QStringLiteral("var x = 1 + 1; obj.value;"));
        }, nullptr, nullptr);

    add("Eval cold (compile)", 5, 100000, true,
        [](BenchEngine& e, int n) {
            // Idempotent adapter call first, so the calibration probes also
            // measure the cold path (setup hooks run only per sample, after
            // calibration).
            e.setEvalCacheEnabled(false);
            for (int i = 0; i < n; ++i) e.evaluate(QStringLiteral("var x = 1 + 1; obj.value;"));
        }, nullptr,
        [](BenchEngine& e) { e.setEvalCacheEnabled(true); });

    // Weight 0 (diagnostic): the README tuning scenario left untuned - a big
    // cache limit fed unique strings. Every evaluate() misses and scans the
    // full 1024-entry cache before compiling; the row watches the miss-path
    // cost (scan + eviction), the number setEvalCacheLimit() exists to bound.
    add("Eval thrash (limit vs unique)", 0, 20000, true,
        [](BenchEngine& e, int n) {
            e.setEvalCacheLimit(1024);
            static const QVector<QString> pool = [] {
                // Equal-length scripts: the linear scan pays a real compare
                // against every cached entry, not just a length mismatch.
                // The number is written as 0x%1 because Qt's parser rejects
                // legacy octal literals (0000) that plain zero-padding
                // would produce.
                QVector<QString> v;
                v.reserve(4096);
                for (int i = 0; i < 4096; ++i)
                    v << QStringLiteral("var t%1 = 0x%2; obj.value;")
                              .arg(i, 4, 10, QLatin1Char('0'))
                              .arg(i, 4, 16, QLatin1Char('0'));
                return v;
            }();
            for (int i = 0; i < n; ++i) e.evaluate(pool[i % pool.size()]);
        }, nullptr,
        [](BenchEngine& e) { e.setEvalCacheLimit(DefaultEvalCacheLimit); });

    add("Wrapper churn (create/delete)", 5, 100000, false,
        [](BenchEngine& e, int n) {
            for (int i = 0; i < n; ++i) {
                TestObject* o = new TestObject();
                e.wrap(o);
                delete o;
            }
            e.collectGarbage();
        }, nullptr, nullptr);

    add("UTF property", 5, 100000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s=''; for(let i=0;i<%1;i++){ s=obj.rusName; } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // ---- Heavy object ----
    add("Heavy object (property reads)", 10, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s=0; for(let i=0;i<%1;i++){ s+=heavyObj.prop39; } return s; } f();").arg(n));
        }, nullptr, nullptr);

    add("Heavy object (method calls)", 10, 1000000, false,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ const m = heavyObj.method39; let s=0; for(let i=0;i<%1;i++){ s+=m(i); } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // Method lookup through the wrapper on every call (nothing hoisted),
    // round-robin over the 40 methods of the heavy object: the cost of the
    // wrapper's per-object method cache as the number of cached methods grows.
    // One op = one method call. Calibrated: V4 retains memory on every
    // string-keyed lookup, so a fixed count would grow without bound.
    add("QObject hot lookup (40 names)", 5, 1000000, true,
        [](BenchEngine& e, int n) {
            QString calls;
            for (int i = 0; i < 40; ++i) calls += QStringLiteral(" s+=heavyObj.method%1(i);").arg(i);
            e.evaluate(QStringLiteral("function f(){ let s=0; for(let i=0;i<%1;i+=40){%2} return s; } f();").arg(n).arg(calls));
        }, nullptr, nullptr);

    // Same-name overloads resolved per call: int / double / QString parameter,
    // each looked up through the wrapper. One op = three calls. Calibrated for
    // the same reason as the row above (V4 retains memory per call).
    add("QObject overloaded dispatch (3 overloads)", 5, 1000000, true,
        [](BenchEngine& e, int n) {
            e.evaluate(QStringLiteral("function f(){ let s=0; for(let i=0;i<%1;i++){ s+=obj.pick(1); s+=obj.pick(1.5); s+=obj.pick('x'); } return s; } f();").arg(n));
        }, nullptr, nullptr);

    // Cold lookup: wrap a fresh 40-method object and call every method once
    // (first access builds the method proxies). Weight 0: the per-object cost
    // is a startup-time number, tracked for regressions only. One op = one
    // object. Not calibrated: the calibration probes run the body before the
    // setup, and this row needs its setup (the script function and the
    // object holder).
    add("QObject cold lookup (40 methods)", 0, 4000, false,
        [](BenchEngine& e, int n) {
            for (int i = 0; i < n; ++i) e.coldLookupOnce();
        },
        [](BenchEngine& e) { e.prepareManyMethods(); },
        [](BenchEngine& e) { e.cleanupManyMethods(); });

    // Constructor cost, previously unmeasured. Weight 0: not part of the
    // weighted total, so the aggregate stays comparable across rounds; the
    // line exists to see regressions in the engine setup path (intrinsics
    // capture, class registration, guard anchoring) and the effect of the
    // process-wide calibration cache on the multi-engine scenario.
    add("Engine ctor+dtor", 0, 200, true,
        [](BenchEngine& e, int n) { e.constructCycle(n); }, nullptr, nullptr);

    return cases;
}

// =================================================================================
// Suite: fresh engines per test
// =================================================================================

static void runSuite(ResultsCollector& qtCol, ResultsCollector& quickCol)
{
    qDebug().noquote() << "========================================";
    qDebug().noquote() << "Benchmark: QJSEngine (Qt V4) vs QQuickJSEngine (quickjs-ng)";
    qDebug().noquote() << "Fresh engines per test; interleaved samples (A,B / B,A).";
    qDebug().noquote() << "========================================";

    TestObject obj;
    HeavyTestObject heavy;
    const QVector<BenchCase> cases = buildCases(obj);

    for (const BenchCase& tc : cases) {
        const double beforeMB = currentRSSKB() / 1024.0;

#ifndef SKIP_QT_BENCHMARK
        std::unique_ptr<QtBenchEngine> qtEng;
        if (g_runQt) {
            qtEng = std::make_unique<QtBenchEngine>();
            qtEng->registerGlobal(QStringLiteral("obj"), &obj);
            qtEng->registerGlobal(QStringLiteral("heavyObj"), &heavy);
        }
#endif
        std::unique_ptr<QuickBenchEngine> qjsEng;
        if (g_runQuick) {
            qjsEng = std::make_unique<QuickBenchEngine>();
            qjsEng->registerGlobal(QStringLiteral("obj"), &obj);
            qjsEng->registerGlobal(QStringLiteral("heavyObj"), &heavy);
        }

#ifndef SKIP_QT_BENCHMARK
        if (qtEng && qjsEng)
            runCase(tc, qtEng.get(), qtCol, "Qt V4", qjsEng.get(), &quickCol, "QuickJS");
        else if (qtEng)
            runCase(tc, qtEng.get(), qtCol, "Qt V4", nullptr, nullptr, nullptr);
        else if (qjsEng)
            runCase(tc, qjsEng.get(), quickCol, "QuickJS", nullptr, nullptr, nullptr);
#else
        if (qjsEng)
            runCase(tc, qjsEng.get(), quickCol, "QuickJS", nullptr, nullptr, nullptr);
#endif

        // Engines die here; measure process-level retention.
        trimMemory();
        quietPeriod(300);
        const double retentionMB = currentRSSKB() / 1024.0 - beforeMB;
#ifndef SKIP_QT_BENCHMARK
        if (g_runQt && !qtCol.results().isEmpty() && qtCol.last().name == QString::fromLatin1(tc.name))
            qtCol.last().retentionMB = retentionMB;
#endif
        if (g_runQuick && !quickCol.results().isEmpty() && quickCol.last().name == QString::fromLatin1(tc.name))
            quickCol.last().retentionMB = retentionMB;
        qDebug().noquote() << QString("    [mem] retention after test: %1 MB").arg(retentionMB, 0, 'f', 1);
    }
}

// =================================================================================
// Memory comparison phase (solo engine, monitored peaks)
// =================================================================================

struct EngineMemRecord {
    QString engine;
    double initMB = 0;
    double peakMB = 0;       // monitored during 1M-object allocation
    double afterGcMB = 0;
    double afterDestroyMB = 0;
};
static QVector<EngineMemRecord> g_memoryRecords;

template <typename EngineT>
static void runMemoryBenchmark(const char* engineLabel)
{
    qDebug().noquote() << "";
    qDebug().noquote() << "========================================";
    qDebug().noquote() << "Memory:" << engineLabel << "(solo, monitored peak)";
    qDebug().noquote() << "========================================";

    EngineMemRecord rec;
    rec.engine = QString::fromLatin1(engineLabel);

    trimMemory();
    quietPeriod(200);
    {
        EngineT eng;
        eng.evaluate(QStringLiteral("var a = 1+1;"));
        rec.initMB = currentRSSKB() / 1024.0;

        MemoryMonitor monitor;
        monitor.start();
        eng.evaluate(QStringLiteral("var arr = []; for(var i=0;i<1000000;i++){ arr.push({x:i, y:'str'}); }"));
        rec.peakMB = monitor.stop() / 1024.0;

        eng.evaluate(QStringLiteral("arr = null; for(var i=0;i<10000;i++){ var tmp = {a:i}; }"));
        eng.collectGarbage();
        rec.afterGcMB = currentRSSKB() / 1024.0;
    }
    trimMemory();
    quietPeriod(300);
    rec.afterDestroyMB = currentRSSKB() / 1024.0;

    g_memoryRecords.append(rec);
    qDebug().noquote() << QString("  init %1 MB | peak(1M objects) %2 MB | after GC %3 MB | after destroy %4 MB")
                              .arg(rec.initMB, 0, 'f', 2).arg(rec.peakMB, 0, 'f', 2)
                              .arg(rec.afterGcMB, 0, 'f', 2).arg(rec.afterDestroyMB, 0, 'f', 2);
}

// =================================================================================
// Environment info
// =================================================================================

struct EnvironmentInfo {
    QString system, cpu, os, qtVersion, buildType, compiler, enginesMode, timestamp, parentProcess;
};

static QString detectParentProcess()
{
    const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const char* var : {"QT_CREATOR", "QT_QTESTING", "XPC_SERVICE_NAME"}) {
        if (!env.value(QString::fromLatin1(var)).isEmpty())
            return QString::fromLatin1(var);
    }
#ifdef _WIN32
    if (IsDebuggerPresent()) return QStringLiteral("debugger attached");
#elif defined(__linux__)
    {
        std::ifstream f("/proc/self/status");
        std::string line;
        while (std::getline(f, line))
            if (line.rfind("TracerPid:", 0) == 0) {
                size_t pos = line.find_first_of("0123456789");
                if (pos != std::string::npos && std::stoul(line.substr(pos)) != 0)
                    return QStringLiteral("debugger attached");
                break;
            }
    }
#endif
    return QStringLiteral("standalone");
}

static EnvironmentInfo collectEnvironmentInfo()
{
    EnvironmentInfo info;
    info.cpu = QSysInfo::currentCpuArchitecture();
#ifdef __linux__
    {
        std::ifstream f("/proc/cpuinfo");
        std::string line;
        while (std::getline(f, line)) {
            if (line.rfind("model name", 0) == 0) {
                size_t pos = line.find(':');
                if (pos != std::string::npos) { info.cpu = QString::fromStdString(line.substr(pos + 1)).trimmed(); break; }
            }
        }
    }
#elif defined(_WIN32)
    {
        HKEY hKey;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                          0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            char buf[256] = {0};
            DWORD len = sizeof(buf);
            if (RegQueryValueExA(hKey, "ProcessorNameString", nullptr, nullptr, (LPBYTE)buf, &len) == ERROR_SUCCESS)
                info.cpu = QString::fromLocal8Bit(buf).trimmed();
            RegCloseKey(hKey);
        }
    }
#endif
    info.os = QSysInfo::prettyProductName();
    info.qtVersion = QString::fromLatin1(qVersion());
#ifdef QT_DEBUG
    info.buildType = QStringLiteral("Debug");
#else
    info.buildType = QStringLiteral("Release");
#endif
    info.compiler = BENCH_COMPILER;
    info.enginesMode = g_runQt && g_runQuick ? QStringLiteral("both")
                       : g_runQt ? QStringLiteral("qt") : QStringLiteral("quickjs");
    info.parentProcess = detectParentProcess();
    info.timestamp = QDateTime::currentDateTime().toString(Qt::ISODate);
    info.system = QString("%1, %2-bit, %3, Qt %4").arg(info.cpu).arg(QSysInfo::WordSize).arg(info.os).arg(info.qtVersion);
    return info;
}

// =================================================================================
// Final score table
// =================================================================================

static void printFinalScore(const EnvironmentInfo& env, ResultsCollector& qtCol, ResultsCollector& quickCol)
{
    // In solo-qt mode quickCol is empty; print the table from qtCol, with the
    // engine in its own column. Otherwise rows come from quickCol.
    const bool soloQt =
#ifndef SKIP_QT_BENCHMARK
        g_runQt && !g_runQuick && quickCol.results().isEmpty();
#else
        false;
#endif
    const QVector<BenchResult>& rowSource = soloQt ? qtCol.results() : quickCol.results();

    // Rows are collected before printing: every column gets the width of its
    // widest cell and the rule lines span the table exactly.
    struct Row { QString cell[6]; };
    QVector<Row> rows;
    double qtScore = 0, quickScore = 0, totalWeight = 0, logSumQt = 0, logSumQuick = 0;
    int cnt = 0, infoCnt = 0;

#ifndef SKIP_QT_BENCHMARK
    QHash<QString, const BenchResult*> qtMap;
    if (g_runQt)
        for (const auto& r : qtCol.results()) qtMap.insert(r.name, &r);
#endif

    for (const BenchResult& qr : rowSource) {
        if (!qr.valid) continue;

        // Weight 0 = informational/diagnostic row: printed and exported, but
        // excluded from both aggregates (relative score, throughput index).
        const bool informational = (qr.weight == 0);
        if (informational) ++infoCnt;

        Row r;
        r.cell[0] = qr.name;
        r.cell[4] = QString::number(qr.weight);
        const double qns = qr.nsPerOp();
#ifndef SKIP_QT_BENCHMARK
        if (soloQt) {
            // Single-engine row: value in the Qt column.
            if (!informational) {
                totalWeight += qr.weight;
                logSumQt += std::log10(1e9 / qns);
                cnt++;
            }
            r.cell[1] = fmtPerOp(qns);
            r.cell[2] = "N/A";
            r.cell[3] = "-";
            r.cell[5] = "-";
            rows.append(r);
            continue;
        }
        if (!g_runQt) {
            if (!informational) {
                totalWeight += qr.weight;
                logSumQuick += std::log10(1e9 / qns);
                cnt++;
            }
            r.cell[1] = "N/A";
            r.cell[2] = fmtPerOp(qns);
            r.cell[3] = "-";
            r.cell[5] = "-";
            rows.append(r);
            continue;
        }
        const BenchResult* tr = qtMap.value(qr.name, nullptr);
        if (!tr || !tr->valid) {
            r.cell[1] = "N/A";
            r.cell[2] = "N/A";
            r.cell[3] = "-";
            r.cell[5] = "N/A";
            rows.append(r);
            continue;
        }
        const double tns = tr->nsPerOp();
        if (!informational) {
            totalWeight += qr.weight;
            qtScore += qr.weight * (qns / (qns + tns));
            quickScore += qr.weight * (tns / (qns + tns));
            logSumQt += std::log10(1e9 / tns);
            logSumQuick += std::log10(1e9 / qns);
            cnt++;
        }
        r.cell[1] = fmtPerOp(tns);
        r.cell[2] = fmtPerOp(qns);
        r.cell[3] = QString::number(qns / tns, 'f', 2) + "x";
        r.cell[5] = (tns < qns) ? QStringLiteral("Qt V4") : QStringLiteral("QuickJS");
#else
        if (!informational) {
            totalWeight += qr.weight;
            logSumQuick += std::log10(1e9 / qns);
            cnt++;
        }
        r.cell[1] = "N/A";
        r.cell[2] = fmtPerOp(qns);
        r.cell[3] = "-";
        r.cell[5] = "-";
#endif
        rows.append(r);
    }

    const QString hdr[6] = {QStringLiteral("Test"), QStringLiteral("Qt V4"), QStringLiteral("QuickJS"),
                            QStringLiteral("Ratio"), QStringLiteral("Weight"), QStringLiteral("Winner")};
    qsizetype w[6];
    for (int c = 0; c < 6; ++c) {
        w[c] = hdr[c].length();
        for (const Row& r : rows) w[c] = qMax(w[c], r.cell[c].length());
    }
    w[1] = w[2] = qMax(w[1], w[2]); // both time columns share one width
    auto join = [&](const QString* cell) {
        QString s;
        for (int c = 0; c < 6; ++c) {
            if (c) s += QStringLiteral(" | ");
            s += (c == 0) ? cell[c].leftJustified(w[c]) : cell[c].rightJustified(w[c]);
        }
        return s;
    };

    const QString rule(qMax(join(hdr).length(), env.system.length()), u'=');
    qDebug().noquote() << ("\n" + rule);
    qDebug().noquote() << env.system;
    qDebug().noquote() << rule;
    qDebug().noquote() << join(hdr);
    qDebug().noquote() << QString(rule.length(), u'-');
    for (const Row& r : rows) qDebug().noquote() << join(r.cell);
    qDebug().noquote() << QString(rule.length(), u'-');
    qDebug().noquote() << QString("Relative score (out of %1):").arg(totalWeight, 0, 'f', 0);
#ifndef SKIP_QT_BENCHMARK
    if (g_runQt) qDebug().noquote() << QString("  QJSEngine (Qt V4) : %1").arg(qtScore, 0, 'f', 2);
#endif
    if (!soloQt) qDebug().noquote() << QString("  QQuickJSEngine    : %1").arg(quickScore, 0, 'f', 2);
    qDebug().noquote() << "  (relative score requires both engines; single-engine run)";
    if (infoCnt > 0)
        qDebug().noquote() << QString("  (%1 weight-0 row(s): informational, excluded from both aggregates)").arg(infoCnt);
#ifndef SKIP_QT_BENCHMARK
    if (g_runQt && !soloQt && quickScore > 0) {
        if (quickScore > qtScore)
            qDebug().noquote() << QString("  Winner: QQuickJSEngine (%1% faster)").arg((quickScore / qtScore - 1.0) * 100.0, 0, 'f', 2);
        else
            qDebug().noquote() << QString("  Winner: QJSEngine (%1% faster)").arg((qtScore / quickScore - 1.0) * 100.0, 0, 'f', 2);
    }
#endif
    if (cnt > 0) {
        qDebug().noquote() << "";
        qDebug().noquote() << "Throughput index (geometric mean of ops/sec, higher = faster):";
#ifndef SKIP_QT_BENCHMARK
        if (g_runQt) qDebug().noquote() << QString("  QJSEngine (Qt V4) : %1").arg(pow(10.0, logSumQt / cnt), 0, 'f', 2);
#endif
        if (!soloQt) qDebug().noquote() << QString("  QQuickJSEngine    : %1").arg(pow(10.0, logSumQuick / cnt), 0, 'f', 2);
    }

    if (!g_memoryRecords.isEmpty()) {
        qDebug().noquote() << "";
        qDebug().noquote() << "Memory comparison (1M objects, monitored peaks):";
        for (const auto& r : g_memoryRecords)
            qDebug().noquote() << QString("  %1: init %2 | peak %3 | after GC %4 | after destroy %5 MB")
                                      .arg(r.engine, -26).arg(r.initMB, 0, 'f', 1).arg(r.peakMB, 0, 'f', 1)
                                      .arg(r.afterGcMB, 0, 'f', 1).arg(r.afterDestroyMB, 0, 'f', 1);
    }
}

// =================================================================================
// CSV export
// =================================================================================

static void saveCsv(const QString& path, const EnvironmentInfo& env,
                    ResultsCollector& qtCol, ResultsCollector& quickCol)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning().noquote() << "Cannot write CSV:" << path;
        return;
    }
    QTextStream s(&f);

    s << "# JavaScript engine benchmark results\n";
    s << "# build_stamp;" << QString::fromLatin1(__DATE__) << " " << QString::fromLatin1(__TIME__) << "\n";
    s << "# timestamp;" << env.timestamp << "\n";
    s << "# cpu;" << env.cpu << "\n";
    s << "# os;" << env.os << "\n";
    s << "# qt_version;" << env.qtVersion << "\n";
    s << "# quickjs_version;" << QQuickJSEngine::version() << "\n";
    s << "# build_type;" << env.buildType << "\n";
    s << "# compiler;" << env.compiler << "\n";
    s << "# launched_from;" << env.parentProcess << "\n";
    s << "# engines;" << env.enginesMode << "\n";
    s << "# runs_per_test;" << g_runs << "\n";
    s << "# hoisting;bridge calls hoisted unless the case name says (inline)\n";
    s << "# script_errors;qt=" << g_scriptErrorsQt << ";quickjs=" << g_scriptErrorsQuick << "\n";
    s << "# note;ns_per_op is the comparable metric; calibrated tests pick per-engine n targeting ~400ms (floor defaultN/10); spread=(max-min)/median; per-test peaks are process RSS maxima sampled at 5ms (include the idle engine's resident memory in duel mode); retention is process-level RSS delta after engines destroyed\n";
    s << "# note;retention is process-level RSS delta after engines destroyed; "
         "in solo-qt mode QVariant tests show GC-surviving retention (~50-70 MB) - "
         "separate QJSEngine issue, see investigation doc\n";

    const bool haveTests = !quickCol.results().isEmpty()
#ifndef SKIP_QT_BENCHMARK
                           || (g_runQt && !qtCol.results().isEmpty())
#endif
        ;
    if (haveTests) {
#ifndef SKIP_QT_BENCHMARK
        QHash<QString, const BenchResult*> qtMap;
        if (g_runQt)
            for (const auto& r : qtCol.results()) qtMap.insert(r.name, &r);
#endif
        auto engineCols = [](const BenchResult* r) -> QString {
            if (!r || !r->valid) return QStringLiteral(";;;;;");
            return QString("%1;%2;%3;%4;%5;%6")
                .arg(r->iterations)
                .arg(QString::number(r->nsPerOp(), 'f', 1))
                .arg(QString::number(r->medianMs, 'f', 2))
                .arg(QString::number(r->spreadPct, 'f', 1))
                .arg(QString::number(r->peakMB, 'f', 1))
                .arg(joinDoubles(r->samples));
        };

        s << "\n[tests]\n";
        s << "test;weight;calibrated;"
             "qt_n;qt_ns_per_op;qt_median_ms;qt_spread_pct;qt_peak_mb;qt_samples;"
             "qjs_n;qjs_ns_per_op;qjs_median_ms;qjs_spread_pct;qjs_peak_mb;qjs_samples;"
             "ratio_qjs_over_qt;winner;retention_mb\n";
        for (const BenchResult& qr : quickCol.results()) {
            if (!qr.valid) continue;
            const BenchResult* tr = nullptr;
            double ratio = 0;
            QString winner = QStringLiteral("n/a");
#ifndef SKIP_QT_BENCHMARK
            if (g_runQt) {
                tr = qtMap.value(qr.name, nullptr);
                if (tr && tr->valid) {
                    ratio = qr.nsPerOp() / tr->nsPerOp();
                    winner = (tr->nsPerOp() < qr.nsPerOp()) ? QStringLiteral("qt") : QStringLiteral("quickjs");
                }
            }
#endif
            s << qr.name << ';' << qr.weight << ';' << (qr.calibrated ? 1 : 0) << ';'
              << engineCols(tr) << ';'
              << engineCols(&qr) << ';'
              << QString::number(ratio, 'f', 3) << ';' << winner << ';'
              << QString::number(qr.retentionMB, 'f', 1) << "\n";
        }
        // Emit Qt-only rows when quickjs is disabled.
        // engineCols(nullptr) renders the 6 empty qjs_* fields (see header).
        if (g_runQt && quickCol.results().isEmpty()) {
            for (const auto& r : qtCol.results()) {
                if (!r.valid) continue;
                s << r.name << ';' << r.weight << ';' << (r.calibrated ? 1 : 0) << ';'
                  << engineCols(&r) << ';'
                  << engineCols(nullptr) << ';'
                  << QStringLiteral("0.000;n/a;")
                  << QString::number(r.retentionMB, 'f', 1) << "\n";
            }
        }
    }

    if (!g_memoryRecords.isEmpty()) {
        s << "\n[memory]\n";
        s << "engine;init_mb;peak_1m_objects_mb;after_gc_mb;after_destroy_mb\n";
        for (const auto& r : g_memoryRecords)
            s << r.engine << ';' << QString::number(r.initMB, 'f', 2) << ';'
              << QString::number(r.peakMB, 'f', 2) << ';'
              << QString::number(r.afterGcMB, 'f', 2) << ';'
              << QString::number(r.afterDestroyMB, 'f', 2) << "\n";
    }

    if (g_verbose) {
        s << "\n[details]\n";
        s << "test;engine;n;samples_ms;sample_peaks_mb;peak_mb;retention_mb\n";
#ifndef SKIP_QT_BENCHMARK
        if (g_runQt)
            for (const auto& r : qtCol.results())
                s << r.name << ";qt;" << r.iterations << ';'
                  << joinDoubles(r.samples) << ';' << joinDoubles(r.samplePeaksMB) << ';'
                  << QString::number(r.peakMB, 'f', 1) << ';'
                  << QString::number(r.retentionMB, 'f', 1) << "\n";
#endif
        for (const auto& r : quickCol.results())
            s << r.name << ";quickjs;" << r.iterations << ';'
              << joinDoubles(r.samples) << ';' << joinDoubles(r.samplePeaksMB) << ';'
              << QString::number(r.peakMB, 'f', 1) << ';'
              << QString::number(r.retentionMB, 'f', 1) << "\n";
    }

    qDebug().noquote() << "Results saved to" << QFileInfo(path).absoluteFilePath();
}

// =================================================================================
// main
// =================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication a(argc, argv);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        "QJSEngine (Qt V4) vs QQuickJSEngine (quickjs-ng) benchmark.\n"
        "Fresh engines per test, interleaved samples, hoisted bridge calls,\n"
        "per-sample memory peaks via an RSS sampling monitor.");
    parser.addHelpOption();
    QCommandLineOption enginesOpt(QStringLiteral("engines"),
                                  "Engines to benchmark: both | qt | quickjs.", QStringLiteral("mode"), QStringLiteral("both"));
    QCommandLineOption runsOpt(QStringLiteral("runs"),
                               "Timed samples per test; the median is reported (1-21).",
                               QStringLiteral("n"), QStringLiteral("5"));
    QCommandLineOption verboseOpt(QStringLiteral("verbose"),
                                  "Write per-sample debug details (times, peaks) into the CSV.");
    QCommandLineOption noMemoryOpt(QStringLiteral("no-memory"),
                                   "Skip the memory comparison phase.");
    QCommandLineOption memoryOnlyOpt(QStringLiteral("memory-only"),
                                     "Run only the memory phase; writes benchmark_memory.csv.");
    parser.addOption(enginesOpt);
    parser.addOption(runsOpt);
    parser.addOption(verboseOpt);
    parser.addOption(noMemoryOpt);
    parser.addOption(memoryOnlyOpt);
    parser.process(a);

    const QString engines = parser.value(enginesOpt).toLower();
    if (engines == QStringLiteral("qt"))
        g_runQuick = false;
    else if (engines == QStringLiteral("quickjs") || engines == QStringLiteral("qjs"))
        g_runQt = false;
    else if (engines != QStringLiteral("both"))
        qWarning().noquote() << ">>> Unknown --engines value:" << engines
                              << "- expected both | qt | quickjs; running both. <<<";

    bool ok = false;
    const int r = parser.value(runsOpt).toInt(&ok);
    if (ok && r >= 1) g_runs = qBound(1, r, 21);
    g_verbose = parser.isSet(verboseOpt);
    const bool skipMemory = parser.isSet(noMemoryOpt);
    const bool memoryOnly = parser.isSet(memoryOnlyOpt);

#ifdef SKIP_QT_BENCHMARK
    if (!g_runQuick) {
        qWarning().noquote() << ">>> Built with SKIP_QT_BENCHMARK: Qt engine unavailable; running QuickJS only. <<<";
        g_runQuick = true;
    }
    g_runQt = false;
#endif

    const EnvironmentInfo env = collectEnvironmentInfo();

    qDebug().noquote() << "Build stamp:" << QString::fromLatin1(__DATE__) << QString::fromLatin1(__TIME__);
    qDebug().noquote() << "JavaScript engine comparison (performance)...";
    qDebug().noquote() << QString("Methodology: %1 run(s) per test, median reported; spread = (max-min)/median.").arg(g_runs);
    qDebug().noquote() << QString("Build: %1, %2, launched from: %3, engines: %4")
                              .arg(env.buildType, env.compiler, env.parentProcess, env.enginesMode);
#ifdef QT_DEBUG
    qWarning() << ">>> WARNING: DEBUG build! Use release for meaningful numbers. <<<";
#endif

    ResultsCollector qtCol, quickCol;

    if (!memoryOnly) {
        // Global warm-up: fault in pages, load libraries.
        if (g_runQuick) {
            QQuickJSEngine warm;
            warm.setMemoryLimit(0); warm.setMaxStackSize(0); warm.setExecutionTimeoutMs(0);
            warm.evaluate(QStringLiteral("for(let i=0;i<100000;i++){ Math.sqrt(i); }"));
        }
#ifndef SKIP_QT_BENCHMARK
        if (g_runQt) {
            QJSEngine warm;
            warm.evaluate(QStringLiteral("for(let i=0;i<100000;i++){ Math.sqrt(i); }"));
        }
#endif
        trimMemory();

        runSuite(qtCol, quickCol);
        printFinalScore(env, qtCol, quickCol);
    }

    if (!skipMemory) {
#ifndef SKIP_QT_BENCHMARK
        if (g_runQt) runMemoryBenchmark<QtBenchEngine>("QJSEngine (Qt V4)");
#endif
        if (g_runQuick) runMemoryBenchmark<QuickBenchEngine>("QQuickJSEngine (quickjs-ng)");
    }

    const QString csvName = memoryOnly ? QStringLiteral("benchmark_memory.csv")
                                       : QStringLiteral("benchmark_results.csv");
    saveCsv(csvName, env, qtCol, quickCol);

    if (g_scriptErrorsQt > 0 || g_scriptErrorsQuick > 0)
        qWarning().noquote() << QString(">>> WARNING: %1 Qt / %2 QuickJS script errors - affected rows are UNRELIABLE! <<<")
                                    .arg(g_scriptErrorsQt).arg(g_scriptErrorsQuick);

    qDebug().noquote() << "\nDone.";
    return 0;
}

#include "main.moc"