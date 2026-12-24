#include "PinWindow.h"
#include "SelectionBorder.h"
#include "editor/Document.h"
#include "ocr/OcrEngine.h"
#ifndef Q_OS_WIN
#include "ocr/RapidOcr.h"
#else
#include "settings/Settings.h"
#endif
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QScreen>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>
#include <cmath>

namespace SnapLing {
namespace {
const auto pinTitle = QStringLiteral("SnapLing · 钉图");
const auto normalTitle = QStringLiteral("SnapLing · 钉图（普通窗口）");
}

/**
 * @brief 快照当前编辑画面和可见文字，浮窗独立于截图会话。
 * @param document 要钉住的文档，只在构造期间读取。
 * @param screen 初始尺寸参考的屏幕，可为空。
 * @param pinArea 截图选框的全局逻辑坐标，空框采用默认尺寸和位置。
 */
PinWindow::PinWindow(const Document &document, QScreen *screen, QRect pinArea)
    : textToImage(document.imageTransform()) {
    QVector<OcrLine> lines;
    image = document.render(-1, &lines);
    textLayout.setLines(std::move(lines));
    // 去掉系统边框，使图片左上角和窗口左上角使用同一坐标。
    setWindowFlags(Qt::Tool | Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(pinTitle);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAccessibleName("钉图");
    setAccessibleDescription("在文字上拖选，拖动空白移动，拖动边缘或滚轮等比缩放。");
    setCursor(Qt::OpenHandCursor);
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (screen)
        setScreen(screen);
    if (pinArea.isValid() && !image.isNull()) {
        const bool wayland = QGuiApplication::platformName().startsWith("wayland");
        const auto origin = pinArea.topLeft();
        if (wayland) {
            // Wayland 由现有 GNOME 扩展读取这个钉图自身的初始位置。
            setWindowTitle(QString("%1 [%2,%3]").arg(pinTitle).arg(origin.x())
                                                .arg(origin.y()));
        } else {
            move(origin);
        }
        setZoom(qMin(qreal(pinArea.width()) / image.width(),
                     qreal(pinArea.height()) / image.height()));
    } else if (screen && !image.isNull()) {
        const auto available = screen->availableGeometry().size() - QSize(32, 64);
        const qreal fit = qMin(qreal(available.width()) / image.width(),
                              qreal(available.height()) / image.height());
        setZoom(qMin(fit, 1 / screen->devicePixelRatio()));
    }
    // 截图没有可用文字时，只对浮窗里真正可见的图像做离线识别。
    if (textLayout.lines().isEmpty() && !image.isNull())
        QTimer::singleShot(0, this, &PinWindow::recognizeText);
}

/**
 * @brief 对已钉住的像素运行一次本地 OCR，补足未经识别的截图。
 */
void PinWindow::recognizeText() {
#ifdef Q_OS_WIN
    auto *engine = new TesseractOcr(this);
    Settings settings;
    const auto model = settings.value("ocr/path").toString();
    const auto languages = settings.value("ocr/languages", "chi_sim+eng").toString();
#else
    auto *engine = new RapidOcr(RapidOcr::Profile::Paddle, this);
    const auto model = RapidOcr::modelDirectory();
    const QString languages = "chinese_english";
#endif
    setToolTip("正在本地识别钉图文字…");
    connect(engine, &IOcrEngine::completed, this,
            [this, engine](auto lines, qint64, bool) {
                textToImage.reset();
                textLayout.setLines(std::move(lines));
                setToolTip({});
                engine->deleteLater();
            });
    connect(engine, &IOcrEngine::failed, this, [this, engine](const QString &error) {
        setToolTip(error);
        engine->deleteLater();
    });
    engine->recognize(image, model, languages, true);
}

/**
 * @brief 将钉图的实际像素位置映射到当前窗口。
 * @return 含统一缩放和像素取整后居中偏移的变换。
 */
QTransform PinWindow::imageToWidget() const {
    if (image.isNull())
        return {};
    const qreal scale = qMin(qreal(width()) / image.width(),
                             qreal(height()) / image.height());
    QTransform transform;
    transform.translate((width() - image.width() * scale) / 2,
                        (height() - image.height() * scale) / 2);
    transform.scale(scale, scale);
    return transform;
}

/**
 * @brief 在选字命中和选区高亮之间共享同一坐标变换。
 * @return 从文字记录坐标到窗口的变换，包含文档裁剪、旋转或翻转。
 */
QTransform PinWindow::textToWidget() const {
    return textToImage * imageToWidget();
}

/**
 * @brief 按一个比例调整窗口宽高，供滚轮和拖拽共用。
 * @param scale 目标逻辑像素与原图像素的比例。
 */
void PinWindow::setZoom(qreal scale) {
    if (image.isNull())
        return;
    const int side = qMax(image.width(), image.height());
    zoom = qBound(qMin(1., 48. / side), scale, qMin(8., 8192. / side));
    resize((QSizeF(image.size()) * zoom).toSize().expandedTo({1, 1}));
}

/**
 * @brief 检测鼠标所在的缩放边缘，角点可同时命中两条边。
 * @param point 浮窗内的逻辑坐标。
 * @return 命中的边缘，图片内部返回空标志。
 */
Qt::Edges PinWindow::resizeEdgesAt(QPointF point) const {
    constexpr int band = 6;
    Qt::Edges edges;
    if (point.x() < qMin(band, width() / 2))
        edges |= Qt::LeftEdge;
    else if (point.x() >= width() - band)
        edges |= Qt::RightEdge;
    if (point.y() < qMin(band, height() / 2))
        edges |= Qt::TopEdge;
    else if (point.y() >= height() - band)
        edges |= Qt::BottomEdge;
    return edges;
}

/**
 * @brief 用同一个比例响应边缘拖动，支持的窗口系统保持对边位置。
 * @param globalPosition 当前鼠标的全局坐标。
 */
void PinWindow::resizeFrom(QPointF globalPosition) {
    if (image.isNull())
        return;
    const QPointF delta = globalPosition - resizePress;
    const bool left = resizeEdges.testFlag(Qt::LeftEdge);
    const bool top = resizeEdges.testFlag(Qt::TopEdge);
    const bool horizontal = left || resizeEdges.testFlag(Qt::RightEdge);
    const bool vertical = top || resizeEdges.testFlag(Qt::BottomEdge);
    const qreal dx = horizontal ? delta.x() * (left ? -1 : 1) / image.width() : 0;
    const qreal dy = vertical ? delta.y() * (top ? -1 : 1) / image.height() : 0;
    // 角点取比例变化较大的方向，任一方向都不会拉伸图片。
    const qreal base = qMin(qreal(resizeStart.width()) / image.width(),
                            qreal(resizeStart.height()) / image.height());
    setZoom(base + (qAbs(dx) >= qAbs(dy) ? dx : dy));
    if (!QGuiApplication::platformName().startsWith("wayland")) {
        const QPoint offset(left ? resizeStart.width() - width() : 0,
                            top ? resizeStart.height() - height() : 0);
        move(resizeStart.topLeft() + offset);
    }
}

/**
 * @brief 绘制快照、文本高亮和用于区分浮窗的绿色边框。
 * @param event Qt 发出的重绘事件。
 * @details 边框仅绘制在窗口内侧，不改变钉图位置、缩放和图片像素。
 */
void PinWindow::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.fillRect(rect(), Qt::black);
    const QRectF bounds(QPointF(0, 0), image.size());
    painter.drawImage(imageToWidget().mapRect(bounds), image, bounds);
    painter.save();
    painter.setTransform(textToWidget());
    for (const auto &box : textLayout.selectionRects(selectionStart, selectionEnd))
        painter.fillRect(box, QColor(64, 158, 255, 90));
    painter.restore();

    const int inset = selectionBorderWidth;
    const auto inner = rect().adjusted(inset, inset, -inset, -inset);
    painter.setClipRegion(QRegion(rect()) - QRegion(inner), Qt::IntersectClip);
    painter.fillRect(rect(), QColor(selectionBorderColor));
}

/**
 * @brief 在边缘开始缩放，文字上开始选区，其余位置可移动浮窗。
 * @param event 包含鼠标按键、修饰键和坐标的事件。
 */
void PinWindow::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton)
        return;
    setFocus();
    if (event->button() == Qt::LeftButton &&
        !event->modifiers().testFlag(Qt::AltModifier)) {
        resizeEdges = resizeEdgesAt(event->position());
        if (resizeEdges) {
            resizeStart = frameGeometry();
            resizePress = event->globalPosition();
            return;
        }
    }
    const auto point = textToWidget().inverted().map(event->position());
    const auto hit = textLayout.hit(point);
    if (event->button() == Qt::LeftButton && hit.valid() &&
        !event->modifiers().testFlag(Qt::AltModifier)) {
        selectionStart = selectionEnd = hit;
        selecting = true;
        setCursor(Qt::IBeamCursor);
        update();
        return;
    }

    selectionStart = selectionEnd = {};
    update();
    // Wayland 要由合成器在鼠标按下时取得移动操作，窗口无法自行定位。
    if (QGuiApplication::platformName().startsWith("wayland")) {
        if (windowHandle())
            windowHandle()->startSystemMove();
    } else {
        moveButton = event->button();
        dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
    }
}

/**
 * @brief 更新缩放、选区或窗口位置，空闲时指示边缘可拖动。
 * @param event 包含当前鼠标坐标与按键状态的事件。
 */
void PinWindow::mouseMoveEvent(QMouseEvent *event) {
    if (resizeEdges) {
        resizeFrom(event->globalPosition());
        return;
    }
    if (moveButton != Qt::NoButton && event->buttons().testFlag(moveButton)) {
        move(event->globalPosition().toPoint() - dragOffset);
        return;
    }
    const auto point = textToWidget().inverted().map(event->position());
    if (selecting) {
        selectionEnd = textLayout.hit(point, true);
        update();
    } else {
        const auto edges = resizeEdgesAt(event->position());
        const bool h = bool(edges & (Qt::LeftEdge | Qt::RightEdge));
        const bool v = bool(edges & (Qt::TopEdge | Qt::BottomEdge));
        if (h && v) {
            const bool downward = edges.testFlag(Qt::LeftEdge) ==
                                  edges.testFlag(Qt::TopEdge);
            setCursor(downward ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
        } else if (h || v) {
            setCursor(h ? Qt::SizeHorCursor : Qt::SizeVerCursor);
        } else {
            setCursor(textLayout.hit(point).valid() ? Qt::IBeamCursor
                                                     : Qt::OpenHandCursor);
        }
    }
}

/**
 * @brief 完成缩放或选字，保留当前选区供复制。
 * @param event 包含松开按键及最终坐标的鼠标事件。
 */
void PinWindow::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && resizeEdges) {
        resizeFrom(event->globalPosition());
        resizeEdges = {};
        return;
    }
    if (event->button() == Qt::LeftButton && selecting) {
        selectionEnd = textLayout.hit(textToWidget().inverted().map(event->position()),
                                      true);
        selecting = false;
        update();
    }
    if (event->button() == moveButton) {
        moveButton = Qt::NoButton;
        setCursor(Qt::OpenHandCursor);
    }
}

/**
 * @brief 把鼠标滚轮映射到等比缩放，保留 Ctrl+滚轮调节透明度。
 * @param event Qt 提供的滚轮或触控板滚动事件。
 */
void PinWindow::wheelEvent(QWheelEvent *event) {
    const int angle = event->angleDelta().y();
    const qreal steps = angle ? angle / 120. : event->pixelDelta().y() / 60.;
    if (steps == 0)
        return;
    if (event->modifiers().testFlag(Qt::ControlModifier))
        setWindowOpacity(qBound(.15, windowOpacity() + steps * .05, 1.));
    else
        setZoom(zoom * std::pow(1.12, steps));
    event->accept();
}

/**
 * @brief 复制当前可见选区中的文字，没有选区时复制完整图片。
 */
void PinWindow::copySelection() {
    const auto text = textLayout.selected(selectionStart, selectionEnd);
    if (text.isEmpty())
        QApplication::clipboard()->setImage(image);
    else
        QApplication::clipboard()->setText(text);
}

/**
 * @brief 支持文字复制、全选和关闭钉图的键盘操作。
 * @param event Qt 提供的按键事件。
 */
void PinWindow::keyPressEvent(QKeyEvent *event) {
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
    } else if (event->matches(QKeySequence::SelectAll) &&
               !textLayout.lines().isEmpty()) {
        const auto last = int(textLayout.lines().size() - 1);
        selectionStart = {0, 0};
        selectionEnd = {last, int(textLayout.characters(last).size() - 1)};
        update();
    } else if (event->key() == Qt::Key_Escape) {
        close();
    } else {
        QWidget::keyPressEvent(event);
    }
}

/**
 * @brief 显示独立浮窗的文字、图片和置顶操作。
 * @param event 提供菜单打开位置的 Qt 上下文菜单事件。
 */
void PinWindow::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu;
    auto *copyText = menu.addAction("复制所选文字", this, &PinWindow::copySelection);
    copyText->setEnabled(!textLayout.selected(selectionStart, selectionEnd).isEmpty());
    auto *copy = menu.addAction("复制图片");
    auto *save = menu.addAction("保存图片…");
    auto *top = menu.addAction("始终置顶");
    auto *closePin = menu.addAction("关闭钉图");
    top->setCheckable(true);
    top->setChecked(windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    auto *choice = menu.exec(event->globalPos());
    if (choice == copy)
        QApplication::clipboard()->setImage(image);
    if (choice == save) {
        const auto file =
            QFileDialog::getSaveFileName(this, "保存钉图", {}, "PNG (*.png)");
        if (!file.isEmpty() && !image.save(file))
            QMessageBox::warning(this, "保存失败", "无法写入图片");
    }
    if (choice == top) {
        setWindowFlag(Qt::WindowStaysOnTopHint, top->isChecked());
        setWindowTitle(top->isChecked() ? pinTitle : normalTitle);
        show();
    }
    if (choice == closePin)
        close();
}
} // namespace SnapLing
