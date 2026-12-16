#pragma once

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QElapsedTimer>
#include <QIcon>
#include <QLabel>
#include <QString>
#include <QTimer>

class QEnterEvent;
class QEvent;
class QMouseEvent;
class QPaintEvent;

namespace LinuxSnowUi {

enum class NavIconKind {
    Wind,
    Icicles,
    Tree,
    Gift,
    System
};

QString formatMeltRate(float value);
QIcon makeVectorIcon(NavIconKind kind, const QColor &color, int size = 18);
QIcon makeColorSwatchIcon(const QColor &color, const QColor &border);

class BreezeSwitch final : public QCheckBox
{
public:
    explicit BreezeSwitch(QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void setAccentColors(const QColor &accent, const QColor &accentText);

protected:
    bool hitButton(const QPoint &pos) const override;
    void paintEvent(QPaintEvent *event) override;

private:
    QColor m_accentColor;
    QColor m_accentTextColor;
};

class InfoBadge final : public QLabel
{
public:
    explicit InfoBadge(QWidget *parent = nullptr);
    void setHelpText(const QString &text);

protected:
    bool event(QEvent *e) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void showTip();
    void hideTip();

    QString m_helpText;
    QTimer m_hoverTimer;
    QElapsedTimer m_shownElapsed;
    bool m_tipActive = false;
    bool m_wasActiveOnPress = false;
};

class SelectionComboBox final : public QComboBox
{
public:
    using QComboBox::QComboBox;

protected:
    void paintEvent(QPaintEvent *event) override;
};

} // namespace LinuxSnowUi
