#pragma once

#include <QPointer>
#include <QRasterWindow>
#include <QRect>
#include <QSize>
#include <functional>

class QMouseEvent;
class QPaintEvent;
class QPointF;
class QScreen;

class GiftHitWindow : public QRasterWindow
{
public:
    static constexpr QSize kFixedSize{224, 224};

    GiftHitWindow(QScreen *screen, std::function<void(const QPointF &)> onClick);

    void setLayerBottom(bool bottom);
    void updateArea(const QRect &localRect);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    void configureShell();

    QPointer<QScreen> m_targetScreen;
    QRect m_lastRect;
    bool m_layerBottom = false;
    std::function<void(const QPointF &)> m_onClick;
};
