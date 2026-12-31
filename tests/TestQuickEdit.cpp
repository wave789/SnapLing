#include "app/Application.h"
#include "selection/SelectionOverlay.h"
#include "ui/EditorWindow.h"
#include "ui/PinWindow.h"
#include <QApplication>
#include <QAbstractItemView>
#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMenu>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QScreen>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QToolBar>
#include <QToolButton>
#include <QWindow>
#include <QtTest>
#include <X11/Xlib.h>

using namespace SnapLing;
class TestQuickEdit : public QObject {
    Q_OBJECT
  private:
    QTemporaryDir files;
    QTcpServer server;
    QProcess fixture;
    std::unique_ptr<Application> application;
    QPointer<SelectionOverlay> overlay;
    QString targetWindow;
    int delay = 0, responseStatus = 200, requests = 0;

    template <class T> static QList<T *> windows() {
        QList<T *> result;
        for (auto *widget : QApplication::topLevelWidgets())
            if (auto *window = qobject_cast<T *>(widget))
                result << window;
        return result;
    }
    QString control(QStringList arguments) {
        QProcess process;
        process.start("xdotool", arguments);
        if (!process.waitForFinished(5000) || process.exitCode() != 0)
            return {};
        return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    }
    void click(QString text) {
        QVERIFY(overlay);
        auto *toolbar = overlay->findChild<QFrame *>("quickToolbar");
        QVERIFY(toolbar && toolbar->isVisible());
        for (auto *button : toolbar->findChildren<QToolButton *>())
            if (button->defaultAction() && button->defaultAction()->text() == text) {
                QVERIFY2(button->isVisible(), qPrintable("工具被隐藏：" + text));
                QTest::mouseClick(button, Qt::LeftButton);
                return;
            }
        QFAIL(qPrintable("未找到工具：" + text));
    }
    void capture(QRect region = QRect(15, 15, 765, 475), bool sendMove = true, bool nativeMouse = false,
                 bool confirm = true) {
        control({"windowfocus", targetWindow});
        control({"key", "Escape"});
        QTest::qWait(80);
        control({"key", "ctrl+alt+a"});
        QTRY_VERIFY_WITH_TIMEOUT(!windows<SelectionOverlay>().isEmpty(), 5000);
        overlay = windows<SelectionOverlay>().first();
        const auto windowId = overlay->winId();
        QVERIFY(windows<EditorWindow>().isEmpty());
        const qreal dpr = qApp->primaryScreen()->devicePixelRatio();
        // 外部测试窗口位于逻辑坐标 (40, 40)，鼠标事件与捕获像素各自按 DPR 映射。
        const auto geometry = control({"getwindowgeometry", "--shell", targetWindow});
        QRegularExpression x("(?:^|\n)X=(\\d+)"), y("(?:^|\n)Y=(\\d+)");
        const QPoint origin(qRound(x.match(geometry).captured(1).toInt() / dpr),
                            qRound(y.match(geometry).captured(1).toInt() / dpr));
        const auto from = overlay->mapFromGlobal(origin + region.topLeft());
        const auto to = overlay->mapFromGlobal(origin + region.topLeft() + QPoint(region.width(), region.height()));
        if (nativeMouse) {
            const auto globalFrom = overlay->mapToGlobal(from);
            const auto globalTo = overlay->mapToGlobal(to);
            control({"mousemove", QString::number(qRound(globalFrom.x() * dpr)),
                                  QString::number(qRound(globalFrom.y() * dpr))});
            control({"mousedown", "1"});
            control({"mousemove", QString::number(qRound(globalTo.x() * dpr)),
                                  QString::number(qRound(globalTo.y() * dpr))});
            QTRY_VERIFY(overlay->selection().width() > 0);
        } else {
            QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, from);
            if (sendMove)
                QTest::mouseMove(overlay, to, 20);
        }
        QCOMPARE(overlay->phase(), SelectionOverlay::Phase::Selecting);
        QVERIFY(!overlay->canvasWidget());
        if (nativeMouse)
            control({"mouseup", "1"});
        else
            QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, to);
        QTRY_VERIFY(overlay->isSelectionReady());
        if (confirm)
            QTest::keyClick(overlay, Qt::Key_Return);
        else
            return;
        QTRY_COMPARE(overlay->phase(), SelectionOverlay::Phase::QuickEditing);
        QVERIFY(overlay->canvasWidget()->isVisible());
        QCOMPARE(overlay->winId(), windowId);
        QCOMPARE(windows<SelectionOverlay>().size(), 1);
        QCOMPARE(overlay->findChild<QFrame *>("quickToolbar")->parentWidget(), overlay.data());
        QVERIFY(windows<EditorWindow>().isEmpty());
    }
    void draw(QString tool, QPointF from = {80, 70}, QPointF to = {260, 140}) {
        click(tool);
        auto *canvas = overlay->canvasWidget();
        const auto transform = canvas->sourceToWidget();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, transform.map(from).toPoint());
        QTest::mouseMove(canvas, transform.map(to).toPoint(), 20);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, transform.map(to).toPoint());
    }
    void waitForTranslation() {
        QTRY_VERIFY_WITH_TIMEOUT(!overlay->session()->document.state().translations.isEmpty(), 10000);
        QCOMPARE(overlay->session()->document.state().translationMode, 1);
        QVERIFY(windows<EditorWindow>().isEmpty());
    }
    void serve(QTcpSocket *socket) {
        auto bytes = socket->property("request").toByteArray() + socket->readAll();
        socket->setProperty("request", bytes);
        const auto boundary = bytes.indexOf("\r\n\r\n");
        if (boundary < 0 || socket->property("responded").toBool())
            return;
        QRegularExpression length("Content-Length: ([0-9]+)", QRegularExpression::CaseInsensitiveOption);
        const auto match = length.match(QString::fromLatin1(bytes.left(boundary)));
        if (!match.hasMatch() || bytes.size() < boundary + 4 + match.captured(1).toInt())
            return;
        socket->setProperty("responded", true);
        ++requests;
        const auto payload = QJsonDocument::fromJson(bytes.mid(boundary + 4)).object();
        const auto messages = payload["messages"].toArray();
        const auto data = QJsonDocument::fromJson(messages.last().toObject()["content"].toString().toUtf8()).object();
        QJsonArray translations;
        for (const auto &block : data["blocks"].toArray())
            translations.append(QJsonObject{{"id", block.toObject()["id"]}, {"text", "你好世界"}});
        const auto content = QString::fromUtf8(QJsonDocument(QJsonObject{{"translations", translations}})
                                                  .toJson(QJsonDocument::Compact));
        const auto response = QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{
            {"message", QJsonObject{{"content", content}}}, {"finish_reason", "stop"}}}}})
                                  .toJson(QJsonDocument::Compact);
        QTimer::singleShot(delay, socket, [socket, response, status = responseStatus] {
            socket->write("HTTP/1.1 " + QByteArray::number(status) + " Test\r\nContent-Type: application/json\r\nContent-Length: " +
                          QByteArray::number(response.size()) + "\r\nConnection: close\r\n\r\n" + response);
            socket->disconnectFromHost();
        });
    }

  private slots:
    void initTestCase() {
        QVERIFY(files.isValid());
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, this, [this] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket] { serve(socket); });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });
    }
    void init() {
        delay = requests = 0;
        responseStatus = 200;
        Settings settings;
        settings.set("hotkey/capture", "Ctrl+Alt+A");
        settings.set("ocr/path", findTessdata());
        settings.set("ocr/languages", "chi_sim+eng");
        ProviderConfig config;
        config.baseUrl = QString("http://127.0.0.1:%1/v1").arg(server.serverPort());
        settings.saveProvider(config);
        fixture.start(QCoreApplication::applicationDirPath() + "/snapling_desktop_test", {"--target-only"});
        QVERIFY(fixture.waitForStarted(3000));
        targetWindow = control({"search", "--sync", "--name", "^SnapLing real desktop target$"}).split('\n').first();
        QVERIFY(!targetWindow.isEmpty());
        application = std::make_unique<Application>();
        QTest::qWait(100);
    }
    void cleanup() {
        control({"mouseup", "1"});
        application.reset();
        overlay = nullptr;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (auto *socket : server.findChildren<QTcpSocket *>())
            socket->abort();
        fixture.terminate();
        QVERIFY(fixture.waitForFinished(3000));
    }
    /** @brief 覆盖普通选框和工具栏宽于选框的情况。 */
    void pinEndsCapture_data() {
        QTest::addColumn<int>("regionWidth");
        QTest::newRow("regular") << 700;
        QTest::newRow("narrow") << 295;
    }
    /**
     * @brief 验证钉图先原位出现，后续截图取消时保持位置及窗口状态。
     */
    void pinEndsCapture() {
        QFETCH(int, regionWidth);
        capture(QRect(25, 25, regionWidth, 380), true, false, false);
        auto *button = overlay->findChild<QToolButton *>("selectionPinButton");
        QVERIFY(button && button->isVisible());
        QVERIFY(button->text().isEmpty());
        QCOMPARE(button->toolButtonStyle(), Qt::ToolButtonIconOnly);
        const auto before = overlay->selectionWidgetRect();
        QVERIFY(!button->geometry().intersects(before));
        const auto pinBefore = button->pos();
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, before.center());
        QTest::mouseMove(overlay, before.center() + QPoint(20, 16));
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier,
                            before.center() + QPoint(20, 16));
        const auto adjusted = overlay->selectionWidgetRect();
        QVERIFY(adjusted.topLeft() != before.topLeft());
        QVERIFY(!button->geometry().intersects(adjusted));
        QCOMPARE(button->pos() - pinBefore, adjusted.topLeft() - before.topLeft());
        const auto origin = overlay->mapToGlobal(adjusted.topLeft());
        overlay->session()->document.change([](auto &state) {
            state.ocr = {{"line", "Selectable text", {12, 14, 140, 20}, {}, .9}};
        });
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(windows<SelectionOverlay>().isEmpty());
        QVERIFY(windows<EditorWindow>().isEmpty());
        QCOMPARE(windows<PinWindow>().size(), 1);
        QPointer<PinWindow> pin = windows<PinWindow>().first();
        const auto close = qScopeGuard([&pin] {
            if (pin)
                pin->close();
        });
        QVERIFY(pin->isVisible());
        QTRY_COMPARE(pin->geometry().topLeft(), origin);
        QVERIFY(qAbs(pin->width() - adjusted.width()) <= 1);
        QVERIFY(qAbs(pin->height() - adjusted.height()) <= 1);
        const auto previous = pin->pos();
        const auto blank = pin->rect().center();
        QTest::mousePress(pin, Qt::LeftButton, Qt::NoModifier, blank);
        QTest::mouseMove(pin, blank + QPoint(25, 15));
        QTest::mouseRelease(pin, Qt::LeftButton, Qt::NoModifier, blank);
        QTRY_VERIFY(pin->pos() != previous);

        // 即使 X11 重新显示后位置碰巧相同，也要捕获中途的隐藏与恢复。
        const auto moved = pin->geometry();
        QVERIFY(pin->windowHandle());
        QSignalSpy pinVisibility(pin->windowHandle(), &QWindow::visibilityChanged);
        capture(QRect(15, 15, 635, 355), true, false, false);
        const bool visibleDuringCapture = pin && pin->isVisible();
        overlay->close();
        QTRY_VERIFY(windows<SelectionOverlay>().isEmpty());
        QVERIFY(pin && pin->isVisible());
        QCOMPARE(pin->geometry(), moved);
        QVERIFY(pinVisibility.isEmpty());
        QVERIFY(visibleDuringCapture);
    }
    void instantAnnotations() {
        capture();
        QVERIFY(overlay);
        auto &document = overlay->session()->document;
        const auto original = document.original();
        draw("箭头");
        draw("矩形", {300, 80}, {500, 200});
        QCOMPARE(document.state().annotations.size(), 2);
        QCOMPARE(document.original(), original);
        QVERIFY(document.render() != original);
        QVERIFY(windows<EditorWindow>().isEmpty());
        auto *toolbar = overlay->findChild<QFrame *>("quickToolbar");
        QVERIFY(overlay->rect().contains(toolbar->geometry()));
        const int scale = qRound(overlay->devicePixelRatioF() * 100);
        const auto suffix = scale == 100 ? QString() : "-" + QString::number(scale);
        QVERIFY(overlay->grab().save(QCoreApplication::applicationDirPath() + "/quick-edit-ui" + suffix + ".png"));
        click("撤销");
        QCOMPARE(document.state().annotations.size(), 1);
        click("重做");
        QCOMPARE(document.state().annotations.size(), 2);
    }
    /**
     * @brief 验证点空白再点回矩形后，可在原工具下移动和缩放。
     * @details 嵌套的矩形同时验证连续绘制、命中顺序和撤销记录。
     */
    void adjustRectangleWithoutSwitchingTools() {
        capture();
        QVERIFY(overlay && overlay->canvasWidget());
        auto *canvas = overlay->canvasWidget();
        auto &document = overlay->session()->document;
        const auto imageToCanvas = canvas->sourceToWidget();
        const auto canvasToImage = imageToCanvas.inverted();
        const auto drag = [canvas](QPoint from, QPoint to) {
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
            QTest::mouseMove(canvas, to, 20);
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
        };

        draw("矩形", {100, 80}, {440, 320});
        QCOMPARE(document.state().annotations.size(), 1);
        const auto first = document.state().annotations.first().points;
        drag(imageToCanvas.map(QPointF(160, 130)).toPoint(),
             imageToCanvas.map(QPointF(300, 245)).toPoint());
        QCOMPARE(document.state().annotations.size(), 2);
        const auto second = document.state().annotations.last().points.boundingRect();

        // 先点空白，再点嵌套区域，确认选到上层矩形。
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier,
                          imageToCanvas.map(QPointF(520, 120)).toPoint());
        QVERIFY(canvas->currentStyle().points.isEmpty());
        const auto center = imageToCanvas.map(second.center()).toPoint();
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center);
        QCOMPARE(canvas->tool(), Tool::Rectangle);
        QCOMPARE(canvas->currentStyle().points.boundingRect(), second);
        QCOMPARE(document.state().annotations.size(), 2);
        const auto translated = center + QPoint(20, 12);
        drag(center, translated);
        const auto moved = second.translated(canvasToImage.map(QPointF(translated)) -
                                             canvasToImage.map(QPointF(center)));
        QCOMPARE(document.state().annotations.last().points.boundingRect(), moved);

        const auto corner = imageToCanvas.map(moved.bottomRight()).toPoint();
        const auto stretched = corner + QPoint(15, 10);
        drag(corner, stretched);
        const auto resizeOffset = canvasToImage.map(QPointF(stretched)) -
                                  canvasToImage.map(QPointF(corner));
        auto resized = moved;
        resized.setBottomRight(moved.bottomRight() + resizeOffset);
        QCOMPARE(document.state().annotations.last().points.boundingRect(), resized);
        QCOMPARE(document.state().annotations.first().points, first);
        QCOMPARE(document.state().annotations.size(), 2);

        document.undo();
        QCOMPARE(document.state().annotations.last().points.boundingRect(), moved);
        document.undo();
        QCOMPARE(document.state().annotations.last().points.boundingRect(), second);
        document.undo();
        QCOMPARE(document.state().annotations.size(), 1);
    }
    /**
     * @brief 列出拖画和点击放置的标注，覆盖不同命中区域与手柄类型。
     * @details 例如用椭圆检查角点，用文字检查单击放置和再次编辑。
     */
    void adjustOtherAnnotations_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<Tool>("tool");
        QTest::addColumn<bool>("hasHandle");
        QTest::newRow("ellipse") << QString("椭圆") << Tool::Ellipse << true;
        QTest::newRow("line") << QString("直线") << Tool::Line << true;
        QTest::newRow("arrow") << QString("箭头") << Tool::Arrow << true;
        QTest::newRow("pen") << QString("画笔") << Tool::Pen << false;
        QTest::newRow("mosaic") << QString("马赛克") << Tool::Mosaic << true;
        QTest::newRow("text") << QString("文字") << Tool::Text << false;
        QTest::newRow("number") << QString("序号") << Tool::Number << false;
    }
    /**
     * @brief 验证使用原工具重新选中、移动标注，并调整可拖动的手柄。
     * @details 文字点空白提交。序号连续放置后仍可选中前一个序号调整。
     */
    void adjustOtherAnnotations() {
        QFETCH(QString, name);
        QFETCH(Tool, tool);
        QFETCH(bool, hasHandle);
        capture();
        QVERIFY(overlay && overlay->canvasWidget());
        auto *canvas = overlay->canvasWidget();
        auto &document = overlay->session()->document;
        const auto imageToCanvas = canvas->sourceToWidget();
        const auto canvasToImage = imageToCanvas.inverted();
        const QPointF start(140, 100), end(340, 220);
        const auto blank = imageToCanvas.map(QPointF(520, 120)).toPoint();
        const auto clickAt = [canvas](QPoint point) {
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, point);
        };
        const auto drag = [canvas, canvasToImage](QPoint from, QPoint to) {
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
            QTest::mouseMove(canvas, to, 20);
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
            return canvasToImage.map(QPointF(to)) - canvasToImage.map(QPointF(from));
        };

        if (tool == Tool::Text || tool == Tool::Number) {
            click(name);
            clickAt(imageToCanvas.map(start).toPoint());
            if (tool == Tool::Text) {
                auto *input = canvas->findChild<QTextEdit *>("annotationTextInput");
                QVERIFY(input && canvas->isEditingText());
                input->setPlainText("测试文字");
            }
        } else if (tool == Tool::Pen) {
            // 即使画笔回到起点，期间的笔迹也应完整保留。
            click(name);
            const auto startPoint = imageToCanvas.map(start).toPoint();
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, startPoint);
            QTest::mouseMove(canvas, imageToCanvas.map(end).toPoint(), 20);
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, startPoint);
        } else {
            draw(name, start, end);
        }
        clickAt(blank);
        QVERIFY(!canvas->isEditingText());
        const int count = tool == Tool::Number ? 2 : 1;
        QCOMPARE(document.state().annotations.size(), count);
        const auto original = document.state().annotations.first();
        QCOMPARE(original.tool, tool);

        const auto body = tool == Tool::Line || tool == Tool::Arrow
                              ? (original.points.first() + original.points.last()) / 2
                              : original.bounds(document.original().size()).center();
        const auto from = imageToCanvas.map(body).toPoint();
        clickAt(from);
        QCOMPARE(canvas->tool(), tool);
        QCOMPARE(canvas->currentStyle().points, original.points);
        const auto to = from + QPoint(25, 16);
        const auto moved = original.points.translated(drag(from, to));
        QCOMPARE(document.state().annotations.first().points, moved);
        QCOMPARE(document.state().annotations.size(), count);

        if (hasHandle) {
            const auto handle = imageToCanvas.map(moved.last()).toPoint();
            auto resized = moved;
            resized.last() += drag(handle, handle + QPoint(16, 12));
            QCOMPARE(document.state().annotations.first().points, resized);
        } else if (tool == Tool::Text) {
            QTest::mouseDClick(canvas, Qt::LeftButton, Qt::NoModifier, to);
            auto *input = qobject_cast<QTextEdit *>(QApplication::focusWidget());
            QVERIFY(input && canvas->isEditingText());
            input->setPlainText("重新编辑");
            QTest::keyClick(input, Qt::Key_Return, Qt::ControlModifier);
            QCOMPARE(document.state().annotations.first().text, QString("重新编辑"));
        } else if (tool == Tool::Number) {
            QCOMPARE(document.state().annotations.first().text, QString("1"));
            QCOMPARE(document.state().annotations.last().text, QString("2"));
            clickAt(imageToCanvas.map(QPointF(520, 260)).toPoint());
            QCOMPARE(document.state().annotations.size(), count);
            QVERIFY(canvas->currentStyle().points.isEmpty());
        }
    }
    void releaseWithoutMoveEvent() {
        capture(QRect(15, 15, 765, 475), false);
        QVERIFY(overlay);
        QCOMPARE(overlay->phase(), SelectionOverlay::Phase::QuickEditing);
        draw("箭头");
        QCOMPARE(overlay->session()->document.state().annotations.size(), 1);
        QVERIFY(windows<EditorWindow>().isEmpty());
    }
    /**
     * @brief 验证框选和调整完成后复制，拖动中保留上次结果。
     */
    void adjustSelectionBeforeEditing() {
        auto *clipboard = QApplication::clipboard();
        clipboard->setText("选区提交前的内容");
        capture(QRect(80, 70, 420, 260), true, false, false);
        QVERIFY(overlay && overlay->isSelectionReady());
        const auto initialImage = overlay->session()->document.original();
        QCOMPARE(clipboard->image(), initialImage);
        auto *toolbar = overlay->findChild<QFrame *>("quickToolbar");
        QVERIFY(toolbar && toolbar->isVisible());
        QVERIFY(overlay->canvasWidget());
        QVERIFY(!overlay->canvasWidget()->isVisible());
        QVERIFY(overlay->grab().save(QCoreApplication::applicationDirPath() + "/selection-adjust.png"));

        const auto initial = overlay->selectionWidgetRect();
        const auto initialToolbarPosition = toolbar->pos();
        const auto center = initial.center();
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, center);
        QTest::mouseMove(overlay, center + QPoint(35, 22), 20);
        // 平移后尺寸相同，比较像素来验证换图时机。
        QCOMPARE(clipboard->image(), initialImage);
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier,
                            center + QPoint(35, 22));
        QVERIFY(overlay->isSelectionReady());
        QVERIFY(clipboard->image() != initialImage);
        QCOMPARE(clipboard->image(), overlay->session()->document.original());
        QCOMPARE(overlay->selectionWidgetRect().size(), initial.size());
        QCOMPARE(overlay->selectionWidgetRect().topLeft(), initial.topLeft() + QPoint(35, 22));
        QVERIFY(toolbar->pos() != initialToolbarPosition);

        const auto moved = overlay->selectionWidgetRect();
        const auto movedCenter = moved.center();
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, movedCenter);
        QTest::mouseMove(overlay, movedCenter + QPoint(-8, 5), 20);
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, movedCenter + QPoint(-8, 5));
        QVERIFY(overlay->isSelectionReady());
        QCOMPARE(overlay->selectionWidgetRect().topLeft(), moved.topLeft() + QPoint(-8, 5));

        const auto movedAgain = overlay->selectionWidgetRect();
        const auto bottomRight = movedAgain.bottomRight();
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, bottomRight);
        QTest::mouseMove(overlay, bottomRight + QPoint(45, 30), 20);
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, bottomRight + QPoint(45, 30));
        QVERIFY(overlay->isSelectionReady());
        const auto resized = overlay->selectionWidgetRect();
        QVERIFY(qAbs(resized.width() - movedAgain.width() - 45) <= 1);
        QVERIFY(qAbs(resized.height() - movedAgain.height() - 30) <= 1);
        QCOMPARE(clipboard->image(), overlay->session()->document.original());

        const auto left = QPoint(resized.left(), resized.center().y());
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, left);
        QTest::mouseMove(overlay, left + QPoint(-15, 0), 20);
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, left + QPoint(-15, 0));
        QVERIFY(overlay->isSelectionReady());
        const auto resizedAgain = overlay->selectionWidgetRect();
        QVERIFY(qAbs(resizedAgain.width() - resized.width() - 15) <= 1);
        const auto beforeKeyboard = overlay->selection();
        QTest::keyClick(overlay, Qt::Key_Right);
        QCOMPARE(overlay->selection(), beforeKeyboard.translated(1, 0));
        QCOMPARE(clipboard->image(), overlay->session()->document.original());
        QTest::keyClick(overlay, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(overlay->selection(),
                 beforeKeyboard.translated(1, 0).adjusted(0, 0, 0, 1));
        QCOMPARE(clipboard->image(), overlay->session()->document.original());

        click("箭头");
        QTRY_COMPARE(overlay->phase(), SelectionOverlay::Phase::QuickEditing);
        QVERIFY(overlay->canvasWidget()->isVisible());
        QCOMPARE(overlay->session()->document.original().size(),
                 overlay->selection().toAlignedRect().size());
    }
    void nativeMouseRelease() {
        capture(QRect(15, 15, 765, 475), true, true);
        QVERIFY(overlay);
        draw("箭头");
        QCOMPARE(overlay->session()->document.state().annotations.size(), 1);
        QVERIFY(windows<EditorWindow>().isEmpty());
    }
    void nativeClickWholeMonitor() {
        control({"windowfocus", targetWindow});
        control({"key", "Escape"});
        control({"key", "ctrl+alt+a"});
        QTRY_COMPARE(windows<SelectionOverlay>().size(), 1);
        overlay = windows<SelectionOverlay>().first();
        const auto id = overlay->winId();
        control({"mousemove", "100", "100"});
        const auto expected = (QSizeF(overlay->size()) * overlay->devicePixelRatioF()).toSize();
        QTRY_COMPARE(overlay->selection().size().toSize(), expected);
        QVERIFY(!overlay->canvasWidget());
        control({"click", "1"});
        QTRY_VERIFY(overlay->isSelectionReady());
        QTest::keyClick(overlay, Qt::Key_Return);
        QTRY_COMPARE(overlay->phase(), SelectionOverlay::Phase::QuickEditing);
        QCOMPARE(overlay->winId(), id);
        QCOMPARE(overlay->session()->document.original().size(), expected);
        QVERIFY(overlay->findChild<QFrame *>("quickToolbar")->isVisible());
        auto *border = overlay->findChild<QFrame *>("selectionGreenBorder");
        QVERIFY(border && border->isVisible());
        QCOMPARE(border->geometry().size(), overlay->rect().adjusted(1, 1, -1, -1).size());
        draw("箭头", {60, 60}, {180, 180});
        QCOMPARE(overlay->session()->document.state().annotations.size(), 1);
        QVERIFY(windows<EditorWindow>().isEmpty());
    }
    void instantOcr() {
        capture({20, 250, 760, 150});
        QVERIFY(overlay);
        click("OCR");
        QTRY_VERIFY_WITH_TIMEOUT(!overlay->session()->document.state().ocr.isEmpty(), 10000);
        TextLayout text;
        text.setLines(overlay->session()->document.state().ocr);
        QVERIFY2(text.all().contains("SnapLing"), qPrintable(text.all()));
        QVERIFY2(text.all().contains("中文"), qPrintable(text.all()));
        const auto boxes = text.characterBoxes(0);
        auto *canvas = overlay->canvasWidget();
        const auto transform = canvas->sourceToWidget();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, transform.map(boxes.first().center()).toPoint());
        QTest::mouseMove(canvas, transform.map(boxes.last().center()).toPoint(), 20);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, transform.map(boxes.last().center()).toPoint());
        QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), text.lines().first().text);
        const auto last = text.characterBoxes(text.lines().size() - 1);
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, transform.map(boxes.first().center()).toPoint());
        QTest::mouseMove(canvas, transform.map(last.last().center()).toPoint(), 20);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, transform.map(last.last().center()).toPoint());
        QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), text.all());
        QTest::keyClick(canvas, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), text.all());
        QVERIFY(windows<EditorWindow>().isEmpty());
        draw("箭头", {20, 10}, {100, 20});
        QCOMPARE(overlay->session()->document.state().annotations.size(), 1);
    }
    void instantTranslation() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        delay = 300;
        click("AI 翻译");
        QTRY_VERIFY_WITH_TIMEOUT(requests > 0, 10000);
        draw("箭头", {20, 10}, {100, 20});
        waitForTranslation();
        const auto &document = overlay->session()->document;
        QCOMPARE(document.state().annotations.size(), 1);
        QVERIFY(document.render() != document.original());
        auto *canvas = overlay->canvasWidget();
        QTest::keyClick(canvas, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
        QVERIFY(QApplication::clipboard()->text().contains("你好世界"));
    }
    void translationFromAdjustmentToolbarActivatesCanvas() {
        capture({20, 250, 760, 80}, true, false, false);
        QVERIFY(overlay && overlay->isSelectionReady());
        QVERIFY(overlay->canvasWidget());
        QVERIFY(!overlay->canvasWidget()->isVisible());
        delay = 0;
        click("AI 翻译");
        QTRY_COMPARE(overlay->phase(), SelectionOverlay::Phase::QuickEditing);
        QVERIFY(overlay->canvasWidget()->isVisible());
        waitForTranslation();
        QVERIFY(overlay->session()->document.render() != overlay->session()->document.original());
        QVERIFY(!overlay->session()->document.state().translations.isEmpty());
        QCOMPARE(overlay->session()->document.state().translationMode, 1);
    }
    void singleConfirmClickOpensAdvancedEditor() {
        capture({20, 250, 760, 80}, true, false, false);
        QVERIFY(overlay && overlay->isSelectionReady());
        QCOMPARE(overlay->phase(), SelectionOverlay::Phase::Selecting);
        click("✅");
        QTRY_COMPARE_WITH_TIMEOUT(windows<EditorWindow>().size(), 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(overlay.isNull(), 3000);
    }
    /**
     * @brief 检查截图工具栏保留的入口及翻译按钮的状态。
     * @details 例如先检查「选择」和旧的样式入口已从截图面板移除，
     * 再启动和取消翻译，核对按钮颜色与文档状态。
     */
    void iconToolbarAndTranslationToggle() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        auto *toolbar = overlay->findChild<QFrame *>("quickToolbar");
        for (const auto &removed : {"选择", "荧光", "颜色、线宽与字体", "模糊",
                                   "全选文字", "复制文字", "复制译文", "原文、译文、对照"})
            for (auto *action : overlay->findChildren<QAction *>())
                QVERIFY2(action->text() != removed, qPrintable(removed));
        for (auto *button : toolbar->findChildren<QToolButton *>())
            if (button->defaultAction() && button->defaultAction()->text() != "取消任务" &&
                (button->parentWidget()->objectName() == "quickAnnotationTools" ||
                 button->parentWidget()->objectName() == "quickActionTools")) {
                QVERIFY2(button->isVisible(), qPrintable(button->defaultAction()->text()));
                QVERIFY(!button->icon().isNull());
                QCOMPARE(button->toolButtonStyle(), Qt::ToolButtonIconOnly);
                QVERIFY(!button->toolTip().isEmpty());
                QVERIFY(!button->accessibleName().isEmpty());
                QVERIFY2(toolbar->rect().contains(QRect(button->mapTo(toolbar, QPoint(0, 0)), button->size())),
                         qPrintable(button->accessibleName()));
            }
        auto *button = toolbar->findChild<QToolButton *>("translationButton");
        QVERIFY(button);
        const auto inactive = button->grab().toImage();
        draw("箭头", {20, 10}, {100, 20});
        const auto preview =
            QCoreApplication::applicationDirPath() + "/icon-toolbar.png";
        QVERIFY(toolbar->grab().save(preview));
        auto session = overlay->session();
        const auto annotated = session->document.render();
        delay = 400;
        click("AI 翻译");
        QVERIFY(button->property("translationActive").toBool());
        QVERIFY(button->isChecked());
        const auto active = button->grab().toImage();
        QVERIFY(active != inactive);
        int green = 0;
        for (int y = 0; y < active.height(); ++y)
            for (int x = 0; x < active.width(); ++x) {
                const auto color = active.pixelColor(x, y);
                green += color.green() > 120 && color.red() < 40 && color.blue() < color.green();
            }
        QVERIFY(green > 100);
        QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 10000);
        click("AI 翻译");
        QVERIFY(!button->property("translationActive").toBool());
        QVERIFY(!button->isChecked());
        QTest::qWait(500);
        QVERIFY(session->document.state().translations.isEmpty());
        QCOMPARE(session->document.render(), annotated);
        delay = 0;
        click("AI 翻译");
        waitForTranslation();
        QCOMPARE(requests, 2);
        QVERIFY(button->isChecked());
        const auto translated = session->document.render();
        click("AI 翻译");
        QCOMPARE(session->document.state().translationMode, 0);
        QCOMPARE(session->document.render(), annotated);
        QVERIFY(!session->document.state().translations.isEmpty());
        click("AI 翻译");
        QCOMPARE(requests, 2);
        QCOMPARE(session->document.render(), translated);
        QVERIFY(button->isChecked());
        click("✅");
        QTRY_COMPARE(windows<EditorWindow>().size(), 1);
        auto *advanced = windows<EditorWindow>().first()->findChild<QToolButton *>("translationButton");
        QVERIFY(advanced && advanced->isChecked());
        QVERIFY(advanced->property("translationActive").toBool());
        QTest::mouseClick(advanced, Qt::LeftButton);
        QVERIFY(!advanced->isChecked());
        QCOMPARE(session->document.render(), annotated);
    }
    /**
     * @brief 分别验证打开和关闭自动复制时的编辑流程。
     * @details 例如开启时会复制刚提交的箭头，关闭时会保留原剪贴板内容。
     */
    void annotationPropertiesAndClipboard_data() {
        QTest::addColumn<bool>("autoCopy");
        QTest::newRow("enabled") << true;
        QTest::newRow("disabled") << false;
    }

    /**
     * @brief 验证即时样式、文字输入尺寸和标注的复制时机。
     * @details 例如从粗细预设切到手输，再用减号调不透明度，
     * 画蓝色箭头时检查剪贴板仍是上一张图。
     * 松手后再画文字，检查输入框逐行增高，提交和撤销都能更新截图。
     */
    void annotationPropertiesAndClipboard() {
        QFETCH(bool, autoCopy);
        Settings settings;
        const auto saved = settings.value("general/autoCopy", true);
        settings.set("general/autoCopy", autoCopy);
        const auto restore = qScopeGuard([&] {
            settings.set("general/autoCopy", saved);
        });
        auto *clipboard = QApplication::clipboard();
        const QString previous = "保留的剪贴板内容";
        clipboard->setText(previous);
        capture(QRect(30, 30, 700, 380), true, false, false);
        QVERIFY(overlay);
        auto *toolbar = overlay->findChild<QFrame *>("quickToolbar");
        auto *properties = toolbar->findChild<QToolBar *>("quickAnnotationProperties");
        QVERIFY(properties && properties->isHidden());
        auto *canvas = overlay->canvasWidget();
        auto &document = overlay->session()->document;
        const auto checkClipboard = [&] {
            if (autoCopy)
                QCOMPARE(clipboard->image(), document.render());
            else
                QCOMPARE(clipboard->text(), previous);
        };
        checkClipboard();

        click("箭头");
        QVERIFY(properties->isVisible());
        auto *tools = toolbar->findChild<QToolBar *>("quickAnnotationTools");
        QVERIFY(properties->geometry().top() > tools->geometry().bottom());
        auto *size = properties->findChild<QComboBox *>();
        QVERIFY(size);
        auto *presets = properties->findChild<QToolButton *>("annotationSizePresets");
        QVERIFY(presets && presets->isVisible() && !presets->icon().isNull());
        QTest::mouseClick(presets, Qt::LeftButton);
        QTRY_VERIFY(size->view()->isVisible());
        QTest::keyClick(size->view(), Qt::Key_End);
        QTest::keyClick(size->view(), Qt::Key_Return);
        QCOMPARE(canvas->currentStyle().width, 10);
        size->setFocus();
        size->setCurrentText("6");
        QTest::keyClick(size->lineEdit(), Qt::Key_Return);
        click("蓝色");
        auto *opacity = properties->findChild<QSpinBox *>("annotationOpacity");
        auto *less = properties->findChild<QToolButton *>("annotationOpacityDown");
        auto *more = properties->findChild<QToolButton *>("annotationOpacityUp");
        QVERIFY(opacity && less && more && !more->isEnabled());
        QTest::mouseClick(less, Qt::LeftButton);
        QCOMPARE(opacity->value(), 95);
        QVERIFY(more->isEnabled());
        QTest::mouseClick(more, Qt::LeftButton);
        QCOMPARE(opacity->value(), 100);
        QTest::mouseClick(less, Qt::LeftButton);
        const auto transform = canvas->sourceToWidget();
        const auto start = transform.map(QPointF(45, 50)).toPoint();
        const auto end = transform.map(QPointF(165, 75)).toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, end, 20);
        checkClipboard();
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end);
        QCOMPARE(document.state().annotations.size(), 1);
        QCOMPARE(document.state().annotations.first().width, 6);
        QCOMPARE(document.state().annotations.first().opacity, .95);
        QCOMPARE(document.state().annotations.first().color, QColor("#2563eb"));
        checkClipboard();

        click("文字");
        QVERIFY(properties->isVisible());
        auto *label = properties->findChild<QLabel *>("annotationSizeLabel");
        QVERIFY(label);
        QCOMPARE(label->text(), QString("字号"));
        QCOMPARE(opacity->value(), 100);
        const auto beforeText = canvas->grab().toImage();
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier,
                          transform.map(QPointF(140, 100)).toPoint());
        auto *input = canvas->findChild<QTextEdit *>("annotationTextInput");
        QVERIFY(input && input->isVisible());
        // 取输入框底部留白的像素，核对透出的仍是截图底色。
        const auto sample = input->pos() + QPoint(3, input->height() - 3);
        const auto pixel = (QPointF(sample) * beforeText.devicePixelRatio()).toPoint();
        const auto actual = canvas->grab().toImage().pixelColor(pixel);
        QCOMPARE(actual, beforeText.pixelColor(pixel));
        const int line = input->fontMetrics().lineSpacing();
        const int initialHeight = input->height();
        QVERIFY(initialHeight < 2 * line);
        const auto hintWidth =
            input->fontMetrics().horizontalAdvance(input->placeholderText());
        QVERIFY(input->width() <= hintWidth + 16);
        QTest::keyClicks(input, "Note");
        QTest::keyClick(input, Qt::Key_Return);
        QTest::keyClicks(input, "Second");
        QVERIFY(input->height() > initialHeight);
        checkClipboard();
        QTest::keyClick(input, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(document.state().annotations.size(), 2);
        checkClipboard();
        click("撤销");
        QCOMPARE(document.state().annotations.size(), 1);
        checkClipboard();
        click("重做");
        QCOMPARE(document.state().annotations.size(), 2);
        checkClipboard();
        clipboard->setText(previous);
        document.change([](auto &state) {
            state.ocr = {{"line", "文字", {20, 20, 48, 24}, {}, .9}};
        });
        QCOMPARE(clipboard->text(), previous);
        canvas->setTool(Tool::Ocr);
        QVERIFY(properties->isHidden());
    }
    void cancelTranslationDuringOcr() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        click("AI 翻译");
        QCOMPARE(overlay->session()->task(), EditorSession::Task::Ocr);
        click("AI 翻译");
        QVERIFY(!overlay->session()->isTranslationEnabled());
        if (overlay->session()->task() == EditorSession::Task::Ocr) {
            click("AI 翻译");
            QVERIFY(!overlay->session()->isTranslationEnabled());
            QVERIFY(!overlay->findChild<QToolButton *>("translationButton")->isChecked());
        }
        QTRY_COMPARE_WITH_TIMEOUT(overlay->session()->task(), EditorSession::Task::Idle, 10000);
        QCOMPARE(requests, 0);
        QVERIFY(overlay->session()->document.state().translations.isEmpty());
        QCOMPARE(overlay->session()->document.state().translationMode, 0);
    }
    void advancedHandoff() {
        capture();
        QVERIFY(overlay);
        draw("箭头");
        click("文字");
        auto *canvas = overlay->canvasWidget();
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->sourceToWidget().map(QPointF(330, 220)).toPoint());
        auto *input = canvas->findChild<QTextEdit *>("annotationTextInput");
        QVERIFY(input && input->hasFocus());
        QTest::keyClicks(input, "Note");
        QTest::keyClick(input, Qt::Key_Return);
        QTest::keyClicks(input, "Second line");
        QVERIFY(windows<EditorWindow>().isEmpty());
        QVERIFY(canvas->isEditingText());
        QTest::keyClick(input, Qt::Key_Return, Qt::ControlModifier);
        auto session = overlay->session();
        auto *document = &session->document;
        QCOMPARE(document->state().annotations.size(), 2);
        const auto rendered = document->render();
        QTest::keyClick(canvas, Qt::Key_Return);
        QTRY_COMPARE(windows<EditorWindow>().size(), 1);
        QTRY_VERIFY(overlay.isNull());
        auto *editor = windows<EditorWindow>().first();
        QCOMPARE(editor->document(), document);
        QCOMPARE(document->render(), rendered);
        for (auto *bar : editor->findChildren<QToolBar *>())
            if (bar->windowTitle() == "标注工具" || bar->windowTitle() == "历史与旋转")
                QVERIFY2(!bar->styleSheet().contains("#202328"), qPrintable(bar->windowTitle()));
        for (const auto &name : {"advancedUndo", "advancedRedo", "advancedRotate"}) {
            auto *action = editor->findChild<QAction *>(name);
            QVERIFY2(action, qPrintable(name));
            QVERIFY2(!action->icon().isNull(), qPrintable(name));
        }
        for (const auto &removed : {"选全部文字", "复制全部文字", "复制译文", "调整译文"})
            for (auto *action : editor->findChildren<QAction *>())
                QVERIFY2(action->text() != removed, qPrintable(removed));
        for (auto *combo : editor->findChildren<QComboBox *>())
            QVERIFY(combo->currentText() != "原文" && combo->findText("对照") < 0);
        document->undo();
        QCOMPARE(document->state().annotations.size(), 1);
        document->redo();
        QCOMPARE(document->state().annotations.size(), 2);
        auto *advanced = editor->canvasWidget();
        const auto transform = advanced->sourceToWidget();
        const auto before = document->state().annotations.first().points;
        const QPointF center = document->state().annotations.first().bounds().center();
        QTest::mousePress(advanced, Qt::LeftButton, Qt::NoModifier, transform.map(center).toPoint());
        QTest::mouseMove(advanced, transform.map(center + QPointF(30, 25)).toPoint(), 20);
        QTest::mouseRelease(advanced, Qt::LeftButton, Qt::NoModifier, transform.map(center + QPointF(30, 25)).toPoint());
        QVERIFY(document->state().annotations.first().points != before);
        advanced->setColor(Qt::blue);
        QCOMPARE(document->state().annotations.first().color, QColor(Qt::blue));
        QTest::keyClick(advanced, Qt::Key_Delete);
        QCOMPARE(document->state().annotations.size(), 1);
        document->change([](auto &state) {
            state.ocr = {{"line_0", "全部文字", {20, 20, 120, 24}, {}, .99}};
            state.translations = {{"line_0", "全部文字", "全部译文", "简体中文", "done",
                                   {20, 20, 120, 24}}};
            state.translationMode = 1;
        });
        advanced->setTool(Tool::Ocr);
        QTest::keyClick(advanced, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(advanced, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QString("全部译文"));
    }
    void translatedPng() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        click("AI 翻译");
        waitForTranslation();
        auto session = overlay->session();
        const auto path = files.filePath("translated.png");
        QSignalSpy saved(session.get(), &EditorSession::imageSaved);
        click("保存");
        QTRY_VERIFY_WITH_TIMEOUT(!windows<QFileDialog>().isEmpty(), 3000);
        auto *dialog = windows<QFileDialog>().first();
        dialog->selectFile(path);
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 5000);
        const auto output = QImage(path).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(output, session->document.render());
        QVERIFY(output != session->document.original());
        click("复制图片");
        QCOMPARE(QApplication::clipboard()->image().convertToFormat(QImage::Format_ARGB32_Premultiplied), output);
        QVERIFY(overlay && overlay->isVisible());
        click("保存");
        QTRY_VERIFY_WITH_TIMEOUT(!windows<QFileDialog>().isEmpty(), 3000);
        dialog = windows<QFileDialog>().first();
        auto *fileType = dialog->findChild<QComboBox *>("fileTypeCombo");
        QVERIFY(fileType);
        fileType->setFocus();
        QTest::keyClick(fileType, Qt::Key_End);
        dialog->selectFile(files.filePath("translated-jpeg"));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 2, 5000);
        const auto jpeg = files.filePath("translated-jpeg.jpg");
        QVERIFY2(QFileInfo::exists(jpeg), qPrintable(saved.last().first().toString()));
        QImageReader reader(jpeg);
        QCOMPARE(reader.format(), QByteArray("jpeg"));
        QCOMPARE(reader.size(), session->document.render().size());
    }
    void unfinishedOcrHandoff() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        click("OCR");
        auto session = overlay->session();
        click("✅");
        QTRY_COMPARE(windows<EditorWindow>().size(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!session->document.state().ocr.isEmpty(), 10000);
        QCOMPARE(windows<EditorWindow>().first()->document(), &session->document);
    }
    void unfinishedTranslationHandoff() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        delay = 400;
        click("AI 翻译");
        QTRY_VERIFY_WITH_TIMEOUT(requests > 0, 10000);
        draw("矩形", {20, 10}, {100, 25});
        auto session = overlay->session();
        click("✅");
        QTRY_COMPARE(windows<EditorWindow>().size(), 1);
        QTRY_VERIFY(overlay.isNull());
        QTRY_VERIFY_WITH_TIMEOUT(!session->document.state().translations.isEmpty(), 5000);
        QCOMPARE(windows<EditorWindow>().first()->document(), &session->document);
        QCOMPARE(session->document.state().annotations.size(), 1);
    }
    void translationFailureAndCancel() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        responseStatus = 500;
        click("AI 翻译");
        QTRY_VERIFY_WITH_TIMEOUT(overlay->session()->message().contains("HTTP 500"), 10000);
        QVERIFY(windows<QMessageBox>().isEmpty());
        QVERIFY(overlay->session()->document.state().translations.isEmpty());
        draw("箭头", {20, 10}, {100, 20});
        QCOMPARE(overlay->session()->document.state().annotations.size(), 1);
        delay = 300;
        responseStatus = 200;
        click("AI 翻译");
        QTRY_COMPARE_WITH_TIMEOUT(requests, 2, 10000);
        click("❌");
        QTRY_VERIFY(overlay.isNull());
        QTest::qWait(350);
        QVERIFY(windows<EditorWindow>().isEmpty());
    }
    void quitWithPendingTranslation() {
        capture({20, 250, 760, 80});
        QVERIFY(overlay);
        delay = 500;
        click("AI 翻译");
        QTRY_VERIFY_WITH_TIMEOUT(requests > 0, 10000);
        application.reset();
        QTRY_VERIFY(overlay.isNull());
        QTest::qWait(550);
        QVERIFY(windows<EditorWindow>().isEmpty());
        QVERIFY(windows<SelectionOverlay>().isEmpty());
    }
};

int main(int argc, char **argv) {
    QTemporaryDir config;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    qputenv("XDG_CACHE_HOME", config.path().toUtf8());
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("QT_QPA_PLATFORMTHEME", "generic");
    qputenv("QT_XCB_GL_INTEGRATION", "none");
    qputenv("QT_USE_PORTAL", "0");
    qputenv("SNAPLING_TEST_X11", "1");
#ifdef SNAPLING_HAVE_TESSERACT
    qputenv("SNAPLING_OCR_TEST_ENGINE", "tesseract");
#endif
    qputenv("XDG_SESSION_TYPE", "x11");
    XInitThreads();
    QApplication app(argc, argv);
    Q_INIT_RESOURCE(resources);
    app.setApplicationName("SnapLingQuickEditTest");
    app.setQuitOnLastWindowClosed(false);
    TestQuickEdit test;
    return QTest::qExec(&test, argc, argv);
}
#include "TestQuickEdit.moc"
