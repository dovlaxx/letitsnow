#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

class TextureManager
{
public:
    TextureManager();

    void reload();

    bool hasLightsImage() const { return !m_lightsImage.isNull(); }
    const QImage &lightsImage() const { return m_lightsImage; }

    bool hasSnowflakesImage() const { return !m_snowflakesImage.isNull(); }
    const QImage &snowflakesImage() const { return m_snowflakesImage; }
    static QImage renderProceduralSnowflakes();
    int snowflakeCols() const { return m_snowflakeCols; }
    int snowflakeRows() const { return m_snowflakeRows; }

    bool hasCustomReindeerOrSleigh() const { return m_hasCustomReindeer || m_hasCustomSleigh; }
    const QImage &sleighCompositeImage() const { return m_sleighCompositeImage; }
    int sleighFrameCount() const { return m_sleighFrameCount; }

    bool hasTreeImage() const { return !m_treeImage.isNull(); }
    const QImage &treeImage() const { return m_treeImage; }

    QString activeAssetsDirectory() const { return m_activeAssetsDir; }
    QStringList allExistingAssetDirs() const;

private:
    QStringList candidateAssetDirs() const;
    QImage loadRgbaPng(const QString &filename) const;
    void buildSleighComposite();
    static QImage renderProceduralSleighAndReindeer();

    QString m_activeAssetsDir;
    QImage m_lightsImage;
    QImage m_snowflakesImage;
    int m_snowflakeCols = 1;
    int m_snowflakeRows = 1;

    QImage m_reindeerImage;
    QImage m_sleighImage;
    QImage m_sleighCompositeImage;
    int m_sleighFrameCount = 1;
    QImage m_treeImage;
    bool m_hasCustomReindeer = false;
    bool m_hasCustomSleigh = false;
};
