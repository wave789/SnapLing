#pragma once
class QToolBar;
namespace SnapLing {
class Canvas;
void addAnnotationTools(QToolBar *toolbar, Canvas *canvas, bool advanced);
void addAnnotationProperties(QToolBar *bar, Canvas *canvas, bool compact);
} // namespace SnapLing
