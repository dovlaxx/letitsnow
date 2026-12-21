#include "WeatherService.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {

constexpr float kMinOutputMultiplier = 0.5f;
constexpr float kMaxOutputMultiplier = 2.5f;
// Audit against the corrected unit: snowfall is stored as preceding-hour snow depth in mm
// (10 mm = 1 cm of snow). Light snow (~0.5 mm/h) maps to ~1.03x density / 1.06x
// accumulation, moderate snow (5 mm/h = 0.5 cm/h) to 1.3x / 1.6x, and heavy snow
// (>=10 mm/h = 1 cm/h) saturates at 1.6x / 2.2x with influence 1.0.
constexpr float kMaxSnowfallForMapping = 10.0f;
constexpr float kMaxWindForMapping = 120.0f;
constexpr float kCalmWindKmh = 10.0f;
constexpr float kDensityPerSnowfall = 0.06f;
constexpr float kAccumulationPerSnowfall = 0.12f;
constexpr float kWindPerKmh = 0.01f;

// Same storage bounds used by both parseForecastJson and loadCache so a corrupted cache can
// never inject infinities/overflow into the simulation.
constexpr double kMaxMetricValue = 100000.0;
constexpr double kMaxWeatherCodeValue = 999.0;

// Unit conversion factors to the canonical stored units (mm and km/h).
constexpr double kMmPerCm = 10.0;
constexpr double kMmPerInch = 25.4;
constexpr double kKmhPerMps = 3.6;
constexpr double kKmhPerMph = 1.609344;
constexpr double kKmhPerKnot = 1.852;

const char kForecastEndpoint[] = "https://api.open-meteo.com/v1/forecast";
const char kGeoLocateEndpoint[] = "https://get.geojs.io/v1/ip/geo.json";
const char kOpenMeteoCurrentFields[] = "snowfall,rain,wind_speed_10m,weather_code";

QString weatherCodeDescription(int code)
{
    switch (code) {
    case 0:
        return QStringLiteral("Clear sky");
    case 1:
        return QStringLiteral("Mainly clear");
    case 2:
        return QStringLiteral("Partly cloudy");
    case 3:
        return QStringLiteral("Overcast");
    case 45:
    case 48:
        return QStringLiteral("Fog");
    case 51:
    case 53:
    case 55:
        return QStringLiteral("Drizzle");
    case 56:
    case 57:
        return QStringLiteral("Freezing drizzle");
    case 61:
    case 63:
    case 65:
        return QStringLiteral("Rain");
    case 66:
    case 67:
        return QStringLiteral("Freezing rain");
    case 71:
        return QStringLiteral("Light snow");
    case 73:
        return QStringLiteral("Moderate snow");
    case 75:
        return QStringLiteral("Heavy snow");
    case 77:
        return QStringLiteral("Snow grains");
    case 80:
    case 81:
    case 82:
        return QStringLiteral("Rain showers");
    case 85:
    case 86:
        return QStringLiteral("Snow showers");
    case 95:
        return QStringLiteral("Thunderstorm");
    case 96:
    case 99:
        return QStringLiteral("Thunderstorm with hail");
    default:
        return QStringLiteral("Unknown conditions");
    }
}

QString formatTimestamp(const QDateTime &dateTime)
{
    if (!dateTime.isValid()) {
        return QStringLiteral("unknown");
    }
    return dateTime.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm 'UTC'"));
}

QString formatConditions(const WeatherReading &reading)
{
    // snowfallMmPerHour stores preceding-hour snow depth in mm; display it in the friendlier
    // cm/h unit (10 mm = 1 cm). Rain stays in mm/h and wind in km/h.
    return QStringLiteral("%1 (code %2), snowfall %3 cm/h, rain %4 mm/h, wind %5 km/h")
        .arg(weatherCodeDescription(reading.weatherCode))
        .arg(reading.weatherCode)
        .arg(static_cast<double>(reading.snowfallMmPerHour) / kMmPerCm, 0, 'f', 1)
        .arg(static_cast<double>(reading.rainMmPerHour), 0, 'f', 1)
        .arg(static_cast<double>(reading.windKmh), 0, 'f', 1);
}

QString formatStatus(const WeatherReading &reading, const QString &prefix)
{
    return QStringLiteral("%1: %2 - fetched %3")
        .arg(prefix, formatConditions(reading), formatTimestamp(reading.fetchedAt));
}

bool readCoordinateValue(const QJsonObject &object, const QString &key, double minValue,
                         double maxValue, double *out)
{
    const QJsonValue value = object.value(key);
    if (value.isString()) {
        return parseCoordinate(value.toString(), out, minValue, maxValue);
    }
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (!std::isfinite(number) || number < minValue || number > maxValue) {
            return false;
        }
        if (out) {
            *out = number;
        }
        return true;
    }
    return false;
}

bool parseGeoLocateJson(const QByteArray &body, double *latitude, double *longitude)
{
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject object = document.object();
    double lat = 0.0;
    double lon = 0.0;
    if (!readCoordinateValue(object, QStringLiteral("latitude"), -90.0, 90.0, &lat)
        || !readCoordinateValue(object, QStringLiteral("longitude"), -180.0, 180.0, &lon)) {
        return false;
    }
    if (latitude) {
        *latitude = lat;
    }
    if (longitude) {
        *longitude = lon;
    }
    return true;
}

bool readUnitString(const QJsonObject &units, const QString &key, QString *out)
{
    const QJsonValue value = units.value(key);
    if (!value.isString()) {
        return false;
    }
    const QString unit = value.toString().trimmed().toLower();
    if (unit.isEmpty()) {
        return false;
    }
    if (out) {
        *out = unit;
    }
    return true;
}

bool parseForecastJson(const QByteArray &body, WeatherReading *out)
{
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject root = document.object();
    const QJsonValue currentValue = root.value(QStringLiteral("current"));
    if (!currentValue.isObject()) {
        return false;
    }
    const QJsonObject current = currentValue.toObject();

    // Open-Meteo returns a current_units object describing the units of every field in
    // current. Validate it so an API default change cannot silently misinterpret values.
    const QJsonValue unitsValue = root.value(QStringLiteral("current_units"));
    if (!unitsValue.isObject()) {
        return false;
    }
    const QJsonObject units = unitsValue.toObject();
    QString snowfallUnit;
    QString rainUnit;
    QString windUnit;
    if (!readUnitString(units, QStringLiteral("snowfall"), &snowfallUnit)
        || !readUnitString(units, QStringLiteral("rain"), &rainUnit)
        || !readUnitString(units, QStringLiteral("wind_speed_10m"), &windUnit)) {
        return false;
    }

    double snowfallToMm = 0.0;
    if (snowfallUnit == QLatin1String("cm")) {
        snowfallToMm = kMmPerCm;
    } else if (snowfallUnit == QLatin1String("inch")) {
        snowfallToMm = kMmPerInch;
    } else {
        return false;
    }
    double rainToMm = 0.0;
    if (rainUnit == QLatin1String("mm")) {
        rainToMm = 1.0;
    } else if (rainUnit == QLatin1String("inch")) {
        rainToMm = kMmPerInch;
    } else {
        return false;
    }
    double windToKmh = 0.0;
    if (windUnit == QLatin1String("km/h")) {
        windToKmh = 1.0;
    } else if (windUnit == QLatin1String("m/s")) {
        windToKmh = kKmhPerMps;
    } else if (windUnit == QLatin1String("mph")) {
        windToKmh = kKmhPerMph;
    } else if (windUnit == QLatin1String("kn")) {
        windToKmh = kKmhPerKnot;
    } else {
        return false;
    }

    auto readNumber = [&current](const QString &key, double *value) -> bool {
        const QJsonValue jsonValue = current.value(key);
        if (!jsonValue.isDouble()) {
            return false;
        }
        const double number = jsonValue.toDouble();
        if (!std::isfinite(number)) {
            return false;
        }
        *value = number;
        return true;
    };

    double snowfall = 0.0;
    double rain = 0.0;
    double wind = 0.0;
    if (!readNumber(QStringLiteral("snowfall"), &snowfall)
        || !readNumber(QStringLiteral("rain"), &rain)
        || !readNumber(QStringLiteral("wind_speed_10m"), &wind)) {
        return false;
    }
    const QJsonValue codeValue = current.value(QStringLiteral("weather_code"));
    if (!codeValue.isDouble()) {
        return false;
    }
    const double code = codeValue.toDouble();
    if (!std::isfinite(code)) {
        return false;
    }

    const double snowfallMm = snowfall * snowfallToMm;
    const double rainMm = rain * rainToMm;
    const double windKmh = wind * windToKmh;
    if (!std::isfinite(snowfallMm) || !std::isfinite(rainMm) || !std::isfinite(windKmh)) {
        return false;
    }

    WeatherReading reading;
    reading.valid = true;
    // snow accumulation is stored as mm of snow depth in the preceding hour (not liquid
    // water equivalent): cm x 10 or inch x 25.4.
    reading.snowfallMmPerHour =
        static_cast<float>(std::clamp(snowfallMm, 0.0, kMaxMetricValue));
    reading.rainMmPerHour = static_cast<float>(std::clamp(rainMm, 0.0, kMaxMetricValue));
    reading.windKmh = static_cast<float>(std::clamp(windKmh, 0.0, kMaxMetricValue));
    reading.weatherCode = static_cast<int>(std::clamp(code, 0.0, kMaxWeatherCodeValue));
    if (out) {
        *out = reading;
    }
    return true;
}

bool readingsEqual(const WeatherReading &a, const WeatherReading &b)
{
    // Compare simulation-relevant weather content only. Timestamp/source changes still update
    // the status text (statusChanged) but do not need to trigger readingUpdated when the
    // conditions are unchanged.
    return a.valid == b.valid && a.weatherCode == b.weatherCode
        && a.snowfallMmPerHour == b.snowfallMmPerHour && a.rainMmPerHour == b.rainMmPerHour
        && a.windKmh == b.windKmh;
}

} // namespace

WeatherMultipliers mapWeatherToMultipliers(const WeatherReading &reading, float influence)
{
    const WeatherMultipliers neutral{};

    if (!reading.valid) {
        return neutral;
    }
    if (!std::isfinite(reading.snowfallMmPerHour) || !std::isfinite(reading.rainMmPerHour)
        || !std::isfinite(reading.windKmh)) {
        return neutral;
    }

    const float effectiveInfluence =
        std::isfinite(influence)
            ? std::clamp(influence, config_limits::kWeatherInfluenceMappingMin,
                         config_limits::kWeatherInfluenceMappingMax)
            : config_limits::kWeatherInfluenceMappingMin;

    const float snowfall =
        std::clamp(reading.snowfallMmPerHour, 0.0f, kMaxSnowfallForMapping);
    const float wind = std::clamp(reading.windKmh, 0.0f, kMaxWindForMapping);
    const float windAboveCalm = std::max(0.0f, wind - kCalmWindKmh);

    const float rawDensity = 1.0f + kDensityPerSnowfall * snowfall;
    const float rawWind = 1.0f + kWindPerKmh * windAboveCalm;
    const float rawAccumulation = 1.0f + kAccumulationPerSnowfall * snowfall;

    auto applyInfluence = [effectiveInfluence](float raw) {
        const float scaled = 1.0f + (raw - 1.0f) * effectiveInfluence;
        return std::clamp(scaled, kMinOutputMultiplier, kMaxOutputMultiplier);
    };

    WeatherMultipliers multipliers;
    multipliers.densityScale = applyInfluence(rawDensity);
    multipliers.windScale = applyInfluence(rawWind);
    multipliers.accumulationScale = applyInfluence(rawAccumulation);
    return multipliers;
}

WeatherService::WeatherService(QObject *parent)
    : QObject(parent)
    , m_status(QStringLiteral("Disabled"))
    , m_network(new QNetworkAccessManager(this))
    , m_refreshTimer(new QTimer(this))
{
    m_refreshTimer->setSingleShot(false);
    m_refreshTimer->setTimerType(Qt::CoarseTimer);
    m_refreshTimer->setInterval(m_intervalMinutes * 60 * 1000);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() {
        if (m_started && m_enabled) {
            refreshNow();
        }
    });
}

WeatherService::~WeatherService()
{
    cancelPending();
}

void WeatherService::setNetworkAccessManager(QNetworkAccessManager *manager)
{
    if (!manager || manager == m_network) {
        return;
    }
    cancelPending();
    if (m_network && m_network->parent() == this) {
        delete m_network;
    }
    m_network = manager;
}

void WeatherService::configure(bool enabled, bool autoLocate, const QString &latitude,
                               const QString &longitude, int intervalMinutes)
{
    const int clampedInterval = intervalMinutes <= 0
        ? kDefaultIntervalMinutes
        : std::clamp(intervalMinutes, kMinIntervalMinutes, kMaxIntervalMinutes);

    const QString latText = latitude.trimmed();
    const QString lonText = longitude.trimmed();
    double lat = 0.0;
    double lon = 0.0;
    bool hasCoords = false;
    if (parseCoordinate(latText, &lat, -90.0, 90.0)
        && parseCoordinate(lonText, &lon, -180.0, 180.0)) {
        hasCoords = true;
    }

    const double effectiveLat = hasCoords ? lat : 0.0;
    const double effectiveLon = hasCoords ? lon : 0.0;
    const bool changed = (m_enabled != enabled) || (m_autoLocate != autoLocate)
        || (m_latitudeText != latText) || (m_longitudeText != lonText)
        || (m_intervalMinutes != clampedInterval) || (m_hasManualCoords != hasCoords)
        || (m_manualLatitude != effectiveLat) || (m_manualLongitude != effectiveLon);

    m_enabled = enabled;
    m_autoLocate = autoLocate;
    m_latitudeText = latText;
    m_longitudeText = lonText;
    m_intervalMinutes = clampedInterval;
    if (m_refreshTimer) {
        m_refreshTimer->setInterval(m_intervalMinutes * 60 * 1000);
    }
    m_hasManualCoords = hasCoords;
    m_manualLatitude = effectiveLat;
    m_manualLongitude = effectiveLon;

    if (changed) {
        m_hasResolvedAutoCoords = false;
        m_resolvedAutoLatitude = 0.0;
        m_resolvedAutoLongitude = 0.0;
    }

    if (!m_enabled) {
        if (m_refreshTimer) {
            m_refreshTimer->stop();
        }
        cancelPending();
        const bool hadReading = m_lastReading.valid || !m_lastReading.source.isEmpty();
        const bool statusDiffers = (m_status != QStringLiteral("Disabled"));
        if (hadReading || statusDiffers) {
            m_lastReading = WeatherReading{};
            m_status = QStringLiteral("Disabled");
            if (hadReading) {
                emit readingUpdated(m_lastReading);
            }
            if (statusDiffers) {
                emit statusChanged(m_status);
            }
        }
        return;
    }

    if (!changed) {
        return;
    }
    if (m_started) {
        beginSession(true);
    }
}

void WeatherService::start()
{
    if (m_started) {
        return;
    }
    m_started = true;
    if (!m_enabled) {
        setStatus(QStringLiteral("Disabled"));
        return;
    }
    beginSession();
}

void WeatherService::stop()
{
    m_started = false;
    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
    cancelPending();
}

void WeatherService::refreshNow()
{
    if (!m_enabled || m_pendingKind != RequestKind::None) {
        return;
    }
    // Single cadence: the periodic timer is restarted only when the fetch cycle completes
    // (success or failure), so a manual refresh resets the interval from completion time.
    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
    if (m_hasManualCoords) {
        requestForecast(m_manualLatitude, m_manualLongitude);
        return;
    }
    if (m_autoLocate) {
        if (m_hasResolvedAutoCoords) {
            requestForecast(m_resolvedAutoLatitude, m_resolvedAutoLongitude);
        } else {
            requestGeolocation();
        }
        return;
    }
    // No coordinates and auto-locate is off: never touch the network.
    applyReading(WeatherReading{}, QStringLiteral("Waiting for coordinates"));
}

void WeatherService::clearCache()
{
    cancelPending();
    const QString path = cacheFilePath();
    if (!path.isEmpty()) {
        QFile::remove(path);
    }
    const bool hadReading = m_lastReading.valid || !m_lastReading.source.isEmpty();
    m_lastReading = WeatherReading{};
    if (hadReading) {
        emit readingUpdated(m_lastReading);
    }
    if (m_enabled) {
        setStatus(QStringLiteral("Cache cleared"));
    }
}

qint64 WeatherService::nextRefreshDelayMs(qint64 cacheAgeMs, int intervalMinutes)
{
    if (cacheAgeMs < 0) {
        return 0;
    }
    const int resolvedInterval = intervalMinutes <= 0
        ? kDefaultIntervalMinutes
        : std::clamp(intervalMinutes, kMinIntervalMinutes, kMaxIntervalMinutes);
    const qint64 intervalMs = static_cast<qint64>(resolvedInterval) * 60LL * 1000LL;
    const qint64 remainingMs =
        static_cast<qint64>(kCacheTtlSeconds) * 1000LL - cacheAgeMs;
    if (remainingMs <= 0) {
        return 0;
    }
    return std::min(remainingMs, intervalMs);
}

QString WeatherService::cacheFilePath()
{
    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty()) {
        return QString();
    }
    return cacheDir + QStringLiteral("/weather.json");
}

bool WeatherService::isCacheFresh(const WeatherReading &reading, const QDateTime &nowUtc)
{
    if (!reading.valid || !reading.fetchedAt.isValid() || !nowUtc.isValid()) {
        return false;
    }
    const qint64 ageSeconds = reading.fetchedAt.toUTC().secsTo(nowUtc.toUTC());
    if (ageSeconds > kCacheTtlSeconds) {
        return false;
    }
    // Tolerate small clock skew, but reject timestamps far in the future.
    if (ageSeconds < -300) {
        return false;
    }
    return true;
}

bool WeatherService::loadCache(WeatherReading *out) const
{
    if (out) {
        *out = WeatherReading{};
    }
    const QString path = cacheFilePath();
    if (path.isEmpty()) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray data = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject object = document.object();
    // Schema version must match exactly. The field name stayed snowfallMmPerHour even though
    // its unit semantics were corrected, so version 1 files remain readable for their TTL.
    const QJsonValue versionValue = object.value(QStringLiteral("version"));
    if (!versionValue.isDouble()
        || versionValue.toDouble() != static_cast<double>(kCacheVersion)) {
        return false;
    }
    if (!object.value(QStringLiteral("valid")).toBool(false)) {
        return false;
    }

    auto readNumber = [&object](const QString &key, double *value) -> bool {
        const QJsonValue jsonValue = object.value(key);
        if (!jsonValue.isDouble()) {
            return false;
        }
        const double number = jsonValue.toDouble();
        if (!std::isfinite(number)) {
            return false;
        }
        *value = number;
        return true;
    };

    double snowfall = 0.0;
    double rain = 0.0;
    double wind = 0.0;
    double code = 0.0;
    if (!readNumber(QStringLiteral("snowfallMmPerHour"), &snowfall)
        || !readNumber(QStringLiteral("rainMmPerHour"), &rain)
        || !readNumber(QStringLiteral("windKmh"), &wind)
        || !readNumber(QStringLiteral("weatherCode"), &code)) {
        return false;
    }
    const QJsonValue fetchedValue = object.value(QStringLiteral("fetchedAt"));
    if (!fetchedValue.isString()) {
        return false;
    }
    QDateTime fetchedAt = QDateTime::fromString(fetchedValue.toString(), Qt::ISODateWithMs);
    if (!fetchedAt.isValid()) {
        fetchedAt = QDateTime::fromString(fetchedValue.toString(), Qt::ISODate);
    }
    if (!fetchedAt.isValid()) {
        return false;
    }

    WeatherReading reading;
    reading.valid = true;
    // Clamp to the same bounds as parseForecastJson before narrowing to float so a corrupt
    // cache value such as 1e308 cannot become +inf.
    reading.snowfallMmPerHour =
        static_cast<float>(std::clamp(snowfall, 0.0, kMaxMetricValue));
    reading.rainMmPerHour = static_cast<float>(std::clamp(rain, 0.0, kMaxMetricValue));
    reading.windKmh = static_cast<float>(std::clamp(wind, 0.0, kMaxMetricValue));
    reading.weatherCode = static_cast<int>(std::clamp(code, 0.0, kMaxWeatherCodeValue));
    reading.fetchedAt = fetchedAt.toUTC();
    reading.source = QStringLiteral("cache");

    if (!isCacheFresh(reading, QDateTime::currentDateTimeUtc())) {
        return false;
    }
    if (out) {
        *out = reading;
    }
    return true;
}

bool WeatherService::saveCache(const WeatherReading &reading) const
{
    if (!reading.valid || !std::isfinite(reading.snowfallMmPerHour)
        || !std::isfinite(reading.rainMmPerHour) || !std::isfinite(reading.windKmh)) {
        return false;
    }
    const QString path = cacheFilePath();
    if (path.isEmpty()) {
        return false;
    }
    const QFileInfo info(path);
    QDir directory(info.absolutePath());
    if (!directory.exists() && !directory.mkpath(QStringLiteral("."))) {
        return false;
    }

    const QDateTime fetchedAt = reading.fetchedAt.isValid()
        ? reading.fetchedAt.toUTC()
        : QDateTime::currentDateTimeUtc();

    QJsonObject object;
    object.insert(QStringLiteral("version"), kCacheVersion);
    object.insert(QStringLiteral("valid"), true);
    object.insert(QStringLiteral("snowfallMmPerHour"),
                  static_cast<double>(reading.snowfallMmPerHour));
    object.insert(QStringLiteral("rainMmPerHour"), static_cast<double>(reading.rainMmPerHour));
    object.insert(QStringLiteral("windKmh"), static_cast<double>(reading.windKmh));
    object.insert(QStringLiteral("weatherCode"), reading.weatherCode);
    object.insert(QStringLiteral("fetchedAt"), fetchedAt.toString(Qt::ISODateWithMs));

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

void WeatherService::beginSession(bool forceRefresh)
{
    const quint64 token = ++m_sessionToken;
    cancelPending();
    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
    if (!m_hasManualCoords && !m_autoLocate) {
        applyReading(WeatherReading{}, QStringLiteral("Waiting for coordinates"));
        return;
    }

    WeatherReading cached;
    const bool haveFreshCache = loadCache(&cached);
    if (haveFreshCache) {
        applyReading(cached, formatStatus(cached, QStringLiteral("Cache")));
    }

    // Single cadence: schedule exactly one initial single-shot at the remaining cache TTL
    // (capped at the sync interval). The periodic timer is not started here; it is
    // (re)started only after a fetch cycle completes.
    qint64 delayMs = 0;
    if (haveFreshCache && !forceRefresh) {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const qint64 rawAgeMs = cached.fetchedAt.toUTC().msecsTo(now);
        // Future timestamps within the clock-skew tolerance count as age 0.
        const qint64 ageMs = std::max<qint64>(0, rawAgeMs);
        delayMs = nextRefreshDelayMs(ageMs, m_intervalMinutes);
    }
    QTimer::singleShot(static_cast<int>(delayMs), this, [this, token]() {
        if (m_started && m_enabled && token == m_sessionToken) {
            refreshNow();
        }
    });
}

void WeatherService::requestGeolocation()
{
    if (!m_autoLocate) {
        return;
    }
    if (m_pendingKind != RequestKind::None) {
        return;
    }
    setStatus(QStringLiteral("Locating via IP..."));
    QNetworkRequest request(QUrl(QString::fromLatin1(kGeoLocateEndpoint)));
    request.setTransferTimeout(kRequestTimeoutMs);
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("linux-snow/1.0"));

    m_pendingKind = RequestKind::GeoLocate;
    QNetworkReply *reply = m_network->get(request);
    m_pendingReply = reply;
    if (!reply) {
        m_pendingKind = RequestKind::None;
        handleFailure(QStringLiteral("Unable to start geolocation request"));
        return;
    }
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onReplyFinished(reply);
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (reply == m_pendingReply && reply->bytesAvailable() > kMaxResponseBytes) {
            reply->setProperty("linuxSnowResponseTooLarge", true);
            reply->abort();
        }
    });
}

void WeatherService::requestForecast(double latitude, double longitude)
{
    if (m_pendingKind != RequestKind::None) {
        return;
    }
    setStatus(QStringLiteral("Updating weather..."));
    const QString urlString = QStringLiteral(
        "%1?latitude=%2&longitude=%3&current=%4")
        .arg(QString::fromLatin1(kForecastEndpoint),
             QString::number(latitude, 'f', 4),
             QString::number(longitude, 'f', 4),
             QString::fromLatin1(kOpenMeteoCurrentFields));
    QNetworkRequest request{QUrl(urlString)};
    request.setTransferTimeout(kRequestTimeoutMs);
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("linux-snow/1.0"));

    m_pendingKind = RequestKind::Forecast;
    QNetworkReply *reply = m_network->get(request);
    m_pendingReply = reply;
    if (!reply) {
        m_pendingKind = RequestKind::None;
        handleFailure(QStringLiteral("Unable to start weather request"));
        return;
    }
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onReplyFinished(reply);
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (reply == m_pendingReply && reply->bytesAvailable() > kMaxResponseBytes) {
            reply->setProperty("linuxSnowResponseTooLarge", true);
            reply->abort();
        }
    });
}

void WeatherService::onReplyFinished(QNetworkReply *reply)
{
    if (!reply) {
        return;
    }
    if (reply != m_pendingReply) {
        reply->deleteLater();
        return;
    }
    const RequestKind kind = m_pendingKind;
    m_pendingReply = nullptr;
    m_pendingKind = RequestKind::None;

    const QNetworkReply::NetworkError networkError = reply->error();
    const QString errorString = reply->errorString();
    const QVariant statusAttribute = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const int httpStatus = statusAttribute.isValid() ? statusAttribute.toInt() : 0;
    const bool flaggedTooLarge = reply->property("linuxSnowResponseTooLarge").toBool();
    bool tooLarge = flaggedTooLarge || reply->bytesAvailable() > kMaxResponseBytes;
    QByteArray body;
    if (!tooLarge && networkError == QNetworkReply::NoError && httpStatus < 400) {
        // Read at most cap + 1 bytes so a too-large body is detected without unbounded
        // allocation.
        body = reply->read(kMaxResponseBytes + 1);
        if (body.size() > kMaxResponseBytes) {
            tooLarge = true;
            if (reply->isRunning()) {
                reply->abort();
            }
        }
    }
    reply->deleteLater();

    if (networkError != QNetworkReply::NoError && !flaggedTooLarge) {
        handleFailure(errorString.isEmpty() ? QStringLiteral("Weather request failed")
                                            : errorString);
        return;
    }
    if (httpStatus >= 400) {
        handleFailure(QStringLiteral("HTTP %1").arg(httpStatus));
        return;
    }
    if (flaggedTooLarge || tooLarge) {
        handleFailure(QStringLiteral("Weather response too large"));
        return;
    }

    if (kind == RequestKind::GeoLocate) {
        double latitude = 0.0;
        double longitude = 0.0;
        if (!parseGeoLocateJson(body, &latitude, &longitude)) {
            handleFailure(QStringLiteral("Invalid geolocation response"));
            return;
        }
        m_hasResolvedAutoCoords = true;
        m_resolvedAutoLatitude = latitude;
        m_resolvedAutoLongitude = longitude;
        requestForecast(latitude, longitude);
        return;
    }

    if (kind == RequestKind::Forecast) {
        WeatherReading reading;
        if (!parseForecastJson(body, &reading)) {
            handleFailure(QStringLiteral("Invalid weather response"));
            return;
        }
        reading.fetchedAt = QDateTime::currentDateTimeUtc();
        reading.source = QStringLiteral("live");
        saveCache(reading);
        applyReading(reading, formatStatus(reading, QStringLiteral("Live")));
        restartPeriodicRefresh();
    }
}

void WeatherService::handleFailure(const QString &errorText)
{
    // Defensive/unreachable through current callers: refreshNow() is gated on m_enabled and
    // configure(false) cancels/disconnects any pending reply before it can finish. Kept as a
    // guard so a stale failure callback can never overwrite the disabled state if a future
    // caller or reply path bypasses those gates.
    if (!m_enabled) {
        return;
    }
    const QString safeError = errorText.trimmed().isEmpty()
        ? QStringLiteral("Weather request failed")
        : errorText.trimmed();

    WeatherReading cached;
    if (loadCache(&cached)) {
        const QString status = QStringLiteral("%1 (%2)")
            .arg(formatStatus(cached, QStringLiteral("Offline (cache)")), safeError);
        applyReading(cached, status);
        restartPeriodicRefresh();
        return;
    }
    if (m_lastReading.valid && isCacheFresh(m_lastReading)) {
        WeatherReading fallback = m_lastReading;
        fallback.source = QStringLiteral("cache");
        const QString status = QStringLiteral("%1 (%2)")
            .arg(formatStatus(fallback, QStringLiteral("Offline (cache)")), safeError);
        applyReading(fallback, status);
        restartPeriodicRefresh();
        return;
    }
    applyReading(WeatherReading{},
                 QStringLiteral("Offline: %1 - neutral weather").arg(safeError));
    restartPeriodicRefresh();
}

void WeatherService::applyReading(const WeatherReading &reading, const QString &status)
{
    const bool readingDiffers = !m_hasAppliedReading || !readingsEqual(m_lastReading, reading);
    m_lastReading = reading;
    m_hasAppliedReading = true;
    const bool statusDiffers = (m_status != status);
    m_status = status;
    if (readingDiffers) {
        emit readingUpdated(reading);
    }
    if (statusDiffers) {
        emit statusChanged(status);
    }
}

void WeatherService::restartPeriodicRefresh()
{
    if (!m_refreshTimer) {
        return;
    }
    m_refreshTimer->stop();
    if (m_started && m_enabled) {
        m_refreshTimer->start(m_intervalMinutes * 60 * 1000);
    }
}

void WeatherService::setStatus(const QString &status)
{
    if (m_status == status) {
        return;
    }
    m_status = status;
    emit statusChanged(status);
}

void WeatherService::cancelPending()
{
    if (!m_pendingReply) {
        m_pendingKind = RequestKind::None;
        return;
    }
    QNetworkReply *reply = m_pendingReply;
    m_pendingReply = nullptr;
    m_pendingKind = RequestKind::None;
    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
}
