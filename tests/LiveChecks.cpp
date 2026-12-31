// Explicit opt-in integration checks using genuine WASAPI endpoints.
// The application never plays non-silent samples in this test. Nothing is recorded.
#include "Checks.h"
#include "MainWindow.h"
#include "SilentPlayback.h"
#include <psapi.h>
#include <QApplication>
#include <QLabel>
#include <QTimer>
#include <QEventLoop>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <string_view>

using namespace ar;
struct SampleUsage {
    Tick now = monotonicNow();
    double cpu = 0;
    DWORD handles = 0;
    size_t bytes = 0;
    SampleUsage() {
        auto proc = GetCurrentProcess();
        FILETIME c, e, k, u;
        GetProcessTimes(proc, &c, &e, &k, &u);
        auto toSeconds = [](FILETIME t) {
            return (double(t.dwHighDateTime) * 4294967296. + t.dwLowDateTime) / 10000000.;
        };
        cpu = toSeconds(k) + toSeconds(u);
        PROCESS_MEMORY_COUNTERS_EX mem{};
        GetProcessMemoryInfo(proc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
        bytes = mem.PrivateUsage;
        GetProcessHandleCount(proc, &handles);
    }
    void log(const char* label, const SampleUsage& base) const {
        double seconds = double(now - base.now) / 1.e9;
        std::cout << label << " sec=" << seconds << " core_percent=" << 100 * (cpu - base.cpu) / seconds
                  << " private_mib=" << bytes / 1048576. << " handles=" << handles << std::endl;
    }
};
void wait(int duration) {
    QEventLoop loop;
    QTimer::singleShot(duration, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}
int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setQuitOnLastWindowClosed(false);
    const bool muted = argc >= 2 && std::string_view(argv[1]) == "--muted";
    const int seconds = argc > 2 ? std::clamp(std::atoi(argv[2]), 3, 900) : 10;
    MainWindow window({}, nullptr, false);
    window.setAttribute(Qt::WA_DontShowOnScreen);
    window.show();
    wait(1500);
    const auto base = SampleUsage();
    auto* title = window.findChild<QLabel*>("status");
    auto* toggle = window.findChild<QAbstractButton*>("toggle");
    CHECK(toggle && title && !toggle->isEnabled());
    if (muted) {
        // Support application uses the GUI thread's STA. Create the silent
        // playback client on its own MTA to avoid changing Qt apartment state.
        bool success = false;
        std::jthread signal([&](std::stop_token stop) {
            try {
                win::Apartment apartment;
                auto events = std::make_shared<win::Notification>();
                win::Directory directory(events);
                auto list = directory.list();
                auto first = std::find_if(list.begin(), list.end(), [](auto& d) { return d.isDefault; });
                if (first == list.end()) {
                    return;
                }
                SilentPlayback zeros(first->id);
                while (!stop.stop_requested()) {
                    zeros.write();
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                }
                success = true;
            } catch (...) {
            }
        });
        auto targets = window.findChildren<QCheckBox*>("targetRow");
        CHECK(!targets.empty());
        auto* row = targets.first();
        row->click();
        auto* slider = row->findChild<QSlider*>("targetVolume");
        CHECK(slider);
        slider->setValue(0);
        CHECK(slider->value() == 0 && toggle->isEnabled());
        toggle->click();
        wait(1000);
        CHECK(toggle->text() == "停止转发");
        auto good = [&]() { return title->text() == "所有输出已静音"; };
        CHECK(good());
        auto begin = SampleUsage();
        wait(seconds * 1000);
        CHECK(good());
        SampleUsage painted;
        painted.log("render+UI", begin);
        window.hide();
        wait(seconds * 1000);
        SampleUsage hidden;
        hidden.log("render+hidden", painted);
        window.show();
        wait(500);
        CHECK(good());
        toggle->click();
        signal.request_stop();
        signal.join();
        CHECK(success);
        wait(1200);
    }
    SampleUsage quiet;
    wait(seconds * 1000);
    SampleUsage final;
    final.log("idle", quiet);
    std::cout << "handles_before=" << base.handles << " after=" << final.handles
              << " initial_mib=" << base.bytes / 1048576. << std::endl;
    window.close();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
