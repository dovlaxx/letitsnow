#include "SettingsTheme.h"

#include <QColor>

namespace {

QColor blendColors(const QColor &a, const QColor &b, qreal t)
{
    const qreal u = 1.0 - t;
    return QColor::fromRgbF(a.redF() * u + b.redF() * t,
                            a.greenF() * u + b.greenF() * t,
                            a.blueF() * u + b.blueF() * t);
}

QString rgbaStr(const QColor &c, int alpha)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(alpha);
}

} // namespace

namespace LinuxSnowUi {

QString buildThemeStyleSheet(const QPalette &pal)
{
    const QColor rawWin = pal.color(QPalette::Window);
    const QColor textCol = pal.color(QPalette::WindowText);
    const QColor accentCol = pal.color(QPalette::Highlight);
    const QColor accentText = pal.color(QPalette::HighlightedText);
    const bool isDark = rawWin.lightness() < 128;

    const QColor dialogBg = isDark
                                ? blendColors(rawWin, QColor(0, 0, 0), 0.22)
                                : blendColors(rawWin, QColor(0, 0, 0), 0.03);
    const QColor chromeBg = isDark
                                ? blendColors(dialogBg, QColor(0, 0, 0), 0.18)
                                : blendColors(dialogBg, QColor(0, 0, 0), 0.03);
    const QColor surfaceBg = isDark
                                 ? blendColors(dialogBg, QColor(255, 255, 255), 0.045)
                                 : pal.color(QPalette::Base);
    const QColor fieldBg = isDark
                               ? blendColors(dialogBg, QColor(255, 255, 255), 0.075)
                               : rawWin;
    const QColor btnBg = isDark
                             ? blendColors(dialogBg, QColor(255, 255, 255), 0.085)
                             : blendColors(rawWin, QColor(0, 0, 0), 0.04);
    const QColor btnHoverBg = blendColors(btnBg, accentCol, 0.22);
    const QString rowHoverBg = rgbaStr(textCol, isDark ? 14 : 10);
    const QString borderCol = rgbaStr(textCol, isDark ? 34 : 38);
    const QString subtleBorder = rgbaStr(textCol, isDark ? 22 : 24);

    return QStringLiteral(R"(
        QDialog {
            font-size: 10pt;
            background-color: %1;
            color: %2;
        }
        QFrame#sidebar {
            background-color: %3;
            border: none;
            border-right: 1px solid %4;
        }
        QLabel#sidebarSection {
            font-size: 8.5pt;
            font-weight: 700;
            letter-spacing: 0.4px;
            color: %10;
            padding: 4px 2px 2px 2px;
        }
        QScrollArea, QWidget#scrollViewport, QWidget#scrollContent {
            background-color: %1;
            border: none;
        }
        QPushButton#navBtn {
            text-align: left;
            padding: 0px;
            border-radius: 7px;
            border: 1px solid transparent;
            background-color: transparent;
            font-size: 9.5pt;
            font-weight: 500;
            color: %2;
            outline: none;
        }
        QPushButton#navBtn QLabel {
            background: transparent;
            border: none;
            color: %2;
        }
        QPushButton#navBtn:hover {
            background-color: %5;
        }
        QPushButton#navBtn:checked {
            background-color: %6;
            border-color: %7;
        }
        QPushButton#navBtn:checked QLabel {
            font-weight: 600;
            color: %2;
        }
        QLabel#navBadge {
            min-width: 18px;
            padding: 1px 5px;
            border-radius: 8px;
            font-size: 8pt;
            font-weight: 700;
            background-color: %8;
            color: %9;
        }
        QLabel#navBadge[zero="true"] {
            background-color: %4;
            color: %10;
        }
        QFrame#searchBanner {
            border-radius: 8px;
            background-color: %6;
            border: 1px solid %7;
        }
        QLabel#searchCatHeader {
            font-size: 8.5pt;
            font-weight: 700;
            letter-spacing: 0.6px;
            color: %10;
            padding: 4px 2px 2px 2px;
        }
        QLabel#sectionTitle {
            font-size: 10pt;
            font-weight: 600;
            padding: 0 2px;
            color: %2;
        }
        QFrame#settingsList {
            background-color: %11;
            border: 1px solid %4;
            border-radius: 9px;
        }
        QFrame#settingRow {
            border: none;
            border-bottom: 1px solid %12;
            background-color: transparent;
        }
        QFrame#settingRow:hover {
            background-color: %13;
        }
        QFrame#settingRow[firstRow="true"] {
            border-top-left-radius: 8px;
            border-top-right-radius: 8px;
        }
        QFrame#settingRow[lastRow="true"] {
            border-bottom: none;
            border-bottom-left-radius: 8px;
            border-bottom-right-radius: 8px;
        }
        QLabel#rowTitle {
            font-size: 9.75pt;
            font-weight: 500;
            color: %2;
        }
        QLabel#rowHint {
            font-size: 8.5pt;
            color: %10;
        }
        QLabel#infoBadge {
            min-width: 15px;
            max-width: 15px;
            min-height: 15px;
            max-height: 15px;
            border-radius: 7px;
            border: 1px solid %4;
            background-color: %14;
            color: %10;
            font-size: 8pt;
            font-weight: 700;
        }
        QLabel#infoBadge:hover {
            border-color: %8;
            color: %2;
            background-color: %6;
        }
        QSlider {
            min-height: 26px;
        }
        QSlider::groove:horizontal {
            height: 6px;
            border-radius: 3px;
            background: %4;
        }
        QSlider::sub-page:horizontal {
            height: 6px;
            border-radius: 3px;
            background: %8;
        }
        QSlider::handle:horizontal {
            width: 16px;
            height: 16px;
            margin: -5px 0;
            border-radius: 8px;
            background: %8;
            border: 2px solid %11;
        }
        QSlider::handle:horizontal:hover {
            width: 18px;
            height: 18px;
            margin: -6px 0;
            border-radius: 9px;
        }
        QSlider::handle:horizontal:disabled {
            background: %10;
        }
        QLabel#valuePill {
            min-width: 72px;
            padding: 0 4px;
            background: transparent;
            border: none;
            font-size: 9pt;
            font-weight: 600;
            color: %2;
        }
        QFrame#segGroup {
            background-color: %14;
            border: 1px solid %4;
            border-radius: 7px;
            padding: 2px;
        }
        QPushButton#segPill {
            min-height: 24px;
            padding: 3px 10px;
            border: none;
            border-radius: 5px;
            font-size: 9pt;
            font-weight: 500;
            color: %2;
            background-color: transparent;
            outline: none;
        }
        QPushButton#segPill:hover:enabled {
            border: none;
            background-color: %5;
        }
        QPushButton#segPill:checked, QPushButton#segPill:checked:hover, QPushButton#segPill:pressed:enabled {
            border: none;
            background-color: %8;
            color: %9;
            font-weight: 600;
        }
        QComboBox, QLineEdit {
            min-height: 29px;
            padding: 2px 10px;
            border: 1px solid %4;
            border-radius: 7px;
            background-color: %14;
            color: %2;
            selection-background-color: %8;
            selection-color: %9;
            font-size: 9.25pt;
            outline: none;
        }
        QComboBox {
            padding: 2px 26px 2px 10px;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: center right;
            width: 24px;
            border: none;
            background: transparent;
        }
        QComboBox QAbstractItemView {
            background-color: %11;
            color: %2;
            border: 1px solid %4;
            border-radius: 6px;
            padding: 4px;
            outline: 0;
            selection-background-color: %8;
            selection-color: %9;
        }
        QComboBox QAbstractItemView::item {
            min-height: 26px;
            padding: 3px 8px;
            border: none;
        }
        QComboBox:hover, QLineEdit:focus {
            border-color: %8;
        }
        QPushButton {
            min-height: 29px;
            padding: 4px 12px;
            border-radius: 7px;
            border: 1px solid %4;
            background-color: %15;
            color: %2;
            font-size: 9.25pt;
            font-weight: 500;
            outline: none;
        }
        QPushButton:hover:enabled {
            border-color: %8;
            background-color: %16;
        }
        QPushButton:pressed:enabled {
            background-color: %8;
            color: %9;
        }
        QPushButton:checked {
            background-color: %6;
            border-color: %7;
            font-weight: 600;
        }
        QPushButton:disabled {
            opacity: 0.45;
            color: %10;
        }
        QPushButton#primaryBtn {
            background-color: %8;
            border-color: %8;
            color: %9;
            font-weight: 600;
        }
        QPushButton#primaryBtn:hover:enabled {
            background-color: %17;
        }
        QToolButton#resetBtn {
            border-radius: 6px;
            border: 1px solid transparent;
            background-color: transparent;
            font-size: 11.5pt;
            font-weight: 700;
            color: %2;
        }
        QToolButton#resetBtn:hover {
            background-color: %6;
            border-color: %7;
            color: %2;
        }
        QLabel#statusPill {
            padding: 3px 10px;
            border-radius: 6px;
            font-size: 8.75pt;
            font-weight: 600;
            background-color: %14;
            border: 1px solid %4;
            color: %2;
        }
        QLabel#statusPill[statusState="ok"] {
            background-color: rgba(39, 174, 96, 36);
            border-color: rgba(39, 174, 96, 115);
            color: #2ecc71;
        }
        QLabel#statusPill[statusState="warn"] {
            background-color: rgba(243, 156, 18, 36);
            border-color: rgba(243, 156, 18, 115);
            color: #f39c12;
        }
        QFrame#footerBar {
            background-color: %3;
            border: none;
            border-top: 1px solid %4;
        }
    )")
        .arg(dialogBg.name(),
             textCol.name(),
             chromeBg.name(),
             borderCol,
             rgbaStr(accentCol, isDark ? 28 : 22),
             rgbaStr(accentCol, isDark ? 64 : 46),
             rgbaStr(accentCol, isDark ? 190 : 170),
             accentCol.name(),
             accentText.name(),
             rgbaStr(textCol, isDark ? 155 : 145),
             surfaceBg.name(),
             subtleBorder,
             rowHoverBg,
             fieldBg.name(),
             btnBg.name(),
             btnHoverBg.name(),
             accentCol.lighter(110).name());
}

} // namespace LinuxSnowUi
