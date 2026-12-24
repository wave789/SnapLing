#include "Document.h"
#include "image/ImageProcessor.h"
#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QPainterPath>
#include <QFontMetricsF>
#include <QRegion>
#include <QSaveFile>
#include <cmath>
namespace SnapLing {
namespace {
QFont textFont(QFont font) {
    if (font.pixelSize() < 1)
        font.setPixelSize(24);
    return font;
}
QRectF textArea(QPointF origin, QSize imageSize) {
    return {origin, QSizeF(qMax(100., imageSize.width() - origin.x()),
                           qMax(100., imageSize.height() - origin.y()))};
}
qreal numberRadius(qreal width) {
    return 11 + width;
}
QPolygonF arrowHead(const Annotation &a) {
    const auto tip = a.points.last();
    const auto direction = tip - a.points.first();
    const auto angle = std::atan2(direction.y(), direction.x());
    const auto len = qMax(10., a.width * 4);
    return {tip, tip - QPointF(std::cos(angle - .5) * len, std::sin(angle - .5) * len),
                 tip - QPointF(std::cos(angle + .5) * len, std::sin(angle + .5) * len)};
}
}
QRectF Annotation::bounds(QSize imageSize) const {
    auto r = points.boundingRect();
    if (tool == Tool::Text)
        return QFontMetricsF(textFont(font)).boundingRect(textArea(r.topLeft(), imageSize),
                                                         Qt::TextWordWrap, text);
    if (tool == Tool::Number) {
        const auto radius = numberRadius(width) + width / 2;
        return r.adjusted(-radius, -radius, radius, radius);
    }
    if (tool == Tool::Arrow && points.size() >= 2)
        r = r.united(arrowHead(*this).boundingRect());
    const auto pad = tool == Tool::Highlighter ? qMax(6., width * 2) : width / 2;
    return r.normalized().adjusted(-pad, -pad, pad, pad);
}
bool Annotation::hit(QPointF point, QSize imageSize, qreal tolerance, bool includeInterior) const {
    if (points.isEmpty() || !bounds(imageSize).adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(point))
        return false;
    if (tool == Tool::Text || tool == Tool::Number || tool == Tool::Mosaic || tool == Tool::Blur)
        return true;
    QPainterPath path;
    const auto rect = points.boundingRect();
    if (tool == Tool::Rectangle)
        path.addRect(rect);
    else if (tool == Tool::Ellipse)
        path.addEllipse(rect);
    else {
        path.addPolygon(points);
        if (tool == Tool::Arrow && points.size() >= 2 && arrowHead(*this).containsPoint(point, Qt::OddEvenFill))
            return true;
    }
    if (includeInterior && (tool == Tool::Rectangle || tool == Tool::Ellipse) && path.contains(point))
        return true;
    QPainterPathStroker stroke;
    stroke.setWidth((tool == Tool::Highlighter ? qMax(12., width * 4) : width) + 2 * tolerance);
    stroke.setCapStyle(Qt::RoundCap);
    stroke.setJoinStyle(Qt::RoundJoin);
    return stroke.createStroke(path).contains(point);
}
Document::Document(QImage i, QObject *p) : QObject(p) {
    reset(std::move(i));
}
void Document::reset(QImage image) {
    source = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    source.setDevicePixelRatio(1);
    current = {};
    current.crop = source.rect();
    past.clear();
    future.clear();
    emit changed();
}
void Document::change(std::function<void(DocumentState &)> edit) {
    past.append(current);
    if (past.size() > 100)
        past.removeFirst();
    edit(current);
    future.clear();
    emit changed();
}
void Document::undo() {
    if (past.isEmpty())
        return;
    future.append(current);
    current = past.takeLast();
    emit changed();
}
void Document::redo() {
    if (future.isEmpty())
        return;
    past.append(current);
    current = future.takeLast();
    emit changed();
}
void Document::paintAnnotation(QPainter &p, const QImage &image, const Annotation &a) {
    if (a.points.isEmpty())
        return;
    auto first = a.points.first(), last = a.points.last();
    QRectF rect(first, last);
    rect = rect.normalized();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setOpacity(a.opacity);
    p.setPen(QPen(a.color, a.width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    switch (a.tool) {
    case Tool::Rectangle:
        p.drawRect(rect);
        break;
    case Tool::Ellipse:
        p.drawEllipse(rect);
        break;
    case Tool::Line:
    case Tool::Arrow: {
        p.drawLine(first, last);
        if (a.tool == Tool::Arrow) {
            p.setBrush(a.color);
            p.drawPolygon(arrowHead(a));
        }
        break;
    }
    case Tool::Pen:
    case Tool::Highlighter:
        if (a.tool == Tool::Highlighter) {
            p.setOpacity(a.opacity * .35);
            p.setPen(QPen(a.color, qMax(12., a.width * 4), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        }
        p.drawPolyline(a.points);
        break;
    case Tool::Text: {
        p.setFont(textFont(a.font));
        p.drawText(textArea(first, image.size()), Qt::TextWordWrap, a.text);
        break;
    }
    case Tool::Number: {
        p.setBrush(a.color);
        const auto radius = numberRadius(a.width);
        p.drawEllipse(first, radius, radius);
        p.setPen(qGray(a.color.rgb()) > 160 ? Qt::black : Qt::white);
        QFont font;
        font.setPixelSize(qRound(18 * radius / 14));
        font.setBold(true);
        p.setFont(font);
        p.drawText(QRectF(first - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)), Qt::AlignCenter, a.text);
        break;
    }
    case Tool::Mosaic:
    case Tool::Blur: {
        auto r = rect.toAlignedRect().intersected(image.rect());
        p.drawImage(r, redactPixels(image, r, qRound(qMax(6., a.width * 3)), a.tool == Tool::Blur));
        break;
    }
    default:
        break;
    }
    p.restore();
}
QTransform Document::imageTransform() const {
    auto crop = current.crop.intersected(source.rect());
    QTransform rotation;
    rotation.rotate(current.rotation);
    QTransform r = QImage::trueMatrix(rotation, crop.width(), crop.height());
    auto rotated = rotation.mapRect(QRectF(0, 0, crop.width(), crop.height())).size().toSize();
    QTransform flip;
    if (current.flipH) {
        flip.translate(rotated.width(), 0);
        flip.scale(-1, 1);
    }
    if (current.flipV) {
        flip.translate(0, rotated.height());
        flip.scale(1, -1);
    }
    return QTransform::fromTranslate(-crop.x(), -crop.y()) * r * flip;
}
/**
 * @brief 从同一份排版提取当前画面中可选择的文字。
 * @param state 当前编辑状态，文字框使用原图像素坐标。
 * @param layouts 正在绘制的译文排版，顺序与 translations 相同。
 * @param crop 实际输出的裁剪范围。
 * @return 可选择的原文与译文行，排除被遮盖或裁掉的文字。
 */
static QVector<OcrLine> renderedText(const DocumentState &state,
                                     const QVector<TextFit> &layouts, QRect crop) {
    QRegion translated, redacted;
    QHash<QString, int> order;
    for (const auto &line : state.ocr)
        order.insert(line.id, line.order);
    for (const auto &annotation : state.annotations)
        if (annotation.tool == Tool::Mosaic || annotation.tool == Tool::Blur)
            redacted += annotation.bounds().toAlignedRect();

    QVector<OcrLine> lines;
    for (qsizetype i = 0; i < layouts.size(); ++i) {
        const auto &fit = layouts[i];
        if (fit.overflow || fit.lines.isEmpty())
            continue;
        const auto &unit = state.translations[i];
        translated += fit.box.toAlignedRect();
        const QFontMetricsF metrics(fit.font);
        // 使用实际绘制的基线定位每一行，换行后的译文也可单独选中。
        for (const auto &row : fit.lines) {
            OcrLine line;
            line.id = unit.id;
            line.text = row.text;
            line.box = metrics.tightBoundingRect(row.text).translated(row.baseline);
            line.box = line.box.intersected(fit.box);
            line.order = order.value(unit.id, int(state.ocr.size() + i));
            lines << line;
        }
    }
    for (const auto &line : state.ocr)
        if (!translated.intersects(line.box.toAlignedRect()))
            lines << line;

    // 裁掉或打码的文字不能通过复制从截图中恢复。
    lines.removeIf([&](const OcrLine &line) {
        const auto box = line.box.toAlignedRect();
        return box.isEmpty() || !crop.contains(box) || redacted.intersects(box);
    });
    return lines;
}
/**
 * @brief 合成译文和标注，再应用文档的裁剪及几何变换。
 * @param omitAnnotation 预览中临时隐藏的标注索引，负数表示全部显示。
 * @param[out] visibleText 可选，接收可见文字及其变换前的像素坐标。
 * @return 合成图像，原始截图为空时返回空图像。
 */
QImage Document::render(int omitAnnotation, QVector<OcrLine> *visibleText) const {
    if (visibleText)
        visibleText->clear();
    if (source.isNull())
        return {};
    QImage out = source;
    QVector<TextFit> layouts;
    const bool showTranslation = current.translationMode != 0 &&
                                 !current.translations.isEmpty();
    if (!current.annotations.isEmpty() || showTranslation) {
        QPainter p(&out);
        if (showTranslation) {
            layouts = layoutTranslations(source, current.translations, current.ocr);
            drawTranslations(p, source, layouts, current.panel);
        }
        for (int i = 0; i < current.annotations.size(); ++i)
            if (i != omitAnnotation)
                paintAnnotation(p, source, current.annotations[i]);
    }
    const auto crop = current.crop.intersected(source.rect());
    if (visibleText)
        *visibleText = renderedText(current, layouts, crop);
    if (current.crop != source.rect())
        out = out.copy(crop);
    if (current.rotation % 360)
        out = out.transformed(QTransform().rotate(current.rotation));
    if (current.flipH || current.flipV)
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        out = out.flipped((current.flipH ? Qt::Horizontal : Qt::Orientations()) |
                          (current.flipV ? Qt::Vertical : Qt::Orientations()));
#else
        out = out.mirrored(current.flipH, current.flipV);
#endif
    return out;
}
/**
 * @brief 按和预览相同的边界校验译文，并原子写出合成图片。
 * @param path 输出路径，由后缀选择 PNG 或 JPEG。
 * @param[out] error 译文放不下或写入失败时的说明。
 * @param bg JPEG 透明区域的填充色。
 * @param quality JPEG 编码质量，限制在 1 到 100。
 * @return 成功写出时为 true，失败时不会生成不完整图片。
 */
bool Document::exportImage(QString path, QString &error, QColor bg, int quality) const {
    QElapsedTimer timer;
    timer.start();
    if (current.translationMode != 0) {
        const auto layouts = layoutTranslations(source, current.translations,
                                                current.ocr);
        for (const auto &fit : layouts) {
            if (fit.overflow) {
                error = "部分译文无法完整放入图像。请关闭原地翻译后导出，"
                        "或保存可编辑副本保留完整文本。";
                return false;
            }
        }
    }
    auto image = render();
    if (image.isNull()) {
        error = "没有可导出的图像";
        return false;
    }
    auto suffix = QFileInfo(path).suffix().toLower();
    QByteArray format = (suffix == "jpg" || suffix == "jpeg") ? "JPEG" : "PNG";
    if (format == "JPEG") {
        QImage flat(image.size(), QImage::Format_RGB32);
        flat.fill(bg);
        QPainter p(&flat);
        p.drawImage(0, 0, image);
        p.end();
        image = flat;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
        return false;
    }
    QImageWriter writer(&file, format);
    if (format == "JPEG")
        writer.setQuality(qBound(1, quality, 100));
    else
        // Qt PNG 使用 0..100 的压缩比例，70 对应 zlib 级别 6。
        writer.setCompression(70);
    if (!writer.write(image)) {
        error = writer.errorString();
        return false;
    }
    if (!file.commit()) {
        error = file.errorString();
        return false;
    }
    qInfo("image_export_ms=%lld", timer.elapsed());
    return true;
}
bool Document::saveProject(QString path, QString &error) const {
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!source.save(&buffer, "PNG")) {
        error = "原图编码失败";
        return false;
    }
    QJsonArray annotations, ocr, units;
    for (auto a : current.annotations) {
        QJsonArray points;
        for (auto p : a.points)
            points.append(QJsonArray{p.x(), p.y()});
        annotations.append(QJsonObject{{"tool", int(a.tool)},
                                       {"points", points},
                                       {"color", a.color.name(QColor::HexArgb)},
                                       {"width", a.width},
                                       {"opacity", a.opacity},
                                       {"text", a.text},
                                       {"font", a.font.toString()}});
    }
    for (auto l : current.ocr)
        ocr.append(ocrJson(l));
    for (auto u : current.translations)
        units.append(unitJson(u));
    QJsonObject obj{{"format", "SnapLing"},
                    {"version", 1},
                    {"sourcePng", QString::fromLatin1(png.toBase64())},
                    {"annotations", annotations},
                    {"ocr", ocr},
                    {"translations", units},
                    {"crop", rectJson(current.crop)},
                    {"rotation", current.rotation},
                    {"flipH", current.flipH},
                    {"flipV", current.flipV},
                    {"translationMode", current.translationMode},
                    {"panel", current.panel}};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
        return false;
    }
    auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
bool Document::loadProject(QString path, QString &error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return false;
    }
    if (file.size() > 384 * 1024 * 1024) {
        error = "工程超过 384 MiB 安全限制";
        return false;
    }
    QJsonParseError parse;
    auto json = QJsonDocument::fromJson(file.readAll(), &parse);
    auto obj = json.object();
    if (parse.error != QJsonParseError::NoError || obj["format"] != "SnapLing" ||
        obj["version"].toInt() != 1) {
        error = "工程已损坏或版本不受支持";
        return false;
    }
    auto bytes = QByteArray::fromBase64(obj["sourcePng"].toString().toLatin1());
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "PNG");
    auto size = reader.size();
    if (!size.isValid() || qint64(size.width()) * size.height() > 100000000) {
        error = "工程图像尺寸无效或过大";
        return false;
    }
    auto image = reader.read();
    if (image.isNull()) {
        error = "工程原图损坏";
        return false;
    }
    DocumentState s;
    s.crop = jsonRect(obj["crop"].toObject()).toAlignedRect().intersected(image.rect());
    if (s.crop.isEmpty())
        s.crop = image.rect();
    s.rotation = obj["rotation"].toInt();
    if (s.rotation % 90 != 0) {
        error = "无效旋转角度";
        return false;
    }
    s.flipH = obj["flipH"].toBool();
    s.flipV = obj["flipV"].toBool();
    s.translationMode = qBound(0, obj["translationMode"].toInt(), 2);
    s.panel = obj["panel"].toBool();
    for (auto v : obj["annotations"].toArray()) {
        auto o = v.toObject();
        int tool = o["tool"].toInt();
        if (tool < 0 || tool > int(Tool::Picker)) {
            error = "无效标注类型";
            return false;
        }
        Annotation a;
        a.tool = Tool(tool);
        a.color = QColor(o["color"].toString());
        a.width = qBound(1., o["width"].toDouble(3), 100.);
        a.opacity = qBound(0., o["opacity"].toDouble(1), 1.);
        a.text = o["text"].toString();
        a.font.fromString(o["font"].toString());
        for (auto v : o["points"].toArray()) {
            auto xy = v.toArray();
            if (xy.size() != 2) {
                error = "标注坐标损坏";
                return false;
            }
            double x = xy[0].toDouble(), y = xy[1].toDouble();
            if (!std::isfinite(x) || !std::isfinite(y) || qAbs(x) > 100000 || qAbs(y) > 100000) {
                error = "标注坐标超出范围";
                return false;
            }
            a.points << QPointF(x, y);
        }
        s.annotations << a;
    }
    for (auto v : obj["ocr"].toArray())
        s.ocr << jsonOcr(v.toObject());
    for (auto v : obj["translations"].toArray())
        s.translations << jsonUnit(v.toObject());
    source = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    current = s;
    past.clear();
    future.clear();
    emit changed();
    return true;
}
} // namespace SnapLing
