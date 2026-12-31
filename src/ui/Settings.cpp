#include "ui/Settings.h"
#include "ui/Controls.h"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRadioButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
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

bool settingsDialog(QWidget* owner, Preferences& prefs, ar::Router& router) {
    QDialog dialog(owner);
    dialog.setObjectName("settingsDialog");
    dialog.setWindowTitle("转发设置");
    dialog.setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    const auto& t = theme();
    dialog.setStyleSheet(
        QString("QRadioButton {spacing:7px; padding:3px; border:1px solid transparent; border-radius:5px;}"
                "QRadioButton:focus {border-color:%1;} QRadioButton::indicator {width:11px;height:11px;"
                "border:2px solid %2;background:%3;border-radius:7px;}"
                "QRadioButton::indicator:checked {width:7px;height:7px;border:4px solid %1;background:%3;}"
                "QRadioButton::indicator:hover {border-color:%1;}")
            .arg(t.action.name(), t.stroke.name(), t.window.name()));
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(10);
    auto title = [&](const QString& text) {
        auto* h = new QLabel(text);
        h->setFont(ui::font(15, QFont::DemiBold));
        layout->addWidget(h);
    };
    auto row = [&](QButtonGroup& group, const QStringList& options, int selected) {
        auto* line = new QHBoxLayout;
        for (int i = 0; i < options.size(); i++) {
            auto* radio = new QRadioButton(options[i]);
            group.addButton(radio, i);
            radio->setCursor(Qt::PointingHandCursor);
            radio->setChecked(i == selected);
            line->addWidget(radio);
        }
        line->addStretch();
        layout->addLayout(line);
    };
    QButtonGroup buffers, appearance;
    title("缓冲策略");
    row(buffers, {"自动低延迟", "稳定优先"}, prefs.mode == ar::LatencyMode::Stable ? 1 : 0);
    auto* note = new QLabel("偶尔断音时可选择「稳定优先」，下次开始转发时生效。");
    note->setWordWrap(true);
    note->setFont(ui::font(13));
    note->setStyleSheet("color:" + theme().sub.name());
    layout->addWidget(note);
    title("外观");
    row(appearance, {"跟随系统", "浅色", "深色"}, int(prefs.appearance));
    title("设备与诊断");
    auto* stats = new QPlainTextEdit;
    stats->setObjectName("statistics");
    stats->setReadOnly(true);
    stats->setFont(ui::font(13));
    stats->setMinimumHeight(95);
    stats->setStyleSheet(
        QString("QPlainTextEdit{background:%1;border:1px solid %2;border-radius:8px;padding:6px;}")
            .arg(theme().soft.name(), theme().line.name()));
    auto refresh = [&] {
        if (stats->textCursor().hasSelection()) {
            return;
        }
        auto* bar = stats->verticalScrollBar();
        int pos = bar->value();
        stats->setPlainText(report(router.snapshot()));
        bar->setValue(pos);
    };
    refresh();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &dialog, refresh);
    timer.start(1000);
    layout->addWidget(stats, 1);
    auto* actions = new QHBoxLayout;
    auto* copy = new Button("复制诊断", "", "复制诊断", Button::Secondary);
    auto* save = new Button("导出诊断", "", "导出诊断", Button::Secondary);
    auto* done = new Button("保存设置", "", "完成", Button::Primary);
    done->setObjectName("settingsDone");
    actions->addWidget(copy);
    actions->addWidget(save);
    actions->addStretch();
    actions->addWidget(done);
    layout->addLayout(actions);
    QObject::connect(done, &Button::clicked, &dialog, &QDialog::accept);
    QObject::connect(copy, &Button::clicked, &dialog, [&] {
        QApplication::clipboard()->setText(stats->toPlainText());
        copy->setText("已复制");
        QTimer::singleShot(1600, copy, [copy] { copy->setText("复制诊断"); });
    });
    QObject::connect(save, &Button::clicked, &dialog, [&] {
        QString path = QFileDialog::getSaveFileName(&dialog, "导出诊断", "AudioRepeater-diagnostics.txt",
                                                    "文本文件 (*.txt)");
        if (path.isEmpty()) {
            return;
        }
        QSaveFile file(path);
        auto bytes = stats->toPlainText().toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            QMessageBox::warning(&dialog, "导出诊断", "写入失败，请选择可写的目录。");
        }
    });
    dialog.resize(QSize(520, 480).boundedTo(owner->screen()->availableGeometry().size() - QSize(24, 64)));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    prefs.appearance = static_cast<ThemeMode>(appearance.checkedId());
    prefs.mode = buffers.checkedId() ? ar::LatencyMode::Stable : ar::LatencyMode::Automatic;
    return true;
}
} // namespace ui
