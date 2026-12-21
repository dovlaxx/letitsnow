#pragma once

#include <QByteArray>
#include <QDir>
#include <QString>
#include <QTemporaryDir>
#include <QtGlobal>

#include <vector>

// RAII guard that redirects process-wide XDG state directories to an isolated
// temporary location so test binaries never read or write the developer's real
// ~/.config/linux-snow, ~/.cache or runtime state.
//
// The guard also sets LINUX_SNOW_TEST_ISOLATION=1, which AppController checks
// to disable external side effects during tests (D-Bus service registration,
// KWin script loading, wlroots compositor IPC, weather network fetches).
//
// Individual tests may still override XDG_* variables temporarily; restoring
// the captured value returns to this guard's isolated path, not to real user
// state, because the previous value is snapshotted at guard construction.
//
// Usage: instantiate exactly once per test process, before any code reads
// configuration, e.g. as a file-scope static next to QTEST_MAIN:
//   namespace { const TestEnvGuard g_testEnvGuard; }
class TestEnvGuard
{
public:
    TestEnvGuard()
    {
        const QString root = m_tempDir.path();
        QDir().mkpath(root + QStringLiteral("/config"));
        QDir().mkpath(root + QStringLiteral("/cache"));
        QDir().mkpath(root + QStringLiteral("/state"));
        QDir().mkpath(root + QStringLiteral("/runtime"));
        setEnv("XDG_CONFIG_HOME", root + QStringLiteral("/config"));
        setEnv("XDG_CACHE_HOME", root + QStringLiteral("/cache"));
        setEnv("XDG_STATE_HOME", root + QStringLiteral("/state"));
        setEnv("XDG_RUNTIME_DIR", root + QStringLiteral("/runtime"));
        setEnv("LINUX_SNOW_TEST_ISOLATION", QStringLiteral("1"));
    }

    ~TestEnvGuard()
    {
        // Restore in reverse so nested overrides unwind cleanly.
        for (auto it = m_saved.rbegin(); it != m_saved.rend(); ++it) {
            if (it->hadPrevious) {
                qputenv(it->name.constData(), it->previous.constData());
            } else {
                qunsetenv(it->name.constData());
            }
        }
    }

    TestEnvGuard(const TestEnvGuard &) = delete;
    TestEnvGuard &operator=(const TestEnvGuard &) = delete;

private:
    struct SavedEnv
    {
        QByteArray name;
        QByteArray previous;
        bool hadPrevious = false;
    };

    void setEnv(const char *name, const QString &value)
    {
        SavedEnv saved;
        saved.name = QByteArray(name);
        saved.previous = qgetenv(saved.name.constData());
        saved.hadPrevious = !saved.previous.isEmpty();
        m_saved.push_back(saved);
        qputenv(saved.name.constData(), value.toUtf8().constData());
    }

    QTemporaryDir m_tempDir;
    std::vector<SavedEnv> m_saved;
};
