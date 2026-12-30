#include "Canvas.h"
#include <QApplication>
#include <QClipboard>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QWheelEvent>
#include <QTextEdit>
#include <QtMath>
#include <algorithm>
namespace SnapLing {
namespace {
// 矩形类标注提供四个角点，直线和箭头沿原方向提供两个端点。
QPolygonF handles(const Annotation &a) {
    if (a.points.size() < 2)
        return {};
    if (a.tool == Tool::Line || a.tool == Tool::Arrow)
        return {a.points.first(), a.points.last()};
    if (a.tool == Tool::Rectangle || a.tool == Tool::Ellipse || a.tool == Tool::Mosaic || a.tool == Tool::Blur) {
        const auto r = a.points.boundingRect();
        return {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    }
    return {};
}
/**
 * @brief 区分单击创建的工具和拖动绘制的工具。
 * @param tool 当前画布工具。
 * @return 文字和序号工具返回 true，其余工具返回 false。
 */
bool placesAnnotationOnClick(Tool tool) {
    return tool == Tool::Text || tool == Tool::Number;
}
}
Canvas::Canvas(Document *d, QWidget *p) : QWidget(p), document(d) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(320, 240);
    for (Tool tool : {Tool::Select, Tool::Rectangle, Tool::Ellipse, Tool::Line, Tool::Arrow, Tool::Pen,
                      Tool::Highlighter, Tool::Text, Tool::Number, Tool::Mosaic, Tool::Blur, Tool::Crop,
                      Tool::Ocr, Tool::Picker}) {
        auto &style = defaults[tool];
        style.tool = tool;
        style.font.setPixelSize(24);
    }
    connect(d, &Document::changed, this, &Canvas::rebuild);
    rebuild();
}
Canvas::~Canvas() {
    if (textEditor)
        textEditor->removeEventFilter(this);
}
void Canvas::setOverlayMode(bool enabled) {
    overlayMode = enabled;
    setMinimumSize(enabled ? QSize(1, 1) : QSize(320, 240));
    update();
}
/**
 * @brief 刷新已提交画面和画布上的文字数据。
 * @details 例如松开鼠标画完箭头后，先合成带箭头的图，再把这张图交给
 * 即时编辑的自动复制逻辑。拖动中的预览不会经过这里。
 */
void Canvas::rebuild() {
    cached = document->render();
    if (textEditor && textIndex >= 0)
        textEditBackground = document->render(textIndex);
    if (editingObject)
        dragging = editingObject = false;
    previewingObject = false;
    textLayout.setLines(document->state().ocr);
    if (selected >= document->state().annotations.size())
        selected = -1;
    emit styleChanged();
    emit zoomChanged(zoomPercent());
    updateGeometry();
    update();
    emit imageCommitted(cached);
}
QSize Canvas::sizeHint() const {
    return cached.isNull() ? QSize(900, 550)
                           : cached.size()
                                 .scaled(QSize(1100, 700), Qt::KeepAspectRatio)
                                 .expandedTo(QSize(400, 300));
}
QTransform Canvas::sourceToWidget() const {
    if (cached.isNull())
        return {};
    const int margin = overlayMode ? 0 : 32;
    qreal scale = qMin(qreal(width() - margin) / cached.width(), qreal(height() - margin) / cached.height()) * zoom;
    QTransform t;
    t.translate((width() - cached.width() * scale) / 2, (height() - cached.height() * scale) / 2);
    t.scale(scale, scale);
    return document->imageTransform() * t;
}
QPointF Canvas::sourcePoint(QPointF p) const {
    return sourceToWidget().inverted().map(p);
}
void Canvas::setTool(Tool t) {
    finishTextEdit(true);
    activeTool = t;
    selected = -1;
    if (previewingObject)
        cached = document->render();
    editingObject = previewingObject = dragging = false;
    selecting = false;
    emit styleChanged();
    if (t != Tool::Ocr) {
        textStart = {};
        textEnd = {};
    }
    setCursor(t == Tool::Ocr ? Qt::IBeamCursor : t == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
    update();
    emit toolChanged(t);
}
const Annotation &Canvas::currentStyle() const {
    if (selected >= 0 && selected < document->state().annotations.size())
        return document->state().annotations[selected];
    return defaults.constFind(activeTool).value();
}
void Canvas::selectAnnotation(int index) {
    selected = index;
    emit styleChanged();
    update();
}
void Canvas::changeStyle(std::function<void(Annotation &)> edit) {
    if (selected >= 0 && selected < document->state().annotations.size())
        document->change([&](auto &state) { edit(state.annotations[selected]); });
    else {
        edit(defaults[activeTool]);
        emit styleChanged();
    }
}
void Canvas::setColor(QColor c) {
    changeStyle([c](auto &a) { a.color = c; });
}
void Canvas::setWidth(qreal w) {
    changeStyle([w](auto &a) { a.width = w; });
}
void Canvas::setFont(QFont f) {
    changeStyle([f](auto &a) { a.font = f; });
}
void Canvas::setOpacity(qreal o) {
    changeStyle([o](auto &a) { a.opacity = o; });
}
qreal Canvas::viewScale() const {
    const auto t = sourceToWidget();
    return qMax(.001, QLineF(t.map(QPointF()), t.map(QPointF(1, 0))).length());
}
int Canvas::zoomPercent() const {
    return qMax(1, qRound(100 * viewScale() * devicePixelRatioF()));
}
bool Canvas::event(QEvent *e) {
    const auto handled = QWidget::event(e);
    if (e->type() == QEvent::ScreenChangeInternal)
        emit zoomChanged(zoomPercent());
    return handled;
}
/**
 * @brief 更新画布缩放显示，并让正在输入的文字框跟随新尺寸。
 * @param e Qt 提供的尺寸变化事件。
 * @details 例如缩小编辑器后，按当前空间重新计算输入框的可见宽高。
 */
void Canvas::resizeEvent(QResizeEvent *e) {
    QWidget::resizeEvent(e);
    fitTextEditor();
    emit zoomChanged(zoomPercent());
}
/**
 * @brief 查找指定位置可选择或拖动的标注。
 * @param point 原图像素坐标，调用方负责映射画布坐标。
 * @param pickUnselected 即时绘图时是否也命中未选中的标注。
 * @return 命中的标注索引，未命中时返回 -1。
 */
int Canvas::annotationAt(QPointF point, bool pickUnselected) const {
    const auto &annotations = document->state().annotations;
    const auto tolerance = 4 / viewScale();
    const auto imageSize = document->original().size();
    const bool quickDrawing = overlayMode && activeTool != Tool::Select;
    // 拖画工具只拖动已选标注，允许在未选中的标注上起笔。
    if (quickDrawing && !pickUnselected) {
        if (selected >= 0 && selected < annotations.size() &&
            annotations[selected].hit(point, imageSize, tolerance, true))
            return selected;
        return -1;
    }
    // 文字和序号只直接命中同类标注，便于在形状内添加标签。
    const bool sameToolOnly = quickDrawing && placesAnnotationOnClick(activeTool);
    for (int i = annotations.size() - 1; i >= 0; --i) {
        const auto &a = annotations[i];
        if (sameToolOnly && a.tool != activeTool)
            continue;
        const bool interior = overlayMode || activeTool == Tool::Select ||
                              activeTool == a.tool;
        if (a.hit(point, imageSize, tolerance, interior))
            return i;
    }
    return -1;
}
int Canvas::handleAt(QPointF point) const {
    if (selected < 0 || selected >= document->state().annotations.size())
        return -1;
    const auto corners = handles(document->state().annotations[selected]);
    const auto tolerance = 7 / viewScale();
    for (int i = 0; i < corners.size(); ++i)
        if (QLineF(corners[i], point).length() <= tolerance)
            return i;
    return -1;
}
void Canvas::updateObjectDrag(QPointF point) {
    if (selected < 0 || selected >= document->state().annotations.size())
        return;
    const auto &original = document->state().annotations[selected];
    pending = original;
    const auto offset = point - anchor;
    if (!previewingObject && QLineF(point, anchor).length() * viewScale() < QApplication::startDragDistance())
        return;
    if (!previewingObject) {
        cached = document->render(selected);
        previewingObject = true;
    }
    if (handle < 0)
        pending.points.translate(offset);
    else if (original.tool == Tool::Line || original.tool == Tool::Arrow)
        pending.points[handle == 0 ? 0 : pending.points.size() - 1] += offset;
    else {
        const auto corners = handles(original);
        pending.points = {corners[(handle + 2) % 4], corners[handle] + offset};
    }
}
QVector<OcrLine> Canvas::selectedLines() const {
    QVector<OcrLine> out;
    auto a = textStart, b = textEnd;
    if (!a.valid() || !b.valid())
        return out;
    if (a > b)
        std::swap(a, b);
    for (int i = a.line; i <= b.line && i < textLayout.lines().size(); ++i) {
        auto line = textLayout.lines()[i];
        auto chars = textLayout.characters(i);
        auto boxes = textLayout.characterBoxes(i);
        int start = i == a.line ? a.index : 0, end = i == b.line ? b.index : int(chars.size()) - 1;
        line.text.clear();
        QRectF box;
        for (int j = qMax(0, start); j <= end && j < chars.size(); ++j) {
            line.text += chars[j];
            box = box.united(boxes[j]);
        }
        if (!line.text.isEmpty()) {
            line.box = box;
            line.polygon = QPolygonF(box);
            out << line;
        }
    }
    return out;
}
void Canvas::selectAllText() {
    if (textLayout.lines().isEmpty())
        return;
    setTool(Tool::Ocr);
    textStart = {0, 0};
    int last = textLayout.lines().size() - 1;
    textEnd = {last, int(textLayout.characters(last).size()) - 1};
    update();
}
/**
 * @brief 画已提交的底图，再画选择框、拖动和绘图预览。
 * @details 例如重新编辑「备注」时，用暂时去掉旧文字的底图，
 * 让透明输入框里的新内容清楚可见。
 */
void Canvas::paintEvent(QPaintEvent *) {
    QPainter p(this);
    if (!overlayMode)
        p.fillRect(rect(), palette().color(QPalette::Window));
    if (cached.isNull())
        return;
    auto t = sourceToWidget();
    auto view = document->imageTransform().inverted() * t;
    p.setTransform(view);
    p.drawImage(0, 0, textEditBackground.isNull() ? cached : textEditBackground);
    p.setTransform(t);
    if (activeTool == Tool::Ocr) {
        p.setPen(QPen(QColor(80, 165, 245, 100), 1));
        p.setBrush(Qt::NoBrush);
        for (auto l : textLayout.lines())
            p.drawRect(l.box);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(50, 145, 255, 95));
        for (auto r : textLayout.selectionRects(textStart, textEnd))
            p.drawRect(r);
    }
    if (selected >= 0 && selected < document->state().annotations.size() &&
        (!textEditor || selected != textIndex)) {
        const auto &a = previewingObject ? pending : document->state().annotations[selected];
        if (previewingObject)
            Document::paintAnnotation(p, document->original(), a);
        p.setPen(QPen(QColor("#3685cc"), 0, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(a.bounds(document->original().size()));
        p.setBrush(Qt::white);
        p.setPen(QPen(QColor("#3685cc"), 0));
        const auto radius = 3.5 / viewScale();
        for (const auto &corner : handles(a))
            p.drawRect(QRectF(corner - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)));
    }
    if (dragging && !editingObject && activeTool != Tool::Select && activeTool != Tool::Ocr) {
        if (activeTool == Tool::Crop) {
            p.setPen(QPen(Qt::cyan, 1, Qt::DashLine));
            p.drawRect(pending.points.boundingRect());
        } else
            Document::paintAnnotation(p, document->original(), pending);
    }
}
/**
 * @brief 根据当前工具开始绘制、调整标注或选择文字。
 * @param e Qt 传入的鼠标按下事件，位置相对于画布。
 * @details 先命中手柄，再判断标注本体。点出文框时先完成当前文字输入。
 */
void Canvas::mousePressEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton)
        return;
    const bool finishingQuickText =
        overlayMode && activeTool == Tool::Text && textEditor;
    if (finishingQuickText)
        finishTextEdit(true);
    setFocus();
    anchor = sourcePoint(e->position());
    if (!document->state().crop.contains(anchor.toPoint())) {
        selectAnnotation(-1);
        return;
    }
    if (activeTool == Tool::Picker) {
        auto color = document->original().pixelColor(anchor.toPoint());
        QApplication::clipboard()->setText(color.name().toUpper());
        emit status(QString("已复制 %1 · RGB(%2, %3, %4)")
                        .arg(color.name().toUpper())
                        .arg(color.red())
                        .arg(color.green())
                        .arg(color.blue()));
        return;
    }
    if (activeTool == Tool::Ocr) {
        textStart = textLayout.hit(anchor);
        textEnd = textStart;
        selecting = textStart.valid();
        update();
        return;
    }
    const bool alt = e->modifiers().testFlag(Qt::AltModifier);
    const bool clickPlacement = placesAnnotationOnClick(activeTool);
    const bool pick = activeTool == Tool::Select || (activeTool != Tool::Crop && !alt);
    handle = pick ? handleAt(anchor) : -1;
    const auto hit = handle >= 0 ? selected
                                 : (pick ? annotationAt(anchor, clickPlacement) : -1);
    // 单击空白可结束一次调整，避免同时放置新的文字或序号。
    const bool dismissSelection =
        overlayMode && clickPlacement && selected >= 0 && !alt;
    selectAnnotation(hit);
    if (hit >= 0) {
        editingObject = dragging = true;
        pending = document->state().annotations[hit];
        return;
    }
    if (activeTool == Tool::Select || finishingQuickText || dismissSelection)
        return;
    pending = currentStyle();
    pending.points = {anchor};
    if (activeTool == Tool::Text) {
        beginTextEdit(pending);
        return;
    }
    if (activeTool == Tool::Number) {
        pending.text = QString::number(std::count_if(document->state().annotations.begin(),
                                                     document->state().annotations.end(),
                                                     [](auto a) { return a.tool == Tool::Number; }) +
                                       1);
        auto a = pending;
        document->change([a](auto &s) { s.annotations << a; });
        return;
    }
    pending.points << anchor;
    dragging = true;
    update();
}
/**
 * @brief 更新绘制、拖动或文字选择的预览，并提示可拖动的标注。
 * @param e Qt 传入的鼠标移动事件，位置相对于画布。
 */
void Canvas::mouseMoveEvent(QMouseEvent *e) {
    auto point = sourcePoint(e->position());
    if (selecting) {
        textEnd = textLayout.hit(point, true);
        update();
        return;
    }
    if (!dragging) {
        if (activeTool == Tool::Ocr)
            setCursor(textLayout.hit(point).valid() ? Qt::IBeamCursor : Qt::ArrowCursor);
        else if (activeTool != Tool::Crop && activeTool != Tool::Picker) {
            const bool clickPlacement = placesAnnotationOnClick(activeTool);
            if (handleAt(point) >= 0)
                setCursor(Qt::CrossCursor);
            else if (!(e->modifiers() & Qt::AltModifier) &&
                     annotationAt(point, clickPlacement) >= 0)
                setCursor(Qt::SizeAllCursor);
            else
                setCursor(activeTool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
        }
        return;
    }
    if (editingObject)
        updateObjectDrag(point);
    else if (activeTool == Tool::Pen || activeTool == Tool::Highlighter)
        pending.points << point;
    else
        pending.points.last() = point;
    update();
}
/**
 * @brief 在左键释放时提交绘制或调整，或选中单击位置的标注。
 * @param e Qt 传入的鼠标释放事件，位置相对于画布。
 * @details 即时编辑按系统拖动距离区分单击和绘制。
 */
void Canvas::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton)
        return;
    selecting = false;
    if (!dragging)
        return;
    dragging = false;
    if (editingObject) {
        updateObjectDrag(sourcePoint(e->position()));
        editingObject = false;
        if (previewingObject && selected >= 0) {
            const auto points = pending.points;
            document->change([&](auto &s) { s.annotations[selected].points = points; });
        }
    } else if (activeTool == Tool::Crop) {
        pending.points.last() = sourcePoint(e->position());
        auto crop = pending.points.boundingRect().toAlignedRect().intersected(document->original().rect());
        if (crop.width() > 1 && crop.height() > 1)
            document->change([crop](auto &s) { s.crop = crop; });
    } else if (pending.points.size() > 1) {
        const auto end = sourcePoint(e->position());
        if (activeTool == Tool::Pen || activeTool == Tool::Highlighter)
            pending.points << end;
        else
            pending.points.last() = end;
        if (overlayMode && !e->modifiers().testFlag(Qt::AltModifier)) {
            // 自由笔迹可能回到起点，必须检查中途取样才能区分单击。
            const auto threshold = QApplication::startDragDistance() / viewScale();
            const bool moved = std::ranges::any_of(
                pending.points, [this, threshold](QPointF point) {
                    return QLineF(anchor, point).length() >= threshold;
                });
            if (!moved) {
                selectAnnotation(annotationAt(anchor, true));
                return;
            }
        }
        if (pending.points.boundingRect().size() != QSizeF(0, 0)) {
            auto a = pending;
            document->change([a](auto &s) { s.annotations << a; });
        }
    }
    update();
}
void Canvas::mouseDoubleClickEvent(QMouseEvent *e) {
    auto pos = sourcePoint(e->position());
    if (activeTool == Tool::Ocr) {
        auto hit = textLayout.hit(pos);
        if (!hit.valid())
            return;
        auto chars = textLayout.characters(hit.line);
        bool whole = e->modifiers() & Qt::ControlModifier;
        int a = hit.index, b = hit.index;
        auto word = [](QString c) { return !c.isEmpty() && (c[0].isLetterOrNumber() || c == "_"); };
        if (whole) {
            a = 0;
            b = chars.size() - 1;
        } else if (word(chars[a])) {
            while (a > 0 && word(chars[a - 1]))
                --a;
            while (b + 1 < chars.size() && word(chars[b + 1]))
                ++b;
        }
        textStart = {hit.line, a};
        textEnd = {hit.line, b};
        update();
    } else if (selected >= 0 && document->state().annotations[selected].tool == Tool::Text) {
        editingObject = dragging = false;
        beginTextEdit(document->state().annotations[selected], selected);
    }
}
void Canvas::keyPressEvent(QKeyEvent *e) {
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        emit confirmRequested();
        return;
    }
    if (e->matches(QKeySequence::Undo)) {
        document->undo();
        return;
    }
    if (e->matches(QKeySequence::Redo) ||
        (e->key() == Qt::Key_Z && e->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier))) {
        document->redo();
        return;
    }
    if (e->matches(QKeySequence::Copy)) {
        emit copyRequested();
        return;
    }
    if (e->matches(QKeySequence::SelectAll)) {
        selectAllText();
        return;
    }
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && selected >= 0) {
        int index = selected;
        selected = -1;
        document->change([index](auto &s) { s.annotations.removeAt(index); });
        return;
    }
    QWidget::keyPressEvent(e);
}
void Canvas::wheelEvent(QWheelEvent *e) {
    if (overlayMode) {
        e->ignore();
        return;
    }
    if (e->angleDelta().y() == 0)
        return;
    zoom = qBound(.2, zoom * (e->angleDelta().y() > 0 ? 1.15 : 1 / 1.15), 5.);
    emit zoomChanged(zoomPercent());
    update();
}
/**
 * @brief 在落笔位置打开透明文字框。
 * @param annotation 本次输入的文字和样式，至少包含一个落笔点。
 * @param index 已有标注的索引，负数表示新建。
 * @details 例如点击空白写备注时，用当前字号显示一行「输入文字」。
 * 若是改旧备注，先用去掉旧文字的底图，再把原内容交给输入框。
 */
void Canvas::beginTextEdit(Annotation annotation, int index) {
    finishTextEdit(true);
    textDraft = std::move(annotation);
    textIndex = index;
    auto *editor = new QTextEdit(this);
    textEditor = editor;
    editor->setObjectName("annotationTextInput");
    editor->setAcceptRichText(false);
    editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor->setStyleSheet("QTextEdit#annotationTextInput{background:transparent;"
                          "border:1px dashed #3685cc}");
    editor->viewport()->setStyleSheet("background:transparent");
    auto palette = editor->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, textDraft.color);
    palette.setColor(QPalette::PlaceholderText, QColor("#808080"));
    editor->setPalette(palette);
    editor->viewport()->setAutoFillBackground(false);
    editor->document()->setDocumentMargin(3);
    auto font = textDraft.font;
    const auto transform = sourceToWidget();
    const auto scale = QLineF(transform.map(QPointF()), transform.map(QPointF(1, 0))).length();
    if (font.pixelSize() > 0)
        font.setPixelSize(qMax(1, qRound(font.pixelSize() * scale)));
    else
        font.setPointSizeF(qMax(1., font.pointSizeF() * scale));
    editor->setFont(font);
    editor->setPlainText(textDraft.text);
    editor->setPlaceholderText("输入文字");
    editor->setToolTip("Enter 换行，Ctrl+Enter 完成，Esc 取消");
    if (index >= 0)
        textEditBackground = document->render(index);
    connect(editor, &QTextEdit::textChanged, this, &Canvas::fitTextEditor);
    editor->ensurePolished();
    fitTextEditor();
    editor->installEventFilter(this);
    editor->show();
    editor->setFocus();
    editor->selectAll();
    update();
}

/**
 * @brief 根据提示、文字和画布边界调整输入框。
 * @details 例如空框只留四个提示字的宽度和一行高度。按 Enter 后，
 * 先算最长行能占多宽，再按该宽度排版，让换行只增加所需的高度。
 */
void Canvas::fitTextEditor() {
    if (!textEditor || width() <= 0 || height() <= 0)
        return;
    auto *document = textEditor->document();
    const QFontMetricsF metrics(textEditor->font());
    const auto frame = 2 * textEditor->frameWidth();
    const auto margin = 2 * document->documentMargin();
    const auto point = sourceToWidget().map(textDraft.points.first()).toPoint();
    const auto hint = metrics.horizontalAdvance(textEditor->placeholderText());
    const auto minWidth = qCeil(hint + margin) + frame + 1;
    qreal longest = hint;
    for (auto block = document->begin(); block.isValid(); block = block.next())
        longest = qMax(longest, metrics.horizontalAdvance(block.text()));

    // 靠近右边缘时至少给提示留一行，长内容在剩余宽度内换行。
    const int available = qMin(width(), qMax(minWidth, width() - point.x()));
    const int editorWidth = qMin(available, qCeil(longest + margin) + frame + 1);
    document->setTextWidth(qMax(1, editorWidth - frame));
    const int editorHeight = qMin(height(), qCeil(document->size().height()) + frame);
    textEditor->setGeometry(qBound(0, point.x(), width() - editorWidth),
                            qBound(0, point.y(), height() - editorHeight),
                            editorWidth, editorHeight);
}

/**
 * @brief 关闭输入框并按需提交一次标注修改。
 * @param commit 为真时保存输入，为假时丢弃输入。
 * @details 例如按 Esc 后，先移除输入框，再恢复原先的文字底图。
 * 保存时才写文档，触发重绘、撤销记录和自动复制。
 */
void Canvas::finishTextEdit(bool commit) {
    if (!textEditor)
        return;
    auto *editor = textEditor.data();
    textEditor = nullptr;
    textEditBackground = {};
    editor->removeEventFilter(this);
    textDraft.text = editor->toPlainText();
    editor->hide();
    editor->deleteLater();
    update();
    if (!commit)
        return;
    const int index = textIndex;
    const auto &annotations = document->state().annotations;
    if (index >= 0 && index < annotations.size()) {
        if (annotations[index].text == textDraft.text)
            return;
        if (textDraft.text.isEmpty()) {
            selectAnnotation(-1);
            document->change([index](auto &state) { state.annotations.removeAt(index); });
        } else
            document->change([&](auto &state) { state.annotations[index].text = textDraft.text; });
    } else if (index < 0 && !textDraft.text.isEmpty()) {
        document->change([this](auto &state) { state.annotations << textDraft; });
    }
}
/**
 * @brief 管理内嵌文字编辑器的焦点和快捷键。
 * @param object Qt 传入的事件目标。
 * @param event Qt 传入的事件，按类型检查焦点原因或快捷键。
 * @return 事件已处理并应拦截时返回 true，否则交给常规事件处理。
 */
bool Canvas::eventFilter(QObject *object, QEvent *event) {
    if (object == textEditor) {
        if (event->type() == QEvent::ShortcutOverride) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->matches(QKeySequence::Copy) || key->matches(QKeySequence::Cut) ||
                key->matches(QKeySequence::Paste) || key->matches(QKeySequence::Undo) ||
                key->matches(QKeySequence::Redo) || key->matches(QKeySequence::SelectAll) ||
                key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Escape) {
                event->accept();
                return true;
            }
        }
        if (event->type() == QEvent::FocusOut) {
            const auto *focus = static_cast<QFocusEvent *>(event);
            // Qt 在派发按下事件前转移焦点，交给画布提交这次点击。
            if (overlayMode && focus->reason() == Qt::MouseFocusReason &&
                QApplication::focusWidget() == this &&
                QApplication::mouseButtons().testFlag(Qt::LeftButton))
                return false;
            finishTextEdit(true);
            return false;
        }
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape) {
                finishTextEdit(false);
                setFocus();
                return true;
            }
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
                (key->modifiers() & Qt::ControlModifier)) {
                finishTextEdit(true);
                setFocus();
                return true;
            }
        }
    }
    return QWidget::eventFilter(object, event);
}
} // namespace SnapLing
