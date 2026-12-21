#pragma once

#include "ConfigLimits.h"

#include <QDateTime>
#include <QLocale>
#include <QMetaType>
#include <QObject>
#include <QRegularExpression>
#include <QString>
#include <cmath>

// Standalone real-weather sync (plan phase 3.3).
// Network + cache only: no dependency on SnowSimulation/Config so it can be unit-tested in
// isolation and wired into AppController.

struct WeatherReading {
    bool valid = false;
    // Preceding-hour snowfall depth converted to millimetres (legacy field name kept for
    // compatibility; Open-Meteo reports snowfall in cm, so 1 cm/h of snow = 10 mm here).
    float snowfallMmPerHour = 0.0f;
    float rainMmPerHour = 0.0f;
    float windKmh = 0.0f;
    int weatherCode = 0;
    QDateTime fetchedAt;
    QString source; // "live" or "cache"
};

struct WeatherMultipliers {
    float densityScale = 1.0f;
    float windScale = 1.0f;
    float accumulationScale = 1.0f;
};

// Pure mapping: reading + user influence -> simulation multipliers.
// Invalid/non-finite readings and neutral conditions return all 1.0. Influence is clamped to
// [0, 2]; outputs are clamped to [0.5, 2.5].
WeatherMultipliers mapWeatherToMultipliers(const WeatherReading &reading, float influence);

// Canonical coordinate parser: trims, accepts only a plain decimal number (optional sign,
// digits, optional fractional part) parsed in the C locale, rejects commas/exponents and
// non-finite input, and enforces [minValue, maxValue]. Inline so SettingsDialog can share it
// without linking WeatherService.cpp into the GUI-test target.
inline bool parseCoordinate(const QString &text, double *out, double minValue, double maxValue)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    // A comma is a group separator in the C locale; reject comma-decimal input instead of
    // silently misreading it as a different coordinate.
    if (trimmed.contains(QLatin1Char(','))) {
        return false;
    }
    // Strict decimal grammar: optional sign, digits, optional fractional part. Rejects
    // exponents, trailing/leading dots, and NaN/inf spellings.
    static const QRegularExpression decimalPattern(QStringLiteral("^[+-]?\\d+(?:\\.\\d+)?$"));
    if (!decimalPattern.match(trimmed).hasMatch()) {
        return false;
    }
    bool ok = false;
    const double value = QLocale::c().toDouble(trimmed, &ok);
    if (!ok || !std::isfinite(value)) {
        return false;
    }
    if (value < minValue || value > maxValue) {
        return false;
    }
    if (out) {
        *out = value;
    }
    return true;
}

// Convenience overload for the full geographic longitudes range [-180, 180].
inline bool parseCoordinate(const QString &text, double *out)
{
    return parseCoordinate(text, out, -180.0, 180.0);
}

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

class WeatherService : public QObject
{
    Q_OBJECT

public:
    static constexpr int kCacheTtlSeconds = 30 * 60;
    static constexpr int kRequestTimeoutMs = 8000;
    static constexpr int kDefaultIntervalMinutes = 30;
    static constexpr int kMinIntervalMinutes = config_limits::kWeatherSyncIntervalMinMinutes;
    static constexpr int kMaxIntervalMinutes = config_limits::kWeatherSyncIntervalMaxMinutes;
    // Cache schema version written by saveCache and required by loadCache.
    static constexpr int kCacheVersion = 1;
    // Hard cap for HTTP response bodies; larger responses are aborted and treated as failed.
    static constexpr qint64 kMaxResponseBytes = 256 * 1024;

    explicit WeatherService(QObject *parent = nullptr);
    ~WeatherService() override;

    // Test seam: replace the owned QNetworkAccessManager with a caller-owned fake.
    // The injected manager must outlive the service.
    void setNetworkAccessManager(QNetworkAccessManager *manager);

    void configure(bool enabled, bool autoLocate, const QString &latitude, const QString &longitude,
                   int intervalMinutes);
    void start();
    void stop();

    // Triggers an asynchronous refresh now (no-op when disabled or a request is in flight).
    void refreshNow();
    // Removes the on-disk cache and resets the current reading to neutral (invalid).
    void clearCache();

    WeatherReading lastReading() const { return m_lastReading; }
    QString statusText() const { return m_status; }

    // Pure scheduling helper: delay until the next refresh after loading a cached reading.
    // cacheAgeMs < 0 means there is no fresh cache (refresh immediately, returns 0).
    // Otherwise the delay is the remaining cache TTL, capped at intervalMinutes and never
    // negative. Intervals <= 0 fall back to kDefaultIntervalMinutes and are clamped to
    // [kMinIntervalMinutes, kMaxIntervalMinutes].
    static qint64 nextRefreshDelayMs(qint64 cacheAgeMs, int intervalMinutes);

    // Cache path: QStandardPaths::CacheLocation + "/weather.json" (never hardcoded).
    static QString cacheFilePath();
    static bool isCacheFresh(const WeatherReading &reading,
                             const QDateTime &nowUtc = QDateTime::currentDateTimeUtc());
    bool loadCache(WeatherReading *out) const;
    bool saveCache(const WeatherReading &reading) const;

Q_SIGNALS:
    void readingUpdated(const WeatherReading &reading);
    void statusChanged(const QString &status);

private:
    enum class RequestKind { None, GeoLocate, Forecast };

    void beginSession(bool forceRefresh = false);
    void requestGeolocation();
    void requestForecast(double latitude, double longitude);
    void onReplyFinished(QNetworkReply *reply);
    void handleFailure(const QString &errorText);
    void applyReading(const WeatherReading &reading, const QString &status);
    void setStatus(const QString &status);
    void restartPeriodicRefresh();
    void cancelPending();

    bool m_enabled = false;
    bool m_autoLocate = false;
    bool m_started = false;
    QString m_latitudeText;
    QString m_longitudeText;
    bool m_hasManualCoords = false;
    double m_manualLatitude = 0.0;
    double m_manualLongitude = 0.0;
    int m_intervalMinutes = kDefaultIntervalMinutes;

    bool m_hasResolvedAutoCoords = false;
    double m_resolvedAutoLatitude = 0.0;
    double m_resolvedAutoLongitude = 0.0;

    RequestKind m_pendingKind = RequestKind::None;
    QNetworkReply *m_pendingReply = nullptr;
    quint64 m_sessionToken = 0;

    WeatherReading m_lastReading;
    bool m_hasAppliedReading = false;
    QString m_status;

    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_refreshTimer = nullptr;
};

Q_DECLARE_METATYPE(WeatherReading)
