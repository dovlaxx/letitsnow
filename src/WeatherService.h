#pragma once

#include "ConfigLimits.h"

#include <QDateTime>
#include <QMetaType>
#include <QObject>
#include <QString>

// Standalone real-weather sync (plan phase 3.3).
// Network + cache only: no dependency on SnowSimulation/Config so it can be unit-tested in
// isolation and wired into AppController later (Wave 5).

struct WeatherReading {
    bool valid = false;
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

// Parses a decimal coordinate using QLocale::c() so comma-decimal locales do not break it.
bool parseCoordinate(const QString &text, double *out);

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

    WeatherReading lastReading() const { return m_lastReading; }
    QString statusText() const { return m_status; }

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
    QString m_status;

    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_refreshTimer = nullptr;
};

Q_DECLARE_METATYPE(WeatherReading)
