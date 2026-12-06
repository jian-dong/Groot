#pragma once

#include <QColor>

#include <functional>

class QWidget;

namespace WorkbenchTheme
{
struct Colors
{
    QColor window;
    QColor panel;
    QColor text;
    QColor accent;
    QColor canvas;
    QColor node;
    QColor connection;
};

Colors savedColors();
void applyPalette(const Colors& colors);
void edit(QWidget* parent, const std::function<void(const Colors&)>& preview);
}  // namespace WorkbenchTheme
