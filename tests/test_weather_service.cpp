#include "ConfigLimits.h"
#include "WeatherService.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QtTest>

#include <cmath>
#include <cstring>
#include <limits>

#include "TestEnvGuard.h"

namespace {

const TestEnvGuard g_testEnvGuard;

bool near(float actual, float expected, float epsilon = 1e-4f)
{
    return std::fabs(actual - expected) <= epsilon;
}

QByteArray forecastBody(double snowfall, double rain, double wind, int code)
{
    const QString json = QStringLiteral(
        "{\"latitude\":52.52,\"longitude\":13.42,"
        "\"current\":{\"time\":\"2026-12-17T14:00\",\"interval\":900,"
        "\"snowfall\":%1,\"rain\":%2,\"wind_speed_10m\":%3,\"weather_code\":%4}}")
        .arg(QString::number(snowfall, 'f', 1))
        .arg(QString::number(rain, 'f', 1))
        .arg(QString::number(wind, 'f', 1))
        .arg(code);
    return json.toUtf8();
}

QByteArray geoLocateBody()
{
    return QByteArrayLiteral(
        "{\"latitude\":\"52.5200\",\"longitude\":\"13.4050\",\"city\":\"Berlin\"}");
}

WeatherReading makeReading(float snowfall, float rain, float wind, int code,
                           const QDateTime &fetchedAt)
{
    WeatherReading reading;
    reading.valid = true;
    reading.snowfallMmPerHour = snowfall;
    reading.rainMmPerHour = rain;
    reading.windKmh = wind;
    reading.weatherCode = code;
    reading.fetchedAt = fetchedAt;
    reading.source = QStringLiteral("live");
    return reading;
}

struct DefaultLocaleGuard {
    DefaultLocaleGuard()
        : previous()
    {
    }
    ~DefaultLocaleGuard()
    {
        QLocale::setDefault(previous);
    }
    QLocale previous;
};

class FakeNetworkReply : public QNetworkReply
{
public:
    FakeNetworkReply(const QNetworkRequest &request, const QByteArray &body,
                     QNetworkReply::NetworkError error, const QString &errorText,
                     int httpStatus, QObject *parent)
        : QNetworkReply(parent)
        , m_body(body)
    {
        setRequest(request);
        setUrl(request.url());
        setOperation(QNetworkAccessManager::GetOperation);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, httpStatus);
        if (error != QNetworkReply::NoError) {
            setError(error, errorText);
        }
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }

    void complete()
    {
        if (isFinished()) {
            return;
        }
        setFinished(true);
        emit finished();
    }

    void abort() override
    {
        if (isFinished()) {
            return;
        }
        setError(QNetworkReply::OperationCanceledError, QStringLiteral("Operation canceled"));
        complete();
    }

    qint64 bytesAvailable() const override
    {
        return (m_body.size() - m_offset) + QIODevice::bytesAvailable();
    }

    bool isSequential() const override { return true; }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        if (m_offset >= m_body.size()) {
            return -1;
        }
        const qint64 available = m_body.size() - m_offset;
        const qint64 count = qMin(maxSize, available);
        std::memcpy(data, m_body.constData() + m_offset, static_cast<size_t>(count));
        m_offset += count;
        return count;
    }

private:
    QByteArray m_body;
    qint64 m_offset = 0;
};

class FakeNetworkAccessManager : public QNetworkAccessManager
{
public:
    struct Response {
        QByteArray body;
        QNetworkReply::NetworkError error = QNetworkReply::NoError;
        QString errorText;
        int httpStatus = 200;
    };

    FakeNetworkAccessManager()
    {
        m_fallback.error = QNetworkReply::HostNotFoundError;
        m_fallback.errorText = QStringLiteral("Host not found (mocked)");
        m_fallback.httpStatus = 0;
    }

    QList<QUrl> requestedUrls;
    QList<int> requestedTimeouts;
    QList<Response> queued;

protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request,
                                 QIODevice *outgoingData) override
    {
        Q_UNUSED(op);
        Q_UNUSED(outgoingData);
        requestedUrls.append(request.url());
        requestedTimeouts.append(request.transferTimeout());
        const Response response = queued.isEmpty() ? m_fallback : queued.takeFirst();
        auto *reply = new FakeNetworkReply(request, response.body, response.error,
                                           response.errorText, response.httpStatus, this);
        QTimer::singleShot(0, reply, [reply]() { reply->complete(); });
        return reply;
    }

private:
    Response m_fallback;
};

} // namespace

class TestWeatherService : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();

    void mapNeutralReadingIsUnity();
    void mapHeavySnowAndStrongWind();
    void mapInfluenceScalesAndClamps();
    void sharedConfigLimitsMatchHistoricalBounds();
    void mapInvalidOrNonFiniteReadingIsNeutral();
    void parseCoordinateUsesCLocale();
    void cacheFilePathUsesStandardCacheLocation();
    void cacheRoundTripAndExpiry();
    void cacheRejectsCorruptFile();
    void networkFetchParsesOpenMeteoAndCaches();
    void autoLocateOnlyWhenEnabled();
    void freshCacheSkipsImmediateNetworkFetch();
    void expiredCacheTriggersImmediateFetch();
    void networkErrorWithoutCacheYieldsNeutral();
    void networkErrorWithCacheFallsBackToCache();
    void disablingResetsToNeutralAndCancelsRequests();
};

void TestWeatherService::initTestCase()
{
    qRegisterMetaType<WeatherReading>("WeatherReading");
}

void TestWeatherService::init()
{
    QFile::remove(WeatherService::cacheFilePath());
}

void TestWeatherService::mapNeutralReadingIsUnity()
{
    const WeatherReading reading =
        makeReading(0.0f, 0.0f, 0.0f, 0, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers mult = mapWeatherToMultipliers(reading, 1.0f);
    QVERIFY(near(mult.densityScale, 1.0f));
    QVERIFY(near(mult.windScale, 1.0f));
    QVERIFY(near(mult.accumulationScale, 1.0f));

    const WeatherReading calm =
        makeReading(0.0f, 0.0f, 10.0f, 0, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers calmMult = mapWeatherToMultipliers(calm, 2.0f);
    QVERIFY(near(calmMult.densityScale, 1.0f));
    QVERIFY(near(calmMult.windScale, 1.0f));
    QVERIFY(near(calmMult.accumulationScale, 1.0f));
}

void TestWeatherService::mapHeavySnowAndStrongWind()
{
    const WeatherReading heavySnow =
        makeReading(10.0f, 0.0f, 0.0f, 75, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers snowMult = mapWeatherToMultipliers(heavySnow, 1.0f);
    QVERIFY(near(snowMult.densityScale, 1.6f));
    QVERIFY(near(snowMult.windScale, 1.0f));
    QVERIFY(near(snowMult.accumulationScale, 2.2f));
    QVERIFY(snowMult.densityScale > 1.0f);
    QVERIFY(snowMult.accumulationScale > snowMult.densityScale);

    const WeatherReading strongWind =
        makeReading(0.0f, 0.0f, 60.0f, 3, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers windMult = mapWeatherToMultipliers(strongWind, 1.0f);
    QVERIFY(near(windMult.densityScale, 1.0f));
    QVERIFY(near(windMult.windScale, 1.5f));
    QVERIFY(near(windMult.accumulationScale, 1.0f));
}

void TestWeatherService::mapInfluenceScalesAndClamps()
{
    const WeatherReading reading =
        makeReading(5.0f, 0.0f, 30.0f, 73, QDateTime::currentDateTimeUtc());

    const WeatherMultipliers half = mapWeatherToMultipliers(reading, 0.5f);
    QVERIFY(near(half.densityScale, 1.15f));
    QVERIFY(near(half.windScale, 1.10f));
    QVERIFY(near(half.accumulationScale, 1.30f));

    const WeatherMultipliers full = mapWeatherToMultipliers(reading, 1.0f);
    QVERIFY(near(full.densityScale, 1.30f));
    QVERIFY(near(full.windScale, 1.20f));
    QVERIFY(near(full.accumulationScale, 1.60f));

    const WeatherMultipliers doubled = mapWeatherToMultipliers(reading, 2.0f);
    QVERIFY(near(doubled.densityScale, 1.60f));
    QVERIFY(near(doubled.windScale, 1.40f));
    QVERIFY(near(doubled.accumulationScale, 2.20f));

    const WeatherMultipliers zero = mapWeatherToMultipliers(reading, 0.0f);
    QVERIFY(near(zero.densityScale, 1.0f));
    QVERIFY(near(zero.windScale, 1.0f));
    QVERIFY(near(zero.accumulationScale, 1.0f));

    const WeatherMultipliers negative = mapWeatherToMultipliers(reading, -5.0f);
    QVERIFY(near(negative.densityScale, 1.0f));
    QVERIFY(near(negative.windScale, 1.0f));
    QVERIFY(near(negative.accumulationScale, 1.0f));

    const WeatherMultipliers nonFinite =
        mapWeatherToMultipliers(reading, std::numeric_limits<float>::quiet_NaN());
    QVERIFY(near(nonFinite.densityScale, 1.0f));
    QVERIFY(near(nonFinite.windScale, 1.0f));
    QVERIFY(near(nonFinite.accumulationScale, 1.0f));

    const WeatherMultipliers huge = mapWeatherToMultipliers(reading, 100.0f);
    QVERIFY(near(huge.densityScale, doubled.densityScale));
    QVERIFY(near(huge.windScale, doubled.windScale));
    QVERIFY(near(huge.accumulationScale, doubled.accumulationScale));

    const WeatherReading extreme =
        makeReading(1000.0f, 0.0f, 10000.0f, 75, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers clamped = mapWeatherToMultipliers(extreme, 2.0f);
    QVERIFY(clamped.densityScale <= 2.5f + 1e-4f);
    QVERIFY(clamped.windScale <= 2.5f + 1e-4f);
    QVERIFY(clamped.accumulationScale <= 2.5f + 1e-4f);
    QVERIFY(near(clamped.accumulationScale, 2.5f));
    QVERIFY(near(clamped.windScale, 2.5f));
}

void TestWeatherService::sharedConfigLimitsMatchHistoricalBounds()
{
    QCOMPARE(config_limits::kWeatherSyncIntervalMinMinutes, 15);
    QCOMPARE(config_limits::kWeatherSyncIntervalMaxMinutes, 180);
    QCOMPARE(WeatherService::kMinIntervalMinutes, 15);
    QCOMPARE(WeatherService::kMaxIntervalMinutes, 180);
    QCOMPARE(config_limits::kWeatherInfluenceMin, 0.2f);
    QCOMPARE(config_limits::kWeatherInfluenceMax, 2.0f);
    QCOMPARE(config_limits::kWeatherInfluenceMappingMin, 0.0f);
    QCOMPARE(config_limits::kWeatherInfluenceMappingMax, 2.0f);
    QVERIFY(config_limits::kWeatherInfluenceMin != config_limits::kWeatherInfluenceMappingMin);

    const WeatherReading reading =
        makeReading(10.0f, 0.0f, 0.0f, 75, QDateTime::currentDateTimeUtc());
    // Pure mapping keeps its explicit [0.0, 2.0] influence clamp.
    const WeatherMultipliers neutral = mapWeatherToMultipliers(reading, 0.0f);
    const WeatherMultipliers zero = mapWeatherToMultipliers(reading, config_limits::kWeatherInfluenceMappingMin);
    const WeatherMultipliers negative = mapWeatherToMultipliers(reading, -3.0f);
    QVERIFY(near(zero.densityScale, neutral.densityScale));
    QVERIFY(near(negative.densityScale, neutral.densityScale));
    const WeatherMultipliers full = mapWeatherToMultipliers(reading, config_limits::kWeatherInfluenceMappingMax);
    const WeatherMultipliers huge = mapWeatherToMultipliers(reading, 50.0f);
    QVERIFY(near(full.densityScale, huge.densityScale));
    // The settings lower bound 0.2 is a distinct point inside the mapping range.
    const WeatherMultipliers settingsMin = mapWeatherToMultipliers(reading, config_limits::kWeatherInfluenceMin);
    QVERIFY(settingsMin.densityScale > neutral.densityScale);
    QVERIFY(settingsMin.densityScale < full.densityScale);
}

void TestWeatherService::mapInvalidOrNonFiniteReadingIsNeutral()
{
    WeatherReading invalid;
    invalid.valid = false;
    invalid.snowfallMmPerHour = 10.0f;
    invalid.windKmh = 100.0f;
    const WeatherMultipliers invalidMult = mapWeatherToMultipliers(invalid, 2.0f);
    QVERIFY(near(invalidMult.densityScale, 1.0f));
    QVERIFY(near(invalidMult.windScale, 1.0f));
    QVERIFY(near(invalidMult.accumulationScale, 1.0f));

    const WeatherReading defaultReading;
    const WeatherMultipliers defaultMult = mapWeatherToMultipliers(defaultReading, 1.0f);
    QVERIFY(near(defaultMult.densityScale, 1.0f));
    QVERIFY(near(defaultMult.windScale, 1.0f));
    QVERIFY(near(defaultMult.accumulationScale, 1.0f));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const WeatherReading &bad : {
             makeReading(nan, 0.0f, 10.0f, 71, QDateTime::currentDateTimeUtc()),
             makeReading(1.0f, inf, 10.0f, 71, QDateTime::currentDateTimeUtc()),
             makeReading(1.0f, 0.0f, -inf, 71, QDateTime::currentDateTimeUtc()),
         }) {
        const WeatherMultipliers mult = mapWeatherToMultipliers(bad, 1.0f);
        QVERIFY(near(mult.densityScale, 1.0f));
        QVERIFY(near(mult.windScale, 1.0f));
        QVERIFY(near(mult.accumulationScale, 1.0f));
    }

    const WeatherReading negative =
        makeReading(-3.0f, -1.0f, -20.0f, 75, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers negativeMult = mapWeatherToMultipliers(negative, 1.0f);
    QVERIFY(near(negativeMult.densityScale, 1.0f));
    QVERIFY(near(negativeMult.windScale, 1.0f));
    QVERIFY(near(negativeMult.accumulationScale, 1.0f));
}

void TestWeatherService::parseCoordinateUsesCLocale()
{
    double value = 0.0;
    QVERIFY(parseCoordinate(QStringLiteral("52.5200"), &value));
    QVERIFY(near(static_cast<float>(value), 52.52f, 1e-3f));

    value = 0.0;
    QVERIFY(parseCoordinate(QStringLiteral(" -13.405 "), &value));
    QVERIFY(near(static_cast<float>(value), -13.405f, 1e-3f));

    value = 0.0;
    QVERIFY(parseCoordinate(QStringLiteral("0"), &value));
    QVERIFY(near(static_cast<float>(value), 0.0f));

    QVERIFY(!parseCoordinate(QString(), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("   "), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("north"), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("52,5200"), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("NaN"), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("inf"), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("1e999"), &value));

    // Under a comma-decimal default locale, C-locale parsing must still accept dot decimals.
    DefaultLocaleGuard localeGuard;
    QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
    value = 0.0;
    QVERIFY(parseCoordinate(QStringLiteral("48.1372"), &value));
    QVERIFY(near(static_cast<float>(value), 48.1372f, 1e-3f));
    QVERIFY(!parseCoordinate(QStringLiteral("48,1372"), &value));
}

void TestWeatherService::cacheFilePathUsesStandardCacheLocation()
{
    const QString expected = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
        + QStringLiteral("/weather.json");
    const QString path = WeatherService::cacheFilePath();
    QCOMPARE(path, expected);
    QVERIFY(path.endsWith(QStringLiteral("/weather.json")));
    QVERIFY(!path.contains(QStringLiteral("/.config/")));
    const QString cacheRoot = QString::fromLocal8Bit(qgetenv("XDG_CACHE_HOME"));
    QVERIFY2(!cacheRoot.isEmpty(), "Test main must set XDG_CACHE_HOME");
    QVERIFY2(path.startsWith(cacheRoot),
             "Cache path should live under the test XDG_CACHE_HOME");
}

void TestWeatherService::cacheRoundTripAndExpiry()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    const QDateTime now = QDateTime::currentDateTimeUtc();
    const WeatherReading saved =
        makeReading(2.5f, 0.25f, 18.5f, 73, now.addSecs(-60));
    QVERIFY(service.saveCache(saved));
    QVERIFY(QFile::exists(WeatherService::cacheFilePath()));

    WeatherReading loaded;
    QVERIFY(service.loadCache(&loaded));
    QVERIFY(loaded.valid);
    QVERIFY(near(loaded.snowfallMmPerHour, 2.5f));
    QVERIFY(near(loaded.rainMmPerHour, 0.25f));
    QVERIFY(near(loaded.windKmh, 18.5f));
    QCOMPARE(loaded.weatherCode, 73);
    QCOMPARE(loaded.source, QStringLiteral("cache"));
    QCOMPARE(loaded.fetchedAt.toUTC().toSecsSinceEpoch(),
             saved.fetchedAt.toUTC().toSecsSinceEpoch());

    QVERIFY(WeatherService::isCacheFresh(loaded, now));
    QVERIFY(!WeatherService::isCacheFresh(
        loaded, now.addSecs(WeatherService::kCacheTtlSeconds + 120)));

    const WeatherReading expired = makeReading(
        2.5f, 0.0f, 18.5f, 73,
        now.addSecs(-WeatherService::kCacheTtlSeconds - 1));
    QVERIFY(service.saveCache(expired));
    WeatherReading expiredOut;
    expiredOut.valid = true;
    QVERIFY(!service.loadCache(&expiredOut));
    QVERIFY(!expiredOut.valid);

    QVERIFY(nam.requestedUrls.isEmpty());
}

void TestWeatherService::cacheRejectsCorruptFile()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    QVERIFY(!service.saveCache(WeatherReading{}));

    const QString path = WeatherService::cacheFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("{ not valid json");
    file.close();

    WeatherReading out;
    out.valid = true;
    QVERIFY(!service.loadCache(&out));
    QVERIFY(!out.valid);
    QVERIFY(nam.requestedUrls.isEmpty());
}

void TestWeatherService::networkFetchParsesOpenMeteoAndCaches()
{
    FakeNetworkAccessManager nam;
    FakeNetworkAccessManager::Response response;
    response.body = forecastBody(4.5, 0.2, 28.4, 75);
    nam.queued.append(response);

    WeatherService service;
    service.setNetworkAccessManager(&nam);
    QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
    QSignalSpy statusSpy(&service, &WeatherService::statusChanged);
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.start();

    QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().valid, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().source == QStringLiteral("live"), 2000);
    QCOMPARE(nam.requestedUrls.size(), 1);
    QCOMPARE(nam.requestedTimeouts.size(), 1);

    const QUrl url = nam.requestedUrls.first();
    QCOMPARE(url.scheme(), QStringLiteral("https"));
    QCOMPARE(url.host(), QStringLiteral("api.open-meteo.com"));
    QCOMPARE(url.path(), QStringLiteral("/v1/forecast"));
    const QUrlQuery query(url);
    QCOMPARE(query.queryItemValue(QStringLiteral("latitude")), QStringLiteral("52.5200"));
    QCOMPARE(query.queryItemValue(QStringLiteral("longitude")), QStringLiteral("13.4050"));
    QCOMPARE(query.queryItemValue(QStringLiteral("current")),
             QStringLiteral("snowfall,rain,wind_speed_10m,weather_code"));
    QCOMPARE(nam.requestedTimeouts.first(), 8000);
    QCOMPARE(nam.requestedTimeouts.first(), WeatherService::kRequestTimeoutMs);

    const WeatherReading reading = service.lastReading();
    QCOMPARE(reading.valid, true);
    QVERIFY(near(reading.snowfallMmPerHour, 4.5f));
    QVERIFY(near(reading.rainMmPerHour, 0.2f));
    QVERIFY(near(reading.windKmh, 28.4f));
    QCOMPARE(reading.weatherCode, 75);
    QCOMPARE(reading.source, QStringLiteral("live"));
    QVERIFY(reading.fetchedAt.isValid());

    const QString status = service.statusText();
    QVERIFY(status.contains(QStringLiteral("Live")));
    QVERIFY(status.contains(QStringLiteral("Heavy snow")));
    QVERIFY(status.contains(QStringLiteral("fetched")));
    QVERIFY(status.contains(QStringLiteral("UTC")));
    QVERIFY(readingSpy.count() >= 1);
    QVERIFY(statusSpy.count() >= 1);

    WeatherReading cached;
    QVERIFY(service.loadCache(&cached));
    QCOMPARE(cached.source, QStringLiteral("cache"));
    QVERIFY(near(cached.snowfallMmPerHour, 4.5f));
    QVERIFY(near(cached.windKmh, 28.4f));
    QCOMPARE(cached.weatherCode, 75);
    service.stop();
}

void TestWeatherService::autoLocateOnlyWhenEnabled()
{
    // Enabled but auto-locate off and no coordinates: no network call at all.
    {
        FakeNetworkAccessManager nam;
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QString(), QString(), 30);
        service.start();
        QTest::qWait(100);
        QVERIFY(nam.requestedUrls.isEmpty());
        QVERIFY(!service.lastReading().valid);
        QVERIFY(service.statusText().contains(QStringLiteral("Waiting for coordinates")));
        service.stop();
    }

    // Disabled with auto-locate on and no coordinates: no network call at all.
    {
        FakeNetworkAccessManager nam;
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(false, true, QString(), QString(), 30);
        service.start();
        QTest::qWait(100);
        QVERIFY(nam.requestedUrls.isEmpty());
        QVERIFY(!service.lastReading().valid);
        service.stop();
    }

    // Disabled with coordinates and auto-locate: no network call at all.
    {
        FakeNetworkAccessManager nam;
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(false, true, QStringLiteral("52.52"), QStringLiteral("13.405"), 30);
        service.start();
        QTest::qWait(100);
        QVERIFY(nam.requestedUrls.isEmpty());
        QVERIFY(!service.lastReading().valid);
        QCOMPARE(service.statusText(), QStringLiteral("Disabled"));
        service.stop();
    }

    // Enabled + manual coordinates + auto-locate on: only Open-Meteo, no IP lookup.
    {
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response apiResponse;
        apiResponse.body = forecastBody(0.5, 0.4, 12.0, 71);
        nam.queued.append(apiResponse);
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, true, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().valid, 2000);
        QCOMPARE(nam.requestedUrls.size(), 1);
        QCOMPARE(nam.requestedUrls.first().host(), QStringLiteral("api.open-meteo.com"));
        QVERIFY(nam.requestedUrls.first().scheme() == QStringLiteral("https"));
        service.stop();
    }

    // Enabled + auto-locate + no coordinates: HTTPS GeoJS lookup, then Open-Meteo.
    {
        // Clear the cache written by the manual-coordinate block above so the service
        // performs its initial fetch instead of serving fresh cached data.
        QFile::remove(WeatherService::cacheFilePath());
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response geoResponse;
        geoResponse.body = geoLocateBody();
        FakeNetworkAccessManager::Response apiResponse;
        apiResponse.body = forecastBody(1.0, 0.0, 12.0, 71);
        nam.queued.append(geoResponse);
        nam.queued.append(apiResponse);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, true, QString(), QString(), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().valid, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().source == QStringLiteral("live"), 2000);

        QCOMPARE(nam.requestedUrls.size(), 2);
        const QUrl geoUrl = nam.requestedUrls.at(0);
        QCOMPARE(geoUrl.scheme(), QStringLiteral("https"));
        QCOMPARE(geoUrl.host(), QStringLiteral("get.geojs.io"));
        QCOMPARE(geoUrl.path(), QStringLiteral("/v1/ip/geo.json"));
        QCOMPARE(nam.requestedTimeouts.at(0), WeatherService::kRequestTimeoutMs);

        const QUrl apiUrl = nam.requestedUrls.at(1);
        QCOMPARE(apiUrl.scheme(), QStringLiteral("https"));
        QCOMPARE(apiUrl.host(), QStringLiteral("api.open-meteo.com"));
        const QUrlQuery query(apiUrl);
        QCOMPARE(query.queryItemValue(QStringLiteral("latitude")), QStringLiteral("52.5200"));
        QCOMPARE(query.queryItemValue(QStringLiteral("longitude")), QStringLiteral("13.4050"));
        QCOMPARE(nam.requestedTimeouts.at(1), WeatherService::kRequestTimeoutMs);

        QCOMPARE(service.lastReading().source, QStringLiteral("live"));
        QCOMPARE(service.lastReading().weatherCode, 71);
        service.stop();
    }
}

void TestWeatherService::freshCacheSkipsImmediateNetworkFetch()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    QVERIFY(service.saveCache(makeReading(
        0.5f, 0.0f, 5.0f, 71, QDateTime::currentDateTimeUtc().addSecs(-300))));
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.start();
    QTest::qWait(100);

    QVERIFY(nam.requestedUrls.isEmpty());
    QVERIFY(service.lastReading().valid);
    QCOMPARE(service.lastReading().source, QStringLiteral("cache"));
    QVERIFY(service.lastReading().weatherCode == 71);
    QVERIFY(service.statusText().contains(QStringLiteral("Cache")));
    service.stop();
}

void TestWeatherService::expiredCacheTriggersImmediateFetch()
{
    FakeNetworkAccessManager nam;
    FakeNetworkAccessManager::Response response;
    response.body = forecastBody(2.0, 0.1, 10.0, 73);
    nam.queued.append(response);

    WeatherService service;
    service.setNetworkAccessManager(&nam);
    QVERIFY(service.saveCache(makeReading(
        0.5f, 0.0f, 5.0f, 71,
        QDateTime::currentDateTimeUtc().addSecs(-WeatherService::kCacheTtlSeconds - 60))));
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.start();

    QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().valid, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().source == QStringLiteral("live"), 2000);
    QCOMPARE(nam.requestedUrls.size(), 1);
    QCOMPARE(service.lastReading().weatherCode, 73);
    QVERIFY(service.statusText().contains(QStringLiteral("Live")));
    service.stop();
}

void TestWeatherService::networkErrorWithoutCacheYieldsNeutral()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);
    QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.start();

    QTRY_VERIFY_WITH_TIMEOUT(readingSpy.count() >= 1, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(service.statusText().contains(QStringLiteral("Offline")), 2000);
    QCOMPARE(nam.requestedUrls.size(), 1);

    const WeatherReading reading = service.lastReading();
    QVERIFY(!reading.valid);
    const WeatherMultipliers mult = mapWeatherToMultipliers(reading, 1.0f);
    QVERIFY(near(mult.densityScale, 1.0f));
    QVERIFY(near(mult.windScale, 1.0f));
    QVERIFY(near(mult.accumulationScale, 1.0f));
    QVERIFY(service.statusText().contains(QStringLiteral("neutral weather")));
    QVERIFY(!QFile::exists(WeatherService::cacheFilePath()));

    const WeatherReading emitted =
        qvariant_cast<WeatherReading>(readingSpy.last().at(0));
    QVERIFY(!emitted.valid);
    service.stop();
}

void TestWeatherService::networkErrorWithCacheFallsBackToCache()
{
    FakeNetworkAccessManager nam;
    FakeNetworkAccessManager::Response failure;
    failure.error = QNetworkReply::HostNotFoundError;
    failure.errorText = QStringLiteral("Simulated offline");
    failure.httpStatus = 0;
    nam.queued.append(failure);

    WeatherService service;
    service.setNetworkAccessManager(&nam);
    const WeatherReading cachedReading = makeReading(
        3.0f, 0.0f, 25.0f, 73, QDateTime::currentDateTimeUtc().addSecs(-120));
    QVERIFY(service.saveCache(cachedReading));

    QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.start();
    QTRY_VERIFY_WITH_TIMEOUT(readingSpy.count() >= 1, 2000);
    service.refreshNow();

    QTRY_VERIFY_WITH_TIMEOUT(service.statusText().contains(QStringLiteral("Offline")), 2000);
    QCOMPARE(nam.requestedUrls.size(), 1);

    const WeatherReading reading = service.lastReading();
    QVERIFY(reading.valid);
    QCOMPARE(reading.source, QStringLiteral("cache"));
    QVERIFY(near(reading.snowfallMmPerHour, 3.0f));
    QVERIFY(near(reading.windKmh, 25.0f));
    QCOMPARE(reading.weatherCode, 73);

    const QString status = service.statusText();
    QVERIFY(status.contains(QStringLiteral("Offline")));
    QVERIFY(status.contains(QStringLiteral("cache"), Qt::CaseInsensitive));
    QVERIFY(status.contains(QStringLiteral("Moderate snow")));
    QVERIFY(status.contains(QStringLiteral("fetched")));

    const WeatherMultipliers mult = mapWeatherToMultipliers(reading, 1.0f);
    QVERIFY(mult.densityScale > 1.0f);
    QVERIFY(mult.windScale > 1.0f);
    QVERIFY(mult.accumulationScale > 1.0f);
    service.stop();
}

void TestWeatherService::disablingResetsToNeutralAndCancelsRequests()
{
    FakeNetworkAccessManager nam;
    FakeNetworkAccessManager::Response response;
    response.body = forecastBody(1.0, 0.0, 5.0, 71);
    nam.queued.append(response);

    WeatherService service;
    service.setNetworkAccessManager(&nam);
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.start();
    QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().valid, 2000);

    QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
    service.configure(false, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    QVERIFY(!service.lastReading().valid);
    QCOMPARE(service.statusText(), QStringLiteral("Disabled"));
    QCOMPARE(readingSpy.count(), 1);
    const WeatherReading emitted =
        qvariant_cast<WeatherReading>(readingSpy.last().at(0));
    QVERIFY(!emitted.valid);
    const int requestCountAfterDisable = nam.requestedUrls.size();
    service.refreshNow();
    QTest::qWait(50);
    QCOMPARE(nam.requestedUrls.size(), requestCountAfterDisable);
    service.stop();
}

int main(int argc, char *argv[])
{
    QTemporaryDir cacheRoot;
    if (!cacheRoot.isValid()) {
        return 1;
    }
    qputenv("XDG_CACHE_HOME", QFile::encodeName(cacheRoot.path()));
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("linux-snow-weather-tests"));
    app.setOrganizationName(QStringLiteral("linux-snow"));
    TestWeatherService tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_weather_service.moc"
