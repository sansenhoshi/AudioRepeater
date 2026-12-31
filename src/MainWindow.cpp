#include "MainWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyleHints>
#include <QVBoxLayout>
#include <QWindow>
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <utility>

using ui::Button;
namespace {
QLabel* textLabel(const QString& text, int px, QFont::Weight weight = QFont::Normal) {
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setFont(ui::font(px, weight));
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    return label;
}
bool present(const ar::Snapshot& view, const ar::Id& id) {
    return std::any_of(view.devices.begin(), view.devices.end(), [&](auto& dev) { return dev.id == id; });
}
QPixmap iconPixmap(const QString& name, QColor color, int size, qreal scale) {
    QPixmap pix(qRound(size * scale), qRound(size * scale));
    pix.setDevicePixelRatio(scale);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    ui::glyph(p, name, QRectF(0, 0, size, size), color);
    return pix;
}
void color(QLabel* label, QColor c) {
    QPalette pal = label->palette();
    if (pal.color(QPalette::WindowText) == c) {
        return;
    }
    pal.setColor(QPalette::WindowText, c);
    label->setPalette(pal);
}
} // namespace

MainWindow::MainWindow(QString path, std::unique_ptr<ar::Router> router, bool tray)
    : path_(std::move(path)), engine_(std::move(router)) {
    setWindowTitle("AudioRepeater");
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowSystemMenuHint |
                   Qt::WindowMinimizeButtonHint);
    setMouseTracking(true);
    prefs_.load(path_);
    displayTheme_ = prefs_.appearance;
    ui::applyTheme(displayTheme_);
    setup();
    if (tray) {
        setupTray();
    }
    updateTheme();
    if (tray_) {
        tray_->show();
        QTimer::singleShot(1200, this, &MainWindow::checkTray);
    }
    resize(QSize(680, 650).boundedTo(screen()->availableGeometry().size() - QSize(24, 24)));
    if (!prefs_.geometry.isEmpty() && restoreGeometry(prefs_.geometry)) {
        initialSize_ = false;
    }
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (displayTheme_ == ui::ThemeMode::System) {
            updateTheme();
        }
    });
    connect(&meter_, &QTimer::timeout, this, &MainWindow::updateMeter);
    meter_.setInterval(60);
    hiddenTimer_.setInterval(1500);
    connect(&hiddenTimer_, &QTimer::timeout, this, [this] {
        if (want_) {
            updateView();
        }
    });
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(450);
    connect(&saveTimer_, &QTimer::timeout, this, [this] { persist(); });
    if (!engine_) {
        engine_ = std::make_unique<ar::AudioEngine>([this] {
            QMetaObject::invokeMethod(
                this,
                [this] {
                    if (!closing_) {
                        sync();
                    }
                },
                Qt::QueuedConnection);
        });
    }
    sync();
}
MainWindow::~MainWindow() {
    closing_ = true;
    if (tray_) {
        tray_->hide();
    }
    source_->closeMenu();
    engine_.reset();
}
void MainWindow::setup() {
    setMinimumSize(QSize(500, 430).boundedTo(screen()->availableGeometry().size() - QSize(16, 16)));
    auto* main = new QVBoxLayout(this);
    main->setSpacing(0);
    main->setContentsMargins(1, 1, 1, 1);
    const bool compactScreen = screen()->availableGeometry().height() < 485;
    const int inset = screen()->availableGeometry().width() < 500 ? 14 : 26;
    auto* title = new QHBoxLayout;
    title->setContentsMargins(inset, compactScreen ? 5 : 9, 12, compactScreen ? 5 : 9);
    title->setSpacing(4);
    brandIcon_ = textLabel("", 14);
    brandIcon_->setFixedSize(27, 27);
    title->addWidget(brandIcon_);
    title->addSpacing(5);
    auto* brand = textLabel("AudioRepeater", 17, QFont::DemiBold);
    auto family = brand->font();
    family.setFamilies({"Segoe UI Variable Text", "Segoe UI"});
    brand->setFont(family);
    title->addWidget(brand);
    title->addStretch();
    auto* options = new Button("设置与诊断", "settings", "", Button::Tool);
    options->setObjectName("openSettings");
    title->addWidget(options);
    auto* separator = new QFrame;
    separator->setObjectName("divider");
    separator->setFixedSize(1, 14);
    title->addSpacing(3);
    title->addWidget(separator);
    title->addSpacing(3);
    auto* minimizeBtn = new Button("最小化", "mini", "", Button::Tool);
    auto* exitBtn = new Button("关闭", "dismiss", "", Button::Close);
    minimizeBtn->setObjectName("minimize");
    exitBtn->setObjectName("close");
    title->addWidget(minimizeBtn);
    title->addWidget(exitBtn);
    main->addLayout(title);
    auto* body = new QVBoxLayout;
    body->setContentsMargins(inset, compactScreen ? 6 : 15, inset, compactScreen ? 10 : 21);
    body->setSpacing(0);
    auto* from = new QHBoxLayout;
    from->addWidget(textLabel("声音来源", 16, QFont::DemiBold));
    from->addStretch();
    notice_ = textLabel("", 13);
    notice_->setObjectName("notice");
    from->addWidget(notice_);
    body->addLayout(from);
    body->addSpacing(compactScreen ? 6 : 12);
    source_ = new ui::SourceButton(this);
    if (compactScreen) {
        source_->setFixedHeight(70);
    }
    body->addWidget(source_);
    body->addSpacing(compactScreen ? 6 : 18);
    auto* to = new QHBoxLayout;
    to->setSpacing(10);
    to->addWidget(textLabel("输出设备", 16, QFont::DemiBold));
    count_ = textLabel("", 13);
    count_->setObjectName("count");
    to->addWidget(count_);
    to->addStretch();
    refresh_ = new Button("刷新设备", "refresh", "刷新设备", Button::Link);
    refresh_->setObjectName("refresh");
    to->addWidget(refresh_);
    body->addLayout(to);
    body->addSpacing(compactScreen ? 5 : 9);
    auto* border = new QFrame;
    border->setObjectName("outputs");
    auto* holder = new QVBoxLayout(border);
    holder->setContentsMargins(1, 1, 1, 1);
    scroll_ = new QScrollArea;
    scroll_->setObjectName("deviceScroll");
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setWidgetResizable(true);
    scroll_->setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
    scroll_->setMinimumHeight(54);
    holder->addWidget(scroll_);
    source_->onExpansion = [border](qreal progress) {
        if (progress > 0 && !ui::theme().contrast) {
            auto* fade = qobject_cast<QGraphicsOpacityEffect*>(border->graphicsEffect());
            if (!fade) {
                fade = new QGraphicsOpacityEffect(border);
                border->setGraphicsEffect(fade);
            }
            fade->setOpacity(1.0 - .5 * progress);
        } else {
            border->setGraphicsEffect(nullptr);
        }
    };
    body->addWidget(border, 1);
    main->addLayout(body, 1);
    footer_ = new QWidget;
    footer_->setObjectName("footer");
    auto* bottom = new QHBoxLayout(footer_);
    bottom->setContentsMargins(inset, compactScreen ? 10 : 17, inset, compactScreen ? 10 : 17);
    auto* left = new QVBoxLayout;
    left->setSpacing(3);
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    symbol_ = textLabel("", 14);
    symbol_->setFixedSize(19, 19);
    status_ = textLabel("正在查找播放设备", 15, QFont::DemiBold);
    status_->setObjectName("status");
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(symbol_);
    row->addWidget(status_, 1);
    left->addLayout(row);
    caption_ = textLabel("", 13);
    caption_->setObjectName("caption");
    caption_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    left->addWidget(caption_);
    bottom->addLayout(left, 1);
    toggle_ = new Button("开始转发", "play", "开始转发", Button::Primary);
    toggle_->setObjectName("toggle");
    bottom->addWidget(toggle_);
    main->addWidget(footer_);
    connect(toggle_, &Button::clicked, this, &MainWindow::toggleSession);
    connect(options, &Button::clicked, this, &MainWindow::settings);
    connect(exitBtn, &Button::clicked, this, &QWidget::close);
    connect(minimizeBtn, &Button::clicked, this, &MainWindow::minimize);
    connect(refresh_, &Button::clicked, this, [this] {
        engine_->refresh();
        refresh_->setText("已刷新");
        QTimer::singleShot(900, this, [this] { refresh_->setText("刷新设备"); });
    });
    source_->onChoose = [this](const ar::Id& id) { chooseSource(id); };
}
void MainWindow::setupTray() {
    tray_ = new QSystemTrayIcon(this);
    tray_->setToolTip("AudioRepeater");
    auto* menu = new ui::TrayMenu(this);
    auto* show = menu->addAction("显示主窗口", this, &MainWindow::restoreWindow);
    show->setData("monitor");
    menu->setDefaultAction(show);
    trayToggle_ = menu->addAction("开始转发", this, &MainWindow::toggleSession);
    trayToggle_->setData("play");
    menu->addSeparator();
    trayExit_ = menu->addAction("退出软件", this, &QWidget::close);
    trayExit_->setData("power");
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](auto why) {
        if (why == QSystemTrayIcon::Trigger || why == QSystemTrayIcon::DoubleClick) {
            restoreWindow();
        }
    });
}
bool MainWindow::trayReady() const {
    // isVisible() only means show() was requested. geometry() asks the shell.
    return tray_ && tray_->isVisible() && tray_->geometry().isValid();
}
void MainWindow::checkTray() {
    if (closing_ || !tray_ || trayReady() || !QSystemTrayIcon::isSystemTrayAvailable()) {
        return;
    }
    // Force a fresh registration after a failed add or an Explorer restart.
    tray_->hide();
    tray_->show();
    if (isHidden() && !trayReady()) {
        showMinimized();
    }
}
void MainWindow::updateTheme() {
    ui::applyTheme(displayTheme_);
    const auto& t = ui::theme();
    setWindowIcon(ui::appIcon());
    if (tray_) {
        tray_->setIcon(windowIcon());
    }
    brandIcon_->setPixmap(windowIcon().pixmap({27, 27}, devicePixelRatioF()));
    setStyleSheet(
        QString("QFrame#outputs { border:1px solid %1; border-radius:12px; }"
                "QFrame#divider {background:%1;} QScrollArea#deviceScroll { background: transparent; }"
                "QWidget#footer { background:%2; border-top:1px solid %1; }"
                "QLabel#targetPercent { color:%3; }")
            .arg(t.line.name(), t.soft.name(), t.sub.name()));
    for (auto* l : {notice_, count_, caption_}) {
        color(l, t.sub);
    }
    symbol_->setProperty("type", QVariant());
    QPalette p = scroll_->viewport()->palette();
    p.setColor(QPalette::Window, t.window);
    scroll_->viewport()->setPalette(p);
    if (engine_) {
        updateView();
    }
    update();
}
void MainWindow::persist() {
    if (!isMinimized() && !isMaximized()) {
        prefs_.geometry = saveGeometry();
    }
    if (!prefs_.save(path_)) {
        caption_->setText("设置未保存，请检查本地目录权限");
    }
}
void MainWindow::sync() {
    auto current = engine_->snapshot();
    const bool deviceChange = !rowBody_ || view_.devices != current.devices || view_.listed != current.listed;
    view_ = std::move(current);
    if (deviceChange) {
        prefs_.remember(view_.devices);
        rebuild();
        if (view_.listed && initialSize_) {
            const int h = std::clamp(352 + static_cast<int>(rows_.size()) * 75, 472, 730);
            const auto bounds = screen()->availableGeometry().adjusted(8, 8, -8, -8);
            resize(QSize(680, h).boundedTo(bounds.size()));
            auto pos = frameGeometry().topLeft();
            pos.setX(std::clamp(pos.x(), bounds.left(), std::max(bounds.left(), bounds.right() + 1 - width())));
            pos.setY(std::clamp(pos.y(), bounds.top(), std::max(bounds.top(), bounds.bottom() + 1 - height())));
            move(pos);
            initialSize_ = false;
        }
    }
    updateView();
}
void MainWindow::rebuild() {
    int previous = scroll_->verticalScrollBar()->value();
    const auto entries = prefs_.entries(view_.devices);
    source_->setDevices(entries, prefs_.source);
    rows_.clear();
    if (auto* old = scroll_->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    rowBody_ = new QWidget;
    rowBody_->setAutoFillBackground(false);
    auto* stack = new QVBoxLayout(rowBody_);
    stack->setSpacing(0);
    stack->setContentsMargins(0, 0, 0, 0);
    for (auto& d : entries) {
        const auto id = d.id;
        if (id == prefs_.source) {
            continue;
        }
        if (!rows_.empty()) {
            auto* line = new QFrame;
            line->setObjectName("divider");
            line->setFixedHeight(1);
            stack->addWidget(line);
        }
        auto* row = new ui::OutputRow(d, rowBody_);
        rows_[id] = row;
        stack->addWidget(row);
        connect(row, &QCheckBox::clicked, this, [this, id](bool checked) { toggleOutput(id, checked); });
        row->onLevel = [this, id](int v) { setVolume(id, v); };
        row->onMute = [this, id] {
            auto& saved = prefs_.devices.at(id);
            setVolume(id, saved.volume ? 0 : saved.previous);
        };
        row->onRetry = [this, id] {
            if (want_) {
                engine_->retry(id);
            } else {
                engine_->refresh();
            }
        };
    }
    if (rows_.empty()) {
        auto* empty = textLabel(!view_.listed           ? "正在查找播放设备…"
                                : view_.devices.empty() ? "连接播放设备后，点击「刷新设备」"
                                                        : "再连接一台耳机、音箱或采集卡即可转发",
                                14);
        empty->setAlignment(Qt::AlignCenter);
        empty->setWordWrap(true);
        color(empty, ui::theme().sub);
        stack->addWidget(empty, 1);
    } else {
        stack->addStretch();
    }
    rowBody_->setMinimumHeight(std::max(0, int(rows_.size()) * 75 - 1));
    scroll_->setWidget(rowBody_);
    rowBody_->setAutoFillBackground(false);
    scroll_->verticalScrollBar()->setValue(previous);
}

void MainWindow::updateView() {
    const auto& colors = ui::theme();
    const auto now = ar::monotonicNow();
    const bool matching = view_.generation == generation_;
    const bool haveSource = present(view_, prefs_.source);
    const auto& src = view_.source;
    const bool signal =
        matching && src.live() && src.stats && src.stats->lastSignal.load() > now - 600 * ar::ms;
    int n = 0, ready = 0, live = 0, failed = 0, streaming = 0, muted = 0;
    for (auto& [id, row] : rows_) {
        auto& device = prefs_.devices.at(id);
        const bool selected = device.checked;
        QString message = row->entry.detail;
        bool warning = !row->entry.available, active = false;
        if (selected) {
            ++n;
            if (!warning) {
                ++ready;
            }
        }
        if (warning) {
            message = want_ && selected ? "等待重新连接" : "已断开";
        } else if (selected && want_) {
            auto found = view_.outputs.find(id);
            if (view_.suspended) {
                message = "已暂停";
            } else if (!haveSource || src.failure) {
                message = "等待来源";
            } else if (!matching || found == view_.outputs.end()) {
                message = "正在连接…";
            } else {
                const auto& route = found->second;
                if (route.failure) {
                    message = ui::errorText(route.failure);
                    warning = true;
                    ++failed;
                } else if (route.live() && src.live()) {
                    ++live;
                    const bool submitted = route.stats && route.stats->lastSubmit.load() > now - 600 * ar::ms;
                    if (!device.volume) {
                        ++muted;
                    } else if (submitted && signal) {
                        ++streaming;
                        active = true;
                    }
                    message = !device.volume ? "已静音"
                              : !signal      ? "等待声音"
                              : !submitted   ? "正在准备"
                                             : "转发中";
                    message += "  ·  " + ui::rate(route.format.rate);
                } else {
                    message = "正在连接…";
                }
            }
        }
        row->updateState(selected, device.volume, message, active, warning);
    }
    if (live) {
        everConnected_ = true;
    }
    count_->setText(QString("已选 %1 台").arg(n));
    source_->setEnabled(!want_ && !view_.devices.empty());
    source_->setCursor(source_->isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    notice_->setText(!view_.listed           ? ""
                     : want_                 ? (!haveSource ? "等待原设备重新连接" : "停止后可切换来源")
                     : view_.devices.empty() ? ""
                                             : "会转发此设备上所有应用的声音");
    QString title, detail, icon = "info";
    bool warn = false;
    if (view_.directoryError) {
        title = "无法获取设备";
        detail = ui::errorText(view_.directoryError);
        warn = true;
    } else if (!view_.listed) {
        title = "正在查找播放设备";
    } else if (view_.suspended) {
        title = "已暂停";
        detail = "唤醒后检查设备";
    } else if (!haveSource) {
        title = view_.devices.empty() ? "未找到可用设备" : want_ ? "等待来源设备" : "来源设备已断开";
        detail = want_ ? "原设备重连后恢复" : "请连接或重新选择播放设备";
        warn = true;
    } else if (!ready) {
        title = want_ ? "等待输出设备" : n ? "已选设备不在线" : "请选择输出设备";
        detail = want_ ? "原设备重连后恢复，也可勾选其他设备" : "可同时选择多台设备";
        warn = n && !ready;
    } else if (!want_) {
        icon = "ok";
        title = "已就绪";
        detail = "来源设备仍会正常播放";
    } else if (matching && src.failure) {
        title = "来源启动失败";
        detail = ui::errorText(src.failure) + "，可刷新重试";
        warn = true;
    } else if (!live && failed == ready) {
        title = "输出启动失败";
        detail = "请检查设备或点击对应的重试按钮";
        warn = true;
    } else if (!matching || !live) {
        title = "正在连接…";
        detail = "正在准备音频设备";
    } else if (live == n && muted == live) {
        title = "所有输出已静音";
        detail = "点击设备旁的音量图标恢复声音";
    } else if (live < n || (streaming && streaming < n)) {
        title =
            QString(streaming ? "正在转发 %1 / %2" : "已连接 %1 / %2").arg(streaming ? streaming : live).arg(n);
        detail = failed || ready < n ? "部分输出不可用，其他设备保持连接"
                 : muted             ? QString("%1 台设备已静音").arg(muted)
                                     : "其余设备正在连接";
        warn = failed || ready < n;
    } else if (!signal || !streaming) {
        title = signal ? "正在准备声音" : "等待声音";
        detail = signal ? "音频客户端已启动" : "来源开始播放后自动转发";
    } else {
        icon = "pulse";
        title = QString("正在转发到 %1 台设备").arg(streaming);
        detail = QString(activeMode_ == ar::LatencyMode::Automatic ? "自适应" : "稳定") +
                 " · 来源设备正常播放";
    }
    const auto action = want_ ? (!everConnected_ && !warn ? "取消启动" : "停止转发") : "开始转发";
    toggle_->setSymbol(want_ ? "stop" : "play");
    toggle_->setText(action);
    toggle_->setAccessibleName(action);
    toggle_->setEnabled(want_ || (!view_.suspended && haveSource && ready > 0 && !view_.directoryError));
    toggle_->setCursor(toggle_->isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    status_->setText(title);
    status_->setToolTip(title);
    caption_->setText(detail);
    caption_->setToolTip(detail);
    auto key = icon + QString::number(warn);
    if (symbol_->property("type").toString() != key) {
        symbol_->setProperty("type", key);
        symbol_->setPixmap(iconPixmap(icon, warn ? colors.warning : colors.positive, 19, devicePixelRatioF()));
    }
    if (tray_) {
        if (trayToggle_->text() != action) {
            trayToggle_->setText(action);
            trayToggle_->setData(want_ ? "stop" : "play");
            trayExit_->setText(want_ ? "停止并退出" : "退出软件");
        }
        trayToggle_->setEnabled(toggle_->isEnabled() && !exitPrompt_);
        const auto tip = "AudioRepeater · " + title;
        if (tip != tray_->toolTip()) {
            tray_->setToolTip(tip);
        }
    }
    if (want_ && isVisible() && !isMinimized()) {
        if (!meter_.isActive()) {
            meter_.start();
        }
        hiddenTimer_.stop();
    } else {
        meter_.stop();
        if (want_ && tray_ && !hiddenTimer_.isActive()) {
            hiddenTimer_.start();
        }
        if (!want_) {
            hiddenTimer_.stop();
            source_->setLevel(0);
        }
    }
}
void MainWindow::updateMeter() {
    auto now = ar::monotonicNow();
    const auto& cap = view_.source;
    float value = 0;
    if (want_ && view_.generation == generation_ && cap.live() && cap.stats &&
        cap.stats->lastPacket.load() > now - 200 * ar::ms) {
        value = cap.stats->peak.load();
    }
    source_->setLevel(value);
    if (now - lastRefresh_ > 250 * ar::ms) {
        lastRefresh_ = now;
        updateView();
    }
}

void MainWindow::chooseSource(const ar::Id& id) {
    if (want_ || !present(view_, id) || prefs_.source == id) {
        return;
    }
    prefs_.source = id;
    prefs_.devices[id].checked = false;
    rebuild();
    updateView();
    saveTimer_.start();
}
void MainWindow::toggleOutput(const ar::Id& id, bool selected) {
    if (id == prefs_.source || !prefs_.devices.contains(id)) {
        return;
    }
    prefs_.devices[id].checked = selected;
    if (want_) {
        apply();
    }
    if (!present(view_, id)) {
        rebuild();
    }
    updateView();
    saveTimer_.start();
}
void MainWindow::setVolume(const ar::Id& id, int volume) {
    auto& d = prefs_.devices.at(id);
    d.volume = std::clamp(volume, 0, 100);
    if (d.volume) {
        d.previous = d.volume;
    }
    if (want_) {
        apply();
    }
    updateView();
    saveTimer_.start();
}
void MainWindow::apply() {
    auto p = prefs_.plan(generation_, activeMode_);
    if (!p.enabled()) {
        stop();
        return;
    }
    engine_->apply(std::move(p));
}
void MainWindow::toggleSession() {
    if (!toggle_->isEnabled() || exitPrompt_) {
        return;
    }
    if (want_) {
        stop();
        return;
    }
    ++generation_;
    activeMode_ = prefs_.mode;
    want_ = true;
    everConnected_ = false;
    source_->closeMenu();
    apply();
    updateView();
    saveTimer_.start();
}
void MainWindow::stop() {
    if (!want_) {
        return;
    }
    want_ = false;
    everConnected_ = false;
    ar::Plan stopped;
    stopped.generation = ++generation_;
    engine_->apply(std::move(stopped));
    updateView();
}
void MainWindow::settings() {
    auto preview = [this](ui::ThemeMode mode) {
        if (displayTheme_ != mode) {
            displayTheme_ = mode;
            updateTheme();
        }
    };
    if (ui::settingsDialog(this, prefs_, *engine_, preview)) {
        persist();
    } else {
        preview(prefs_.appearance);
    }
}
void MainWindow::minimize() {
    if (trayReady()) {
        hide();
    } else {
        // Keep a taskbar entry when Explorer did not accept our icon.
        showMinimized();
    }
}
void MainWindow::restoreWindow() {
    if (closing_) {
        return;
    }
    if (isHidden() || isMinimized()) {
        showNormal();
    }
    auto* active = QApplication::activeModalWidget();
    auto* target = active ? active : this;
    target->raise();
    target->activateWindow();
}
void MainWindow::confirmExit() {
    if (!isVisible() || isMinimized() || exitPrompt_) {
        restoreWindow();
    }
    if (exitPrompt_) {
        return;
    }
    auto* dialog = new QDialog(this, Qt::Dialog | Qt::FramelessWindowHint);
    exitPrompt_ = dialog;
    if (tray_) {
        trayToggle_->setEnabled(false);
    }
    dialog->setObjectName("exitConfirmation");
    dialog->setWindowTitle("退出 AudioRepeater");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAttribute(Qt::WA_TranslucentBackground);
    const auto& t = ui::theme();
    auto* outer = new QVBoxLayout(dialog);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* card = new QFrame;
    card->setObjectName("exitCard");
    outer->addWidget(card);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(22, 14, 16, 20);
    layout->setSpacing(10);
    auto* title = new QHBoxLayout;
    auto* icon = textLabel("", 14);
    icon->setPixmap(iconPixmap("pulse", t.action, 22, devicePixelRatioF()));
    title->addWidget(icon);
    title->addWidget(textLabel("停止转发并退出？", 17, QFont::DemiBold), 1);
    auto* dismiss = new Button("取消退出", "dismiss", "", Button::Close);
    dismiss->setObjectName("dismissExit");
    title->addWidget(dismiss);
    layout->addLayout(title);
    auto* description = textLabel("所有目标设备将停止接收转发的音频。若要继续转发，可以最小化窗口。", 14);
    description->setWordWrap(true);
    color(description, t.sub);
    layout->addWidget(description);
    layout->addSpacing(10);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(10);
    actions->addStretch();
    auto* cancel = new QPushButton("取消");
    cancel->setObjectName("cancelExit");
    cancel->setDefault(true);
    auto* confirm = new QPushButton("停止转发并退出");
    confirm->setObjectName("confirmExit");
    for (auto* button : {cancel, confirm}) {
        button->setCursor(Qt::PointingHandCursor);
        button->setFont(ui::font(14, QFont::DemiBold));
        actions->addWidget(button);
    }
    layout->addLayout(actions);
    dialog->setStyleSheet(
        QString("QFrame#exitCard { background:%1; border:1px solid %2; border-radius:12px; }"
                "QPushButton { color:%3; background:%1; border:1px solid %2; border-radius:8px;"
                " min-width:48px; padding:0 15px; min-height:36px; }"
                "QPushButton:hover { background:%4; } QPushButton:pressed { background:%2; }"
                "QPushButton#confirmExit { background:%5; color:%6; border-color:%5; }"
                "QPushButton#confirmExit:hover { background:%7; }"
                "QPushButton:focus { border-color:%5; } QPushButton#confirmExit:focus { border-color:%3; }")
            .arg(t.window.name(), t.line.name(), t.text.name(), t.hover.name(), t.action.name(),
                 t.onAction.name(), t.active.name()));
    dialog->setFixedWidth(std::min(384, screen()->availableGeometry().width() - 24));
    connect(dismiss, &Button::clicked, dialog, &QDialog::reject);
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    connect(confirm, &QPushButton::clicked, dialog, &QDialog::accept);
    connect(dialog, &QDialog::finished, this, [this](int result) {
        exitPrompt_ = nullptr;
        if (result == QDialog::Accepted) {
            stop();
            close();
        } else if (tray_) {
            trayToggle_->setEnabled(toggle_->isEnabled());
        }
    });
    cancel->setFocus();
    dialog->open();
}
void MainWindow::closeEvent(QCloseEvent* e) {
    if (want_ && !qApp->isSavingSession()) {
        e->ignore();
        confirmExit();
        return;
    }
    closing_ = true;
    meter_.stop();
    saveTimer_.stop();
    hiddenTimer_.stop();
    if (tray_) {
        tray_->hide();
    }
    source_->closeMenu();
    stop();
    persist();
    QWidget::closeEvent(e);
    if (QApplication::quitOnLastWindowClosed()) {
        QApplication::quit();
    }
}
void MainWindow::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    source_->closeMenu();
    meter_.stop();
    if (want_ && tray_ && !closing_) {
        hiddenTimer_.start();
    }
}
void MainWindow::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (QGuiApplication::platformName() == "windows") {
        const DWORD rounded = 2;
        DwmSetWindowAttribute(reinterpret_cast<HWND>(winId()), 33, &rounded, sizeof(rounded));
    }
    if (engine_) {
        updateView();
    }
}
void MainWindow::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange && source_ && engine_) {
        updateView();
    }
}
void MainWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const auto& t = ui::theme();
    p.fillRect(rect(), t.window);
    p.setPen(t.line);
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}
Qt::Edges MainWindow::edgesAt(QPoint pos) const {
    Qt::Edges edges;
    if (pos.x() < 6) {
        edges |= Qt::LeftEdge;
    }
    if (pos.y() < 6) {
        edges |= Qt::TopEdge;
    }
    if (pos.x() >= width() - 6) {
        edges |= Qt::RightEdge;
    }
    if (pos.y() >= height() - 6) {
        edges |= Qt::BottomEdge;
    }
    return edges;
}
void MainWindow::mouseMoveEvent(QMouseEvent* e) {
    const auto edges = edgesAt(e->position().toPoint());
    auto cursor = Qt::ArrowCursor;
    if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge)) {
        cursor = Qt::SizeFDiagCursor;
    } else if (edges == (Qt::LeftEdge | Qt::BottomEdge) || edges == (Qt::RightEdge | Qt::TopEdge)) {
        cursor = Qt::SizeBDiagCursor;
    } else if (edges & (Qt::LeftEdge | Qt::RightEdge)) {
        cursor = Qt::SizeHorCursor;
    } else if (edges) {
        cursor = Qt::SizeVerCursor;
    }
    setCursor(cursor);
    QWidget::mouseMoveEvent(e);
}
void MainWindow::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && windowHandle()) {
        const auto edge = edgesAt(e->position().toPoint());
        if (edge && windowHandle()->startSystemResize(edge)) {
            return;
        }
        if (e->position().y() < 52 && windowHandle()->startSystemMove()) {
            return;
        }
    }
    QWidget::mousePressEvent(e);
}
bool MainWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
    if (type == "windows_generic_MSG" && engine_) {
        auto* msg = static_cast<MSG*>(message);
        static const auto restoreMessage = RegisterWindowMessageW(L"AudioRepeater.Show.v2");
        if (restoreMessage && msg->message == restoreMessage) {
            QTimer::singleShot(0, this, &MainWindow::restoreWindow);
            *result = 1;
            return true;
        }
        static const auto taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        if (tray_ && taskbarCreated && msg->message == taskbarCreated) {
            QTimer::singleShot(1200, this, &MainWindow::checkTray);
        }
        if (msg->message == WM_POWERBROADCAST) {
            if (msg->wParam == PBT_APMSUSPEND) {
                engine_->suspend(true);
            }
            if (msg->wParam == PBT_APMRESUMEAUTOMATIC || msg->wParam == PBT_APMRESUMESUSPEND) {
                engine_->suspend(false);
            }
        }
        if (msg->message == WM_SETTINGCHANGE && msg->wParam == SPI_SETHIGHCONTRAST) {
            QTimer::singleShot(0, this, [this] { updateTheme(); });
        }
    }
    return QWidget::nativeEvent(type, message, result);
}
