#include "SettingsWidgets.h"

#include <QEnterEvent>
#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPixmap>
#include <QSizePolicy>
#include <QToolTip>

namespace LinuxSnowUi {

QString formatMeltRate(float value)
{
    QString text = QString::number(value, 'f', 3);
    while (text.endsWith(QLatin1Char('0'))) {
        text.chop(1);
    }
    if (text.endsWith(QLatin1Char('.'))) {
        text.chop(1);
    }
    return text.isEmpty() ? QStringLiteral("0") : text;
}

BreezeSwitch::BreezeSwitch(QWidget *parent)
    : QCheckBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize BreezeSwitch::sizeHint() const
{
    return QSize(38, 22);
}

QSize BreezeSwitch::minimumSizeHint() const
{
    return sizeHint();
}

void BreezeSwitch::setAccentColors(const QColor &accent, const QColor &accentText)
{
    m_accentColor = accent;
    m_accentTextColor = accentText;
    update();
}

bool BreezeSwitch::hitButton(const QPoint &pos) const
{
    return rect().contains(pos);
}

void BreezeSwitch::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF trackRect(1.0, 1.0, width() - 2.0, height() - 2.0);
    const qreal radius = trackRect.height() / 2.0;
    const bool enabled = isEnabled();
    const bool checked = isChecked();

    const QPalette pal = palette();
    const QColor hiCol = m_accentColor.isValid() ? m_accentColor : pal.color(QPalette::Highlight);
    const QColor hiText = m_accentTextColor.isValid() ? m_accentTextColor : pal.color(QPalette::HighlightedText);
    QColor trackFill;
    QColor trackBorder;
    QColor thumbFill;

    if (!enabled) {
        trackFill = pal.color(QPalette::Disabled, QPalette::Button);
        trackBorder = pal.color(QPalette::Disabled, QPalette::Mid);
        thumbFill = pal.color(QPalette::Disabled, QPalette::WindowText);
    } else if (checked) {
        trackFill = hiCol;
        if (underMouse()) {
            trackFill = trackFill.lighter(112);
        }
        trackBorder = trackFill;
        thumbFill = hiText;
    } else {
        const QColor baseWin = pal.color(QPalette::Window);
        const QColor txt = pal.color(QPalette::WindowText);
        const bool dark = baseWin.lightness() < 128;
        trackFill = QColor(
            qRound(baseWin.red() * 0.78 + txt.red() * 0.22),
            qRound(baseWin.green() * 0.78 + txt.green() * 0.22),
            qRound(baseWin.blue() * 0.78 + txt.blue() * 0.22));
        trackBorder = underMouse()
                          ? hiCol
                          : QColor(txt.red(), txt.green(), txt.blue(), dark ? 85 : 95);
        thumbFill = dark ? QColor(242, 245, 249) : QColor(255, 255, 255);
    }

    p.setPen(QPen(trackBorder, 1.2));
    p.setBrush(trackFill);
    p.drawRoundedRect(trackRect, radius, radius);

    const qreal margin = 3.5;
    const qreal knobDia = trackRect.height() - margin * 2.0;
    const qreal knobX = checked ? (trackRect.right() - margin - knobDia)
                                : (trackRect.left() + margin);
    const QRectF knobRect(knobX, trackRect.top() + margin, knobDia, knobDia);

    p.setPen(Qt::NoPen);
    p.setBrush(thumbFill);
    p.drawEllipse(knobRect);

    if (hasFocus()) {
        // Keyboard focus indicator (accessibility): ring around the track in the
        // highlight color so tab-focused switches are visibly announced.
        p.setPen(QPen(hiCol, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(trackRect.adjusted(-2.0, -2.0, 2.0, 2.0), radius + 2.0, radius + 2.0);
    }
}

InfoBadge::InfoBadge(QWidget *parent)
    : QLabel(QStringLiteral("?"), parent)
{
    setObjectName(QStringLiteral("infoBadge"));
    setAlignment(Qt::AlignCenter);
    setAttribute(Qt::WA_Hover, true);
    // Keyboard-accessible help badge: focusable so Tab reaches it, with the help
    // text as the accessible description (screen readers announce it).
    setFocusPolicy(Qt::StrongFocus);
    m_hoverTimer.setSingleShot(true);
    m_hoverTimer.setInterval(1000);
    connect(&m_hoverTimer, &QTimer::timeout, this, [this]() {
        if (underMouse() && isVisible() && !m_tipActive) {
            m_tipActive = true;
            showTip();
        }
    });
}

void InfoBadge::setHelpText(const QString &text)
{
    m_helpText = text;
    setAccessibleDescription(text);
}

bool InfoBadge::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {
        return true;
    }
    if (e->type() == QEvent::Hide) {
        m_hoverTimer.stop();
        m_wasActiveOnPress = false;
        hideTip();
    }
    return QLabel::event(e);
}

void InfoBadge::enterEvent(QEnterEvent *event)
{
    QLabel::enterEvent(event);
    if (!m_tipActive) {
        m_hoverTimer.start();
    }
}

void InfoBadge::leaveEvent(QEvent *event)
{
    QLabel::leaveEvent(event);
    m_hoverTimer.stop();
    m_wasActiveOnPress = false;
    hideTip();
}

void InfoBadge::mousePressEvent(QMouseEvent *event)
{
    event->accept();
    m_hoverTimer.stop();
    m_wasActiveOnPress = m_tipActive &&
                         m_shownElapsed.isValid() &&
                         m_shownElapsed.elapsed() < 14500;
    if (m_wasActiveOnPress) {
        hideTip();
    }
}

void InfoBadge::mouseReleaseEvent(QMouseEvent *event)
{
    event->accept();
    m_hoverTimer.stop();
    const bool wasOpen = m_wasActiveOnPress;
    m_wasActiveOnPress = false;
    if (!wasOpen && rect().contains(event->pos())) {
        m_tipActive = true;
        showTip();
    }
}

void InfoBadge::showTip()
{
    if (!m_helpText.isEmpty()) {
        m_shownElapsed.restart();
        QToolTip::showText(mapToGlobal(QPoint(width() / 2, height())),
                           m_helpText,
                           this,
                           rect(),
                           15000);
    }
}

void InfoBadge::hideTip()
{
    m_tipActive = false;
    m_shownElapsed.invalidate();
    QToolTip::showText(QPoint(), QString());
}

void SelectionComboBox::paintEvent(QPaintEvent *event)
{
    QComboBox::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor col = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled,
                                 QPalette::WindowText);
    col.setAlpha(isEnabled() ? 215 : 115);
    p.setPen(QPen(col, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    const qreal cx = width() - 13.5;
    const qreal cy = height() * 0.5;
    p.drawPolyline(QPolygonF{
        QPointF(cx - 4.0, cy - 1.8),
        QPointF(cx, cy + 2.4),
        QPointF(cx + 4.0, cy - 1.8),
    });
}

QIcon makeVectorIcon(NavIconKind kind, const QColor &color, int size)
{
    QPixmap pm(size * 2, size * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case NavIconKind::Wind: {
        p.drawLine(QPointF(2.5, 7), QPointF(12.5, 7));
        p.drawArc(QRectF(10.5, 3.5, 4.0, 3.5), -90 * 16, 210 * 16);
        p.drawLine(QPointF(2.5, 10.5), QPointF(14.5, 10.5));
        p.drawArc(QRectF(12.5, 6.5, 4.0, 4.0), -90 * 16, 210 * 16);
        p.drawLine(QPointF(2.5, 14), QPointF(10.5, 14));
        p.drawArc(QRectF(8.5, 14.0, 3.6, 3.2), 90 * 16, -210 * 16);
        break;
    }
    case NavIconKind::Icicles: {
        p.drawLine(QPointF(2.5, 4.5), QPointF(15.5, 4.5));
        QPolygonF poly;
        poly << QPointF(3.5, 4.5)
             << QPointF(5.2, 11.5)
             << QPointF(6.8, 6.5)
             << QPointF(9.0, 14.8)
             << QPointF(11.2, 6.5)
             << QPointF(12.8, 10.8)
             << QPointF(14.5, 4.5);
        p.drawPolyline(poly);
        p.drawLine(QPointF(2.5, 16), QPointF(15.5, 16));
        break;
    }
    case NavIconKind::Tree: {
        QPolygonF tree;
        tree << QPointF(9, 2.5)
             << QPointF(4.2, 9.5)
             << QPointF(6.8, 9.5)
             << QPointF(3.5, 14.2)
             << QPointF(14.5, 14.2)
             << QPointF(11.2, 9.5)
             << QPointF(13.8, 9.5);
        p.drawPolygon(tree);
        p.drawLine(QPointF(9, 14.2), QPointF(9, 16.5));
        break;
    }
    case NavIconKind::Gift: {
        p.drawRoundedRect(QRectF(3, 7.5, 12, 8.5), 1.5, 1.5);
        p.drawRect(QRectF(2.2, 5.2, 13.6, 2.5));
        p.drawLine(QPointF(9, 5.2), QPointF(9, 16));
        p.drawEllipse(QRectF(5.5, 2.6, 3.5, 2.6));
        p.drawEllipse(QRectF(9.0, 2.6, 3.5, 2.6));
        break;
    }
    case NavIconKind::System: {
        p.drawRoundedRect(QRectF(4.2, 4.2, 9.6, 9.6), 1.8, 1.8);
        p.drawRect(QRectF(7.0, 7.0, 4.0, 4.0));
        p.drawLine(QPointF(7, 2.2), QPointF(7, 4.2));
        p.drawLine(QPointF(11, 2.2), QPointF(11, 4.2));
        p.drawLine(QPointF(7, 13.8), QPointF(7, 15.8));
        p.drawLine(QPointF(11, 13.8), QPointF(11, 15.8));
        p.drawLine(QPointF(2.2, 7), QPointF(4.2, 7));
        p.drawLine(QPointF(2.2, 11), QPointF(4.2, 11));
        p.drawLine(QPointF(13.8, 7), QPointF(15.8, 7));
        p.drawLine(QPointF(13.8, 11), QPointF(15.8, 11));
        break;
    }
    }

    return QIcon(pm);
}

QIcon makeColorSwatchIcon(const QColor &color, const QColor &border)
{
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(border, 1.2));
    p.setBrush(color.isValid() ? color : QColor(61, 174, 233));
    p.drawRoundedRect(QRectF(1.0, 1.0, 14.0, 14.0), 4.0, 4.0);
    return QIcon(pm);
}

} // namespace LinuxSnowUi
