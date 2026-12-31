#pragma once
#include "ui/Appearance.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QListWidget>
#include <QMenu>
#include <QSlider>
#include <QVariantAnimation>
#include <functional>
#include <initializer_list>
#include <vector>

class QLabel;

namespace ui {
class CapsuleSwitch final : public QWidget {
public:
    struct Choice {
        int id;
        QString label, icon;
    };
    CapsuleSwitch(const QString& name, std::initializer_list<Choice> choices, int selected, bool iconsOnly,
                  QWidget* parent = nullptr);
    QButtonGroup* group() { return &group_; }
    int value() const { return group_.checkedId(); }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    class Segment;
    QRectF indicator() const;
    QButtonGroup group_;
    QVariantAnimation motion_;
    qreal position_ = 0;
    bool iconsOnly_;
};

class TrayMenu final : public QMenu {
public:
    explicit TrayMenu(QWidget* parent);

protected:
    void paintEvent(QPaintEvent*) override;
};

class Button : public QAbstractButton {
public:
    enum Style { Tool, Close, Link, Primary, Secondary };
    Button(const QString& name, QString symbol, const QString& text, Style style, QWidget* parent = nullptr);
    void setSymbol(QString name);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString symbol_;
    Style style_;
};
class PickerMenu;
class SourceButton final : public QAbstractButton {
public:
    explicit SourceButton(QWidget* parent);
    void setDevices(std::vector<Entry> rows, const ar::Id& selected);
    void setLevel(float value);
    void openMenu();
    void closeMenu();
    bool expanded() const;
    std::function<void(const ar::Id&)> onChoose;
    std::function<void(qreal)> onExpansion;

protected:
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent*) override;

private:
    std::vector<Entry> items_;
    int current_ = -1;
    float level_ = 0;
    PickerMenu* menu_;
};
class VolumeSlider final : public QSlider {
public:
    explicit VolumeSlider(QWidget* parent);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

private:
    void slide(int x);
};
class OutputRow final : public QCheckBox {
public:
    explicit OutputRow(Entry entry, QWidget* parent);
    void updateState(bool selected, int level, QString status, bool live, bool warning);
    std::function<void()> onRetry, onMute;
    std::function<void(int)> onLevel;
    const Entry entry;

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool hitButton(const QPoint& p) const override;

private:
    QWidget* volume_;
    Button* mute_;
    Button* retry_;
    VolumeSlider* slider_;
    QLabel* percent_;
    QRect nameRect_, statusRect_;
    QString status_;
    bool live_ = false, warning_ = false;
    int level_ = -1;
    void layoutControls();
};
} // namespace ui
