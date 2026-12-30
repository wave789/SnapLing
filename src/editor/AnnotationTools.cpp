#include "AnnotationTools.h"
#include "Canvas.h"
#include "ui/ToolIcons.h"
#include <QActionGroup>
#include <QColorDialog>
#include <QComboBox>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QSignalBlocker>
#include <QFontDialog>
#include <QSpinBox>
#include <QToolBar>
#include <tuple>

namespace SnapLing {
static QIcon colorSwatch(QColor color) {
    QPixmap pixels(32, 32);
    pixels.fill(Qt::transparent);
    QPainter p(&pixels);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor("#89929c"), 1.5));
    p.setBrush(color);
    p.drawEllipse(QRectF(4, 4, 24, 24));
    return QIcon(pixels);
}
/**
 * @brief 把正在使用的绘图或文字样式接到工具栏控件上。
 * @param bar 放颜色和尺寸控件的工具栏。
 * @param canvas 提供默认样式和已选标注样式的画布。
 * @param compact 为真时，仅在有可调样式时显示独立的属性栏。
 * @details 例如切到文字时，先读取文字字体，把「线宽」换成「字号」，
 * 再更新控件。读回样式时拦住控件信号，避免切工具也写入撤销记录。
 */
void addAnnotationProperties(QToolBar *bar, Canvas *canvas, bool compact) {
    QList<QAction *> colors;
    const QList<QPair<QString, QColor>> palette{
        {"红", QColor("#ef4444")}, {"绿", QColor("#16a34a")}, {"蓝", QColor("#2563eb")},
        {"黄", QColor("#facc15")}, {"黑", Qt::black}, {"白", Qt::white}};
    for (const auto &[name, color] : palette) {
        auto *action = bar->addAction(colorSwatch(color), name + "色");
        action->setCheckable(true);
        action->setData(color);
        QObject::connect(action, &QAction::triggered, canvas, [canvas, color] { canvas->setColor(color); });
        colors << action;
    }
    const auto colorIcon = compact ? toolIcon(ToolIcon::Style, true)
                                   : toolIcon(ToolIcon::Style);
    auto *custom = bar->addAction(colorIcon, "自定义颜色…");
    QObject::connect(custom, &QAction::triggered, canvas, [canvas] {
        const auto color = QColorDialog::getColor(canvas->color(), canvas, "自定义标注颜色");
        if (color.isValid())
            canvas->setColor(color);
    });
    auto *sizeLabel = new QLabel;
    bar->addWidget(sizeLabel);
    auto *size = new QComboBox;
    size->setEditable(true);
    size->setInsertPolicy(QComboBox::NoInsert);
    size->setMinimumContentsLength(3);
    auto *range = new QIntValidator(1, 50, size);
    size->setValidator(range);
    bar->addWidget(size);
    auto applySize = [canvas, size] {
        if (!size->lineEdit()->hasAcceptableInput())
            return;
        const auto value = size->currentText().toInt();
        const auto &style = canvas->currentStyle();
        if (style.tool == Tool::Text) {
            auto font = style.font;
            if (font.pixelSize() != value) {
                font.setPixelSize(value);
                canvas->setFont(font);
            }
        } else if (style.width != value)
            canvas->setWidth(value);
    };
    QObject::connect(size, &QComboBox::activated, canvas, applySize);
    QObject::connect(size->lineEdit(), &QLineEdit::editingFinished, canvas, applySize);
    auto *font = compact ? bar->addAction(toolIcon(ToolIcon::Text, true), "字体…")
                         : bar->addAction("字体…");
    QObject::connect(font, &QAction::triggered, canvas, [canvas] {
        bool ok;
        auto f = QFontDialog::getFont(&ok, canvas->currentStyle().font, canvas, "标注字体");
        if (ok) {
            if (f.pixelSize() < 1)
                f.setPixelSize(qMax(1, qRound(f.pointSizeF() * canvas->logicalDpiY() / 72)));
            canvas->setFont(f);
        }
    });
    auto *opacity = new QSpinBox;
    opacity->setRange(5, 100);
    opacity->setSingleStep(5);
    opacity->setPrefix("不透明度 ");
    opacity->setSuffix("%");
    opacity->setAccessibleName("标注不透明度");
    bar->addWidget(opacity);
    QObject::connect(opacity, &QSpinBox::valueChanged, canvas, [canvas](int value) {
        canvas->setOpacity(value / 100.);
    });
    auto sync = [=] {
        const auto &style = canvas->currentStyle();
        const bool text = style.tool == Tool::Text;
        const bool redact = style.tool == Tool::Mosaic || style.tool == Tool::Blur;
        const bool applicable = style.tool != Tool::Select && style.tool != Tool::Crop &&
                                style.tool != Tool::Ocr && style.tool != Tool::Picker;
        for (auto *action : colors) {
            const bool matches = action->data().value<QColor>() == style.color;
            action->setChecked(applicable && !redact && matches);
            action->setEnabled(applicable && !redact);
            if (compact)
                action->setVisible(!redact);
        }
        custom->setEnabled(applicable && !redact);
        if (compact) {
            custom->setVisible(!redact);
            bar->setVisible(applicable);
        }
        font->setVisible(text);
        const QSignalBlocker blockSize(size), blockOpacity(opacity);
        const bool highlight = style.tool == Tool::Highlighter;
        if (size->count() == 0 || size->property("textSize").toBool() != text ||
            size->property("highlightSize").toBool() != highlight) {
            size->setProperty("textSize", text);
            size->setProperty("highlightSize", highlight);
            size->clear();
            size->addItems(text ? QStringList{"16", "24", "32", "48"} :
                           highlight ? QStringList{"3", "5", "8", "12"} : QStringList{"1", "3", "6", "10"});
            range->setTop(text ? 512 : 50);
        }
        const QString label = text ? "字号" : redact ? "颗粒" : style.tool == Tool::Number ? "大小" : "线宽";
        sizeLabel->setText(label);
        size->setAccessibleName(label);
        size->setToolTip(label + "（像素），可选择预设或输入数值");
        size->setCurrentText(QString::number(text ? qMax(1, style.font.pixelSize()) : qRound(style.width)));
        size->setEnabled(applicable);
        opacity->setValue(qRound(100 * style.opacity));
        opacity->setEnabled(applicable);
    };
    QObject::connect(canvas, &Canvas::styleChanged, bar, sync);
    sync();
    if (compact)
        configureIconToolbar(bar, true);
}

/**
 * @brief 放置标注工具，并让按钮跟随画布当前工具。
 * @param toolbar 放工具按钮的工具栏。
 * @param canvas 接收工具切换的画布。
 * @param advanced 为真时添加高级编辑工具和同排样式控件。
 * @details 例如即时编辑点箭头时，按钮先切换画布工具并交还焦点，
 * 画布再通知下方属性栏显示箭头的颜色和线宽。
 */
void addAnnotationTools(QToolBar *toolbar, Canvas *canvas, bool advanced) {
    auto *group = new QActionGroup(toolbar);
    QList<std::tuple<QString, Tool, ToolIcon>> tools{
        {"选择", Tool::Select, ToolIcon::Select}, {"矩形", Tool::Rectangle, ToolIcon::Rectangle},
        {"椭圆", Tool::Ellipse, ToolIcon::Ellipse}, {"直线", Tool::Line, ToolIcon::Line},
        {"箭头", Tool::Arrow, ToolIcon::Arrow}, {"画笔", Tool::Pen, ToolIcon::Pen},
        {"荧光", Tool::Highlighter, ToolIcon::Highlighter}, {"文字", Tool::Text, ToolIcon::Text},
        {"序号", Tool::Number, ToolIcon::Number}, {"马赛克", Tool::Mosaic, ToolIcon::Mosaic}};
    if (advanced) {
        tools.append({"裁剪", Tool::Crop, ToolIcon::Crop});
        tools.append({"取色", Tool::Picker, ToolIcon::Picker});
    }
    for (const auto &[name, tool, icon] : tools) {
        if (!advanced && (tool == Tool::Select || tool == Tool::Highlighter))
            continue;
        const auto image = advanced ? toolIcon(icon) : toolIcon(icon, true);
        auto *action = toolbar->addAction(image, name);
        action->setCheckable(true);
        action->setChecked(tool == Tool::Select);
        action->setData(int(tool));
        group->addAction(action);
        QObject::connect(action, &QAction::triggered, canvas, [canvas, tool] {
            canvas->setTool(tool);
            canvas->setFocus();
        });
    }
    QObject::connect(canvas, &Canvas::toolChanged, group, [group](Tool tool) {
        group->setExclusive(false);
        for (auto *action : group->actions())
            action->setChecked(action->data().toInt() == int(tool));
        group->setExclusive(true);
    });
    if (advanced) {
        toolbar->addSeparator();
        addAnnotationProperties(toolbar, canvas, false);
    }
    configureIconToolbar(toolbar, !advanced);
}
} // namespace SnapLing
