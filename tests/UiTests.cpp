#include "MainWindow.h"
#include "Checks.h"
#include <QApplication>
#include <QBackingStore>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QFontDatabase>
#include <QPaintEngine>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QScreen>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <QVariantAnimation>
#include <QSignalSpy>
#include <algorithm>
#include <QBuffer>
#include <QImage>
#include <QDataStream>
#include <exception>
#include <iostream>

using namespace ar;
namespace {
class Fixture final : public Router {
public:
    Snapshot data;
    int refreshes = 0;
    Id retried;
    Plan last;
    Fixture() {
        data.listed = true;
        data.watching = true;
        data.devices = {{L"A", L"游戏耳机", L"USB", DeviceKind::Headphones, true, 48000, 2},
                        {L"B", L"HDMI 采集卡", L"HDMI", DeviceKind::Digital, false, 48000, 2},
                        {L"C", L"桌面音箱", L"USB", DeviceKind::Speaker, false, 44100, 2},
                        {L"D", L"蓝牙耳机", L"蓝牙", DeviceKind::Bluetooth, false, 48000, 2},
                        {L"E", L"显示器扬声器", L"DisplayPort", DeviceKind::Display, false, 48000, 2}};
    }
    void apply(Plan p) override {
        last = std::move(p);
        data.generation = last.generation;
        data.source = {};
        data.outputs.clear();
        if (last.enabled()) {
            data.source.phase = Phase::Starting;
            for (auto& [id, g] : last.outputs) {
                data.outputs[id].phase = Phase::Starting;
            }
        }
    }
    void live(bool signal = true) {
        const auto time = monotonicNow();
        data.source.phase = Phase::Live;
        data.source.stats = std::make_shared<LiveStats>();
        data.source.stats->lastSignal = signal ? time : 0;
        data.source.stats->lastPacket = time;
        data.source.stats->peak = signal ? .13f : 0.f;
        data.source.period = 480;
        for (auto& [id, line] : data.outputs) {
            line.phase = Phase::Live;
            line.stats = std::make_shared<LiveStats>();
            line.period = id == L"C" ? 441 : 240;
            line.format.rate = id == L"C" ? 44100 : 48000;
            line.stats->lastSubmit = time;
            line.stats->frames = 48000;
            line.stats->converting = id == L"C";
        }
    }
    void refresh() override { refreshes++; }
    void retry(const Id& id) override { retried = id; }
    void suspend(bool flag) override { data.suspended = flag; }
    Snapshot snapshot() const override { return data; }
};

void settle(int duration = 10) {
    QTest::qWait(duration);
    QApplication::processEvents();
}
template <class T> T* child(QWidget* w, const char* name) {
    auto* result = dynamic_cast<T*>(w->findChild<QWidget*>(QString::fromLatin1(name)));
    CHECK(result != nullptr);
    return result;
}
ui::OutputRow* row(MainWindow& w, const Id& id) {
    for (QWidget* widget : w.findChildren<QWidget*>("targetRow")) {
        auto* r = dynamic_cast<ui::OutputRow*>(widget);
        if (r && r->entry.id == id && r->isVisible()) {
            return r;
        }
    }
    return nullptr;
}
void click(QWidget* w) {
    CHECK(w);
    QTest::mouseClick(w, Qt::LeftButton, Qt::NoModifier, QPoint(13, w->height() / 2));
    settle();
}
QString outputDir;
void snap(QWidget& w, const QString& label) {
    if (outputDir.isEmpty()) {
        return;
    }
    auto pix = w.grab();
    if (auto* pop = QApplication::activePopupWidget(); pop && pop->isVisible()) {
        QPainter p(&pix);
        auto rect = pop->frameGeometry().translated(-w.mapToGlobal(QPoint()));
        p.drawPixmap(rect.topLeft(), pop->grab());
    }
    CHECK(pix.save(outputDir + "/" + label + ".png"));
}
template <typename Action> void withSettings(MainWindow& owner, Action test) {
    std::exception_ptr error;
    bool opened = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &owner, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            return;
        }
        opened = true;
        try {
            CHECK(dialog->objectName() == "settingsDialog");
            test(dialog);
            CHECK(!dialog->isVisible());
        } catch (...) {
            error = std::current_exception();
            dialog->reject();
        }
    });
    timer.start(55);
    click(child<ui::Button>(&owner, "openSettings"));
    if (error) {
        std::rethrow_exception(error);
    }
    CHECK(opened && !QApplication::activeModalWidget());
}
class PaintProbe final : public QObject {
public:
    bool mainRaster = false, settingsRaster = false;
    bool eventFilter(QObject* obj, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            auto* widget = qobject_cast<QWidget*>(obj);
            if (widget && widget->isWindow() && widget->backingStore() && widget->windowHandle()) {
                const bool settings = widget->objectName() == "settingsDialog";
                if ((settings && !settingsRaster) || (!mainRaster && dynamic_cast<MainWindow*>(widget))) {
                    auto* device = widget->backingStore()->paintDevice();
                    auto* engine = device ? device->paintEngine() : nullptr;
                    if (engine) {
                        const bool raster = engine->type() == QPaintEngine::Raster;
                        const bool surface = widget->windowHandle()->surfaceType() == QSurface::RasterSurface;
                        std::cout << (settings ? "settings" : "main") << " platform="
                                  << QGuiApplication::platformName().toStdString() << " rasterEngine="
                                  << raster << " rasterSurface=" << surface << std::endl;
                        (settings ? settingsRaster : mainRaster) = raster && surface;
                    }
                }
            }
        }
        return false;
    }
};
void settingsControls(const QString& path) {
    using ui::ThemeMode;
    PaintProbe probe;
    qApp->installEventFilter(&probe);
    {
        QSettings ini(path, QSettings::IniFormat);
        ini.setValue("theme", int(ThemeMode::Dark));
    }
    auto fixture = std::make_unique<Fixture>();
    auto* mock = fixture.get();
    MainWindow owner(path, std::move(fixture), false);
    owner.show();
    settle();
    click(row(owner, L"B"));
    auto* toggle = child<ui::Button>(&owner, "toggle");
    click(toggle);
    mock->live();
    owner.sync();
    const auto generation = mock->last.generation;
    CHECK(ui::theme().dark && mock->last.mode == LatencyMode::Automatic);
    withSettings(owner, [&](QDialog* dialog) {
        CHECK(dialog->windowFlags().testFlag(Qt::FramelessWindowHint));
        CHECK(dialog->testAttribute(Qt::WA_TranslucentBackground));
        auto* buffers = child<ui::CapsuleSwitch>(dialog, "bufferSwitch");
        auto* appearance = child<ui::CapsuleSwitch>(dialog, "themeSwitch");
        CHECK(buffers->value() == 0 && appearance->value() == int(ThemeMode::Dark));
        CHECK(buffers->width() == appearance->width() && buffers->x() == appearance->x());
        const auto room = dialog->screen()->availableGeometry().adjusted(-1, -1, 1, 1);
        CHECK(room.contains(dialog->geometry()));
        auto* done = child<ui::Button>(dialog, "settingsDone");
        auto* summary = child<QAbstractButton>(dialog, "diagnosticSummary");
        auto* stats = child<QPlainTextEdit>(dialog, "statistics");
        CHECK(summary->accessibleName().contains("5 台可用设备") && !stats->isVisible());
        const int original = dialog->height();
        for (auto* control : {buffers, appearance}) {
            for (auto* choice : control->group()->buttons()) {
                CHECK(!choice->accessibleName().isEmpty() && !choice->toolTip().isEmpty());
                CHECK(control->rect().contains(choice->geometry()) && choice->height() >= 30);
            }
        }
        auto* stable = buffers->group()->button(1);
        auto* motion = buffers->findChild<QVariantAnimation*>("bufferSwitchMotion");
        CHECK(motion);
        stable->click();
        if (ui::animationsEnabled() && !ui::theme().contrast) {
            CHECK(motion->state() == QAbstractAnimation::Running);
            motion->pause();
            motion->setCurrentTime(40);
            const auto partial = motion->currentValue().toReal();
            CHECK(partial > 0 && partial < 1);
            buffers->group()->button(0)->click();
            CHECK(qFuzzyCompare(motion->startValue().toReal(), partial));
            CHECK(motion->endValue().toReal() == 0);
            stable->click();
        }
        CHECK(buffers->value() == 1);
        click(appearance->group()->button(int(ThemeMode::Light)));
        CHECK(!ui::theme().dark && appearance->value() == int(ThemeMode::Light));
        QTest::keyClick(appearance->group()->checkedButton(), Qt::Key_Right);
        CHECK(ui::theme().dark && appearance->value() == int(ThemeMode::Dark));
        click(appearance->group()->button(int(ThemeMode::System)));
        CHECK(appearance->value() == int(ThemeMode::System));
        CHECK(ui::theme().dark == (QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark));
        settle(200);
        snap(*dialog, "settings-system");
        click(summary);
        CHECK(stats->isVisible() && stats->isReadOnly());
        CHECK(room.contains(dialog->geometry()) && dialog->rect().contains(done->geometry()));
        CHECK(stats->height() >= 100 && stats->geometry().bottom() < done->y());
        CHECK(stats->toPlainText().contains("输出 1") && !stats->toPlainText().contains("游戏耳机"));
        snap(*dialog, "settings-live");
        click(summary);
        CHECK(dialog->height() == original && !stats->isVisible() && buffers->isVisible() &&
              appearance->isVisible());
        if (QGuiApplication::platformName() == "offscreen") {
            click(child<ui::Button>(dialog, "copyReport"));
            const auto copied = QApplication::clipboard()->text();
            CHECK(copied.contains("输出 1") && !copied.contains("游戏耳机"));
        }
        click(appearance->group()->button(int(ThemeMode::Light)));
        CHECK(!ui::theme().dark);
        QTest::keyClick(dialog, Qt::Key_Escape);
    });
    CHECK(ui::theme().dark && mock->last.enabled() && mock->last.generation == generation);
    CHECK(probe.mainRaster && probe.settingsRaster);
    qApp->removeEventFilter(&probe);
    withSettings(owner, [&](QDialog* dialog) {
        CHECK(child<ui::CapsuleSwitch>(dialog, "bufferSwitch")->value() == 0);
        click(child<ui::CapsuleSwitch>(dialog, "themeSwitch")->group()->button(int(ThemeMode::Light)));
        click(child<ui::Button>(dialog, "settingsClose"));
    });
    CHECK(ui::theme().dark);
    withSettings(owner, [&](QDialog* dialog) {
        click(child<ui::CapsuleSwitch>(dialog, "bufferSwitch")->group()->button(1));
        click(child<ui::CapsuleSwitch>(dialog, "themeSwitch")->group()->button(int(ThemeMode::Light)));
        click(child<ui::Button>(dialog, "settingsDone"));
    });
    ui::Preferences saved;
    saved.load(path);
    CHECK(!ui::theme().dark && saved.appearance == ThemeMode::Light && saved.mode == LatencyMode::Stable);
    CHECK(mock->last.generation == generation && mock->last.mode == LatencyMode::Automatic);
    click(toggle);
    click(toggle);
    CHECK(mock->last.mode == LatencyMode::Stable);
    click(toggle);
    owner.close();
}
void outputRowLayout(const QString& path, bool dark) {
    {
        QSettings ini(path, QSettings::IniFormat);
        ini.setValue("theme", dark ? 2 : 1);
    }
    auto fixture = std::make_unique<Fixture>();
    fixture->data.devices.resize(3);
    fixture->data.devices[1] = {L"B", L"LCD-24 (NVIDIA High Definition Audio)", L"", DeviceKind::Display,
                                false, 48000, 2};
    fixture->data.devices[2] = {L"C", L"扬声器 (High Definition Audio Device)", L"", DeviceKind::Speaker,
                                false, 48000, 2};
    MainWindow w(path, std::move(fixture), false);
    const bool offscreen = QGuiApplication::platformName() == "offscreen";
    w.resize(500, 520);
    if (offscreen) {
        w.move(0, 0);
    }
    w.show();
    settle(40);
    auto* target = row(w, L"B");
    CHECK(target);
    const QString mark = dark ? "dark-output-" : "light-output-";
    auto checkFrame = [&](const QString& name) {
        settle();
        if (!offscreen) {
            snap(w, mark + name);
            return;
        }
        // Read the offscreen plugin's backing store. QWidget::grab() would first
        // repaint the row and hide any stale pixels left by a partial update.
        auto frame = [&] { return w.screen()->grabWindow(0, 0, 0, w.width(), w.height()).toImage(); };
        const auto actual = frame();
        CHECK(!actual.isNull());
        if (!outputDir.isEmpty()) {
            CHECK(actual.save(outputDir + "/" + mark + name + ".png"));
        }
        target->repaint();
        settle();
        CHECK(actual == frame());
    };
    auto* group = child<QWidget>(target, "targetVolumeControls");
    auto* slider = child<ui::VolumeSlider>(group, "targetVolume");
    auto* mute = child<ui::Button>(group, "targetMute");
    auto* percent = child<QLabel>(group, "targetPercent");
    CHECK(!group->isVisible());
    const auto checkbox = target->mapTo(&w, QPoint(25, target->height() / 2));
    QTest::mouseMove(w.windowHandle(), checkbox);
    settle();
    QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, checkbox);
    checkFrame("clicked");
    CHECK(target->isChecked() && group->isVisible() && percent->text() == "100%");
    CHECK(target->toolTip().contains(target->entry.name));
    CHECK(target->rect().contains(group->geometry()) && group->y() >= target->height() / 2 - 2);
    CHECK(mute->geometry().right() < slider->x() && slider->geometry().right() < percent->x());
    CHECK(group->rect().contains(percent->geometry()) && percent->width() >= percent->sizeHint().width());
    CHECK(slider->height() == group->height());
    const auto track = slider->geometry();
    auto clickCenter = [&](QWidget* widget) {
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                          widget->mapTo(&w, widget->rect().center()));
    };
    clickCenter(percent);
    CHECK(target->isChecked() && slider->value() == 100);
    clickCenter(mute);
    checkFrame("muted");
    CHECK(target->isChecked() && slider->value() == 0 && percent->text() == "0%");
    CHECK(slider->geometry() == track);
    clickCenter(mute);
    CHECK(slider->value() == 100);
    const auto center = slider->mapTo(&w, slider->rect().center());
    QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                      slider->mapTo(&w, QPoint(slider->width() - 9, slider->height() / 2)));
    QTest::mouseMove(w.windowHandle(), center);
    QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, center);
    CHECK(target->isChecked() && std::abs(slider->value() - 50) <= 2);
    CHECK(percent->text() == QString::number(slider->value()) + "%");
    QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                      target->mapTo(&w, QPoint(group->x() + 12, 21)));
    checkFrame("unchecked");
    CHECK(!target->isChecked() && !group->isVisible());
    QTest::keyClick(target, Qt::Key_Space);
    checkFrame("keyboard");
    CHECK(target->isChecked() && group->isVisible());
    w.resize(800, 520);
    checkFrame("wide");
    CHECK(target->rect().contains(group->geometry()));
    CHECK(group->geometry().center().y() == target->rect().center().y());
    w.resize(500, 520);
    checkFrame("narrow");
    CHECK(group->y() >= target->height() / 2 - 2 && slider->geometry() == track);
    w.close();
}
void trayAndExit(const QString& path, bool dark) {
    const QString mark = dark ? "dark-" : "light-";
    {
        QSettings ini(path, QSettings::IniFormat);
        ini.setValue("theme", dark ? 2 : 1);
    }
    auto fixture = std::make_unique<Fixture>();
    auto* mock = fixture.get();
    MainWindow w(path, std::move(fixture), true);
    w.show();
    settle(50);
    auto* tray = w.findChild<QSystemTrayIcon*>();
    CHECK(tray && tray->isVisible() && !tray->icon().isNull());
    const bool registered = tray->geometry().isValid();
    if (QCoreApplication::arguments().contains("--require-tray")) {
        CHECK(registered);
    }
    auto* menu = tray->contextMenu();
    CHECK(menu && menu->actions().size() == 4);
    auto* show = menu->actions().at(0);
    auto* toggle = menu->actions().at(1);
    auto* quit = menu->actions().at(3);
    CHECK(!toggle->isEnabled() && quit->text() == "退出软件");
    auto openMenu = [&](QAction* active, QString state) {
        menu->popup(w.screen()->availableGeometry().bottomRight() - QPoint(4, 4));
        CHECK(QTest::qWaitFor([&] { return menu->isVisible() && menu->windowHandle()->isExposed(); }, 1000));
        settle(30);
        CHECK(menu->isVisible());
        menu->setActiveAction(active);
        settle();
        CHECK(menu->activeAction() == active);
        auto image = menu->grab().toImage();
        if (!outputDir.isEmpty()) {
            CHECK(image.save(outputDir + "/" + mark + "tray-" + state + ".png"));
        }
        std::cout << "tray: " << menu->width() << " x " << menu->height()
                  << " item " << menu->actionGeometry(show).height() << std::endl;
        CHECK(image.pixelColor(0, 0).alpha() == 0 && image.pixelColor(image.width() - 1, 0).alpha() == 0);
        CHECK(image.pixelColor(image.width() / 2, image.height() / 2).alpha() == 255);
        CHECK(menu->height() <= 106 && menu->actionGeometry(show).height() <= 30);
        CHECK(menu->actionAt(menu->actionGeometry(active).center()) == active);
    };
    openMenu(show, "idle");
    QTest::keyClick(menu, Qt::Key_Escape);
    settle();
    CHECK(!menu->isVisible());
    click(row(w, L"B"));
    CHECK(toggle->isEnabled());
    click(child<ui::Button>(&w, "minimize"));
    CHECK(tray->isVisible());
    CHECK(registered ? w.isHidden() : (w.isVisible() && w.isMinimized()));
    show->trigger();
    settle();
    CHECK(w.isVisible() && !w.isMinimized() && tray->isVisible());
    CHECK(!registered || tray->geometry().isValid());
    tray->hide();
    click(child<ui::Button>(&w, "minimize"));
    CHECK(w.isVisible() && w.isMinimized());
    w.restoreWindow();
    tray->show();
    settle();
    CHECK(w.isVisible() && !w.isMinimized());
    CHECK(!registered || tray->geometry().isValid());
    openMenu(toggle, "ready");
    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(toggle).center());
    settle();
    CHECK(mock->last.enabled() && !menu->isVisible());
    const auto gen = mock->last.generation;
    mock->live();
    w.sync();
    CHECK(toggle->text() == "停止转发" && quit->text() == "停止并退出");
    openMenu(toggle, "live");
    QTest::keyClick(menu, Qt::Key_Escape);
    settle();
    auto* close = child<ui::Button>(&w, "close");
    click(close);
    auto* prompt = child<QDialog>(&w, "exitConfirmation");
    CHECK(prompt->isVisible() && prompt->isModal() && !toggle->isEnabled());
    CHECK(mock->last.enabled() && mock->last.generation == gen && tray->isVisible());
    CHECK(!w.close() && w.findChildren<QDialog*>("exitConfirmation").size() == 1);
    auto* cancel = child<QPushButton>(prompt, "cancelExit");
    CHECK(cancel->isDefault() && prompt->focusWidget() == cancel);
    snap(*prompt, mark + "exit");
    QTest::keyClick(cancel, Qt::Key_Return);
    settle();
    CHECK(!QApplication::activeModalWidget() && w.isVisible() && toggle->isEnabled());
    CHECK(mock->last.enabled() && mock->last.generation == gen);
    CHECK(!w.close());
    settle();
    QTest::keyClick(child<QDialog>(&w, "exitConfirmation"), Qt::Key_Escape);
    settle();
    CHECK(!QApplication::activeModalWidget() && mock->last.enabled() && mock->last.generation == gen);
    click(close);
    click(child<ui::Button>(&w, "dismissExit"));
    CHECK(!QApplication::activeModalWidget() && mock->last.enabled() && w.isVisible());
    click(close);
    click(child<QPushButton>(&w, "cancelExit"));
    CHECK(w.isVisible() && tray->isVisible() && mock->last.enabled() && mock->last.generation == gen);
    w.hide();
    settle(60);
    openMenu(quit, "quit");
    QTest::keyClick(menu, Qt::Key_Return);
    settle();
    CHECK(w.isVisible() && child<QDialog>(&w, "exitConfirmation")->isVisible());
    CHECK(mock->last.enabled() && mock->last.generation == gen);
    click(child<QPushButton>(&w, "confirmExit"));
    CHECK(!w.isVisible() && !tray->isVisible() && !mock->last.enabled() && mock->last.generation == gen + 1);
}
void makeIcon() {
    // Keep the Explorer icon in sync with the app's vector mark.
    ui::applyTheme(ui::ThemeMode::Light);
    const auto icon = ui::appIcon();
    std::vector<QByteArray> images;
    const unsigned sizes[] = {16, 20, 24, 32, 40, 48, 64, 128, 256};
    for (const unsigned size : sizes) {
        auto img = icon.pixmap(QSize(int(size), int(size)), 1.)
                       .toImage()
                       .scaled(int(size), int(size), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QByteArray data;
        QBuffer buffer(&data);
        CHECK(buffer.open(QIODevice::WriteOnly));
        CHECK(img.save(&buffer, "PNG"));
        if (size == 64) {
            CHECK(img.save(outputDir + "/favicon.png"));
        }
        images.push_back(data);
    }
    QFile file(outputDir + "/favicon.ico");
    CHECK(file.open(QIODevice::WriteOnly));
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint16(0) << quint16(1) << quint16(images.size());
    quint32 pos = 6 + 16 * quint32(images.size());
    for (size_t i = 0; i < images.size(); ++i) {
        quint32 len = static_cast<quint32>(images[i].size());
        stream << quint8(sizes[i]) << quint8(sizes[i]) << quint8(0) << quint8(0) << quint16(1) << quint16(32)
               << len << pos;
        pos += len;
    }
    for (auto& data : images) {
        CHECK(file.write(data) == data.size());
    }
}
void captureMotion(MainWindow& w, ui::SourceButton& source, QVariantAnimation& motion) {
    if (!QCoreApplication::arguments().contains("--motion-frames") || outputDir.isEmpty() ||
        !ui::animationsEnabled()) {
        return;
    }
    const QString folder = "menu-motion/";
    CHECK(QDir(outputDir).mkpath(folder));
    int frame = 0;
    auto save = [&] { snap(w, folder + QString::number(frame++).rightJustified(3, '0')); };
    save();
    for (int i = 0; i < 2; ++i) {
        source.click();
        CHECK(motion.state() == QAbstractAnimation::Running);
        motion.pause();
        const int duration = motion.duration();
        for (int t = 10; t < duration; t += 10) {
            motion.setCurrentTime(t);
            save();
        }
        motion.resume();
        CHECK(QTest::qWaitFor([&] { return motion.state() == QAbstractAnimation::Stopped; }, 750));
        save();
    }
    std::cout << "menu frames=" << frame << std::endl;
}
void toggleSourceMenu() {
    auto fixture = std::make_unique<Fixture>();
    // Three devices with the default source last, like a typical desktop.
    fixture->data.devices.resize(3);
    std::rotate(fixture->data.devices.begin(), fixture->data.devices.begin() + 1, fixture->data.devices.end());
    MainWindow w({}, std::move(fixture), false);
    w.show();
    settle(50);
    auto* source = child<ui::SourceButton>(&w, "source");
    auto* list = child<QListWidget>(&w, "sourceOptions");
    auto* popup = list->window();
    const QPoint card = source->rect().center();
    const QPoint arrow(source->width() - 25, source->height() / 2);
    auto clickCard = [&](QPoint pos) {
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, source->mapTo(&w, pos));
    };
    // Both QWidget activation and native QWindow events must toggle, not reopen.
    click(source);
    CHECK(source->expanded());
    click(source);
    settle(240);
    CHECK(!source->expanded() && !popup->isVisible());
    for (auto pos : {card, arrow}) {
        clickCard(pos);
        settle(230);
        CHECK(source->expanded() && popup->isVisible());
        clickCard(pos);
        settle(230);
        CHECK(!source->expanded() && !popup->isVisible());
    }
    CHECK(!row(w, L"A") && !row(w, L"B")->isChecked());
    auto* clip = child<QWidget>(&w, "sourceReveal");
    auto* motion = popup->findChild<QVariantAnimation*>("sourceTransition");
    CHECK(motion);
    captureMotion(w, *source, *motion);
    auto waitUntil = [&](bool expanded) {
        CHECK(QTest::qWaitFor(
            [&] {
                return motion->state() == QAbstractAnimation::Stopped && popup->isVisible() == expanded &&
                       source->expanded() == expanded;
            },
            1000));
        CHECK(expanded ? clip->height() == popup->height() - 12 : !clip->height());
    };
    auto sample = [&](int atPercent) {
        CHECK(motion->state() == QAbstractAnimation::Running);
        motion->pause();
        motion->setCurrentTime(motion->duration() * atPercent / 100);
        CHECK(clip->height() > 0 && clip->height() < popup->height() - 12);
        CHECK(popup->isVisible());
        return clip->height();
    };
    if (ui::animationsEnabled()) {
        clickCard(card);
        const int revealHeight = sample(24);
        CHECK(source->expanded());
        snap(w, "transition-opening");
        clickCard(arrow);
        CHECK(!source->expanded());
        // Mouse dispatch can pump another timer tick before returning. Verify
        // continuity at the actual animation boundary, not the next paint.
        CHECK(qRound(motion->startValue().toReal()*popup->height())-12==revealHeight);
        const int folded = sample(55);
        CHECK(folded < revealHeight);
        snap(w, "transition-closing");
        clickCard(card);
        CHECK(source->expanded());
        CHECK(qRound(motion->startValue().toReal()*popup->height())-12==folded);
        waitUntil(true);
        snap(w, "transition-open");
        clickCard(arrow);
        CHECK(!source->expanded());
        sample(50);
        motion->resume();
        waitUntil(false);
        snap(w, "transition-closed");
        QSignalSpy steps(motion, &QVariantAnimation::valueChanged);
        clickCard(card);
        waitUntil(true);
        const auto opening = steps.count();
        steps.clear();
        clickCard(card);
        waitUntil(false);
        std::cout << "animation steps: open=" << opening << " close=" << steps.count() << std::endl;
        CHECK(opening >= 2 && steps.count() >= 2);
    }
    // Cover a real double-click sequence, including the special mouse event
    // Qt emits when both presses hit the same pixel.
    QTest::mouseDClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, source->mapTo(&w, card), 15);
    waitUntil(false);
    clickCard(card);
    waitUntil(true);
    const QPoint local = popup->mapFromGlobal(source->mapToGlobal(arrow));
    QTest::mousePress(popup, Qt::LeftButton, Qt::NoModifier, local);
    CHECK(popup->testAttribute(Qt::WA_NoMouseReplay));
    QTest::mouseRelease(popup, Qt::LeftButton, Qt::NoModifier, local);
    waitUntil(false);
    // Escape, clicking away, then selecting via the window system.
    clickCard(arrow);
    waitUntil(true);
    QTest::keyClick(list, Qt::Key_Escape);
    CHECK(!source->expanded());
    waitUntil(false);
    clickCard(card);
    waitUntil(true);
    QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, QPoint(60, 20));
    waitUntil(false);
    clickCard(card);
    waitUntil(true);
    const auto index = list->visualItemRect(list->item(0)).center();
    QTest::mouseClick(popup->windowHandle(), Qt::LeftButton, Qt::NoModifier,
                      list->viewport()->mapTo(popup, index));
    CHECK(!source->expanded() && !row(w, L"B") && row(w, L"A"));
    if (ui::animationsEnabled()) {
        CHECK(popup->isVisible());
        CHECK(motion->state() == QAbstractAnimation::Running);
    }
    waitUntil(false);
    clickCard(arrow);
    waitUntil(true);
    CHECK(list->currentRow() == 0);
    QTest::keyClick(list, Qt::Key_Down);
    CHECK(list->currentRow() == 1);
    QTest::keyClick(list, Qt::Key_Escape);
    waitUntil(false);
    CHECK(!row(w, L"B") && row(w, L"C"));
    for (int i = 0; i < 6; i++) {
        clickCard(i % 2 ? arrow : card);
        CHECK(source->expanded() == (i % 2 == 0));
        settle(35);
    }
    waitUntil(false);
    clickCard(card);
    w.hide();
    waitUntil(false);
    w.show();
    settle(45);
    clickCard(arrow);
    waitUntil(true);
    w.resize(w.width() > w.minimumWidth() ? w.width() - 8 : w.width() + 8, w.height());
    waitUntil(false);
    // Cover a popup anchored at the bottom of the available display.
    const auto bounds = w.screen()->availableGeometry();
    const auto target = bounds.bottom() - source->height() - 12;
    w.move(w.x(), target - source->mapTo(&w, QPoint()).y());
    settle();
    clickCard(card);
    const bool upward = popup->geometry().bottom() < source->mapToGlobal(QPoint()).y();
    CHECK(upward);
    if (ui::animationsEnabled()) {
        sample(22);
        CHECK(std::abs(clip->geometry().bottom() - (popup->height() - 7)) <= 1);
        motion->resume();
    }
    waitUntil(true);
    clickCard(arrow);
    waitUntil(false);
    w.close();
}
void flow(QString path, bool dark) {
    const auto mark = dark ? "dark-" : "light-";
    {
        QSettings ini(path, QSettings::IniFormat);
        ini.clear();
        ini.setValue("theme", dark ? 2 : 1);
    }
    auto fixture = std::make_unique<Fixture>();
    auto* mock = fixture.get();
    {
        MainWindow w(path, std::move(fixture), false);
        w.show();
        settle(70);
        auto* toggle = child<ui::Button>(&w, "toggle");
        auto* source = child<ui::SourceButton>(&w, "source");
        auto* status = child<QLabel>(&w, "status");
        auto* count = child<QLabel>(&w, "count");
        CHECK(!toggle->isEnabled() && source->isEnabled() && !row(w, L"A"));
        CHECK(w.width() <= w.screen()->availableGeometry().width());
        CHECK(w.height() <= w.screen()->availableGeometry().height());
        CHECK(w.rect().contains(toggle->mapTo(&w, toggle->rect().bottomRight())));
        CHECK(row(w, L"B") && !row(w, L"B")->isChecked());
        CHECK(count->text() == "已选 0 台");
        snap(w, QString(mark) + "idle");
        click(source);
        CHECK(source->expanded());
        auto* list = child<QListWidget>(&w, "sourceOptions");
        CHECK(list->count() == 5 && list->currentRow() == 0);
        const auto actual = list->window()->geometry();
        const auto screen = list->screen()->availableGeometry();
        const int wanted = std::min(source->width(), screen.width() - 16);
        std::cout << "picker " << actual.width() << " x " << actual.height() << ", source " << source->width()
                  << ", screen " << screen.width() << " x " << screen.height() << std::endl;
        CHECK(std::abs(actual.width() - wanted) <= 1);
        CHECK(std::abs(actual.left() - source->mapToGlobal(QPoint()).x()) <= 1);
        CHECK(screen.adjusted(-1, -1, 1, 1).contains(actual));
        settle(215);
        snap(w, QString(mark) + "picker");
        QTest::keyClick(list, Qt::Key_Down);
        CHECK(list->currentRow() == 1);
        QTest::keyClick(list, Qt::Key_Escape);
        settle(180);
        CHECK(!source->expanded() && !row(w, L"A"));
        click(row(w, L"B"));
        click(row(w, L"C"));
        CHECK(toggle->isEnabled() && count->text() == "已选 2 台");
        auto* slider = child<ui::VolumeSlider>(row(w, L"C"), "targetVolume");
        slider->setValue(72);
        auto* mute = child<ui::Button>(row(w, L"C"), "targetMute");
        click(mute);
        CHECK(slider->value() == 0 && row(w, L"C")->isChecked());
        click(mute);
        CHECK(slider->value() == 72);
        click(toggle);
        CHECK(!source->isEnabled() && toggle->text() == "取消启动");
        CHECK(mock->last.source == L"A" && mock->last.outputs.size() == 2 && mock->last.outputs.at(L"C") == 72);
        auto gen = mock->last.generation;
        click(toggle);
        CHECK(!mock->last.enabled() && mock->last.generation > gen);
        mock->data.generation = gen;
        mock->live();
        w.sync();
        CHECK(toggle->text() == "开始转发" && source->isEnabled());
        click(toggle);
        mock->live(false);
        w.sync();
        CHECK(status->text() == "等待声音");
        mock->live();
        w.sync();
        settle(120);
        CHECK(toggle->text() == "停止转发" && status->text() == "正在转发到 2 台设备");
        snap(w, QString(mark) + "live");
        click(mute);
        mock->live();
        w.sync();
        CHECK(status->text().contains("1 / 2"));
        auto* secondMute = child<ui::Button>(row(w, L"B"), "targetMute");
        click(secondMute);
        mock->live();
        w.sync();
        CHECK(status->text() == "所有输出已静音");
        click(mute);
        click(secondMute);
        mock->live();
        w.sync();
        CHECK(status->text().contains("2 台"));
        click(row(w, L"D"));
        CHECK(mock->last.outputs.size() == 3 && mock->last.generation == gen + 2);
        mock->live();
        auto& broken = mock->data.outputs.at(L"C");
        broken.phase = Phase::Failed;
        broken.failure = {"Initialize", static_cast<long>(0x8889000a)};
        w.sync();
        settle();
        CHECK(status->text().contains("2 / 3"));
        CHECK(!child<QWidget>(row(w, L"C"), "targetVolumeControls")->isVisible());
        CHECK(child<ui::Button>(row(w, L"C"), "targetRetry")->isVisible());
        snap(w, QString(mark) + "partial");
        click(child<ui::Button>(row(w, L"C"), "targetRetry"));
        CHECK(mock->retried == L"C");
        click(row(w, L"D"));
        click(row(w, L"C"));
        click(row(w, L"B"));
        CHECK(!mock->last.enabled() && !toggle->isEnabled() && source->isEnabled());
        click(row(w, L"B"));
        QTest::keyClick(source, Qt::Key_Space);
        settle();
        CHECK(source->expanded());
        QTest::keyClick(list, Qt::Key_Down);
        QTest::keyClick(list, Qt::Key_Return);
        CHECK(QTest::qWaitFor([&] { return !list->window()->isVisible(); }, 1000));
        CHECK(!source->expanded() && !row(w, L"B") && row(w, L"A") && !toggle->isEnabled());
        click(source);
        auto* popup = list->window();
        auto* animation = popup->findChild<QVariantAnimation*>("sourceTransition");
        CHECK(animation && QTest::qWaitFor([&] {
            return popup->isVisible() && animation->state() == QAbstractAnimation::Stopped;
        }, 1000));
        const auto first = list->visualItemRect(list->item(0)).center();
        QTest::mouseClick(popup->windowHandle(), Qt::LeftButton, Qt::NoModifier,
                          list->viewport()->mapTo(popup, first));
        CHECK(QTest::qWaitFor([&] { return !popup->isVisible(); }, 1000));
        CHECK(!row(w, L"A") && row(w, L"B"));
        click(row(w, L"B"));
        click(row(w, L"C"));
        click(toggle);
        mock->live();
        w.sync();
        auto temp = mock->data.devices;
        mock->data.devices.erase(mock->data.devices.begin() + 1);
        mock->data.outputs[L"B"] = {};
        mock->data.outputs[L"B"].phase = Phase::Offline;
        w.sync();
        settle();
        CHECK(row(w, L"B")->isChecked() && status->text().contains("1 / 2"));
        CHECK(!child<QWidget>(row(w, L"B"), "targetVolumeControls")->isVisible());
        CHECK(child<ui::Button>(row(w, L"B"), "targetRetry")->isVisible());
        mock->data.devices = temp;
        mock->live();
        w.sync();
        settle();
        CHECK(status->text().contains("2 台"));
        CHECK(child<QWidget>(row(w, L"B"), "targetVolumeControls")->isVisible());
        CHECK(!child<ui::Button>(row(w, L"B"), "targetRetry")->isVisible());
        click(toggle);
        click(child<ui::Button>(&w, "refresh"));
        CHECK(mock->refreshes == 1);
        withSettings(w, [&](QDialog* dlg) {
            auto* buffers = child<ui::CapsuleSwitch>(dlg, "bufferSwitch");
            auto* stats = child<QPlainTextEdit>(dlg, "statistics");
            snap(*dlg, QString(mark) + "settings");
            click(buffers->group()->button(1));
            click(child<QAbstractButton>(dlg, "diagnosticSummary"));
            CHECK(stats->isVisible() && !stats->toPlainText().isEmpty() &&
                  !stats->toPlainText().contains("游戏耳机"));
            settle(200);
            snap(*dlg, QString(mark) + "settings-details");
            child<ui::Button>(dlg, "settingsDone")->click();
        });
        click(toggle);
        CHECK(mock->last.mode == LatencyMode::Stable);
        if (!outputDir.isEmpty()) {
            mock->live();
            w.sync();
            w.resize(500, 430);
            settle();
            snap(w, QString(mark) + "compact");
            w.resize(680, 650);
            settle();
        }
        CHECK(!w.close() && mock->last.enabled());
        click(child<QPushButton>(&w, "confirmExit"));
        settle();
        CHECK(!mock->last.enabled() && !w.isVisible());
    }
    {
        auto saved = std::make_unique<Fixture>();
        auto* current = saved.get();
        MainWindow again(path, std::move(saved), false);
        again.show();
        settle();
        CHECK(!current->last.enabled() && row(again, L"B")->isChecked() && row(again, L"C")->isChecked());
        CHECK(child<ui::VolumeSlider>(row(again, L"C"), "targetVolume")->value() == 72);
        CHECK(child<ui::Button>(&again, "toggle")->text() == "开始转发");
        auto* heading = child<QLabel>(&again, "status");
        current->data.devices.erase(current->data.devices.begin());
        again.sync();
        settle();
        CHECK(heading->text().contains("断开"));
        CHECK(!child<ui::Button>(&again, "toggle")->isEnabled());
        click(child<ui::SourceButton>(&again, "source"));
        auto* list = child<QListWidget>(&again, "sourceOptions");
        CHECK(!(list->item(list->count() - 1)->flags() & Qt::ItemIsEnabled));
        QTest::keyClick(list, Qt::Key_Escape);
        settle();
        current->data.devices.clear();
        again.sync();
        CHECK(!child<ui::SourceButton>(&again, "source")->isEnabled());
        CHECK(again.close() && !again.isVisible());
        settle();
    }
}
void duplicatesAndPrivacy(const QString& path) {
    ui::Preferences p;
    const std::vector<ar::Device> devices{
        {L"A-0001", L"同名设备", L"USB", DeviceKind::Headphones, true, 48000, 2},
        {L"A-0002", L"同名设备", L"USB", DeviceKind::Headphones, false, 48000, 2},
        {L"monitor-0003", L"很长的显示器名称 (NVIDIA High Definition Audio) 1234567890123456789", L"HDMI",
         DeviceKind::Display, false, 44100, 2}};
    p.remember(devices);
    p.devices[L"A-0002"].checked = true;
    p.devices[L"A-0002"].volume = 0;
    p.devices[L"A-0002"].previous = 48;
    CHECK(p.save(path));
    ui::Preferences copy;
    copy.load(path);
    auto entries = copy.entries(devices);
    CHECK(entries[0].name != entries[1].name);
    CHECK(!copy.devices.at(L"A-0001").checked);
    auto changed = devices;
    changed[0].isDefault = false;
    changed[2].isDefault = true;
    changed[1].name = L"重命名设备";
    copy.remember(changed);
    const auto route = copy.plan(2, LatencyMode::Stable);
    CHECK(route.source == L"A-0001" && route.outputs.at(L"A-0002") == 0);
    CHECK(copy.devices.at(L"A-0002").previous == 48);
    auto router = std::make_unique<Fixture>();
    auto* source = router.get();
    source->data.devices = devices;
    MainWindow w(path, std::move(router), false);
    w.show();
    settle();
    auto* toggle = child<ui::Button>(&w, "toggle");
    click(toggle);
    source->live();
    w.sync();
    auto text = ui::report(source->data);
    CHECK(!text.contains("A-0001") && !text.contains("A-0002") && !text.contains("同名设备"));
    auto* state = child<QLabel>(&w, "status");
    CHECK(state->text() == "所有输出已静音");
    auto* output = row(w, L"A-0002");
    click(child<ui::Button>(output, "targetMute"));
    CHECK(source->last.outputs.at(L"A-0002") == 48);
    source->live();
    source->data.source.phase = Phase::Failed;
    source->data.source.failure = {"Start", static_cast<long>(0x88890004)};
    w.sync();
    CHECK(state->text() == "来源启动失败");
    source->data.source.failure = {};
    source->live();
    source->data.outputs.at(L"A-0002").phase = Phase::Failed;
    source->data.outputs.at(L"A-0002").failure = {"Start", static_cast<long>(0x8889000a)};
    w.sync();
    CHECK(state->text() == "输出启动失败");
    click(toggle);
    source->data.devices = changed;
    w.sync();
    settle();
    CHECK(!row(w, L"A-0001") && row(w, L"A-0002")->isChecked());
    CHECK(row(w, L"A-0002")->entry.name == "重命名设备");
    w.close();
}
} // namespace
int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setApplicationVersion(AUDIOREPEATER_VERSION);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir tmp(QDir::currentPath() + "/uitest-XXXXXX");
    CHECK(tmp.isValid());
    if (app.arguments().contains("--snapshots")) {
        outputDir = QDir::currentPath() + "/ui-snapshots";
        QDir().mkpath(outputDir);
        makeIcon();
    }
    if (app.platformName() == "offscreen") {
        const QString fonts = qEnvironmentVariable("WINDIR") + "/Fonts/";
        for (const QString& file : QStringList{"msyh.ttc", "msyhbd.ttc", "segoeui.ttf", "seguisb.ttf"}) {
            QFontDatabase::addApplicationFont(fonts + file);
        }
        std::cout << "font families: " << QFontDatabase::families().size() << std::endl;
    }
    if (app.arguments().contains("--settings-only")) {
        settingsControls(tmp.path() + "/settings.ini");
        std::cout << assertions << " settings checks passed" << std::endl;
        return 0;
    }
    if (app.arguments().contains("--tray-only") ||
        (app.platformName() == "offscreen" && !app.arguments().contains("--picker-only") &&
         !app.arguments().contains("--outputs-only"))) {
        trayAndExit(tmp.path() + "/tray-light.ini", false);
        trayAndExit(tmp.path() + "/tray-dark.ini", true);
        if (app.arguments().contains("--tray-only")) {
            std::cout << assertions << " tray and exit checks passed" << std::endl;
            return 0;
        }
    }
    if (!app.arguments().contains("--picker-only")) {
        outputRowLayout(tmp.path() + "/output-light.ini", false);
        outputRowLayout(tmp.path() + "/output-dark.ini", true);
        if (app.arguments().contains("--outputs-only")) {
            std::cout << assertions << " output row checks passed" << std::endl;
            return 0;
        }
    }
    toggleSourceMenu();
    if (app.arguments().contains("--picker-only")) {
        std::cout << assertions << " source menu checks passed via " << app.platformName().toStdString()
                  << " at " << app.primaryScreen()->devicePixelRatio() << "x" << std::endl;
        return 0;
    }
    settingsControls(tmp.path() + "/settings.ini");
    flow(tmp.path() + "/a.ini", false);
    flow(tmp.path() + "/b.ini", true);
    duplicatesAndPrivacy(tmp.path() + "/c.ini");
    std::cout << assertions << " UI checks passed" << std::endl;
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
