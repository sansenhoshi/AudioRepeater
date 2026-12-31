#include "ui/Controls.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOption>
#include <QVariantAnimation>
#include <algorithm>
#include <cmath>

namespace ui {
namespace {
bool keyboardFocus(const QWidget* widget) {
    return widget->hasFocus() && widget->window()->testAttribute(Qt::WA_KeyboardFocusChange);
}
} // namespace
Button::Button(const QString& name, QString symbol, const QString& text, Style style, QWidget* parent)
    : QAbstractButton(parent), symbol_(std::move(symbol)), style_(style) {
    setText(text);
    setAccessibleName(name);
    if (text.isEmpty()) {
        setToolTip(name);
    }
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
}
void Button::setSymbol(QString name) {
    if (symbol_ != name) {
        symbol_ = std::move(name);
        update();
    }
}
QSize Button::sizeHint() const {
    if (style_ == Tool || style_ == Close) {
        return {34, 34};
    }
    int w = QFontMetrics(ui::font(style_ == Primary ? 15 : 13, QFont::DemiBold)).horizontalAdvance(text());
    if (!symbol_.isEmpty()) {
        w += 23;
    }
    if (style_ == Primary) {
        return {std::max(126, w + 40), 44};
    }
    return {w + (style_ == Link ? 14 : 22), 32};
}
void Button::paintEvent(QPaintEvent*) {
    const auto& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    bool hover = underMouse() && isEnabled();
    QColor bg = isDown() ? t.line : hover ? t.hover : Qt::transparent;
    QColor fg = t.sub, border = Qt::transparent;
    if (style_ == Primary) {
        bg = !isEnabled() ? t.line : isDown() || hover ? t.active : t.action;
        fg = isEnabled() ? t.onAction : t.sub;
    } else if (style_ == Secondary) {
        bg = hover ? t.chosen : t.accentBg;
        fg = t.action;
        border = t.sourceEdge;
    } else if (style_ == Close && hover) {
        bg = t.danger;
        fg = t.window;
    } else if (hover) {
        fg = t.text;
    }
    const bool focus = keyboardFocus(this);
    if (focus) {
        border = style_ == Primary ? t.text : t.action;
    }
    panel(p, rect(), style_ == Primary ? 9 : 7, bg, border, focus ? 2 : 1);
    const int size = style_ == Primary ? 17 : style_ == Link ? 16 : 19;
    auto f = ui::font(style_ == Primary ? 15 : 13,
                      (style_ == Primary || style_ == Secondary) ? QFont::DemiBold : QFont::Normal);
    const int tw = QFontMetrics(f).horizontalAdvance(text());
    const int iw = symbol_.isEmpty() ? 0 : size + (tw ? 7 : 0);
    int x = (width() - iw - tw) / 2;
    if (isDown()) {
        p.translate(0, 1);
    }
    if (iw) {
        glyph(p, symbol_, QRectF(x, (height() - size) * .5, size, size), fg);
    }
    if (tw) {
        label(p, QRect(x + iw, 0, tw + 2, height()), text(), f, fg);
    }
}

class DeviceDelegate final : public QStyledItemDelegate {
public:
    explicit DeviceDelegate(QObject* parent) : QStyledItemDelegate(parent) {}
    int chosen = -1;
    bool keyboard = false;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {200, 50}; }
    void paint(QPainter* painter, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        const auto& t = theme();
        auto& p = *painter;
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const QRect r = opt.rect.adjusted(0, 1, 0, -1);
        const bool selected = idx.row() == chosen;
        const bool enabled = opt.state & QStyle::State_Enabled;
        const bool hover = enabled && (opt.state & QStyle::State_MouseOver);
        const bool focused = keyboard && (opt.state & QStyle::State_Selected);
        panel(p, r, 8,
              selected ? t.chosen
              : hover  ? t.hover
                       : QColor(Qt::transparent),
              focused ? t.action : Qt::transparent, focused ? 2 : 1);
        const int mid = r.y() + r.height() / 2;
        const bool isDefault = idx.data(Qt::UserRole + 2).toBool();
        const bool narrow = r.width() < 490;
        const int x = r.left() + (narrow ? 47 : 74);
        const int right = r.right() - 38;
        const int center = r.x() + (narrow ? 23 : 35);
        const QString caption = enabled ? idx.data(Qt::UserRole + 1).toString() : QStringLiteral("已断开");
        auto primary = ui::font(narrow ? 14 : 15, selected ? QFont::DemiBold : QFont::Medium);
        auto secondary = ui::font(narrow ? 12 : 13);
        const int details =
            narrow ? 0 : std::min((right - x) * 2 / 5, QFontMetrics(secondary).horizontalAdvance(caption) + 4);
        const int room = right - x - details - (narrow ? 0 : 14);
        const QString text = idx.data().toString();
        const int name =
            std::min(room - (isDefault ? 61 : 0), QFontMetrics(primary).horizontalAdvance(text) + 2);
        const int y = narrow ? mid - 11 : mid;
        glyph(p, idx.data(Qt::UserRole).toString(), QRectF(center - 11, mid - 11, 22, 22),
              selected ? t.action : t.sub);
        label(p, {x, y - 13, name, 26}, text, primary, enabled ? t.text : t.sub);
        if (isDefault) {
            label(p, {x + name + 8, y - 13, 54, 26}, "系统默认", ui::font(12), selected ? t.action : t.sub);
        }
        if (narrow) {
            label(p, {x, mid, right - x, 22}, caption, secondary, enabled ? t.sub : t.warning);
        } else {
            label(p, {right - details, mid - 14, details, 28}, caption, secondary, enabled ? t.sub : t.warning,
                  Qt::AlignVCenter | Qt::AlignRight);
        }
        if (selected) {
            glyph(p, "tick", QRectF(r.right() - 28, mid - 9, 18, 18), t.action);
        }
        p.restore();
    }
};

class PickerMenu final : public QWidget {
public:
    explicit PickerMenu(SourceButton* anchor)
        : QWidget(anchor, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), anchor_(anchor),
          clip_(new QWidget(this)), list_(new QListWidget(clip_)), delegate_(new DeviceDelegate(list_)) {
        setObjectName("sourcePopup");
        setAccessibleName("选择声音来源");
        setAttribute(Qt::WA_TranslucentBackground);
        clip_->setObjectName("sourceReveal");
        motion_.setParent(this);
        motion_.setObjectName("sourceTransition");
        connect(&motion_, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& value) { reveal(value.toReal()); });
        connect(&motion_, &QVariantAnimation::finished, this, [this] {
            if (!open_) {
                closeNow();
            }
        });
        list_->setObjectName("sourceOptions");
        list_->setAccessibleName("可用的播放设备");
        list_->setFrameShape(QFrame::NoFrame);
        list_->setItemDelegate(delegate_);
        list_->setUniformItemSizes(true);
        list_->setMouseTracking(true);
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list_->setStyleSheet("QListWidget { background: transparent; border: none; outline: none; }");
        list_->installEventFilter(this);
        list_->viewport()->installEventFilter(this);
        setFocusProxy(list_);
        connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { commit(item); });
    }
    bool expanded() const { return open_; }
    qreal progress() const { return progress_; }

    void dismiss() {
        if (!open_) {
            return;
        }
        open_ = false;
        animateTo(0);
    }
    void closeNow() {
        // Qt clears WA_NoMouseReplay before every new press, including
        // outside presses redirected to this popup on Windows.
        setAttribute(Qt::WA_NoMouseReplay);
        hide();
    }
    void open(const std::vector<Entry>& items, int current, bool keyboard) {
        if (open_) {
            return;
        }
        open_ = true;
        motion_.stop();
        list_->clear();
        delegate_->chosen = current;
        delegate_->keyboard = keyboard;
        for (const auto& d : items) {
            auto* row = new QListWidgetItem(d.name, list_);
            row->setData(Qt::UserRole, d.icon);
            row->setData(Qt::UserRole + 1, d.detail);
            row->setData(Qt::UserRole + 2, d.isDefault);
            row->setData(Qt::UserRole + 3, QString::fromStdWString(d.id));
            row->setData(Qt::AccessibleTextRole, d.name + " " + d.detail + (d.isDefault ? " 系统默认" : "") +
                                                     (list_->count() - 1 == current ? " 当前选择" : ""));
            row->setToolTip(d.name + " · " + d.detail);
            if (!d.available) {
                row->setFlags(Qt::NoItemFlags);
            }
        }
        if (current >= 0) {
            list_->setCurrentRow(current);
        }
        const auto bounds = anchor_->screen()->availableGeometry().adjusted(8, 8, -8, -8);
        const auto top = anchor_->mapToGlobal(QPoint{0, 0});
        const int below = top.y() + anchor_->height() + 6;
        const int down = bounds.bottom() + 1 - below;
        const int up = top.y() - 6 - bounds.top();
        const int preferred = std::min(364, 50 * int(items.size()) + 12);
        flip_ = down < preferred && up > down;
        const int h = std::min(preferred, std::max(64, flip_ ? up : down));
        const int w = std::min(anchor_->width(), bounds.width());
        const int x = std::clamp(top.x(), bounds.left(), bounds.right() + 1 - w);
        const int y = flip_ ? top.y() - h - 6 : below;
        setGeometry(x, std::clamp(y, bounds.top(), std::max(bounds.top(), bounds.bottom() - h + 1)), w, h);
        list_->resize(w - 12, h - 12);
        reveal(progress_);
        show();
        list_->setFocus(Qt::PopupFocusReason);
        if (list_->currentItem()) {
            list_->scrollToItem(list_->currentItem());
        }
        animateTo(1);
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        e->accept();
        // Qt::Popup grabs the mouse. A click on the original source card is
        // normally delivered here, with a position outside the popup.
        if (visibleArea_.contains(e->position().toPoint())) {
            return;
        }
        setAttribute(Qt::WA_NoMouseReplay);
        const auto hit = anchor_->mapFromGlobal(e->globalPosition().toPoint());
        if (!open_ && e->button() == Qt::LeftButton && anchor_->rect().contains(hit)) {
            anchor_->openMenu();
        } else {
            dismiss();
        }
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override { mousePressEvent(e); }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (!open_ && (event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress ||
                       event->type() == QEvent::MouseButtonRelease)) {
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent*>(event)->key();
            if (key == Qt::Key_Escape || key == Qt::Key_Tab || key == Qt::Key_Backtab || key == Qt::Key_F4) {
                dismiss();
                return true;
            }
            if (key == Qt::Key_Enter || key == Qt::Key_Return || key == Qt::Key_Space) {
                commit(list_->currentItem());
                return true;
            }
            if (!delegate_->keyboard) {
                delegate_->keyboard = true;
                list_->viewport()->update();
            }
        }
        if (event->type() == QEvent::MouseMove && delegate_->keyboard) {
            delegate_->keyboard = false;
            list_->viewport()->update();
        }
        return QWidget::eventFilter(watched, event);
    }
    void hideEvent(QHideEvent* e) override {
        motion_.stop();
        open_ = false;
        reveal(0);
        QWidget::hideEvent(e);
    }
    void paintEvent(QPaintEvent*) override {
        if (visibleArea_.isEmpty()) {
            return;
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        panel(p, visibleArea_, 12, theme().popup, theme().line);
    }

private:
    void animateTo(qreal end) {
        motion_.stop();
        const qreal start = progress_;
        const int duration = qRound((open_ ? 180 : 145) * std::abs(end - start));
        if (!duration || !animationsEnabled()) {
            reveal(end);
            if (!open_) {
                closeNow();
            }
            return;
        }
        {
            // Reconfiguring a stopped animation can emit its previous end value.
            // A reversal must start from the last painted frame.
            const QSignalBlocker blocker(&motion_);
            motion_.setCurrentTime(0);
            motion_.setEasingCurve(open_ ? QEasingCurve::OutCubic : QEasingCurve::InOutQuad);
            motion_.setDuration(duration);
            motion_.setStartValue(start);
            motion_.setEndValue(end);
        }
        motion_.start();
    }
    void reveal(qreal value) {
        progress_ = value;
        const int h = qRound(height() * value);
        visibleArea_ = QRect(0, flip_ ? height() - h : 0, width(), h);
        // Clip the real list instead of resizing the native window or
        // re-laying out the rows every frame. Keep both edges anchored.
        clip_->setGeometry(6, visibleArea_.top() + 6, width() - 12, std::max(0, h - 12));
        list_->move(0, flip_ ? h - height() : 0);
        anchor_->update();
        if (anchor_->onExpansion) {
            anchor_->onExpansion(value);
        }
        update();
    }
    void commit(QListWidgetItem* item) {
        if (!open_ || !item || !(item->flags() & Qt::ItemIsEnabled)) {
            return;
        }
        auto id = item->data(Qt::UserRole + 3).toString().toStdWString();
        dismiss();
        if (anchor_->onChoose) {
            anchor_->onChoose(id);
        }
    }
    SourceButton* anchor_;
    QWidget* clip_;
    QListWidget* list_;
    DeviceDelegate* delegate_;
    QVariantAnimation motion_;
    QRect visibleArea_;
    qreal progress_ = 0;
    bool open_ = false, flip_ = false;
};

SourceButton::SourceButton(QWidget* owner) : QAbstractButton(owner), menu_(new PickerMenu(this)) {
    setObjectName("source");
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
    setFixedHeight(86);
    connect(this, &QAbstractButton::clicked, this, [this] {
        if (expanded()) {
            menu_->dismiss();
        } else {
            openMenu();
        }
    });
}
void SourceButton::setDevices(std::vector<Entry> rows, const ar::Id& id) {
    if (expanded()) {
        closeMenu();
    }
    items_ = std::move(rows);
    current_ = -1;
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].id == id) {
            current_ = static_cast<int>(i);
        }
    }
    auto value = current_ >= 0 ? items_[current_].name : QString("未选择播放设备");
    setAccessibleName("选择声音来源，" + value);
    setToolTip(value);
    update();
}
bool SourceButton::expanded() const {
    return menu_->expanded();
}
void SourceButton::closeMenu() {
    menu_->closeNow();
}
void SourceButton::openMenu() {
    if (!isEnabled() || items_.empty() || expanded()) {
        return;
    }
    menu_->open(items_, current_, false);
}
void SourceButton::keyPressEvent(QKeyEvent* e) {
    switch (e->key()) {
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_F4:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
        if (!e->isAutoRepeat() && isEnabled() && !items_.empty()) {
            menu_->open(items_, current_, true);
        }
        e->accept();
        return;
    default:
        QAbstractButton::keyPressEvent(e);
    }
}
void SourceButton::resizeEvent(QResizeEvent* e) {
    closeMenu();
    QAbstractButton::resizeEvent(e);
}
void SourceButton::setLevel(float v) {
    if (level_ == v) {
        return;
    }
    level_ = v;
    update(QRect(width() - 208, 26, 164, 34));
}
void SourceButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto& t = theme();
    const bool focus = expanded() || keyboardFocus(this);
    panel(p, rect(), 12, isDown() ? t.accentBg : t.source,
          focus || (isEnabled() && underMouse()) ? t.action : t.sourceEdge, focus ? 1.5 : 1);
    const Entry none{{},
                     items_.empty() ? "未发现播放设备" : "选择播放设备",
                     items_.empty() ? "请先连接耳机、音箱或采集卡" : "请选择需要转发的设备",
                     "headset",
                     false,
                     false};
    const auto& d = current_ < 0 ? none : items_[current_];
    const int cy = height() / 2;
    panel(p, QRectF(17, cy - 25, 50, 50), 13, t.accentBg);
    glyph(p, d.icon, QRectF(27, cy - 15, 30, 30), t.action);
    const int bars = width() < 480 ? 0 : width() < 555 ? 12 : 22;
    const int room = width() - 81 - 58 - bars * 7;
    label(p, {81, cy - 26, room, 29}, d.name, ui::font(18, QFont::DemiBold), t.text);
    label(p, {81, cy + 3, room, 24}, d.detail + (d.isDefault ? " · 系统默认" : ""), ui::font(13),
          d.available || current_ < 0 ? t.sub : t.warning);
    if (current_ >= 0) {
        const auto ratio = level_ <= .0001f ? 0.f : std::clamp(1.f + std::log10(level_) / 3.f, 0.f, 1.f);
        for (int i = 0; i < bars; ++i) {
            panel(p, QRectF(width() - 48 - (bars - i) * 7, cy - 8.5, 4, 17), 1.4,
                  i < int(std::ceil(ratio * bars)) ? t.signal : t.sourceEdge, Qt::transparent, 0);
        }
    }
    if (isEnabled() || items_.empty()) {
        p.translate(width() - 25, cy);
        p.rotate(180 * menu_->progress());
        glyph(p, "chevron", QRectF(-9, -9, 18, 18), expanded() ? t.action : t.sub);
    } else {
        glyph(p, "lock", QRectF(width() - 34, cy - 9, 18, 18), t.sub);
    }
}

VolumeSlider::VolumeSlider(QWidget* parent) : QSlider(Qt::Horizontal, parent) {
    setRange(0, 100);
    setPageStep(10);
    setSingleStep(1);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
}
void VolumeSlider::paintEvent(QPaintEvent*) {
    const auto& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const int x = 9 + QStyle::sliderPositionFromValue(0, 100, value(), width() - 18);
    const int mid = height() / 2;
    panel(p, QRectF(9, mid - 2, width() - 18, 4), 2, t.line, Qt::transparent, 0);
    panel(p, QRectF(9, mid - 2, x - 9, 4), 2, t.action, Qt::transparent, 0);
    if (keyboardFocus(this)) {
        panel(p, rect(), 7, Qt::transparent, t.action);
    }
    p.setPen(QPen(t.window, 1.5));
    p.setBrush(t.action);
    int r = underMouse() ? 8 : 7;
    p.drawEllipse(QPoint(x, mid), r, r);
}
void VolumeSlider::slide(int x) {
    setValue(QStyle::sliderValueFromPosition(0, 100, x - 9, width() - 18));
}
void VolumeSlider::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        setSliderDown(true);
        slide(qRound(e->position().x()));
    }
    e->accept();
}
void VolumeSlider::mouseMoveEvent(QMouseEvent* e) {
    if (isSliderDown()) {
        slide(qRound(e->position().x()));
    }
    e->accept();
}
void VolumeSlider::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        setSliderDown(false);
    }
    e->accept();
}
void VolumeSlider::wheelEvent(QWheelEvent* e) {
    if (hasFocus()) {
        QSlider::wheelEvent(e);
    } else {
        e->ignore();
    }
}

OutputRow::OutputRow(Entry d, QWidget* parent)
    : QCheckBox(parent), entry(std::move(d)),
      mute_(new Button(entry.name + " 静音", "speaker", "", Button::Tool, this)),
      retry_(new Button(entry.name + " 重试", "", "重试", Button::Secondary, this)),
      slider_(new VolumeSlider(this)) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumWidth(0);
    setFixedHeight(74);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAccessibleName(entry.name);
    setObjectName("targetRow");
    slider_->setObjectName("targetVolume");
    slider_->setAccessibleName(entry.name + " 转发音量");
    mute_->setObjectName("targetMute");
    retry_->setObjectName("targetRetry");
    connect(mute_, &QAbstractButton::clicked, this, [this] {
        if (onMute) {
            onMute();
        }
    });
    connect(retry_, &QAbstractButton::clicked, this, [this] {
        if (onRetry) {
            onRetry();
        }
    });
    connect(slider_, &QSlider::valueChanged, this, [this](int value) {
        if (onLevel) {
            onLevel(value);
        }
    });
    updateState(false, 100, entry.detail, false, false);
}
int OutputRow::reserved() const {
    if (!retry_->isHidden()) {
        return 92;
    }
    if (!slider_->isHidden()) {
        return width() < 400 ? 146 : width() < 500 ? 177 : 226;
    }
    return entry.icon == "bt" && width() > 450 ? 131 : 18;
}
void OutputRow::layoutControls() {
    const int y = (height() - 32) / 2;
    retry_->setGeometry(width() - 80, y, 64, 32);
    const int left = width() - reserved();
    mute_->setGeometry(left, y, 30, 32);
    slider_->setGeometry(left + 31, y, width() - left - 87, 32);
}
void OutputRow::resizeEvent(QResizeEvent* e) {
    layoutControls();
    QCheckBox::resizeEvent(e);
}
bool OutputRow::hitButton(const QPoint& pos) const {
    return rect().contains(pos) && (!isChecked() || pos.x() < width() - reserved());
}
void OutputRow::updateState(bool selected, int level, QString status, bool live, bool warning) {
    if (isChecked() != selected) {
        QSignalBlocker hold(this);
        setChecked(selected);
    }
    if (status != status_ || level_ != level || live_ != live || warning_ != warning) {
        status_ = std::move(status);
        level_ = level;
        live_ = live;
        warning_ = warning;
        setAccessibleDescription(status_);
        setToolTip(entry.name + "\n" + entry.detail + (status_ == entry.detail ? "" : "\n" + status_));
        update();
    }
    const bool gain = selected && entry.available && !warning;
    mute_->setVisible(gain);
    slider_->setVisible(gain);
    retry_->setVisible(warning);
    if (slider_->value() != level) {
        QSignalBlocker hold(slider_);
        slider_->setValue(level);
    }
    mute_->setSymbol(level ? "speaker" : "mute");
    const QString hint = level ? "静音" : "取消静音";
    mute_->setToolTip(hint);
    mute_->setAccessibleName(entry.name + " " + hint);
    layoutControls();
}
void OutputRow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto& t = theme();
    if (underMouse() || isDown()) {
        panel(p, rect(), 8, isDown() ? t.hover : t.soft);
    }
    if (keyboardFocus(this)) {
        panel(p, rect(), 8, Qt::transparent, t.action, 1.5);
    }
    const int cy = height() / 2;
    const bool checked = isChecked();
    panel(p, {16., cy - 9.5, 19., 19.}, 5, checked ? t.action : t.window, checked ? t.action : t.stroke, 1.3);
    if (checked) {
        glyph(p, "tick", QRectF(18, cy - 7.5, 15, 15), t.onAction);
    }
    const int indent = width() < 410 ? 77 : 95;
    glyph(p, entry.icon, QRectF(indent == 77 ? 43 : 52, cy - 12, 24, 24), checked ? t.text : t.sub);
    const int room = width() - indent - reserved() - 6;
    label(p, {indent, cy - 24, room, 25}, entry.name, ui::font(15, QFont::DemiBold), t.text);
    QColor statusColor = warning_ ? t.warning : live_ ? t.positive : t.sub;
    const int dot = live_ || warning_ ? 11 : 0;
    if (dot) {
        p.setPen(Qt::NoPen);
        p.setBrush(statusColor);
        p.drawEllipse(QPointF(indent + 3, cy + 13), 3, 3);
    }
    label(p, {indent + dot, cy + 1, room - dot, 24}, status_, ui::font(13), statusColor);
    if (!slider_->isHidden()) {
        label(p, {width() - 58, cy - 14, 42, 28}, QString::number(level_) + "%", ui::font(13), t.sub,
              Qt::AlignRight | Qt::AlignVCenter);
    } else if (!warning_ && entry.icon == "bt" && width() > 450) {
        label(p, {width() - 128, cy - 14, 112, 28}, "延迟可能较高", ui::font(13), t.sub,
              Qt::AlignRight | Qt::AlignVCenter);
    }
}
} // namespace ui
