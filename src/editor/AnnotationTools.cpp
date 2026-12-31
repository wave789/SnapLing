#include "AnnotationTools.h"
#include "Canvas.h"
#include "ui/ToolIcons.h"
#include <QActionGroup>
#include <QColorDialog>
#include <QComboBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QSignalBlocker>
#include <QFontDialog>
#include <QSpinBox>
#include <QToolBar>
#include <QToolButton>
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
 * @brief 在即时工具栏里放一个带边框的小组。
 * @param bar 接收小组的工具栏。
 * @param name 用来给小组设置样式的对象名。
 * @return 小组的布局，调用方把同一个属性的控件加进去。
 * @details 例如先给线宽建一个小组，再把图标、数值和展开按钮排在一起，
 * 它们会共享边框和内边距。
 */
static QHBoxLayout *addPropertyGroup(QToolBar *bar, const char *name) {
    auto *group = new QWidget(bar);
    group->setObjectName(name);
    group->setAttribute(Qt::WA_StyledBackground);
    auto *layout = new QHBoxLayout(group);
    layout->setContentsMargins(5, 2, 3, 2);
    layout->setSpacing(3);
    bar->addWidget(group);
    return layout;
}

/**
 * @brief 在小组里放一个尺寸统一的图标按钮。
 * @param layout 小组的布局。
 * @param icon 要显示的符号。
 * @param label 提示和读屏名称。
 * @return 已加入布局的按钮，调用方接上操作。
 * @details 例如给不透明度放一个减号，点它时保留数值输入框的焦点，
 * 用户可以继续用键盘改数值。
 */
static QToolButton *addPropertyButton(QHBoxLayout *layout, ToolIcon icon,
                                      const QString &label) {
    auto *button = new QToolButton(layout->parentWidget());
    button->setProperty("annotationPropertyButton", true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(22, 24);
    button->setIconSize({16, 16});
    button->setIcon(toolIcon(icon, true));
    button->setToolTip(label);
    button->setAccessibleName(label);
    layout->addWidget(button);
    return button;
}

/**
 * @brief 把正在使用的绘图或文字样式接到工具栏控件上。
 * @param bar 放颜色和尺寸控件的工具栏。
 * @param canvas 提供默认样式和已选标注样式的画布。
 * @param compact 为真时，仅在有可调样式时显示独立的属性栏。
 * @details 例如切到文字时，先读取文字字体，把「线宽」换成「字号」，
 * 再更新图标和数值。读回样式时拦住控件信号，避免切工具也写入撤销记录。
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
    const auto colorIcon = compact ? toolIcon(ToolIcon::Palette, true)
                                   : toolIcon(ToolIcon::Style);
    auto *custom = bar->addAction(colorIcon, "自定义颜色…");
    QObject::connect(custom, &QAction::triggered, canvas, [canvas] {
        const auto color = QColorDialog::getColor(canvas->color(), canvas, "自定义标注颜色");
        if (color.isValid())
            canvas->setColor(color);
    });
    auto *colorDivider = compact ? bar->addSeparator() : nullptr;
    auto *sizeLabel = new QLabel;
    sizeLabel->setObjectName("annotationSizeLabel");
    QLabel *sizeIcon = nullptr;
    QToolButton *presets = nullptr;
    auto *size = new QComboBox;
    size->setEditable(true);
    size->setInsertPolicy(QComboBox::NoInsert);
    size->setMinimumContentsLength(3);
    auto *range = new QIntValidator(1, 50, size);
    size->setValidator(range);
    if (compact) {
        auto *row = addPropertyGroup(bar, "annotationSizeGroup");
        sizeIcon = new QLabel(row->parentWidget());
        sizeIcon->setFixedSize(16, 16);
        row->addWidget(sizeIcon);
        row->addWidget(sizeLabel);
        size->setObjectName("annotationSize");
        const auto digitsWidth = size->fontMetrics().horizontalAdvance("000");
        size->setFixedWidth(qMax(36, digitsWidth + 10));
        size->lineEdit()->setAlignment(Qt::AlignCenter);
        row->addWidget(size);
        presets = addPropertyButton(row, ToolIcon::ChevronDown, "预设");
        presets->setObjectName("annotationSizePresets");
        QObject::connect(presets, &QToolButton::clicked, size, &QComboBox::showPopup);
    } else {
        bar->addWidget(sizeLabel);
        bar->addWidget(size);
    }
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
    QToolButton *lessOpacity = nullptr;
    QToolButton *moreOpacity = nullptr;
    opacity->setRange(5, 100);
    opacity->setSingleStep(5);
    opacity->setSuffix("%");
    opacity->setAccessibleName("标注不透明度");
    if (compact) {
        auto *row = addPropertyGroup(bar, "annotationOpacityGroup");
        auto *icon = new QLabel(row->parentWidget());
        icon->setFixedSize(16, 16);
        icon->setPixmap(toolIcon(ToolIcon::Opacity, true).pixmap(
            icon->size(), icon->devicePixelRatioF()));
        row->addWidget(icon);
        row->addWidget(new QLabel("不透明度", row->parentWidget()));
        lessOpacity = addPropertyButton(row, ToolIcon::Minus, "降低不透明度");
        lessOpacity->setObjectName("annotationOpacityDown");
        lessOpacity->setAutoRepeat(true);
        opacity->setObjectName("annotationOpacity");
        opacity->setButtonSymbols(QAbstractSpinBox::NoButtons);
        opacity->setAlignment(Qt::AlignCenter);
        opacity->setFixedWidth(
            qMax(43, opacity->fontMetrics().horizontalAdvance("100%") + 10));
        row->addWidget(opacity);
        moreOpacity = addPropertyButton(row, ToolIcon::Plus, "提高不透明度");
        moreOpacity->setObjectName("annotationOpacityUp");
        moreOpacity->setAutoRepeat(true);
        QObject::connect(lessOpacity, &QToolButton::clicked,
                         opacity, &QSpinBox::stepDown);
        QObject::connect(moreOpacity, &QToolButton::clicked,
                         opacity, &QSpinBox::stepUp);
    } else {
        opacity->setPrefix("不透明度 ");
        bar->addWidget(opacity);
    }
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
            colorDivider->setVisible(!redact);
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
        const bool number = style.tool == Tool::Number;
        const QString label = text ? "字号" : redact ? "颗粒" : number ? "大小" : "线宽";
        sizeLabel->setText(label);
        size->setAccessibleName(label);
        size->setToolTip(label + "（像素），可选择预设或输入数值");
        size->setCurrentText(QString::number(text ? qMax(1, style.font.pixelSize()) : qRound(style.width)));
        size->setEnabled(applicable);
        opacity->setValue(qRound(100 * style.opacity));
        opacity->setEnabled(applicable);
        if (compact) {
            const auto glyph = text ? ToolIcon::Text : redact ? ToolIcon::Mosaic
                : number ? ToolIcon::Number : ToolIcon::StrokeWidth;
            sizeIcon->setPixmap(toolIcon(glyph, true).pixmap(
                sizeIcon->size(), sizeIcon->devicePixelRatioF()));
            presets->setToolTip(label + "预设");
            presets->setAccessibleName(presets->toolTip());
            const auto value = opacity->value();
            lessOpacity->setEnabled(applicable && value > opacity->minimum());
            moreOpacity->setEnabled(applicable && value < opacity->maximum());
        }
    };
    QObject::connect(canvas, &Canvas::styleChanged, bar, sync);
    sync();
    if (compact) {
        configureIconToolbar(bar, true);
        bar->setStyleSheet(bar->styleSheet() + QStringLiteral(
            "QWidget#annotationSizeGroup,QWidget#annotationOpacityGroup{"
            "background:#292f39;border:1px solid #434e5f;border-radius:6px}"
            "#annotationSizeGroup QLabel,#annotationOpacityGroup QLabel{"
            "background:transparent;color:#e2e8f0}"
            "QComboBox#annotationSize,QSpinBox#annotationOpacity{"
            "background:#1d222a;color:#f7faff;border:1px solid #465265;"
            "border-radius:4px;padding:2px}"
            "QComboBox#annotationSize::drop-down{width:0;border:0}"
            "QComboBox#annotationSize::down-arrow{image:none;width:0;height:0}"
            "QComboBox#annotationSize QAbstractItemView{background:#292f39;"
            "color:#f7faff;border:1px solid #465265;"
            "selection-background-color:#235643}"
            "#annotationSize QLineEdit,#annotationOpacity QLineEdit{"
            "background:transparent;color:#f7faff;border:0;padding:0}"
            "#annotationSize:focus,#annotationOpacity:focus{border-color:#3fcf9b}"
            "QToolButton[annotationPropertyButton=true]{padding:0;"
            "background:transparent;border:0;border-radius:4px}"
            "QToolButton[annotationPropertyButton=true]:hover{background:#424e60}"
            "QToolButton[annotationPropertyButton=true]:pressed{background:#1e5042}"));
    }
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
