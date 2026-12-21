#include "TextureManager.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QRegularExpression>
#include <algorithm>

namespace {

// Hard caps for user-supplied asset PNGs. Dimensions are validated from the PNG header
// via QImageReader before any pixel allocation so a hostile/corrupt oversized image cannot
// exhaust memory.
constexpr int kMaxTextureDimension = 4096;
constexpr qint64 kMaxTexturePixels = 32LL * 1024LL * 1024LL;

QImage loadBoundedRgbaImage(const QString &path)
{
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    if (!reader.canRead()) {
        return {};
    }
    const QSize declared = reader.size();
    if (!declared.isValid() || declared.width() <= 0 || declared.height() <= 0) {
        qWarning().noquote() << "[linux-snow] Ignoring texture with invalid dimensions:" << path;
        return {};
    }
    if (declared.width() > kMaxTextureDimension ||
        declared.height() > kMaxTextureDimension ||
        static_cast<qint64>(declared.width()) * static_cast<qint64>(declared.height()) >
            kMaxTexturePixels) {
        qWarning().noquote()
            << "[linux-snow] Ignoring oversized texture:" << path
            << QStringLiteral("(%1x%2 exceeds %3px side or %4M pixel limit)")
                   .arg(declared.width())
                   .arg(declared.height())
                   .arg(kMaxTextureDimension)
                   .arg(kMaxTexturePixels / (1024LL * 1024LL));
        return {};
    }
    QImage img = reader.read();
    if (img.isNull()) {
        return {};
    }
    if (img.width() > kMaxTextureDimension || img.height() > kMaxTextureDimension ||
        static_cast<qint64>(img.width()) * static_cast<qint64>(img.height()) > kMaxTexturePixels) {
        qWarning().noquote()
            << "[linux-snow] Ignoring decoded texture that exceeds size limits:" << path;
        return {};
    }
    return img.convertToFormat(QImage::Format_RGBA8888);
}

} // namespace

TextureManager::TextureManager()
{
    reload();
}

QStringList TextureManager::candidateAssetDirs() const
{
    QStringList dirs;
    const QString xdgConfig = qEnvironmentVariable("XDG_CONFIG_HOME",
                                                   QDir::homePath() + QStringLiteral("/.config"));
    dirs << (xdgConfig + QStringLiteral("/linux-snow/assets"));

    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        dirs << (appDir + QStringLiteral("/assets"));
        dirs << (appDir + QStringLiteral("/../assets"));
        dirs << (appDir + QStringLiteral("/../share/linux-snow/assets"));
    }

    dirs << (QDir::currentPath() + QStringLiteral("/assets"));
    dirs << QStringLiteral("/usr/share/linux-snow/assets");
    return dirs;
}

QStringList TextureManager::allExistingAssetDirs() const
{
    QStringList existing;
    for (const QString &dir : candidateAssetDirs()) {
        if (QDir(dir).exists()) {
            existing << dir;
        }
    }
    return existing;
}

QImage TextureManager::loadRgbaPng(const QString &filename) const
{
    for (const QString &dir : candidateAssetDirs()) {
        const QString path = QDir(dir).filePath(filename);
        if (QFileInfo::exists(path)) {
            QImage img = loadBoundedRgbaImage(path);
            if (!img.isNull()) {
                return img;
            }
        }
    }
    return {};
}

void TextureManager::reload()
{
    m_activeAssetsDir.clear();
    for (const QString &dir : candidateAssetDirs()) {
        if (QDir(dir).exists()) {
            m_activeAssetsDir = dir;
            break;
        }
    }

    m_lightsImage = loadRgbaPng(QStringLiteral("lights.png"));

    m_snowflakesImage = loadRgbaPng(QStringLiteral("snowflakes.png"));
    if (m_snowflakesImage.isNull()) {
        m_snowflakesImage = loadRgbaPng(QStringLiteral("snowflake.png"));
    }
    m_snowflakeCols = 1;
    m_snowflakeRows = 1;

    if (m_snowflakesImage.isNull()) {
        // Also scan for explicit grid filenames like snowflakes_4x2.png or snowflake_3x2.png
        static const QRegularExpression gridRe(
            QStringLiteral("^snowflakes?_([1-9][0-9]?)x([1-9][0-9]?)\\.png$"),
            QRegularExpression::CaseInsensitiveOption);
        for (const QString &dirPath : candidateAssetDirs()) {
            QDir dir(dirPath);
            if (!dir.exists()) {
                continue;
            }
            const QStringList files = dir.entryList(
                QStringList{QStringLiteral("snowflakes_*.png"), QStringLiteral("snowflake_*.png")},
                QDir::Files,
                QDir::Name);
            for (const QString &fn : files) {
                const QRegularExpressionMatch m = gridRe.match(fn);
                if (!m.hasMatch()) {
                    continue;
                }
                const int cols = m.captured(1).toInt();
                const int rows = m.captured(2).toInt();
                if (cols < 1 || rows < 1 || cols > 16 || rows > 16 || cols * rows > 64) {
                    continue;
                }
                QImage img = loadBoundedRgbaImage(dir.filePath(fn));
                if (!img.isNull() && img.width() >= cols && img.height() >= rows) {
                    m_snowflakesImage = img;
                    m_snowflakeCols = cols;
                    m_snowflakeRows = rows;
                    break;
                }
            }
            if (!m_snowflakesImage.isNull()) {
                break;
            }
        }
    } else {
        const int w = m_snowflakesImage.width();
        const int h = m_snowflakesImage.height();
        if (w > h && h > 0 && (w % h == 0)) {
            m_snowflakeCols = std::clamp(w / h, 1, 16);
            m_snowflakeRows = 1;
        } else if (h > w && w > 0 && (h % w == 0)) {
            m_snowflakeCols = 1;
            m_snowflakeRows = std::clamp(h / w, 1, 16);
        }
    }

    m_reindeerImage = loadRgbaPng(QStringLiteral("reindeer.png"));
    m_sleighImage = loadRgbaPng(QStringLiteral("sleigh.png"));
    m_treeImage = loadRgbaPng(QStringLiteral("tree.png"));
    m_hasCustomReindeer = !m_reindeerImage.isNull();
    m_hasCustomSleigh = !m_sleighImage.isNull();

    buildSleighComposite();
}

void TextureManager::buildSleighComposite()
{
    if (m_hasCustomSleigh && m_hasCustomReindeer) {
        // Combine sleigh (left) + reindeer team (right) facing +X
        const int targetH = std::max(m_sleighImage.height(), m_reindeerImage.height());
        const int sleighW = m_sleighImage.width() * targetH / std::max(1, m_sleighImage.height());
        const int reindeerW = m_reindeerImage.width() * targetH / std::max(1, m_reindeerImage.height());
        const int gap = std::max(12, targetH / 6);

        QImage combined(sleighW + gap + reindeerW, targetH, QImage::Format_RGBA8888);
        combined.fill(Qt::transparent);

        QPainter p(&combined);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(QRect(0, 0, sleighW, targetH), m_sleighImage);
        p.drawImage(QRect(sleighW + gap, 0, reindeerW, targetH), m_reindeerImage);

        // Subtle golden reins connecting sleigh to reindeer
        QPen reinPen(QColor(245, 208, 120, 175), std::max(1.5, targetH * 0.015), Qt::SolidLine, Qt::RoundCap);
        p.setPen(reinPen);
        p.drawLine(QPointF(sleighW * 0.85, targetH * 0.45),
                   QPointF(sleighW + gap + reindeerW * 0.25, targetH * 0.48));
        m_sleighCompositeImage = std::move(combined);
        m_sleighFrameCount = 1;
    } else if (m_hasCustomSleigh) {
        m_sleighCompositeImage = m_sleighImage;
        m_sleighFrameCount = 1;
    } else if (m_hasCustomReindeer) {
        m_sleighCompositeImage = m_reindeerImage;
        m_sleighFrameCount = 1;
    } else {
        m_sleighCompositeImage = renderProceduralSleighAndReindeer();
        m_sleighFrameCount = 8;
    }
}

QImage TextureManager::renderProceduralSleighAndReindeer()
{
    // 8-frame vertical gallop sprite sheet facing right (+X), 420 x (132 * 8) RGBA8888
    constexpr int kFrameW = 420;
    constexpr int kFrameH = 132;
    constexpr int kFrames = 8;
    constexpr float kTwoPi = 6.2831853f;

    QImage sheet(kFrameW, kFrameH * kFrames, QImage::Format_RGBA8888);
    sheet.fill(Qt::transparent);

    QPainter p(&sheet);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor runnerGold(246, 206, 98, 250);
    const QColor crimsonBright(212, 34, 44, 245);
    const QColor crimsonDeep(138, 18, 28, 248);
    const QColor furDark(84, 52, 34, 244);
    const QColor hoofDark(36, 26, 22, 248);

    for (int frame = 0; frame < kFrames; ++frame) {
        const float framePhi = (static_cast<float>(frame) / static_cast<float>(kFrames)) * kTwoPi;

        p.save();
        p.translate(0, frame * kFrameH);

        // Subtle crisp 4-point sparkle stars trailing behind sleigh
        p.setPen(Qt::NoPen);
        for (int si = 0; si < 5; ++si) {
            constexpr std::array<QPointF, 5> kStars = {{
                QPointF(16, 48), QPointF(26, 26), QPointF(54, 18), QPointF(158, 32), QPointF(236, 28)
            }};
            const QPointF sp = kStars[static_cast<size_t>(si)];
            const float tw = 2.6f + 1.4f * std::sin(framePhi + static_cast<float>(si) * 1.4f);
            p.setBrush(QColor(255, 240, 165, 215));
            QPainterPath star;
            star.moveTo(sp.x(), sp.y() - tw);
            star.lineTo(sp.x() + tw * 0.3, sp.y() - tw * 0.3);
            star.lineTo(sp.x() + tw, sp.y());
            star.lineTo(sp.x() + tw * 0.3, sp.y() + tw * 0.3);
            star.lineTo(sp.x(), sp.y() + tw);
            star.lineTo(sp.x() - tw * 0.3, sp.y() + tw * 0.3);
            star.lineTo(sp.x() - tw, sp.y());
            star.lineTo(sp.x() - tw * 0.3, sp.y() - tw * 0.3);
            star.closeSubpath();
            p.drawPath(star);
        }

        // Ornate golden sleigh runners with front curl
        QPainterPath runner;
        runner.moveTo(18, 102);
        runner.lineTo(124, 102);
        runner.cubicTo(146, 102, 152, 82, 136, 76);
        runner.cubicTo(128, 74, 125, 82, 133, 85);
        p.setPen(QPen(runnerGold, 3.6, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawPath(runner);

        p.setPen(QPen(runnerGold, 2.5));
        p.drawLine(40, 102, 46, 86);
        p.drawLine(98, 102, 95, 86);

        // Plush toy-filled velvet gift sack + peeking wrapped boxes
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(22, 138, 62, 245));
        p.drawRoundedRect(QRectF(32, 30, 15, 16), 2, 2);
        p.setBrush(QColor(250, 212, 74, 245));
        p.drawRect(QRectF(38, 30, 3, 16));
        p.setBrush(QColor(46, 128, 224, 245));
        p.drawRoundedRect(QRectF(47, 27, 14, 14), 2, 2);
        p.setBrush(QColor(174, 34, 44, 245));
        p.drawEllipse(QRectF(28, 40, 40, 38));

        // Santa with fur-trimmed crimson coat, beard & hat
        p.setBrush(crimsonBright);
        p.drawEllipse(QRectF(66, 36, 28, 36));
        p.setBrush(QColor(250, 250, 255, 248));
        p.drawRoundedRect(QRectF(65, 58, 30, 7), 3, 3);
        p.setBrush(QColor(250, 224, 204, 248));
        p.drawEllipse(QRectF(74, 23, 14, 14));
        p.setBrush(QColor(252, 252, 255, 250));
        p.drawEllipse(QRectF(77, 30, 14, 12));
        p.setBrush(crimsonBright);
        QPainterPath hat;
        hat.moveTo(71, 27);
        hat.quadTo(78, 10, 64, 15);
        hat.lineTo(89, 26);
        hat.closeSubpath();
        p.drawPath(hat);
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(71, 24, 18, 5), 2.5, 2.5);
        p.drawEllipse(QPointF(63, 15), 3.0, 3.0);

        // Crimson & gold festive sleigh body
        QPainterPath sleigh;
        sleigh.moveTo(20, 62);
        sleigh.cubicTo(16, 86, 40, 90, 66, 90);
        sleigh.lineTo(114, 90);
        sleigh.cubicTo(136, 90, 138, 64, 120, 56);
        sleigh.lineTo(96, 64);
        sleigh.lineTo(62, 64);
        sleigh.cubicTo(42, 64, 32, 52, 20, 62);
        sleigh.closeSubpath();
        QLinearGradient sleighGrad(20, 56, 20, 90);
        sleighGrad.setColorAt(0.0, crimsonBright);
        sleighGrad.setColorAt(1.0, crimsonDeep);
        p.setBrush(sleighGrad);
        p.setPen(QPen(runnerGold, 2.4));
        p.drawPath(sleigh);

        // Golden filigree trim & warm lantern
        p.setPen(QPen(QColor(255, 228, 132, 230), 1.6));
        p.drawArc(QRectF(42, 69, 44, 15), 15 * 16, 150 * 16);
        {
            QRadialGradient lanternGlow(QPointF(129, 55), 8.5);
            lanternGlow.setColorAt(0.0, QColor(255, 246, 190, 255));
            lanternGlow.setColorAt(0.5, QColor(255, 195, 75, 150));
            lanternGlow.setColorAt(1.0, QColor(255, 180, 50, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(lanternGlow);
            p.drawEllipse(QPointF(129, 55), 8.5, 8.5);
            p.setBrush(QColor(255, 248, 205, 255));
            p.drawEllipse(QPointF(129, 55), 3.2, 4.0);
        }

        // Slack catenary golden reins flexing gently with the reindeer gallop
        const float flex1 = std::sin(framePhi + 0.5f) * 2.2f;
        const float flex2 = std::sin(framePhi + 1.9f) * 2.0f;
        const float flex3 = std::sin(framePhi + 3.2f) * 1.8f;

        auto drawSlackRein = [&](QPointF a, QPointF b, float sagPx, const QPen &pen, bool addBell) {
            const QPointF ctrl((a.x() + b.x()) * 0.5, (a.y() + b.y()) * 0.5 + sagPx);
            QPainterPath path;
            path.moveTo(a);
            path.quadTo(ctrl, b);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            if (addBell) {
                const QPointF mid(0.25 * a.x() + 0.5 * ctrl.x() + 0.25 * b.x(),
                                  0.25 * a.y() + 0.5 * ctrl.y() + 0.25 * b.y());
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 242, 165, 225));
                p.drawEllipse(mid, 2.0, 2.0);
            }
        };

        const QPen mainReinPen(QColor(255, 224, 128, 215), 1.6, Qt::SolidLine, Qt::RoundCap);
        const QPen twinReinPen(QColor(218, 172, 74, 155), 1.1, Qt::SolidLine, Qt::RoundCap);
        const QPointF pHand(92, 54);
        const QPointF pBow(134, 57);
        const QPointF pRear(226, 56 + std::sin(framePhi + 1.0f) * 1.6);
        const QPointF pMid(292, 54 + std::sin(framePhi + 2.3f) * 1.6);
        const QPointF pLead(354, 51 + std::sin(framePhi + 3.6f) * 1.6);

        drawSlackRein(pHand, pBow, 5.5f + flex1 * 0.4f, mainReinPen, false);
        drawSlackRein(pBow, pRear, 11.5f + flex1, mainReinPen, true);
        drawSlackRein(pBow, pRear, 14.5f + flex1 * 1.15f, twinReinPen, false);
        drawSlackRein(pRear, pMid, 8.5f + flex2, mainReinPen, true);
        drawSlackRein(pMid, pLead, 8.0f + flex3, mainReinPen, true);

        auto drawArticulatedLeg = [&](QPointF hip, float phase, bool frontLeg, const QColor &legCol) {
            // Smooth 2-joint gallop swing: upper segment pivots forward/back, lower knee bends on tuck
            const float hipAng = std::sin(phase) * (frontLeg ? 0.62f : 0.68f) + (frontLeg ? 0.14f : -0.18f);
            const float kneeTuck = std::max(0.0f, std::cos(phase + (frontLeg ? 0.4f : -0.5f)));
            const float shinAng = hipAng + (frontLeg ? (-0.75f * kneeTuck) : (0.65f * kneeTuck));

            const float len1 = 10.5f;
            const float len2 = 10.0f;
            const QPointF knee(hip.x() + std::sin(hipAng) * len1, hip.y() + std::cos(hipAng) * len1);
            const QPointF hoof(knee.x() + std::sin(shinAng) * len2, knee.y() + std::cos(shinAng) * len2);

            p.setPen(QPen(legCol, 3.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawLine(hip, knee);
            p.drawLine(knee, hoof);
            p.setPen(Qt::NoPen);
            p.setBrush(hoofDark);
            p.drawEllipse(hoof, 2.0, 1.6);
        };

        auto drawReindeer = [&](float ox, float oy, float scale, float deerPhase, bool rudolph, const QColor &blanketCol) {
            const float bounce = std::sin(deerPhase) * 2.0f;
            p.save();
            p.translate(ox, oy + bounce);
            p.scale(scale, scale);

            // Far-side legs drawn behind body
            drawArticulatedLeg(QPointF(-14, 5), deerPhase + 3.14159f + 0.45f, false, furDark);
            drawArticulatedLeg(QPointF( 12, 5), deerPhase + 0.55f, true, furDark);

            p.setPen(Qt::NoPen);
            QLinearGradient furGrad(-22, -14, 24, 10);
            furGrad.setColorAt(0.0, QColor(126, 80, 52, 245));
            furGrad.setColorAt(1.0, QColor(92, 56, 36, 245));
            p.setBrush(furGrad);

            // Torso & white fluffy tail
            p.drawRoundedRect(QRectF(-22, -8, 42, 16), 8, 8);
            p.setBrush(QColor(246, 238, 225, 240));
            p.drawEllipse(QPointF(-24, -4), 4.0, 3.0);

            // Festive saddle blanket
            p.setBrush(blanketCol);
            p.setPen(QPen(runnerGold, 1.3));
            p.drawRoundedRect(QRectF(-12, -9, 20, 12), 3, 3);

            // Neck & head
            p.setPen(Qt::NoPen);
            p.setBrush(furGrad);
            QPainterPath head;
            head.moveTo(12, -4);
            head.lineTo(24, -22);
            head.lineTo(36, -20);
            head.lineTo(35, -13);
            head.lineTo(23, -10);
            head.lineTo(18, 4);
            head.closeSubpath();
            p.drawPath(head);

            // Near-side legs drawn cleanly in front
            drawArticulatedLeg(QPointF(-16, 5), deerPhase + 3.14159f, false, QColor(112, 70, 44, 246));
            drawArticulatedLeg(QPointF( 14, 5), deerPhase, true, QColor(112, 70, 44, 246));

            // Red harness collar & gleaming gold jingle bell
            p.setPen(QPen(crimsonBright, 2.6, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(14, -7), QPointF(21, 1));
            p.setPen(Qt::NoPen);
            p.setBrush(runnerGold);
            p.drawEllipse(QPointF(22, 2), 2.8, 2.8);

            // Golden-brown branched antlers
            p.setPen(QPen(QColor(178, 134, 82, 240), 2.1, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(23, -21), QPointF(16, -36));
            p.drawLine(QPointF(19, -29), QPointF(26, -33));
            p.drawLine(QPointF(25, -21), QPointF(28, -36));
            p.drawLine(QPointF(26, -28), QPointF(32, -31));

            // Rudolph glowing red nose on lead deer
            if (rudolph) {
                QRadialGradient glow(QPointF(36, -17), 9.0);
                glow.setColorAt(0.0, QColor(255, 95, 95, 255));
                glow.setColorAt(0.45, QColor(255, 45, 45, 185));
                glow.setColorAt(1.0, QColor(255, 40, 40, 0));
                p.setPen(Qt::NoPen);
                p.setBrush(glow);
                p.drawEllipse(QPointF(36, -17), 9.0, 9.0);

                p.setBrush(QColor(255, 110, 110, 255));
                p.drawEllipse(QPointF(36, -17), 3.2, 3.2);
            }
            p.restore();
        };

        drawReindeer(196.0f, 70.0f, 0.88f, framePhi + 2.1f, false, QColor(28, 138, 64, 240));
        drawReindeer(276.0f, 64.0f, 0.94f, framePhi + 1.0f, false, crimsonBright);
        drawReindeer(356.0f, 58.0f, 1.02f, framePhi,        true,  QColor(28, 138, 64, 240));

        p.restore();
    }

    return sheet;
}

QImage TextureManager::renderProceduralSnowflakes()
{
    constexpr int kCell = 128;
    constexpr int kVariants = 8;
    constexpr float kTwoPi = 6.2831853f;

    QImage sheet(kCell * kVariants, kCell, QImage::Format_RGBA8888);
    sheet.fill(Qt::transparent);

    QPainter p(&sheet);
    p.setRenderHint(QPainter::Antialiasing, true);

    for (int v = 0; v < kVariants; ++v) {
        p.save();
        p.translate(v * kCell + kCell * 0.5, kCell * 0.5);

        // Soft ambient crystalline halo behind each snowflake so tiny rotated sprites keep round balance
        QRadialGradient halo(QPointF(0, 0), 54.0);
        halo.setColorAt(0.0, QColor(245, 251, 255, 145));
        halo.setColorAt(0.55, QColor(210, 234, 255, 58));
        halo.setColorAt(1.0, QColor(200, 228, 255, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(QPointF(0, 0), 54.0, 54.0);

        const qreal armLen = 40.0 + (v % 3) * 4.5;
        const qreal stemWidth = (v % 2 == 0) ? 4.2 : 3.6;
        const QPen mainPen(QColor(248, 252, 255, 246), stemWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        const QPen subPen(QColor(228, 243, 255, 236), stemWidth * 0.80, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

        for (int arm = 0; arm < 6; ++arm) {
            p.save();
            p.rotate(arm * 60.0);

            p.setPen(mainPen);
            p.drawLine(QPointF(0, 0), QPointF(0, -armLen));

            // Two tiers of crystalline side-branches (spacing/angle varied per variant)
            p.setPen(subPen);
            const qreal y1 = -armLen * (0.38 + (v % 4) * 0.03);
            const qreal l1 = 11.5 + (v % 3) * 2.5;
            p.drawLine(QPointF(0, y1), QPointF(-l1 * 0.76, y1 - l1 * 0.65));
            p.drawLine(QPointF(0, y1), QPointF(l1 * 0.76, y1 - l1 * 0.65));

            const qreal y2 = -armLen * 0.68;
            const qreal l2 = 8.0 + ((v + 1) % 3) * 2.0;
            p.drawLine(QPointF(0, y2), QPointF(-l2 * 0.78, y2 - l2 * 0.62));
            p.drawLine(QPointF(0, y2), QPointF(l2 * 0.78, y2 - l2 * 0.62));

            if ((v & 1) == 0) {
                // Fine needle tips at outer third
                const qreal y3 = -armLen * 0.86;
                p.drawLine(QPointF(0, y3), QPointF(-4.5, y3 - 3.8));
                p.drawLine(QPointF(0, y3), QPointF(4.5, y3 - 3.8));
            } else {
                // Tiny diamond crystal tip
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(246, 252, 255, 236));
                QPainterPath tip;
                tip.moveTo(0, -armLen - 4.2);
                tip.lineTo(3.4, -armLen + 0.5);
                tip.lineTo(0, -armLen + 4.8);
                tip.lineTo(-3.4, -armLen + 0.5);
                tip.closeSubpath();
                p.drawPath(tip);
            }

            // Inner geometric hexagon ring / star bridges on selected variants
            if (v % 3 != 1) {
                const qreal hexR = armLen * (v < 4 ? 0.30 : 0.24);
                const qreal nextX = hexR * std::sin(kTwoPi / 6.0f);
                const qreal nextY = -hexR * std::cos(kTwoPi / 6.0f);
                p.setPen(QPen(QColor(232, 245, 255, 200), 1.9, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(0, -hexR), QPointF(nextX, nextY));
            }
            p.restore();
        }

        // Luminous ice core
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 248));
        p.drawEllipse(QPointF(0, 0), 5.2, 5.2);
        p.restore();
    }

    return sheet;
}
