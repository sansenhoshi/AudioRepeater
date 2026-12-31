#include "MainWindow.h"
#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTimer>
#include <windows.h>
#include <cwchar>
#include <iterator>
#include <memory>
#include <QLibraryInfo>
#include <QTranslator>

namespace {
constexpr auto instanceName = L"Local\\AudioRepeater.Desktop.v2";
constexpr auto mainWindowTag = L"AudioRepeater.MainWindow.v2";

struct InstanceWindows {
    HWND primary = nullptr;
    HWND legacy = nullptr;
};
BOOL CALLBACK findInstanceWindow(HWND hwnd, LPARAM context) {
    auto& found = *reinterpret_cast<InstanceWindows*>(context);
    if (GetPropW(hwnd, mainWindowTag)) {
        found.primary = hwnd;
        return FALSE;
    }
    // Older builds have no tag. Don't mistake a folder named AudioRepeater
    // or a different application with the same caption for the router.
    wchar_t title[32]{};
    if (GetWindow(hwnd, GW_OWNER) || !GetWindowTextW(hwnd, title, 32) || wcscmp(title, L"AudioRepeater")) {
        return TRUE;
    }
    wchar_t className[96]{};
    if (!GetClassNameW(hwnd, className, 96) || !wcsstr(className, L"QWindowIcon")) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        wchar_t path[1024]{};
        DWORD length = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(process, 0, path, &length)) {
            const auto* file = wcsrchr(path, L'\\');
            if (file && _wcsicmp(file + 1, L"AudioRepeater.exe") == 0) {
                found.legacy = hwnd;
            }
        }
        CloseHandle(process);
    }
    return TRUE;
}
bool wakeInstance() {
    const UINT message = RegisterWindowMessageW(L"AudioRepeater.Show.v2");
    if (!message) {
        return false;
    }
    // The mutex exists before the first window is created. Only a second
    // launch waits, and only while the original application is starting.
    const ULONGLONG deadline = GetTickCount64() + 3000;
    do {
        InstanceWindows found;
        EnumWindows(findInstanceWindow, reinterpret_cast<LPARAM>(&found));
        HWND hwnd = found.primary ? found.primary : found.legacy;
        if (hwnd) {
            DWORD pid = 0;
            if (GetWindowThreadProcessId(hwnd, &pid)) {
                AllowSetForegroundWindow(pid);
                DWORD_PTR reply = 0;
                if (SendMessageTimeoutW(hwnd, message, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &reply)) {
                    return !found.primary || reply == 1;
                }
                if (IsWindow(hwnd)) {
                    return false;
                }
            }
        }
        Sleep(40);
    } while (GetTickCount64() < deadline);
    return false;
}
} // namespace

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
        HANDLE mutex = CreateMutexExW(nullptr, instanceName, 0, SYNCHRONIZE);
        const DWORD error = GetLastError();
        guard.reset(mutex);
        if (!guard && error != ERROR_ACCESS_DENIED) {
            QMessageBox::warning(nullptr, "AudioRepeater", "无法检查程序是否已运行，请稍后重试。");
            return 1;
        }
        if (!guard || error == ERROR_ALREADY_EXISTS) {
            guard.reset();
            if (wakeInstance()) {
                return 0;
            }
            QMessageBox::information(nullptr, "AudioRepeater",
                                     "无法唤回已有窗口。请检查程序是否仍在启动，或从任务栏恢复窗口。");
            return 1;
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
        if (!smoke) {
            SetPropW(reinterpret_cast<HWND>(window.winId()), mainWindowTag, reinterpret_cast<HANDLE>(1));
        }
        return app.exec();
    } catch (...) {
        if (!smoke) {
            QMessageBox::critical(nullptr, "AudioRepeater",
                                  "无法初始化音频服务，请检查 Windows 音频服务与安装目录。");
        }
        return 1;
    }
}
