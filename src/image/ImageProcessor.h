#pragma once
#include "core/Types.h"
#include <QPainter>
namespace SnapLing {
struct TranslationTextLine {
    QString text;
    QPointF baseline;
};
struct TextFit {
    QRectF box;
    QFont font;
    QColor foreground; // 原文字色可辨认时，用于保留标题和说明的对比度。
    QString text;
    QVector<TranslationTextLine> lines;
    bool overflow = false;
};
class IImageProcessor {
  public:
    virtual ~IImageProcessor() = default;
    virtual QColor background(const QImage &image, QRect rect, bool &complex) const = 0;
    virtual QColor cover(QPainter &p, const QImage &image, QRect rect, bool panel) const = 0;
};
class BasicImageProcessor final : public IImageProcessor {
  public:
    QColor background(const QImage &, QRect, bool &) const override;
    QColor cover(QPainter &, const QImage &, QRect, bool panel) const override;
};
bool rendersTranslation(const TranslationUnit &unit);
TextFit fitTranslation(const QString &text, QRectF box, QSize imageSize,
                       int requestedSize = 0, QRectF available = {});
QVector<TextFit> layoutTranslations(const QImage &source,
                                    const QVector<TranslationUnit> &units,
                                    const QVector<OcrLine> &ocr);
void drawTranslations(QPainter &p, const QImage &source,
                      const QVector<TextFit> &layouts, bool panel);
QImage redactPixels(const QImage &image, QRect rect, int block, bool blur);
QStringList decodeQr(const QImage &image, QString &error);
} // namespace SnapLing
