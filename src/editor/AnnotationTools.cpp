#include "AnnotationTools.h"
#include "Canvas.h"
#include "ui/ToolIcons.h"
#include <QApplication>
#include <QActionGroup>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QSignalBlocker>
#include <QFontDialog>
#include <QMenu>
#include <QSpinBox>
#include <QToolBar>
#include <QWidgetAction>
#include <tuple>

namespace SnapLing {
static void addProperties(QToolBar *toolbar, Canvas *canvas, bool dark) {
    QObject::connect(toolbar->addAction(toolIcon(ToolIcon::Style, dark), "颜色"), &QAction::triggered, canvas, [canvas] {
        const auto color = QColorDialog::getColor(canvas->color(), canvas);
        if (color.isValid())
            canvas->setColor(color);
    });
    auto *width = new QSpinBox(toolbar);
    width->setRange(1, 50);
    width->setValue(3);
    width->setPrefix("线宽 ");
    width->setAccessibleName("线宽");
    toolbar->addWidget(width);
    QObject::connect(width, qOverload<int>(&QSpinBox::valueChanged), canvas, &Canvas::setWidth);
    QObject::connect(toolbar->addAction(toolIcon(ToolIcon::Text, dark), "字体"), &QAction::triggered, canvas, [canvas] {
        bool accepted;
        auto font = QFontDialog::getFont(&accepted, canvas->currentStyle().font, canvas);
        if (accepted) {
            if (font.pixelSize() < 1)
                font.setPixelSize(qRound(font.pointSizeF() * 96 / 72));
            canvas->setFont(font);
        }
    });
    auto *opacity = new QDoubleSpinBox(toolbar);
    opacity->setRange(.05, 1);
    opacity->setSingleStep(.1);
    opacity->setValue(1);
    opacity->setPrefix("透明度 ");
    opacity->setAccessibleName("透明度");
    toolbar->addWidget(opacity);
    QObject::connect(opacity, qOverload<double>(&QDoubleSpinBox::valueChanged), canvas, &Canvas::setOpacity);
    QObject::connect(canvas, &Canvas::styleChanged, toolbar, [canvas, width, opacity] {
        const QSignalBlocker blockWidth(width), blockOpacity(opacity);
        width->setValue(qRound(canvas->currentStyle().width));
        opacity->setValue(canvas->currentStyle().opacity);
    });
    configureIconToolbar(toolbar, dark);
}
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
static void addAdvancedProperties(QToolBar *bar, Canvas *canvas) {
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
    auto *custom = bar->addAction(toolIcon(ToolIcon::Style), "自定义颜色…");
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
    auto *font = bar->addAction("字体…");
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
            action->setChecked(applicable && !redact && action->data().value<QColor>() == style.color);
            action->setEnabled(applicable && !redact);
        }
        custom->setEnabled(applicable && !redact);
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
}
void addAnnotationTools(QToolBar *toolbar, Canvas *canvas, bool advanced, bool compact) {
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
        auto *action = toolbar->addAction(compact ? toolIcon(icon, true) : toolIcon(icon), name);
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
    toolbar->addSeparator();
    if (compact) {
        auto *menu = new QMenu(toolbar);
        auto *properties = new QToolBar(menu);
        addProperties(properties, canvas, true);
        auto *content = new QWidgetAction(menu);
        content->setDefaultWidget(properties);
        menu->addAction(content);
        auto *style = toolbar->addAction(toolIcon(ToolIcon::Style, true), "颜色、线宽与字体");
        QObject::connect(style, &QAction::triggered, toolbar, [toolbar, style, menu] {
            const auto *button = toolbar->widgetForAction(style);
            menu->popup(button->mapToGlobal(QPoint(0, button->height() + 4)));
        });
    } else
        addAdvancedProperties(toolbar, canvas);
    configureIconToolbar(toolbar, compact);
}
} // namespace SnapLing
