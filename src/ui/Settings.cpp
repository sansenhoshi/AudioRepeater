#include "ui/Settings.h"
#include "ui/Controls.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QMouseEvent>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QStyleHints>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <set>

namespace ui {
void Preferences::load(const QString& path) {
    if (path.isEmpty()) {
        return;
    }
    QSettings ini(path, QSettings::IniFormat);
    appearance = static_cast<ThemeMode>(std::clamp(ini.value("theme", 0).toInt(), 0, 2));
    mode = ini.value("stable", false).toBool() ? ar::LatencyMode::Stable : ar::LatencyMode::Automatic;
    source = ini.value("source").toString().toStdWString();
    geometry = ini.value("geometry").toByteArray();
    const int count = ini.beginReadArray("devices");
    for (int i = 0; i < count; i++) {
        ini.setArrayIndex(i);
        auto key = ini.value("id").toString().toStdWString();
        if (key.empty()) {
            continue;
        }
        auto& d = devices[key];
        d.name = ini.value("name").toString();
        d.volume = std::clamp(ini.value("level", 100).toInt(), 0, 100);
        d.previous = std::clamp(ini.value("unmuted", 100).toInt(), 1, 100);
        d.checked = key != source && ini.value("checked", false).toBool();
    }
    ini.endArray();
}
bool Preferences::save(const QString& path) const {
    if (path.isEmpty()) {
        return true;
    }
    QSettings ini(path, QSettings::IniFormat);
    ini.setValue("theme", int(appearance));
    ini.setValue("stable", mode == ar::LatencyMode::Stable);
    ini.setValue("source", QString::fromStdWString(source));
    ini.setValue("geometry", geometry);
    ini.remove("devices");
    ini.beginWriteArray("devices");
    int i = 0;
    for (const auto& [key, d] : devices) {
        if (key != source && !d.checked && d.volume == 100) {
            continue;
        }
        ini.setArrayIndex(i++);
        ini.setValue("id", QString::fromStdWString(key));
        ini.setValue("name", d.name);
        ini.setValue("level", d.volume);
        ini.setValue("unmuted", d.previous);
        ini.setValue("checked", key != source && d.checked);
    }
    ini.endArray();
    ini.sync();
    return ini.status() == QSettings::NoError;
}
void Preferences::remember(const std::vector<ar::Device>& catalog) {
    for (const auto& d : catalog) {
        devices[d.id].name = QString::fromStdWString(d.name);
    }
    if (source.empty() && !catalog.empty()) {
        auto it = std::find_if(catalog.begin(), catalog.end(), [](auto& d) { return d.isDefault; });
        source = it != catalog.end() ? it->id : catalog.front().id;
    }
    if (!source.empty()) {
        devices[source].checked = false;
    }
}
std::vector<Entry> Preferences::entries(const std::vector<ar::Device>& catalog) const {
    std::vector<Entry> result;
    std::map<QString, int> frequency, ordinal;
    std::set<ar::Id> seen;
    for (const auto& d : catalog) {
        ++frequency[QString::fromStdWString(d.name)];
    }
    for (const auto& d : catalog) {
        auto entry = display(d);
        const QString key = entry.name;
        if (frequency[key] > 1) {
            entry.name = QString("%1  ·  %2").arg(++ordinal[key]).arg(key);
        }
        result.push_back(std::move(entry));
        seen.insert(d.id);
    }
    for (const auto& [id, d] : devices) {
        if (!seen.contains(id) && (d.checked || id == source)) {
            result.push_back({id, d.name.isEmpty() ? "已保存的设备" : d.name, "已断开，等待原设备", "speaker",
                              false, false});
        }
    }
    return result;
}
ar::Plan Preferences::plan(uint64_t generation, ar::LatencyMode active) const {
    ar::Plan p{generation, source, {}, active};
    for (const auto& [id, d] : devices) {
        if (d.checked && source != id) {
            p.outputs.emplace(id, d.volume);
        }
    }
    p.normalize();
    return p;
}
namespace {
void reportLine(QTextStream& out, const ar::Line& line, unsigned sourceRate) {
    static const QStringList phases{"未启动", "启动中", "已连接", "离线", "失败"};
    out << phases.value(int(line.phase));
    if (line.failure) {
        out << " · " << QString::fromStdString(line.failure.stage) << " · 0x"
            << QString::number(quint32(line.failure.code), 16);
    }
    if (line.retries) {
        out << " · 重试 " << line.retries;
    }
    if (!line.live() || !line.stats) {
        out << "\n";
        return;
    }
    const auto& stats = *line.stats;
    out << " · " << rate(line.format.rate) << " · " << line.format.channels << " 声道"
        << " · 周期 " << QString::number(1000. * line.period / line.format.rate, 'f', 2) << " ms · 缓冲容量 "
        << line.buffer << " 帧\n";
    out << "帧数 " << stats.frames.load() << "   包 " << stats.packets.load() << "   不连续 "
        << stats.interruptions.load() << "   MMCSS " << (stats.mmcss ? "开" : "关");
    if (sourceRate) {
        out << "\n"
            << (line.lowPeriod ? "协商周期" : "常规周期") << "   " << (stats.converting ? "重采样" : "同频直通")
            << "   校正 " << stats.ppm.load() << " ppm"
            << "   欠载 " << stats.underflows.load() << "   丢帧 " << stats.dropped.load() << "\n队列 "
            << QString::number(1000. * stats.fill.load() / sourceRate, 'f', 1) << " ms"
            << "   预留 " << QString::number(1000. * stats.reserve.load() / sourceRate, 'f', 1) << " ms"
            << "   已提交待播 " << stats.padding.load() << " 帧";
        if (stats.lastSubmit.load()) {
            out << "   取包至提交约 " << QString::number(stats.queueAge.load() / 1.e6, 'f', 1) << " ms";
        }
    } else {
        out << "   时间戳异常 " << stats.badTimestamps.load();
    }
    out << "\n";
}
} // namespace
QString report(const ar::Snapshot& view) {
    QString text;
    QTextStream out(&text);
    out << "AudioRepeater " << QCoreApplication::applicationVersion() << " · "
        << QDateTime::currentDateTime().toString(Qt::ISODate) << "\n";
    out << "可用播放设备 " << view.devices.size() << " 台 · 设备通知 " << (view.watching ? "已启用" : "未启用")
        << "\n";
    if (view.directoryError) {
        out << errorText(view.directoryError) << "\n";
    }
    out << "来源  ";
    reportLine(out, view.source, 0);
    int n = 0;
    // Match the order of checked rows, without exposing endpoint identifiers.
    for (const auto& dev : view.devices) {
        if (auto it = view.outputs.find(dev.id); it != view.outputs.end()) {
            out << "\n输出 " << ++n << "  ";
            reportLine(out, it->second, view.source.format.rate);
        }
    }
    for (const auto& [id, line] : view.outputs) {
        if (std::none_of(view.devices.begin(), view.devices.end(), [&](auto& d) { return d.id == id; })) {
            out << "\n输出 " << ++n << "  ";
            reportLine(out, line, view.source.format.rate);
        }
    }
    out.flush();
    return text;
}

namespace {
class SettingsWindow final : public QDialog {
public:
    explicit SettingsWindow(QWidget* owner) : QDialog(owner, Qt::Dialog | Qt::FramelessWindowHint) {
        setObjectName("settingsDialog");
        setWindowTitle("转发设置");
        setAttribute(Qt::WA_TranslucentBackground);
        const QSize available = owner->screen()->availableGeometry().size();
        setFixedWidth(std::min(540, available.width() - 8));
        compact = width() < 480 || available.height() < 500;
        inset = compact ? 16 : 24;
    }
    void fit(bool details) {
        if (parentWidget() && !isVisible()) {
            setScreen(parentWidget()->screen());
        }
        layout()->activate();
        const auto room = screen()->availableGeometry().adjusted(4, 4, -4, -4);
        if (!details) {
            collapsedHeight_ = layout()->sizeHint().height();
        }
        setFixedHeight(std::min(room.height(), collapsedHeight_ + (details ? 172 : 0)));
        auto topLeft = isVisible() ? pos() : parentWidget()->frameGeometry().center() - rect().center();
        topLeft.setX(std::clamp(topLeft.x(), room.left(), std::max(room.left(), room.right() - width() + 1)));
        topLeft.setY(std::clamp(topLeft.y(), room.top(), std::max(room.top(), room.bottom() - height() + 1)));
        move(topLeft);
    }
    static constexpr int margin = 10;
    int inset;
    bool compact;

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto card = QRectF(rect()).adjusted(margin, margin, -margin, -margin);
        if (!t.contrast) {
            for (int i = 8; i > 0; --i) {
                panel(p, card.adjusted(-i, 2 - i, i, i + 2), 15 + i,
                      QColor(0, 0, 0, (9 - i) * (t.dark ? 4 : 2)), Qt::transparent, 0);
            }
        }
        panel(p, card, 15, t.window, t.line);
        const int cy = margin + (compact ? 25 : 30);
        glyph(p, "settings", QRectF(margin + inset, cy - 10, 20, 20), t.action);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && event->position().y() < margin + (compact ? 50 : 60) &&
            windowHandle() && windowHandle()->startSystemMove()) {
            event->accept();
            return;
        }
        QDialog::mousePressEvent(event);
    }

private:
    int collapsedHeight_ = 0;
};

class DiagnosticSummary final : public QAbstractButton {
public:
    DiagnosticSummary() {
        setObjectName("diagnosticSummary");
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(48);
    }
    void setSnapshot(const ar::Snapshot& snapshot) {
        const QString devices = snapshot.directoryError ? "设备枚举失败"
                                : snapshot.listed      ? QString("%1 台可用设备").arg(snapshot.devices.size())
                                                       : "正在查找设备";
        const QString notice = snapshot.watching ? "设备通知已启用" : "设备通知未启用";
        if (devices_ == devices && notice_ == notice) {
            return;
        }
        devices_ = devices;
        notice_ = notice;
        watching_ = snapshot.watching;
        setAccessibleName("诊断详情，" + devices_ + "，" + notice_);
        update();
    }
    QSize sizeHint() const override { return {260, 48}; }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool focused = hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange);
        panel(p, rect(), 10, underMouse() ? t.hover : t.soft, focused ? t.action : t.line, focused ? 1.5 : 1);
        const int cy = height() / 2;
        glyph(p, "monitor", QRectF(14, cy - 9, 18, 18), t.sub);
        const auto face = ui::font(13);
        const int textWidth = QFontMetrics(face).horizontalAdvance(devices_) + 2;
        label(p, {41, 0, textWidth, height()}, devices_, face, t.text);
        const int x = 41 + textWidth + (width() < 370 ? 12 : 20);
        p.setPen(Qt::NoPen);
        p.setBrush(watching_ ? t.positive : t.warning);
        p.drawEllipse(QPointF(x + 3, cy), 3, 3);
        label(p, {x + 12, 0, width() - x - 80, height()}, notice_, face, t.sub);
        label(p, {width() - 65, 0, 35, height()}, isChecked() ? "收起" : "详情", face, t.action);
        p.translate(width() - 22, cy);
        if (isChecked()) {
            p.rotate(180);
        }
        glyph(p, "chevron", QRectF(-8, -8, 16, 16), t.action);
    }

private:
    QString devices_, notice_;
    bool watching_ = false;
};
} // namespace

bool settingsDialog(QWidget* owner, Preferences& prefs, ar::Router& router,
                    const std::function<void(ThemeMode)>& previewTheme) {
    SettingsWindow dialog(owner);
    const bool compact = dialog.compact;
    auto* layout = new QVBoxLayout(&dialog);
    const int side = dialog.margin + dialog.inset;
    layout->setContentsMargins(side, dialog.margin, side, dialog.margin + (compact ? 10 : 17));
    layout->setSpacing(0);
    auto text = [](const QString& value, int px, bool muted = false) {
        auto* label = new QLabel(value);
        label->setTextFormat(Qt::PlainText);
        label->setFont(ui::font(px, muted ? QFont::Normal : QFont::DemiBold));
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        if (muted) {
            label->setProperty("muted", true);
        }
        return label;
    };
    auto divider = [](QVBoxLayout* parent) {
        auto* line = new QFrame;
        line->setObjectName("settingsDivider");
        line->setFixedHeight(1);
        parent->addWidget(line);
    };
    auto* header = new QHBoxLayout;
    header->setContentsMargins(30, compact ? 8 : 13, 0, compact ? 8 : 13);
    header->addWidget(text("转发设置", 18), 1);
    auto* close = new Button("取消并关闭设置", "dismiss", "", Button::Close);
    close->setObjectName("settingsClose");
    header->addWidget(close);
    layout->addLayout(header);
    divider(layout);

    auto* preferences = new QWidget;
    auto* options = new QVBoxLayout(preferences);
    options->setContentsMargins(0, 0, 0, 0);
    options->setSpacing(0);
    layout->addWidget(preferences);
    auto option = [&](const QString& title, CapsuleSwitch* control) {
        auto* row = new QHBoxLayout;
        row->setSpacing(compact ? 8 : 14);
        auto* captions = new QVBoxLayout;
        captions->setSpacing(compact ? 1 : 4);
        captions->addWidget(text(title, 15));
        auto* hint = text("", 13, true);
        captions->addWidget(hint);
        row->addLayout(captions, 1);
        control->setAccessibleName(title);
        control->setFixedWidth(compact ? 168 : 206);
        row->addWidget(control);
        options->addLayout(row);
        return hint;
    };
    options->addSpacing(compact ? 10 : 20);
    auto* buffers = new CapsuleSwitch("bufferSwitch", {{0, "自适应", "pulse"}, {1, "稳定", "shield"}},
                                      prefs.mode == ar::LatencyMode::Stable ? 1 : 0, false);
    auto* bufferHint = option("缓冲策略", buffers);
    auto* appearance = new CapsuleSwitch("themeSwitch", {{int(ThemeMode::Light), "浅色", "sun"},
                                                         {int(ThemeMode::Dark), "深色", "moon"},
                                                         {int(ThemeMode::System), "跟随系统", "monitor"}},
                                         int(prefs.appearance), true);
    options->addSpacing(compact ? 10 : 20);
    auto* themeHint = option("外观主题", appearance);
    options->addSpacing(compact ? 10 : 20);
    divider(options);

    layout->addSpacing(compact ? 5 : 12);
    auto* tools = new QHBoxLayout;
    tools->setSpacing(4);
    tools->addWidget(text("设备与诊断", 15), 1);
    auto* copy = new Button("复制诊断", "copy", "复制", Button::Link);
    auto* save = new Button("导出诊断", "export", "导出", Button::Link);
    copy->setObjectName("copyReport");
    copy->setToolTip("复制诊断");
    save->setObjectName("exportReport");
    save->setToolTip("导出诊断");
    tools->addWidget(copy);
    tools->addWidget(save);
    layout->addLayout(tools);
    layout->addSpacing(compact ? 4 : 8);
    auto* summary = new DiagnosticSummary;
    layout->addWidget(summary);
    auto* stats = new QPlainTextEdit;
    stats->setObjectName("statistics");
    stats->setAccessibleName("诊断详情");
    stats->setReadOnly(true);
    stats->setFont(ui::font(13));
    stats->setMinimumHeight(50);
    stats->hide();
    layout->addWidget(stats, 1);
    layout->addSpacing(compact ? 10 : 18);
    divider(layout);
    layout->addSpacing(compact ? 8 : 14);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(10);
    auto* footer = text("", 12, true);
    actions->addWidget(footer, 1);
    auto* cancel = new Button("取消设置", "", "取消", Button::Link);
    auto* done = new Button("保存设置", "", "完成", Button::Primary);
    cancel->setObjectName("settingsCancel");
    done->setObjectName("settingsDone");
    done->setFixedSize(compact ? 84 : 98, compact ? 34 : 38);
    actions->addWidget(cancel);
    actions->addWidget(done);
    layout->addLayout(actions);
    auto setBufferHint = [&] {
        const bool stable = buffers->value() == 1;
        bufferHint->setText(stable ? "减少断音，延迟略高" : "优先降低延迟");
        footer->setText(stable == (prefs.mode == ar::LatencyMode::Stable)
                            ? "AudioRepeater  " + QCoreApplication::applicationVersion()
                            : "下次开始转发时生效");
    };
    auto style = [&] {
        const auto mode = static_cast<ThemeMode>(appearance->value());
        const auto& t = theme();
        themeHint->setText(mode == ThemeMode::System ? (t.dark ? "跟随系统 · 深色" : "跟随系统 · 浅色")
                                                     : (t.dark ? "深色模式" : "浅色模式"));
        dialog.setStyleSheet(
            QString("QLabel[muted=true] {color:%1;} QFrame#settingsDivider {background:%2;}"
                    "QPlainTextEdit#statistics {background:%3; border:1px solid %2;"
                    " border-radius:10px; padding:8px; margin-top:6px; color:%4;}"
                    "QPlainTextEdit#statistics:focus {border-color:%5;}")
                .arg(t.sub.name(), t.line.name(), t.soft.name(), t.text.name(), t.action.name()));
        dialog.update();
    };
    setBufferHint();
    style();
    QObject::connect(buffers->group(), &QButtonGroup::idToggled, &dialog, [&](int, bool checked) {
        if (checked) {
            setBufferHint();
        }
    });
    QObject::connect(appearance->group(), &QButtonGroup::idToggled, &dialog, [&](int id, bool checked) {
        if (checked) {
            previewTheme(static_cast<ThemeMode>(id));
            style();
        }
    });
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, &dialog, style);
    auto refresh = [&] {
        const auto view = router.snapshot();
        summary->setSnapshot(view);
        if (!summary->isChecked() || stats->textCursor().hasSelection()) {
            return;
        }
        auto* bar = stats->verticalScrollBar();
        int pos = bar->value();
        stats->setPlainText(report(view));
        bar->setValue(pos);
    };
    QObject::connect(summary, &QAbstractButton::toggled, &dialog, [&](bool expanded) {
        // Leave enough space for the report even on short, high-DPI desktops.
        preferences->setVisible(!expanded || dialog.screen()->availableGeometry().height() >= 470);
        stats->setVisible(expanded);
        dialog.fit(expanded);
        refresh();
    });
    refresh();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &dialog, refresh);
    timer.start(1000);
    QObject::connect(close, &Button::clicked, &dialog, &QDialog::reject);
    QObject::connect(cancel, &Button::clicked, &dialog, &QDialog::reject);
    QObject::connect(done, &Button::clicked, &dialog, &QDialog::accept);
    QObject::connect(copy, &Button::clicked, &dialog, [&] {
        QApplication::clipboard()->setText(report(router.snapshot()));
        copy->setSymbol("tick");
        copy->setText("已复制");
        QTimer::singleShot(1600, copy, [copy] {
            copy->setSymbol("copy");
            copy->setText("复制");
        });
    });
    QObject::connect(save, &Button::clicked, &dialog, [&] {
        const auto bytes = report(router.snapshot()).toUtf8();
        QString path = QFileDialog::getSaveFileName(&dialog, "导出诊断", "AudioRepeater-diagnostics.txt",
                                                    "文本文件 (*.txt)");
        if (path.isEmpty()) {
            return;
        }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            QMessageBox::warning(&dialog, "导出诊断", "写入失败，请选择可写的目录。");
        }
    });
    dialog.fit(false);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    prefs.appearance = static_cast<ThemeMode>(appearance->value());
    prefs.mode = buffers->value() ? ar::LatencyMode::Stable : ar::LatencyMode::Automatic;
    return true;
}
} // namespace ui
