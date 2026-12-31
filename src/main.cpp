#include "MainWindow.h"
#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTimer>
#include <windows.h>
#include <memory>
#include <QLibraryInfo>
#include <QTranslator>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName("AudioRepeater");
    QCoreApplication::setApplicationVersion(AUDIOREPEATER_VERSION);
    QApplication::setStyle("Fusion");
    QTranslator translator;
    if (translator.load("qtbase_zh_CN", QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        app.installTranslator(&translator);
    }
    const bool smoke = app.arguments().contains("--smoke-test");
    // Restrict a session to one live router, including while hidden in the tray.
    struct Close {
        void operator()(void* h) const noexcept { CloseHandle(h); }
    };
    std::unique_ptr<void, Close> guard;
    if (!smoke) {
        guard.reset(CreateMutexW(nullptr, FALSE, L"Local\\AudioRepeater.Desktop.v2"));
        if (guard && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND hwnd = FindWindowW(nullptr, L"AudioRepeater");
            if (hwnd) {
                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(hwnd, RegisterWindowMessageW(L"AudioRepeater.Show.v2"), 0, 0);
                return 0;
            }
            QMessageBox::information(nullptr, "AudioRepeater", "应用已在运行，请从系统托盘打开。");
            return 0;
        }
    }
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!smoke) {
        QDir().mkpath(dir);
    }
    try {
        MainWindow window(smoke ? QString{} : dir + "/settings.ini", {}, !smoke);
        if (smoke) {
            // Exercise the same FFmpeg loader and converter used by a real route.
            ar::FrameQueue queue(9600, 2);
            ar::Pipeline pipeline(queue, {}, {44100, 2, 3}, 480, 441, 441, ar::LatencyMode::Automatic);
            float packet[960]{}, out[882]{};
            for (int n = 0; n < 4; n++) {
                const auto stamp = ar::monotonicNow();
                if (!queue.push(packet, 480, stamp)) {
                    return 3;
                }
                const auto frames = pipeline.render(out, 441, 1.f, stamp);
                if (n == 3 && frames != 441) {
                    return 4;
                }
            }
            window.setAttribute(Qt::WA_DontShowOnScreen);
            QTimer::singleShot(1000, &app, [&] { app.exit(window.grab().isNull() ? 2 : 0); });
        }
        window.show();
        return app.exec();
    } catch (...) {
        if (!smoke) {
            QMessageBox::critical(nullptr, "AudioRepeater",
                                  "无法初始化音频服务，请检查 Windows 音频服务与安装目录。");
        }
        return 1;
    }
}
