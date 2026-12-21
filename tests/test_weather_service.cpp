#include "ConfigLimits.h"
#include "WeatherService.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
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

QByteArray forecastBody(double snowfall, double rain, double wind, int code,
                        const QString &snowfallUnit = QStringLiteral("cm"),
                        const QString &rainUnit = QStringLiteral("mm"),
                        const QString &windUnit = QStringLiteral("km/h"))
{
    const QString json = QStringLiteral(
        "{\"latitude\":52.52,\"longitude\":13.42,"
        "\"current_units\":{\"time\":\"iso8601\",\"interval\":\"seconds\","
        "\"snowfall\":\"%1\",\"rain\":\"%2\",\"wind_speed_10m\":\"%3\","
        "\"weather_code\":\"wmo code\"},"
        "\"current\":{\"time\":\"2026-12-17T14:00\",\"interval\":900,"
        "\"snowfall\":%4,\"rain\":%5,\"wind_speed_10m\":%6,\"weather_code\":%7}}")
        .arg(snowfallUnit)
        .arg(rainUnit)
        .arg(windUnit)
        .arg(QString::number(snowfall, 'f', 1))
        .arg(QString::number(rain, 'f', 1))
        .arg(QString::number(wind, 'f', 1))
        .arg(code);
    return json.toUtf8();
}

QByteArray openMeteoRealSampleCm()
{
    return QByteArrayLiteral(R"json({
  "latitude": 52.52,
  "longitude": 13.419998,
  "generationtime_ms": 0.08106231689453125,
  "utc_offset_seconds": 0,
  "timezone": "GMT",
  "timezone_abbreviation": "GMT",
  "elevation": 38.0,
  "current_units": {
    "time": "iso8601",
    "interval": "seconds",
    "snowfall": "cm",
    "rain": "mm",
    "wind_speed_10m": "km/h",
    "weather_code": "wmo code"
  },
  "current": {
    "time": "2026-12-21T12:00",
    "interval": 900,
    "snowfall": 1.2,
    "rain": 0.0,
    "wind_speed_10m": 14.8,
    "weather_code": 71
  }
})json");
}

QByteArray openMeteoRealSampleInch()
{
    return QByteArrayLiteral(
        "{\"latitude\":40.7143,\"longitude\":-74.006,\"utc_offset_seconds\":0,"
        "\"timezone\":\"GMT\",\"timezone_abbreviation\":\"GMT\",\"elevation\":10.0,"
        "\"current_units\":{\"time\":\"iso8601\",\"interval\":\"seconds\","
        "\"snowfall\":\"inch\",\"rain\":\"inch\",\"wind_speed_10m\":\"mph\","
        "\"weather_code\":\"wmo code\"},"
        "\"current\":{\"time\":\"2026-12-21T12:00\",\"interval\":900,"
        "\"snowfall\":0.4,\"rain\":0.1,\"wind_speed_10m\":9.7,\"weather_code\":73}}");
}

bool writeRawCache(const QByteArray &json)
{
    const QString path = WeatherService::cacheFilePath();
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const bool ok = file.write(json) == json.size();
    file.close();
    return ok;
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
    void mapUsesMillimetreSnowDepthSemantics();
    void sharedConfigLimitsMatchHistoricalBounds();
    void mapInvalidOrNonFiniteReadingIsNeutral();
    void parseCoordinateUsesCLocale();
    void parseCoordinateEnforcesBoundsAndStrictGrammar();
    void cacheFilePathUsesStandardCacheLocation();
    void cacheRoundTripAndExpiry();
    void cacheRejectsCorruptFile();
    void cacheValidatesVersionAndClampsValues();
    void cacheRejectsFutureTimestamp();
    void networkFetchParsesOpenMeteoAndCaches();
    void openMeteoRealSampleCmAndInchUnits();
    void openMeteoRejectsUnexpectedOrMissingUnits();
    void malformedForecastResponsesAreRejected();
    void httpErrorsWithNoErrorReplyAreHandled();
    void oversizedResponseIsRejected();
    void autoLocateOnlyWhenEnabled();
    void invalidGeolocateResponseIsRejected();
    void freshCacheSkipsImmediateNetworkFetch();
    void expiredCacheTriggersImmediateFetch();
    void nextRefreshDelayComputation();
    void periodicTimerStartsOnlyAfterFetch();
    void identicalReadingsAreDeduped();
    void clearCacheRemovesFileAndResetsReading();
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

void TestWeatherService::mapUsesMillimetreSnowDepthSemantics()
{
    // Stored snowfall is preceding-hour snow depth in mm (1 cm = 10 mm). Light snow
    // (~0.5 mm/h = 0.05 cm/h) has a subtle effect; heavy snow (>=10 mm/h = 1 cm/h) saturates
    // at the calibrated ~1.6x density / ~2.2x accumulation.
    const WeatherReading light =
        makeReading(0.5f, 0.0f, 0.0f, 71, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers lightMult = mapWeatherToMultipliers(light, 1.0f);
    QVERIFY(near(lightMult.densityScale, 1.03f));
    QVERIFY(near(lightMult.accumulationScale, 1.06f));

    const WeatherReading moderate =
        makeReading(5.0f, 0.0f, 0.0f, 73, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers moderateMult = mapWeatherToMultipliers(moderate, 1.0f);
    QVERIFY(near(moderateMult.densityScale, 1.3f));
    QVERIFY(near(moderateMult.accumulationScale, 1.6f));

    const WeatherReading heavy =
        makeReading(10.0f, 0.0f, 0.0f, 75, QDateTime::currentDateTimeUtc());
    const WeatherReading extreme =
        makeReading(25.0f, 0.0f, 0.0f, 75, QDateTime::currentDateTimeUtc());
    const WeatherMultipliers heavyMult = mapWeatherToMultipliers(heavy, 1.0f);
    const WeatherMultipliers extremeMult = mapWeatherToMultipliers(extreme, 1.0f);
    QVERIFY(near(heavyMult.densityScale, 1.6f));
    QVERIFY(near(heavyMult.accumulationScale, 2.2f));
    QVERIFY(near(heavyMult.densityScale, extremeMult.densityScale));
    QVERIFY(near(heavyMult.accumulationScale, extremeMult.accumulationScale));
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

void TestWeatherService::parseCoordinateEnforcesBoundsAndStrictGrammar()
{
    double value = 0.0;
    QVERIFY(parseCoordinate(QStringLiteral("90"), &value, -90.0, 90.0));
    QVERIFY(near(static_cast<float>(value), 90.0f));
    QVERIFY(parseCoordinate(QStringLiteral("-90.0"), &value, -90.0, 90.0));
    QVERIFY(near(static_cast<float>(value), -90.0f));
    QVERIFY(!parseCoordinate(QStringLiteral("90.0001"), &value, -90.0, 90.0));
    QVERIFY(!parseCoordinate(QStringLiteral("-90.1"), &value, -90.0, 90.0));

    QVERIFY(parseCoordinate(QStringLiteral("180"), &value, -180.0, 180.0));
    QVERIFY(parseCoordinate(QStringLiteral("-180.0"), &value, -180.0, 180.0));
    QVERIFY(!parseCoordinate(QStringLiteral("180.1"), &value, -180.0, 180.0));
    QVERIFY(!parseCoordinate(QStringLiteral("-180.0001"), &value, -180.0, 180.0));

    // Strict canonical decimal grammar (shared with the Settings dialog).
    QVERIFY(parseCoordinate(QStringLiteral("+52.5"), &value, -90.0, 90.0));
    QVERIFY(near(static_cast<float>(value), 52.5f));
    QVERIFY(!parseCoordinate(QStringLiteral("45."), &value, -90.0, 90.0));
    QVERIFY(!parseCoordinate(QStringLiteral(".5"), &value, -90.0, 90.0));
    QVERIFY(!parseCoordinate(QStringLiteral("1e2"), &value, -90.0, 90.0));
    QVERIFY(!parseCoordinate(QStringLiteral("12,5"), &value, -90.0, 90.0));
    QVERIFY(!parseCoordinate(QStringLiteral("52.5 degrees"), &value, -90.0, 90.0));
    QVERIFY(!parseCoordinate(QStringLiteral("-"), &value, -90.0, 90.0));

    // The 2-argument overload accepts the full geographic range [-180, 180] only.
    QVERIFY(parseCoordinate(QStringLiteral("120.5"), &value));
    QVERIFY(!parseCoordinate(QStringLiteral("180.5"), &value));

    // Service configure uses the same canonical validation: out-of-range manual coords are
    // ignored and no network request is made.
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);
    service.configure(true, false, QStringLiteral("91.0"), QStringLiteral("13.4050"), 30);
    service.start();
    QTest::qWait(50);
    QVERIFY(nam.requestedUrls.isEmpty());
    QVERIFY(!service.lastReading().valid);
    QVERIFY(service.statusText().contains(QStringLiteral("Waiting for coordinates")));
    service.stop();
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

void TestWeatherService::cacheValidatesVersionAndClampsValues()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    const QString nowText = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    auto makeCacheJson = [&nowText](const QString &versionField, const QString &values) {
        return QStringLiteral("{\"version\":%1,\"valid\":true,%2,"
                              "\"fetchedAt\":\"%3\"}")
            .arg(versionField, values, nowText)
            .toUtf8();
    };
    const QString normalValues = QStringLiteral(
        "\"snowfallMmPerHour\":1.5,\"rainMmPerHour\":0.2,\"windKmh\":10.0,\"weatherCode\":71");

    // Version must be present and exactly match kCacheVersion.
    QCOMPARE(WeatherService::kCacheVersion, 1);
    WeatherReading out;
    out.valid = true;
    QVERIFY(writeRawCache(makeCacheJson(QStringLiteral("2"), normalValues)));
    QVERIFY(!service.loadCache(&out));
    QVERIFY(!out.valid);
    QVERIFY(writeRawCache(makeCacheJson(QStringLiteral("\"1\""), normalValues)));
    QVERIFY(!service.loadCache(&out));
    QVERIFY(writeRawCache(makeCacheJson(QStringLiteral("3"), normalValues)));
    QVERIFY(!service.loadCache(&out));
    QVERIFY(writeRawCache(QStringLiteral("{\"valid\":true,%1,\"fetchedAt\":\"%2\"}")
                              .arg(normalValues, nowText)
                              .toUtf8()));
    QVERIFY(!service.loadCache(&out));
    QVERIFY(!out.valid);

    // Current version with overflowing/negative values is clamped to the same bounds as
    // parseForecastJson instead of becoming +inf when narrowed to float.
    const QString overflowValues = QStringLiteral(
        "\"snowfallMmPerHour\":1e308,\"rainMmPerHour\":-5.0,"
        "\"windKmh\":1e308,\"weatherCode\":1e308");
    QVERIFY(writeRawCache(
        makeCacheJson(QString::number(WeatherService::kCacheVersion), overflowValues)));
    QVERIFY(service.loadCache(&out));
    QVERIFY(out.valid);
    QVERIFY(std::isfinite(out.snowfallMmPerHour));
    QVERIFY(near(out.snowfallMmPerHour, 100000.0f));
    QVERIFY(near(out.rainMmPerHour, 0.0f));
    QVERIFY(std::isfinite(out.windKmh));
    QVERIFY(near(out.windKmh, 100000.0f));
    QCOMPARE(out.weatherCode, 999);

    // saveCache writes the current schema version.
    QVERIFY(service.saveCache(makeReading(2.0f, 0.0f, 5.0f, 71,
                                          QDateTime::currentDateTimeUtc().addSecs(-30))));
    QFile savedFile(WeatherService::cacheFilePath());
    QVERIFY(savedFile.open(QIODevice::ReadOnly));
    const QJsonObject savedObject = QJsonDocument::fromJson(savedFile.readAll()).object();
    QCOMPARE(savedObject.value(QStringLiteral("version")).toInt(),
             WeatherService::kCacheVersion);
    QVERIFY(nam.requestedUrls.isEmpty());
}

void TestWeatherService::cacheRejectsFutureTimestamp()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    const QDateTime now = QDateTime::currentDateTimeUtc();
    QVERIFY(service.saveCache(
        makeReading(1.0f, 0.0f, 5.0f, 71, now.addSecs(3600))));
    WeatherReading out;
    out.valid = true;
    QVERIFY(!service.loadCache(&out));
    QVERIFY(!out.valid);

    // Small clock skew (within the 300 s tolerance) is still accepted.
    QVERIFY(service.saveCache(
        makeReading(1.0f, 0.0f, 5.0f, 71, now.addSecs(60))));
    QVERIFY(service.loadCache(&out));
    QVERIFY(out.valid);
    QVERIFY(near(out.snowfallMmPerHour, 1.0f));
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
    // 4.5 cm of preceding-hour snowfall -> 45 mm snow depth.
    QVERIFY(near(reading.snowfallMmPerHour, 45.0f));
    QVERIFY(near(reading.rainMmPerHour, 0.2f));
    QVERIFY(near(reading.windKmh, 28.4f));
    QCOMPARE(reading.weatherCode, 75);
    QCOMPARE(reading.source, QStringLiteral("live"));
    QVERIFY(reading.fetchedAt.isValid());

    const QString status = service.statusText();
    QVERIFY(status.contains(QStringLiteral("Live")));
    QVERIFY(status.contains(QStringLiteral("Heavy snow")));
    QVERIFY(status.contains(QStringLiteral("snowfall 4.5 cm/h")));
    QVERIFY(!status.contains(QStringLiteral("snowfall 4.5 mm/h")));
    QVERIFY(status.contains(QStringLiteral("fetched")));
    QVERIFY(status.contains(QStringLiteral("UTC")));
    QVERIFY(readingSpy.count() >= 1);
    QVERIFY(statusSpy.count() >= 1);

    WeatherReading cached;
    QVERIFY(service.loadCache(&cached));
    QCOMPARE(cached.source, QStringLiteral("cache"));
    QVERIFY(near(cached.snowfallMmPerHour, 45.0f));
    QVERIFY(near(cached.windKmh, 28.4f));
    QCOMPARE(cached.weatherCode, 75);
    service.stop();
}

void TestWeatherService::openMeteoRealSampleCmAndInchUnits()
{
    // Real Open-Meteo response shape (current + current_units): metric cm/mm/km/h sample.
    {
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = openMeteoRealSampleCm();
        nam.queued.append(response);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("52.52"), QStringLiteral("13.42"), 30);
        service.start();

        QTRY_VERIFY_WITH_TIMEOUT(
            service.lastReading().source == QStringLiteral("live"), 2000);
        const WeatherReading reading = service.lastReading();
        QVERIFY(reading.valid);
        QVERIFY(near(reading.snowfallMmPerHour, 12.0f)); // 1.2 cm -> 12 mm
        QVERIFY(near(reading.rainMmPerHour, 0.0f));
        QVERIFY(near(reading.windKmh, 14.8f));
        QCOMPARE(reading.weatherCode, 71);
        QVERIFY(service.statusText().contains(QStringLiteral("snowfall 1.2 cm/h")));
        QVERIFY(service.statusText().contains(QStringLiteral("Light snow")));
        WeatherReading cached;
        QVERIFY(service.loadCache(&cached));
        QVERIFY(near(cached.snowfallMmPerHour, 12.0f));
        QVERIFY(near(cached.windKmh, 14.8f));
        service.stop();
    }

    // Imperial units response: inch snowfall/rain and mph wind are converted.
    QFile::remove(WeatherService::cacheFilePath());
    {
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = openMeteoRealSampleInch();
        nam.queued.append(response);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("40.7143"), QStringLiteral("-74.0060"), 30);
        service.start();

        QTRY_VERIFY_WITH_TIMEOUT(
            service.lastReading().source == QStringLiteral("live"), 2000);
        const WeatherReading reading = service.lastReading();
        QVERIFY(reading.valid);
        // 0.4 inch * 25.4 = 10.16 mm; 0.1 inch rain = 2.54 mm; 9.7 mph = 15.6106 km/h
        QVERIFY(near(reading.snowfallMmPerHour, 10.16f, 0.01f));
        QVERIFY(near(reading.rainMmPerHour, 2.54f, 0.01f));
        QVERIFY(near(reading.windKmh, 15.61f, 0.02f));
        QCOMPARE(reading.weatherCode, 73);
        QVERIFY(service.statusText().contains(QStringLiteral("snowfall 1.0 cm/h")));
        WeatherReading cached;
        QVERIFY(service.loadCache(&cached));
        QVERIFY(near(cached.snowfallMmPerHour, 10.16f, 0.01f));
        service.stop();
    }

    // Sanity: default (metric) sample body matches the helper's current_units shape.
    QFile::remove(WeatherService::cacheFilePath());
    FakeNetworkAccessManager nam;
    FakeNetworkAccessManager::Response response;
    response.body = forecastBody(1.0, 0.0, 10.0, 71, QStringLiteral("inch"),
                                 QStringLiteral("mm"), QStringLiteral("km/h"));
    nam.queued.append(response);
    WeatherService service;
    service.setNetworkAccessManager(&nam);
    service.configure(true, false, QStringLiteral("52.52"), QStringLiteral("13.42"), 30);
    service.start();
    QTRY_VERIFY_WITH_TIMEOUT(service.lastReading().source == QStringLiteral("live"), 2000);
    QVERIFY(near(service.lastReading().snowfallMmPerHour, 25.4f));
    service.stop();
}

void TestWeatherService::openMeteoRejectsUnexpectedOrMissingUnits()
{
    const QByteArray currentOnly = QByteArrayLiteral(
        "{\"latitude\":52.52,\"longitude\":13.42,"
        "\"current\":{\"snowfall\":1.0,\"rain\":0.0,\"wind_speed_10m\":10.0,"
        "\"weather_code\":71}}");
    const QByteArray unitsNotObject = QByteArrayLiteral(
        "{\"current_units\":\"cm\",\"current\":{\"snowfall\":1.0,\"rain\":0.0,"
        "\"wind_speed_10m\":10.0,\"weather_code\":71}}");
    const QByteArray snowfallMmUnit = forecastBody(1.0, 0.0, 10.0, 71,
                                                   QStringLiteral("mm"));
    const QByteArray snowfallMeterUnit = forecastBody(1.0, 0.0, 10.0, 71,
                                                      QStringLiteral("m"));
    const QByteArray rainCmUnit = forecastBody(1.0, 0.0, 10.0, 71,
                                               QStringLiteral("cm"),
                                               QStringLiteral("cm"));
    const QByteArray windBadUnit = forecastBody(1.0, 0.0, 10.0, 71,
                                                QStringLiteral("cm"),
                                                QStringLiteral("mm"),
                                                QStringLiteral("kmh"));

    for (const QByteArray &body : {currentOnly, unitsNotObject, snowfallMmUnit,
                                   snowfallMeterUnit, rainCmUnit, windBadUnit}) {
        QFile::remove(WeatherService::cacheFilePath());
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = body;
        nam.queued.append(response);
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.statusText().contains(QStringLiteral("Invalid weather response")), 2000);
        QVERIFY(!service.lastReading().valid);
        QVERIFY(!QFile::exists(WeatherService::cacheFilePath()));
        QCOMPARE(nam.requestedUrls.size(), 1);
        QVERIFY(readingSpy.count() >= 1);
        service.stop();
    }
}

void TestWeatherService::malformedForecastResponsesAreRejected()
{
    const QList<QByteArray> badBodies = {
        QByteArrayLiteral("not json at all"),
        QByteArrayLiteral("[]"),
        QByteArrayLiteral("{}"),
        QByteArrayLiteral("{\"current\":42,\"current_units\":{}}"),
        forecastBody(1.0, 0.0, 10.0, 71).replace("\"snowfall\":1.0", "\"snowfall\":\"1.0\""),
        forecastBody(1.0, 0.0, 10.0, 71).replace("\"rain\":0.0", "\"rain\":null"),
        forecastBody(1.0, 0.0, 10.0, 71).replace("\"wind_speed_10m\":10.0",
                                                 "\"wind_speed_10m\":\"10.0\""),
        forecastBody(1.0, 0.0, 10.0, 71).replace("\"weather_code\":71",
                                                 "\"weather_code\":\"71\""),
        forecastBody(1.0, 0.0, 10.0, 71).replace("\"weather_code\":71",
                                                 "\"weather_code\":null"),
        QByteArrayLiteral(
            "{\"current_units\":{\"rain\":\"mm\",\"wind_speed_10m\":\"km/h\","
            "\"snowfall\":\"cm\"},"
            "\"current\":{\"snowfall\":1.0,\"rain\":0.0,\"wind_speed_10m\":10.0}}"),
    };

    for (const QByteArray &body : badBodies) {
        QFile::remove(WeatherService::cacheFilePath());
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = body;
        nam.queued.append(response);
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.statusText().contains(QStringLiteral("Invalid weather response")), 2000);
        QVERIFY(!service.lastReading().valid);
        QVERIFY(!QFile::exists(WeatherService::cacheFilePath()));
        service.stop();
    }

    // Missing individual current fields only (with valid units) are also rejected.
    for (const QString &missingKey : {QStringLiteral("snowfall"), QStringLiteral("rain"),
                                      QStringLiteral("wind_speed_10m")}) {
        QFile::remove(WeatherService::cacheFilePath());
        QJsonObject current;
        current.insert(QStringLiteral("snowfall"), 1.0);
        current.insert(QStringLiteral("rain"), 0.0);
        current.insert(QStringLiteral("wind_speed_10m"), 10.0);
        current.insert(QStringLiteral("weather_code"), 71);
        current.remove(missingKey);
        QJsonObject units;
        units.insert(QStringLiteral("snowfall"), QStringLiteral("cm"));
        units.insert(QStringLiteral("rain"), QStringLiteral("mm"));
        units.insert(QStringLiteral("wind_speed_10m"), QStringLiteral("km/h"));
        QJsonObject root;
        root.insert(QStringLiteral("current"), current);
        root.insert(QStringLiteral("current_units"), units);
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
        nam.queued.append(response);
        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.statusText().contains(QStringLiteral("Invalid weather response")), 2000);
        QVERIFY(!service.lastReading().valid);
        service.stop();
    }
}

void TestWeatherService::httpErrorsWithNoErrorReplyAreHandled()
{
    // HTTP 429 with QNetworkReply::NoError (fake network stack) -> neutral offline failure.
    {
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = QByteArrayLiteral(
            "{\"error\":true,\"reason\":\"Minutely API request limit exceeded\"}");
        response.error = QNetworkReply::NoError;
        response.httpStatus = 429;
        nam.queued.append(response);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.statusText().contains(QStringLiteral("HTTP 429")), 2000);
        QVERIFY(!service.lastReading().valid);
        QVERIFY(service.statusText().contains(QStringLiteral("Offline")));
        QVERIFY(service.statusText().contains(QStringLiteral("neutral weather")));
        QVERIFY(!QFile::exists(WeatherService::cacheFilePath()));
        service.stop();
    }

    // HTTP 500 with QNetworkReply::NoError falls back to fresh cache when available.
    QFile::remove(WeatherService::cacheFilePath());
    {
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = QByteArrayLiteral("{\"error\":true,\"reason\":\"internal\"}");
        response.error = QNetworkReply::NoError;
        response.httpStatus = 500;
        nam.queued.append(response);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        const WeatherReading cachedReading =
            makeReading(2.0f, 0.0f, 12.0f, 73, QDateTime::currentDateTimeUtc().addSecs(-60));
        QVERIFY(service.saveCache(cachedReading));
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        // Fresh cache serves immediately; manually refresh to hit the queued HTTP 500.
        QVERIFY(service.lastReading().valid);
        service.refreshNow();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.statusText().contains(QStringLiteral("HTTP 500")), 2000);
        QVERIFY(service.lastReading().valid);
        QCOMPARE(service.lastReading().source, QStringLiteral("cache"));
        QVERIFY(service.statusText().contains(QStringLiteral("Offline")));
        QVERIFY(service.statusText().contains(QStringLiteral("cache"),
                                              Qt::CaseInsensitive));
        service.stop();
    }
}

void TestWeatherService::oversizedResponseIsRejected()
{
    // Response larger than the 256 KiB cap is rejected without parsing or caching.
    {
        const QByteArray huge(WeatherService::kMaxResponseBytes + 1, 'x');
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = huge;
        nam.queued.append(response);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.statusText().contains(QStringLiteral("too large")), 2000);
        QVERIFY(!service.lastReading().valid);
        QVERIFY(service.statusText().contains(QStringLiteral("neutral weather")));
        QVERIFY(!QFile::exists(WeatherService::cacheFilePath()));
        QCOMPARE(nam.requestedUrls.size(), 1);
        service.stop();
    }

    // A valid payload padded to exactly the cap is still accepted (boundary inclusive).
    {
        QFile::remove(WeatherService::cacheFilePath());
        QByteArray body = forecastBody(1.0, 0.0, 10.0, 71);
        QVERIFY(body.size() < WeatherService::kMaxResponseBytes);
        body.append(QByteArray(static_cast<int>(WeatherService::kMaxResponseBytes - body.size()),
                               ' '));
        QCOMPARE(static_cast<qint64>(body.size()), WeatherService::kMaxResponseBytes);
        FakeNetworkAccessManager nam;
        FakeNetworkAccessManager::Response response;
        response.body = body;
        nam.queued.append(response);

        WeatherService service;
        service.setNetworkAccessManager(&nam);
        service.configure(true, false, QStringLiteral("52.5200"),
                          QStringLiteral("13.4050"), 30);
        service.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            service.lastReading().source == QStringLiteral("live"), 2000);
        QVERIFY(service.lastReading().valid);
        QVERIFY(near(service.lastReading().snowfallMmPerHour, 10.0f));
        service.stop();
    }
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

void TestWeatherService::invalidGeolocateResponseIsRejected()
{
    // GeoJS response with out-of-range coordinates must not trigger a forecast request.
    FakeNetworkAccessManager nam;
    FakeNetworkAccessManager::Response response;
    response.body = QByteArrayLiteral(
        "{\"latitude\":\"91.0\",\"longitude\":\"13.4050\",\"city\":\"Nowhere\"}");
    nam.queued.append(response);

    WeatherService service;
    service.setNetworkAccessManager(&nam);
    service.configure(true, true, QString(), QString(), 30);
    service.start();
    QTRY_VERIFY_WITH_TIMEOUT(
        service.statusText().contains(QStringLiteral("Invalid geolocation response")), 2000);
    QCOMPARE(nam.requestedUrls.size(), 1);
    QCOMPARE(nam.requestedUrls.first().host(), QStringLiteral("get.geojs.io"));
    QVERIFY(!service.lastReading().valid);
    service.stop();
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
    // No periodic timer is started while waiting for the single-shot cache-TTL refresh.
    bool periodicActive = false;
    for (QTimer *timer : service.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (!timer->isSingleShot() && timer->interval() == 30 * 60 * 1000 && timer->isActive()) {
            periodicActive = true;
        }
    }
    QVERIFY(!periodicActive);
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

void TestWeatherService::nextRefreshDelayComputation()
{
    const qint64 minute = 60LL * 1000LL;
    // No fresh cache / expired cache -> immediate refresh.
    QCOMPARE(WeatherService::nextRefreshDelayMs(-1, 30), qint64(0));
    QCOMPARE(WeatherService::nextRefreshDelayMs(WeatherService::kCacheTtlSeconds * 1000LL, 30),
             qint64(0));
    QCOMPARE(WeatherService::nextRefreshDelayMs(
                 WeatherService::kCacheTtlSeconds * 1000LL + 60000, 30),
             qint64(0));
    // Fresh cache: remaining TTL, capped at intervalMinutes.
    QCOMPARE(WeatherService::nextRefreshDelayMs(0, 30), 30 * minute);
    QCOMPARE(WeatherService::nextRefreshDelayMs(5 * minute, 30), 25 * minute);
    QCOMPARE(WeatherService::nextRefreshDelayMs(5 * minute, 15), 15 * minute);
    // Invalid/out-of-range intervals use default 30 or clamp to [15, 180].
    QCOMPARE(WeatherService::nextRefreshDelayMs(5 * minute, 0), 25 * minute);
    QCOMPARE(WeatherService::nextRefreshDelayMs(5 * minute, -10), 25 * minute);
    QCOMPARE(WeatherService::nextRefreshDelayMs(5 * minute, 5), 15 * minute);
    QCOMPARE(WeatherService::nextRefreshDelayMs(5 * minute, 500), 25 * minute);
    // The remaining TTL (30 min max) always caps the interval, even when interval > TTL.
    QCOMPARE(WeatherService::nextRefreshDelayMs(0, 500), 30 * minute);
    // Extreme age values do not overflow.
    QCOMPARE(WeatherService::nextRefreshDelayMs(std::numeric_limits<qint64>::max(), 30),
             qint64(0));
}

void TestWeatherService::periodicTimerStartsOnlyAfterFetch()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    QVERIFY(service.saveCache(makeReading(
        0.5f, 0.0f, 5.0f, 71, QDateTime::currentDateTimeUtc().addSecs(-60))));
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 45);
    service.start();
    QTest::qWait(50);

    QTimer *periodic = nullptr;
    for (QTimer *timer : service.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (!timer->isSingleShot() && timer->interval() == 45 * 60 * 1000) {
            periodic = timer;
            break;
        }
    }
    QVERIFY(periodic != nullptr);
    QVERIFY(!periodic->isActive());
    QVERIFY(nam.requestedUrls.isEmpty());

    FakeNetworkAccessManager::Response response;
    response.body = forecastBody(1.0, 0.0, 8.0, 71);
    nam.queued.append(response);
    service.refreshNow();
    QTRY_VERIFY_WITH_TIMEOUT(
        service.lastReading().source == QStringLiteral("live"), 2000);
    QVERIFY(periodic->isActive());
    QCOMPARE(periodic->interval(), 45 * 60 * 1000);

    service.stop();
    QVERIFY(!periodic->isActive());
}

void TestWeatherService::identicalReadingsAreDeduped()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);

    const WeatherReading cachedReading =
        makeReading(0.75f, 0.25f, 5.0f, 71, QDateTime::currentDateTimeUtc().addSecs(-120));
    QVERIFY(service.saveCache(cachedReading));
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
    QSignalSpy statusSpy(&service, &WeatherService::statusChanged);
    service.start();
    QTest::qWait(50);

    QCOMPARE(readingSpy.count(), 1);
    QCOMPARE(service.lastReading().source, QStringLiteral("cache"));
    QVERIFY(service.statusText().contains(QStringLiteral("Cache")));

    // A failed refresh falls back to the identical cached reading: the status changes, but
    // readingUpdated must not be emitted again for identical data.
    FakeNetworkAccessManager::Response failure;
    failure.error = QNetworkReply::HostNotFoundError;
    failure.errorText = QStringLiteral("Simulated offline");
    failure.httpStatus = 0;
    nam.queued.append(failure);
    service.refreshNow();
    QTRY_VERIFY_WITH_TIMEOUT(
        service.statusText().contains(QStringLiteral("Offline (cache)")), 2000);
    QCOMPARE(readingSpy.count(), 1);
    QVERIFY(statusSpy.count() >= 1);
    QVERIFY(near(service.lastReading().snowfallMmPerHour, 0.75f));

    // A genuinely different live reading emits again.
    FakeNetworkAccessManager::Response changed;
    changed.body = forecastBody(2.5, 0.1, 20.0, 75);
    nam.queued.append(changed);
    service.refreshNow();
    QTRY_VERIFY_WITH_TIMEOUT(
        service.lastReading().source == QStringLiteral("live"), 2000);
    QCOMPARE(readingSpy.count(), 2);
    QVERIFY(near(service.lastReading().snowfallMmPerHour, 25.0f));
    service.stop();
}

void TestWeatherService::clearCacheRemovesFileAndResetsReading()
{
    FakeNetworkAccessManager nam;
    WeatherService service;
    service.setNetworkAccessManager(&nam);
    QVERIFY(service.saveCache(makeReading(
        1.5f, 0.0f, 8.0f, 73, QDateTime::currentDateTimeUtc().addSecs(-60))));
    service.configure(true, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    QSignalSpy readingSpy(&service, &WeatherService::readingUpdated);
    QSignalSpy statusSpy(&service, &WeatherService::statusChanged);
    service.start();
    QTest::qWait(50);

    QVERIFY(service.lastReading().valid);
    QCOMPARE(service.lastReading().source, QStringLiteral("cache"));
    QCOMPARE(readingSpy.count(), 1);
    QVERIFY(QFile::exists(WeatherService::cacheFilePath()));

    service.clearCache();
    QVERIFY(!QFile::exists(WeatherService::cacheFilePath()));
    WeatherReading loaded;
    QVERIFY(!service.loadCache(&loaded));
    QVERIFY(!loaded.valid);
    QVERIFY(!service.lastReading().valid);
    QVERIFY(service.lastReading().source.isEmpty());
    QCOMPARE(readingSpy.count(), 2);
    const WeatherReading emitted = qvariant_cast<WeatherReading>(readingSpy.last().at(0));
    QVERIFY(!emitted.valid);
    QCOMPARE(service.statusText(), QStringLiteral("Cache cleared"));
    QVERIFY(statusSpy.count() >= 1);
    QVERIFY(nam.requestedUrls.isEmpty());

    // Clearing an already-empty cache is a no-op (no duplicate readingUpdated).
    service.clearCache();
    QCOMPARE(readingSpy.count(), 2);

    // Disabled service keeps its Disabled status when clearing cache.
    service.stop();
    service.configure(false, false, QStringLiteral("52.5200"), QStringLiteral("13.4050"), 30);
    service.clearCache();
    QCOMPARE(service.statusText(), QStringLiteral("Disabled"));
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
