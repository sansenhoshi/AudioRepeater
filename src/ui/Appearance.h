#pragma once
#include "AudioEngine.h"
#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPainter>
#include <QWidget>

namespace ui {
enum class ThemeMode { System, Light, Dark };
struct Theme {
    bool dark = false, contrast = false;
    QColor window, soft, hover, text, sub, line, stroke, action, active, onAction, accentBg, source, sourceEdge,
        positive, signal, warning, danger, popup, chosen;
};
const Theme& theme();
bool animationsEnabled();
void applyTheme(ThemeMode mode);
QFont font(int px, QFont::Weight weight = QFont::Normal);
void glyph(QPainter& p, const QString& name, QRectF box, QColor color);
QIcon appIcon();
void panel(QPainter& p, QRectF rect, qreal radius, QColor bg, QColor border = Qt::transparent, qreal width = 1);
void label(QPainter& p, QRect rect, const QString& text, const QFont& font, QColor color,
           Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter);

struct Entry {
    ar::Id id;
    QString name, detail, icon;
    bool isDefault = false, available = true;
};
Entry display(const ar::Device& dev);
QString rate(unsigned hz);
QString errorText(const ar::Failure& failure);
} // namespace ui
