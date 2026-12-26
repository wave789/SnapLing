#include "ImageProcessor.h"
#include <QFontMetricsF>
#include <QTextLayout>
#include <QtMath>
#ifdef SNAPLING_HAVE_ZXING
#ifdef Q_OS_WIN
// Windows 直接构建 ZXing 源码，头文件仍位于源码目录而非安装目录。
#include <ReadBarcode.h>
#include <ReaderOptions.h>
#else
#include <ZXing/ReadBarcode.h>
#include <ZXing/ReaderOptions.h>
#endif
#endif
namespace SnapLing {
QColor BasicImageProcessor::background(const QImage &image, QRect box, bool &complex) const {
    QVector<QColor> samples;
    auto r = box.adjusted(-3, -3, 3, 3).intersected(image.rect());
    for (int x = r.left(); x <= r.right(); x += qMax(1, r.width() / 50)) {
        samples << image.pixelColor(x, r.top()) << image.pixelColor(x, r.bottom());
    }
    for (int y = r.top(); y <= r.bottom(); y += qMax(1, r.height() / 50)) {
        samples << image.pixelColor(r.left(), y) << image.pixelColor(r.right(), y);
    }
    if (samples.isEmpty()) {
        complex = true;
        return Qt::white;
    }
    auto median = [&](auto getter) {
        QVector<int> c;
        for (auto color : samples)
            c << getter(color);
        std::sort(c.begin(), c.end());
        return c[c.size() / 2];
    };
    QColor color(median([](QColor c) { return c.red(); }), median([](QColor c) { return c.green(); }),
                 median([](QColor c) { return c.blue(); }));
    double variance = 0;
    for (auto c : samples)
        variance +=
            qAbs(c.red() - color.red()) + qAbs(c.green() - color.green()) + qAbs(c.blue() - color.blue());
    complex = variance / samples.size() > 35;
    return color;
}
QColor BasicImageProcessor::cover(QPainter &p, const QImage &image, QRect rect, bool panel) const {
    bool complex = false;
    auto color = background(image, rect, complex);
    if (complex || panel)
        color = qGray(color.rgb()) < 128 ? QColor(37, 39, 43) : QColor(248, 248, 248);
    color.setAlpha(255);
    p.fillRect(rect, color);
    return color;
}
bool rendersTranslation(const TranslationUnit &unit) {
    return unit.status == "done" && !unit.target.trimmed().isEmpty() &&
           unit.target.trimmed() != unit.source.trimmed();
}
/**
 * @brief 在原行和可用空白内排版，优先利用同行宽度，必要时有限缩小。
 * @param text 已翻译的文本，可包含换行。
 * @param box OCR 的原文像素框。
 * @param size 原图的像素尺寸。
 * @param requested 首选像素字号，非正值时由原框高度估算。
 * @param available 含原框的可用范围，空框表示可用至图像右下边缘。
 * @return 可同时用于预览和导出的排版，无法容纳时标记 overflow。
 */
TextFit fitTranslation(const QString &text, QRectF box, QSize size, int requested,
                       QRectF available) {
    const QRectF imageRect(QPointF(0, 0), size);
    const auto original = box.intersected(imageRect);
    if (available.isEmpty())
        available = QRectF(original.topLeft(), imageRect.bottomRight());
    available = available.intersected(imageRect);
    TextFit fit;
    fit.box = original;
    fit.font = QFont("Noto Sans CJK SC");
    fit.text = text;
    if (original.isEmpty()) {
        fit.overflow = true;
        return fit;
    }
    auto layoutText = text;
    layoutText.replace("\r\n", "\n");
    layoutText.replace('\n', QChar::LineSeparator);

    const int estimate = requested > 0 ? requested : qRound(box.height());
    const int preferred = qBound(8, estimate, 96);
    const int minimum = qMax(8, qCeil(preferred * .8));
    for (int px = preferred; px >= minimum && available.width() > 2; --px) {
        fit.font.setPixelSize(px);
        fit.lines.clear();
        QFontMetricsF metrics(fit.font);
        QTextLayout layout(layoutText, fit.font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        QRectF ink;
        qreal y = 0;
        while (true) {
            auto line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(available.width() - 2);
            auto value = layoutText.mid(line.textStart(), line.textLength());
            value.remove(QChar::LineSeparator);
            const QPointF baseline(0, y + line.ascent());
            ink = ink.united(metrics.tightBoundingRect(value).translated(baseline));
            fit.lines << TranslationTextLine{value, baseline};
            y += line.height();
            if (ink.height() > available.height() ||
                ink.width() > available.width() - 2)
                break;
        }
        layout.endLayout();
        if (ink.isEmpty() || ink.height() > available.height() ||
            ink.width() > available.width() - 2)
            continue;

        // 只涂盖原框和实际使用的空白，避免把整行背景一起覆盖。
        fit.box.setWidth(qMax(original.width(), ink.width() + 2));
        fit.box.setHeight(qMax(original.height(), ink.height()));
        const auto offset = original.topLeft() +
                            QPointF(1, (fit.box.height() - ink.height()) / 2) -
                            ink.topLeft();
        for (auto &line : fit.lines)
            line.baseline += offset;
        return fit;
    }
    fit.lines.clear();
    fit.overflow = true;
    return fit;
}

/**
 * @brief 从原图的文字墨迹估算译文字号与颜色。
 * @param source 原始截图，用于区分前景和局部背景。
 * @param box OCR 在原图中的行框。
 * @param preferred OCR 预估字号，零表示使用行框高度。
 * @param[out] foreground 可识别的原文字色，复杂背景时保持无效。
 * @return 可读的像素字号，复杂背景使用保守的框高估计。
 */
static int translationFontSize(const QImage &source, QRectF box, int preferred,
                               QColor &foreground) {
    const auto rect = box.toAlignedRect().intersected(source.rect());
    const int maximum = qBound(8, preferred > 0 ? preferred : rect.height(), 96);
    const int fallback = qBound(8, qRound(rect.height() * .82), maximum);
    if (rect.isEmpty())
        return fallback;

    bool complex = false;
    const auto background = BasicImageProcessor().background(source, rect, complex);
    if (complex)
        return fallback;

    const int tone = qGray(background.rgb());
    const int minimumPixels = qMax(1, rect.width() / 160);
    int first = -1, last = -1, strongest = 25;
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
        int pixels = 0;
        for (int x = rect.left(); x <= rect.right(); ++x) {
            const auto color = source.pixel(x, y);
            const int contrast = qAbs(qGray(color) - tone);
            pixels += contrast >= 26;
            if (contrast > strongest) {
                strongest = contrast;
                foreground = QColor::fromRgb(color);
            }
        }
        if (pixels >= minimumPixels) {
            if (first < 0)
                first = y;
            last = y;
        }
    }
    // OCR 框通常带检测留白。字形留有字面空白，字号略大于实测墨迹。
    if (first < 0 || last - first + 1 >= rect.height())
        return fallback;
    return qBound(8, qRound((last - first + 1) * 1.10), maximum);
}

/**
 * @brief 将 OCR 邻行和同排相邻文字视为译文的排版边界。
 * @param source 用于测量字体和限制坐标的原始截图。
 * @param units 供应商已返回的译文，可包含无变化的文字。
 * @param ocr 原图的 OCR 行，包括保持原样的文字。
 * @return 与 units 顺序一致的排版，未替换的原文对应空框。
 */
QVector<TextFit> layoutTranslations(const QImage &source,
                                    const QVector<TranslationUnit> &units,
                                    const QVector<OcrLine> &ocr) {
    QVector<QRectF> obstacles;
    if (ocr.isEmpty()) {
        for (const auto &unit : units)
            obstacles << unit.box;
    } else {
        for (const auto &line : ocr)
            obstacles << line.box;
    }

    QVector<TextFit> layouts;
    layouts.reserve(units.size());
    const QRectF imageRect(source.rect());
    for (const auto &unit : units) {
        if (!rendersTranslation(unit)) {
            layouts.append(TextFit{});
            continue;
        }
        const auto box = unit.box.intersected(imageRect);
        qreal right = imageRect.right();
        qreal bottom = imageRect.bottom();
        // 同一排先留出右邻文字，再按可用宽度查找下方最接近的文字。
        for (const auto &other : obstacles) {
            const auto overlap = qMin(other.bottom(), box.bottom()) -
                                 qMax(other.top(), box.top());
            if (other.left() > box.left() &&
                overlap > qMin(other.height(), box.height()) / 2)
                right = qMin(right, qMax(box.right(), other.left() - 1));
        }
        for (const auto &other : obstacles)
            if (other.top() >= box.center().y() &&
                other.left() < right && other.right() > box.left())
                bottom = qMin(bottom, qMax(box.bottom(), other.top() - 1));

        const QRectF available(box.topLeft(), QPointF(right, bottom));
        QColor foreground;
        const int font = translationFontSize(source, box, unit.fontSize, foreground);
        // 检测框有时恰好切到字形边缘，在安全空白里多遮盖一像素。
        const auto cover = box.adjusted(0, 0, 1, 1).intersected(available);
        auto fit = fitTranslation(unit.target, cover, source.size(), font, available);
        fit.foreground = foreground;
        layouts << fit;
    }
    return layouts;
}

/**
 * @brief 在截图上绘制替换后的译文和未能排下的提示框。
 * @param p 已绑定输出图像的画笔。
 * @param source 原始截图，用于获取排版边界和背景。
 * @param layouts layoutTranslations 计算出的排版。
 * @param panel 启用时使用纯色译文底板。
 */
void drawTranslations(QPainter &p, const QImage &source,
                      const QVector<TextFit> &layouts, bool panel) {
    BasicImageProcessor processor;
    for (const auto &fit : layouts) {
        if (fit.box.isEmpty())
            continue;
        p.save();
        p.setClipRect(fit.box, Qt::IntersectClip);
        if (fit.overflow) {
            p.setPen(QPen(Qt::red, 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(fit.box.adjusted(1, 1, -1, -1));
            p.restore();
            continue;
        }
        const auto bg = processor.cover(p, source, fit.box.toAlignedRect(), panel);
        const int tone = qGray(bg.rgb());
        const bool matchSource = fit.foreground.isValid() &&
                                 qAbs(qGray(fit.foreground.rgb()) - tone) >= 26;
        p.setPen(matchSource ? fit.foreground : QColor(tone > 128 ? Qt::black
                                                                 : Qt::white));
        p.setFont(fit.font);
        for (const auto &line : fit.lines)
            p.drawText(line.baseline, line.text);
        p.restore();
    }
}
QImage redactPixels(const QImage &image, QRect r, int block, bool blur) {
    r = r.intersected(image.rect());
    if (r.isEmpty())
        return {};
    auto piece = image.copy(r);
    int step = qMax(2, block);
    return piece
        .scaled(qMax(1, piece.width() / step), qMax(1, piece.height() / step), Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation)
        .scaled(piece.size(), Qt::IgnoreAspectRatio,
                blur ? Qt::SmoothTransformation : Qt::FastTransformation);
}
QStringList decodeQr(const QImage &image, QString &error) {
    error.clear();
#ifdef SNAPLING_HAVE_ZXING
    auto gray = image.convertToFormat(QImage::Format_Grayscale8);
    ZXing::ImageView view(gray.constBits(), gray.width(), gray.height(), ZXing::ImageFormat::Lum,
                          int(gray.bytesPerLine()));
    auto results = ZXing::ReadBarcodes(
        view, ZXing::ReaderOptions().setFormats(ZXing::BarcodeFormat::QRCode).setTryRotate(true));
    QStringList out;
    for (const auto &r : results)
        if (r.isValid())
            out << QString::fromStdString(r.text());
    return out;
#else
    Q_UNUSED(image)
    error = "此构建未包含 ZXing 二维码库";
    return {};
#endif
}
} // namespace SnapLing
