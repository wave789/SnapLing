#include "EditorWindow.h"
#include "editor/AnnotationTools.h"
#include "PinWindow.h"
#include "image/ImageProcessor.h"
#include "ToolIcons.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHash>
#include <QMessageBox>
#include <QRegularExpression>
#include <QLabel>
#include <QShortcut>
#include <QScrollArea>
#include <QScreen>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QStyle>
#include <QtConcurrent>
namespace SnapLing {
EditorWindow::EditorWindow(QImage image, Settings &s, ProviderConfig &c)
    : EditorWindow(std::make_shared<EditorSession>(std::move(image), s, c)) {}
EditorWindow::EditorWindow(std::shared_ptr<EditorSession> session)
    : editing(std::move(session)), settings(editing->settings),
      doc(editing->document) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle("SnapLing · 截图编辑");
    const auto available = QGuiApplication::primaryScreen()->availableGeometry().size() - QSize(32, 32);
    resize(QSize(1180, 780).boundedTo(available));
    auto *scroll = new QScrollArea;
    canvas = new Canvas(&doc);
    scroll->setWidget(canvas);
    scroll->setWidgetResizable(true);
    setCentralWidget(scroll);
    auto *tools = addToolBar("标注工具");
    tools->setMovable(false);
    addAnnotationTools(tools, canvas, true);
    addToolBarBreak();
    auto *history = addToolBar("历史与旋转");
    history->setMovable(false);
    auto historyAction = [&](QString name, ToolIcon icon, auto fn, QKeySequence shortcut = {}) {
        auto *a = history->addAction(toolIcon(icon), name);
        a->setToolTip(shortcut.isEmpty()
                          ? name
                          : name + " (" + shortcut.toString(QKeySequence::NativeText) + ")");
        connect(a, &QAction::triggered, this, fn);
        if (!shortcut.isEmpty())
            a->setShortcut(shortcut);
        return a;
    };
    auto *undo = historyAction("撤销", ToolIcon::Undo, [this] { doc.undo(); }, QKeySequence::Undo);
    auto *redo = historyAction("重做", ToolIcon::Redo, [this] { doc.redo(); },
                               QKeySequence("Ctrl+Shift+Z"));
    auto *rotate = historyAction(
        "顺时针旋转 90°", ToolIcon::Rotate,
        [this] { doc.change([](auto &s) { s.rotation = (s.rotation + 90) % 360; }); });
    undo->setObjectName("advancedUndo");
    redo->setObjectName("advancedRedo");
    rotate->setObjectName("advancedRotate");
    configureIconToolbar(history);
    connect(&doc, &Document::changed, this, [this, undo, redo] {
        undo->setEnabled(doc.canUndo());
        redo->setEnabled(doc.canRedo());
    });
    undo->setEnabled(doc.canUndo());
    redo->setEnabled(doc.canRedo());
    actions = addToolBar("截图操作");
    actions->setMovable(false);
    auto action = [&](QString name, auto fn, QKeySequence shortcut = {}) {
        auto *a = actions->addAction(name);
        connect(a, &QAction::triggered, this, fn);
        if (!shortcut.isEmpty())
            a->setShortcut(shortcut);
        return a;
    };
    action("恢复裁剪", [this] { doc.change([this](auto &s) { s.crop = doc.original().rect(); }); });
    action("水平翻转", [this] { doc.change([](auto &s) { s.flipH = !s.flipH; }); });
    action("垂直翻转", [this] { doc.change([](auto &s) { s.flipV = !s.flipV; }); });
    actions->addSeparator();
    action("OCR", [this] { runOcr(); }, QKeySequence("Ctrl+Shift+O"));
    auto *translation = action("原地翻译", [this] { translate(); });
    translation->setIcon(toolIcon(ToolIcon::Translate));
    translation->setCheckable(true);
    auto *translationButton = qobject_cast<QToolButton *>(actions->widgetForAction(translation));
    translationButton->setObjectName("translationButton");
    translationButton->setAccessibleName("原地翻译");
    auto updateTranslation = [translation, translationButton](bool enabled) {
        translation->setChecked(enabled);
        translation->setToolTip(enabled ? "取消翻译，恢复原图" : "原地翻译");
        translationButton->setToolTip(translation->toolTip());
        translationButton->setProperty("translationActive", enabled);
        translationButton->style()->unpolish(translationButton);
        translationButton->style()->polish(translationButton);
        translationButton->update();
    };
    connect(editing.get(), &EditorSession::translationStateChanged, this, updateTranslation);
    connect(translation, &QAction::triggered, this, [this, updateTranslation] {
        updateTranslation(editing->isTranslationEnabled());
    });
    updateTranslation(editing->isTranslationEnabled());
    auto *panel = new QComboBox;
    panel->addItems({"译文背景：自动", "译文背景：纯色"});
    panel->setAccessibleName("译文背景");
    panel->setToolTip("自动模式使用文字周围的背景色；纯色模式使用浅色或深色底板遮盖原文。");
    auto *panelAction = actions->addWidget(panel);
    auto syncPanel = [this, panel, panelAction] {
        const auto &state = doc.state();
        panel->setCurrentIndex(state.panel ? 1 : 0);
        panelAction->setVisible(state.translationMode != 0 &&
                                std::any_of(state.translations.cbegin(), state.translations.cend(), rendersTranslation));
    };
    connect(&doc, &Document::changed, this, syncPanel);
    syncPanel();
    connect(panel, qOverload<int>(&QComboBox::activated), this,
            [this](int i) { doc.change([i](auto &s) { s.panel = i == 1; }); });
    cancelAction = action("取消任务", [this] {
        editing->cancel();
    });
    cancelAction->setEnabled(editing->task() != EditorSession::Task::Idle || editing->awaitingApproval());
    addToolBarBreak();
    output = addToolBar("输出");
    output->setMovable(false);
    auto outputAction = [&](QString name, auto fn, QKeySequence shortcut = {}) {
        auto *a = output->addAction(name);
        connect(a, &QAction::triggered, this, fn);
        a->setShortcut(shortcut);
        return a;
    };
    auto *copyAction = outputAction("复制", [this] { copy(); }, QKeySequence::Copy);
    copyAction->setToolTip("Ctrl+C：复制所选文字；没有文字选区时复制图片");
    outputAction("保存图片", [this] { saveImage(); }, QKeySequence::Save);
    outputAction("保存可编辑副本", [this] { saveProject(); }, QKeySequence("Ctrl+Shift+S"))
        ->setToolTip("保存原图、标注和译文为 .snapling 文件。用 SnapLing 重新打开可继续编辑标注。");
    outputAction("复制文件路径", [this] {
        if (savedPath.isEmpty())
            saveImage();
        if (!savedPath.isEmpty())
            QApplication::clipboard()->setText(savedPath);
    });
    outputAction("钉在桌面", [this] {
        // 与选框使用相同的图像与文字快照，提交尚在输入的标注。
        canvas->finishTextEdit(true);
        auto *pin = new PinWindow(doc, screen());
        pin->show();
    })
        ->setToolTip("将当前图片钉为独立浮窗；置顶效果取决于桌面环境。");
    outputAction("二维码识别", [this] {
        QString error;
        auto result = decodeQr(doc.render(), error);
        QMessageBox::information(this, "二维码识别",
                                 error.isEmpty() ? (result.isEmpty() ? "未识别到二维码" : result.join("\n\n"))
                                                 : error);
        if (!result.isEmpty())
            QApplication::clipboard()->setText(result.join('\n'));
    });
    outputAction("隐私打码建议", [this] { sensitive(); });
    outputAction("搜索选中文字", [this] {
        auto text = canvas->selectedText();
        if (!text.isEmpty())
            QDesktopServices::openUrl(QUrl("https://www.google.com/search?q=" +
                                           QString::fromLatin1(QUrl::toPercentEncoding(text))));
    });
    outputAction("设置", [this] { emit settingsRequested(); });
    updateCommandBarColors();
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this, &QWidget::close);
    auto *zoom = new QLabel;
    zoom->setAccessibleName("画布缩放比例");
    zoom->setToolTip("图像像素与屏幕物理像素一一对应时为 100%");
    statusBar()->addPermanentWidget(zoom);
    auto showZoom = [zoom](int percent) { zoom->setText(QString("缩放 %1%").arg(percent)); };
    connect(canvas, &Canvas::zoomChanged, this, showZoom);
    showZoom(canvas->zoomPercent());
    connect(canvas, &Canvas::copyRequested, this, &EditorWindow::copy);
    connect(canvas, &Canvas::status, this, [this](QString m) { statusBar()->showMessage(m, 8000); });
    connect(editing.get(), &EditorSession::statusChanged, this, [this](QString message, bool) {
        statusBar()->showMessage(message);
    });
    connect(editing.get(), &EditorSession::taskChanged, this, [this] {
        cancelAction->setEnabled(editing->task() != EditorSession::Task::Idle || editing->awaitingApproval());
    });
    connect(editing.get(), &EditorSession::imageSaved, this, [this](QString path) { savedPath = path; });
    connect(editing.get(), &EditorSession::translationApprovalRequested,
            this, &EditorWindow::requestTranslationApproval);
    if (editing->awaitingApproval())
        QTimer::singleShot(0, this, [this] { requestTranslationApproval(editing->translationEndpoint()); });
    savedPath = editing->savedPath();
    statusBar()->showMessage(editing->message().isEmpty()
        ? "拖动标注移动，拖动手柄调整大小，双击文字修改。Alt 可在标注上绘图，滚轮缩放。"
        : editing->message());
}
void EditorWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
        updateCommandBarColors();
}
void EditorWindow::updateCommandBarColors() {
    if (!actions || !output)
        return;
    // 原生样式可能为文字按钮单独绘制底色，让这两排按钮直接使用编辑器的浅色背景。
    const bool light = QApplication::palette().window().color().lightness() >= 128;
    const QString sheet = light ? QStringLiteral(
        "QToolBar{background:palette(window);border:0}"
        "QToolButton{background:transparent;color:#1c2535;border:1px solid transparent;"
        "border-radius:4px;padding:5px}"
        "QToolButton:hover{background:#e5ebf2;color:#1c2535}"
        "QToolButton:pressed{background:#d6e0eb;color:#1c2535}"
        "QToolButton:checked{background:#ceeade;color:#134735;border-color:#9fcbb9}"
        "QToolButton:disabled{background:transparent;color:#667282}"
        "QComboBox,QComboBox QAbstractItemView,QMenu{background:#fff;color:#1c2535;"
        "selection-background-color:#ceeade;selection-color:#134735;border:1px solid #cbd3de}"
        "QComboBox{padding:3px}"
        "QMenu::item:selected{background:#ceeade;color:#134735}")
        : QStringLiteral("QToolButton[translationActive=\"true\"]{background:#08b783;border-radius:5px}");
    for (auto *bar : {actions, output})
        if (bar->styleSheet() != sheet)
            bar->setStyleSheet(sheet);
}
EditorWindow::~EditorWindow() {
    disconnect(editing.get(), nullptr, this, nullptr);
    disconnect(&doc, nullptr, this, nullptr);
    canvas->finishTextEdit(true);
    delete canvas;
    canvas = nullptr;
}
void EditorWindow::requestTranslationApproval(QString endpoint) {
    auto *dialog = new QMessageBox(QMessageBox::Question, "翻译内容发送确认",
        "允许将 OCR 文字发送到该服务？\n" + QUrl(endpoint).adjusted(
            QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment).toString(),
        QMessageBox::Yes | QMessageBox::No, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::NonModal);
    connect(dialog, &QMessageBox::finished, editing.get(), [session = editing](int result) {
        session->approveTranslation(result == QMessageBox::Yes);
    });
    dialog->show();
}
void EditorWindow::runOcr(bool thenTranslate) {
    canvas->setTool(Tool::Ocr);
    editing->runOcr(thenTranslate);
}
void EditorWindow::translate() {
    editing->toggleTranslation(canvas->selectedLines());
}
void EditorWindow::copy() {
    const auto selected = canvas->selectedLines();
    if (selected.isEmpty()) {
        editing->copyImage();
    } else if (editing->isTranslationEnabled()) {
        QHash<QString, QString> translated;
        for (const auto &unit : doc.state().translations)
            if (unit.status == "done")
                translated.insert(unit.id, unit.target);
        QStringList text;
        for (const auto &line : selected)
            if (translated.contains(line.id))
                text << translated.value(line.id);
        QApplication::clipboard()->setText(
            text.isEmpty() ? canvas->selectedText() : text.join('\n'));
    } else {
        QApplication::clipboard()->setText(canvas->selectedText());
    }
    statusBar()->showMessage("已复制", 3000);
    if (settings.value("general/closeAfterCopy", false).toBool())
        close();
}
void EditorWindow::saveImage() {
    canvas->finishTextEdit(true);
    editing->requestSave(this);
}
void EditorWindow::saveProject() {
    canvas->finishTextEdit(true);
    QFileDialog dialog(this, "保存可编辑副本");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter("SnapLing 可编辑副本 (*.snapling)");
    dialog.setDefaultSuffix("snapling");
    if (!dialog.exec())
        return;
    const auto path = dialog.selectedFiles().value(0);
    if (path.isEmpty())
        return;
    auto source = doc.original();
    auto state = doc.state();
    auto *w = new QFutureWatcher<QString>(this);
    connect(w, &QFutureWatcher<QString>::finished, this, [this, w] {
        auto error = w->result();
        w->deleteLater();
        if (!error.isEmpty())
            QMessageBox::warning(this, "保存可编辑副本失败", error);
        else
            statusBar()->showMessage("已保存可编辑副本", 4000);
    });
    w->setFuture(QtConcurrent::run([source, state, path] {
        Document d(source);
        d.change([state](auto &s) { s = state; });
        QString error;
        d.saveProject(path, error);
        return error;
    }));
}
bool EditorWindow::loadProject(QString path) {
    QString error;
    if (!doc.loadProject(path, error)) {
        QMessageBox::warning(this, "打开可编辑副本失败", error);
        return false;
    }
    return true;
}
void EditorWindow::sensitive() {
    if (doc.state().ocr.isEmpty()) {
        runOcr();
        return;
    }
    QRegularExpression regex(
        "(?:1[3-9][0-9]{9}|[\\w.+-]+@[\\w.-]+\\.[A-Za-z]{2,}|(?:[0-9]{1,3}\\.){3}[0-9]{1,3})");
    QVector<QRectF> boxes;
    for (auto line : doc.state().ocr)
        if (regex.match(line.text).hasMatch())
            boxes << line.box;
    if (boxes.isEmpty()) {
        QMessageBox::information(this, "隐私建议", "未发现手机号、邮箱或 IP。你仍可手工打码。");
        return;
    }
    if (QMessageBox::question(this, "确认打码",
                              QString("发现 %1 行可能包含敏感信息，是否对这些行打码？").arg(boxes.size())) !=
        QMessageBox::Yes)
        return;
    doc.change([boxes](auto &s) {
        for (auto b : boxes) {
            Annotation a;
            a.tool = Tool::Mosaic;
            a.width = 6;
            a.points << b.topLeft() << b.bottomRight();
            s.annotations << a;
        }
    });
}
} // namespace SnapLing
