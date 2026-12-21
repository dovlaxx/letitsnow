#pragma once

#include <QChar>
#include <QLatin1Char>
#include <QString>

// Quotes a path for a desktop-entry Exec= value per the spec: values containing
// spaces or reserved characters are wrapped in double quotes with backslash,
// double-quote, backtick and dollar escaped. Paths without special characters are
// returned unchanged so Exec lines stay readable.
inline QString quoteDesktopExecArg(const QString &path)
{
    if (path.isEmpty()) {
        return path;
    }
    const bool needsQuoting = path.contains(QLatin1Char(' ')) ||
                              path.contains(QLatin1Char('\t')) ||
                              path.contains(QLatin1Char('"')) ||
                              path.contains(QLatin1Char('\\')) ||
                              path.contains(QLatin1Char('`')) ||
                              path.contains(QLatin1Char('$'));
    if (!needsQuoting) {
        return path;
    }
    QString escaped;
    escaped.reserve(path.size() + 2);
    for (const QChar ch : path) {
        if (ch == QLatin1Char('\\') || ch == QLatin1Char('"') || ch == QLatin1Char('`') ||
            ch == QLatin1Char('$')) {
            escaped.append(QLatin1Char('\\'));
        }
        escaped.append(ch);
    }
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}
