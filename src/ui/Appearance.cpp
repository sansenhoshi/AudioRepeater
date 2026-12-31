#include "ui/Appearance.h"
#include <QApplication>
#include <QFontMetrics>
#include <QStyleHints>
#include <QSvgRenderer>
#include <QPalette>
#include <QHash>
#include <QRegularExpression>
#include <windows.h>
#include <audioclient.h>
#include <map>
#include <memory>

namespace ui {
namespace {
Theme current;
const QHash<QString, QByteArray>
    icons{
        {"logo",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32" fill="none" stroke="none" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><rect x="1" y="1" width="30" height="30" rx="9" fill="@color"/> <path d="M6.5 14v4m4-8v12m4-15v18m4-13v8m0-8c0-3 2-4 5-4m-5 12c0 3 2 4 5 4m-5-8h7" stroke="@background" stroke-width="2.25" /></svg>)svg"},
        {"headset",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M3 15v-3a9 9 0 0 1 18 0v3M3 15a2 2 0 0 1 2-2h3v8H5a2 2 0 0 1-2-2zm18 0a2 2 0 0 0-2-2h-3v8h3a2 2 0 0 0 2-2z"/></svg>)svg"},
        {"hdmi",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><rect x="2" y="4" width="20" height="16" rx="3"/><path d="M10 9v6l5-3-5-3Z"/></svg>)svg"},
        {"speakers",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><rect x="2" y="3" width="8" height="18" rx="2"/><rect x="14" y="3" width="8" height="18" rx="2"/><path d="M6 7h.01M18 7h.01" stroke-width="2.3"/><circle cx="6" cy="15" r="1.9"/><circle cx="18" cy="15" r="1.9"/></svg>)svg"},
        {"bt",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="m6 7 12 10-6 5V2l6 5L6 17"/></svg>)svg"},
        {"monitor",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><rect x="2" y="4" width="20" height="13" rx="2"/><path d="M12 17v4m-4 0h8"/></svg>)svg"},
        {"speaker",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M3 9h4l5-4v14l-5-4H3zm13-.5a5 5 0 0 1 0 7M19 5a10 10 0 0 1 0 14"/></svg>)svg"},
        {"mute",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M3 9h4l5-4v14l-5-4H3zm13 .5 5 5m0-5-5 5"/></svg>)svg"},
        {"settings",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M3 6h4m4 0h10M3 12h10m4 0h4M3 18h4m4 0h10"/><circle cx="9" cy="6" r="2"/><circle cx="15" cy="12" r="2"/><circle cx="9" cy="18" r="2"/></svg>)svg"},
        {"shield",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.9"><path d="M12 2.5c3.1 2 5.5 2.7 8 3.2v5.1c0 4.6-2.8 8.1-8 10.7-5.2-2.6-8-6.1-8-10.7V5.7c2.5-.5 4.9-1.2 8-3.2Z"/><path d="m8.5 11.8 2.3 2.3 4.7-4.7"/></svg>)svg"},
        {"copy",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linejoin="round" stroke-linecap="round" stroke-width="1.8"><rect x="8" y="8" width="13" height="13" rx="2.5"/><path d="M15.5 5V4.8A1.8 1.8 0 0 0 13.7 3H5a2 2 0 0 0-2 2v8.7a1.8 1.8 0 0 0 1.8 1.8H5"/></svg>)svg"},
        {"export",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.8"><path d="M12 3v12m-5-5 5 5 5-5M4 15v3a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2v-3"/></svg>)svg"},
        {"moon",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M20.6 14.1A9 9 0 0 1 9.9 3.4a9 9 0 1 0 10.7 10.7Z"/></svg>)svg"},
        {"sun",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.4 1.4M17.6 17.6 19 19M5 19l1.4-1.4M17.6 6.4 19 5"/><circle cx="12" cy="12" r="4.5"/></svg>)svg"},
        {"dismiss",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="m5 5 14 14M19 5 5 19"/></svg>)svg"},
        {"power",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.9"><path d="M12 3v9M6.5 6a9 9 0 1 0 11 0"/></svg>)svg"},
        {"mini",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M5 12h14"/></svg>)svg"},
        {"chevron",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="m6 9 6 6 6-6"/></svg>)svg"},
        {"tick",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="m4.5 12.5 5 5 10-11"/></svg>)svg"},
        {"lock",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><rect x="5" y="10" width="14" height="11" rx="2.5"/><path d="M8 10V7a4 4 0 1 1 8 0v3m-4 5v2"/></svg>)svg"},
        {"refresh",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M20 10a8 8 0 1 0-.8 6M20 5v5h-5"/></svg>)svg"},
        {"play",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M6 4a1 1 0 0 1 1.4-.9l13 8a1 1 0 0 1 0 1.8l-13 8A1 1 0 0 1 6 20Z" fill="@color" stroke="none"/></svg>)svg"},
        {"stop",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><rect x="4" y="4" width="16" height="16" rx="3" fill="@color" stroke="none"/></svg>)svg"},
        {"pulse",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><path d="M3 10v4m4.5-8v12M12 3v18m4.5-14v10M21 10v4" stroke-width="2.5"/></svg>)svg"},
        {"ok",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><circle cx="12" cy="12" r="9"/><path d="m8 12 3 3 5-6"/></svg>)svg"},
        {"info",
         R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="@color" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.75"><circle cx="12" cy="12" r="9"/><path d="M12 8v4.5m0 3.5h.01"/></svg>)svg"},
    };
std::map<QString, std::unique_ptr<QSvgRenderer>> drawings;
} // namespace
const Theme& theme() {
    return current;
}
bool animationsEnabled() {
    BOOL enabled = TRUE;
    return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) || enabled;
}

QFont font(int px, QFont::Weight weight) {
    QFont f;
    f.setFamilies({"Microsoft YaHei UI", "Segoe UI Variable Text", "Segoe UI"});
    f.setPixelSize(px);
    f.setWeight(weight);
    return f;
}
void applyTheme(ThemeMode mode) {
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
    const bool dark = mode == ThemeMode::Dark || (mode == ThemeMode::System && scheme == Qt::ColorScheme::Dark);
    if (dark) {
        current = {true,      false,     "#1b2129", "#202730", "#2b333f", "#e9eef6", "#a6b4c6",
                   "#394352", "#8793a3", "#87b2ff", "#abcaff", "#10213e", "#223655", "#1e2a3b",
                   "#384f71", "#68dcb5", "#32c79a", "#f8bb6b", "#ff8d83", "#202730", "#25374e"};
    } else {
        current = {false,     false,     "#fefeff", "#f5f7fa", "#eaf0f6", "#142031", "#505f74",
                   "#dce3eb", "#8290a3", "#2455d8", "#1947bf", "#ffffff", "#e4eeff", "#f1f6ff",
                   "#cddfff", "#006344", "#05996f", "#92500e", "#bd322d", "#fefeff", "#e5efff"};
    }
    auto& t = current;
    HIGHCONTRASTW settings{sizeof(HIGHCONTRASTW)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(settings), &settings, 0) &&
        (settings.dwFlags & HCF_HIGHCONTRASTON)) {
        auto sys = [](int which) {
            const auto c = GetSysColor(which);
            return QColor(GetRValue(c), GetGValue(c), GetBValue(c));
        };
        t.contrast = true;
        t.window = t.soft = t.popup = t.hover = t.source = t.chosen = t.accentBg = sys(COLOR_WINDOW);
        t.text = t.sub = t.stroke = t.line = t.sourceEdge = t.positive = t.signal = t.warning = t.danger =
            sys(COLOR_WINDOWTEXT);
        t.action = t.active = sys(COLOR_HIGHLIGHT);
        t.onAction = sys(COLOR_HIGHLIGHTTEXT);
    }
    drawings.clear();
    QPalette p;
    p.setColor(QPalette::Window, t.window);
    p.setColor(QPalette::WindowText, t.text);
    p.setColor(QPalette::Text, t.text);
    p.setColor(QPalette::Base, t.window);
    p.setColor(QPalette::Button, t.soft);
    p.setColor(QPalette::ButtonText, t.text);
    p.setColor(QPalette::Highlight, t.action);
    p.setColor(QPalette::HighlightedText, t.onAction);
    p.setColor(QPalette::ToolTipBase, t.popup);
    p.setColor(QPalette::ToolTipText, t.text);
    p.setColor(QPalette::Disabled, QPalette::Text, t.sub);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, t.sub);
    QApplication::setPalette(p);
    QApplication::setFont(font(14));
    qApp->setStyleSheet(
        QStringLiteral(
            "QToolTip { background: %1; color: %2; border: 1px solid %3; padding: 4px; }"
            "QScrollBar:vertical { background: transparent; width: 8px; margin: 4px 1px; }"
            "QScrollBar::handle:vertical { background: %4; min-height: 24px; border-radius: 3px; }"
            "QScrollBar::sub-line:vertical,QScrollBar::add-line:vertical { height: 0; }"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical { background: transparent; }"
            "QMenu { background:%1; color:%2; border:1px solid %3; padding:5px; }"
            "QMenu::item { padding:7px 22px; border-radius:5px; } QMenu::item:selected { background:%5; }"
            "QMenu::separator { height:1px; background:%3; margin:4px 6px; }")
            .arg(t.popup.name(), t.text.name(), t.line.name(), t.stroke.name(), t.chosen.name()));
}
void glyph(QPainter& p, const QString& name, QRectF box, QColor color) {
    if (name.isEmpty()) {
        return;
    }
    const QString key = name + color.name();
    auto& g = drawings[key];
    if (!g) {
        auto svg = icons.value(name);
        svg.replace("@color", color.name().toLatin1());
        svg.replace("@background", current.onAction.name().toLatin1());
        g = std::make_unique<QSvgRenderer>(svg);
    }
    g->render(&p, box);
}
QIcon appIcon() {
    QIcon icon;
    for (int size : {16, 20, 24, 32, 48, 64, 128, 256}) {
        QPixmap pix(size, size);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        p.setRenderHint(QPainter::Antialiasing);
        glyph(p, "logo", QRectF(0, 0, size, size), current.action);
        p.end();
        icon.addPixmap(pix);
    }
    return icon;
}
void panel(QPainter& p, QRectF box, qreal radius, QColor bg, QColor edge, qreal width) {
    const auto pad = width / 2;
    p.setPen(edge.alpha() ? QPen(edge, width) : QPen(Qt::NoPen));
    p.setBrush(bg);
    p.drawRoundedRect(box.adjusted(pad, pad, -pad, -pad), radius, radius);
}
void label(QPainter& p, QRect rect, const QString& text, const QFont& f, QColor color, Qt::Alignment align) {
    if (rect.width() <= 0) {
        return;
    }
    p.setPen(color);
    p.setFont(f);
    p.drawText(rect, align, QFontMetrics(f).elidedText(text, Qt::ElideRight, rect.width()));
}
QString rate(unsigned hz) {
    if (!hz) {
        return {};
    }
    return QString::number(double(hz) / 1000, 'g', 5) + " kHz";
}
Entry display(const ar::Device& d) {
    QString name = QString::fromStdWString(d.name);
    const auto details = QString::fromStdWString(d.interfaceName);
    auto icon = QStringLiteral("speakers");
    QString type;
    const auto info = (name + " " + details).toLower();
    if (d.kind == ar::DeviceKind::Bluetooth) {
        icon = "bt";
        type = "蓝牙";
    } else if (d.kind == ar::DeviceKind::Display) {
        icon = "monitor";
        type = "显示器音频";
    } else if (d.kind == ar::DeviceKind::Headphones) {
        icon = "headset";
        type = "耳机";
    } else if (d.kind == ar::DeviceKind::Digital) {
        icon = "hdmi";
        type = "数字音频";
    } else {
        type = "扬声器";
    }
    if (info.contains("usb")) {
        type = "USB";
    }
    if (info.contains("hdmi")) {
        type = "HDMI";
        icon = "hdmi";
    }
    if (info.contains("displayport")) {
        type = "DisplayPort";
        icon = "monitor";
    }
    QStringList detail{type};
    if (d.rate) {
        detail << rate(d.rate);
    }
    if (!details.isEmpty() && !name.contains(details, Qt::CaseInsensitive) &&
        !details.contains(type, Qt::CaseInsensitive)) {
        detail << details;
    }
    return {d.id, name, detail.join(" · "), icon, d.isDefault, true};
}
QString errorText(const ar::Failure& f) {
    if (!f) {
        return {};
    }
    if (f.stage == "Resampler") {
        return "音频转换失败，请检查 FFmpeg 运行库";
    }
    switch (f.code) {
    case AUDCLNT_E_DEVICE_IN_USE:
        return "设备被独占，请关闭占用它的应用";
    case AUDCLNT_E_DEVICE_INVALIDATED:
    case AUDCLNT_E_RESOURCES_INVALIDATED:
    case HRESULT_FROM_WIN32(ERROR_NOT_FOUND):
        return "设备已失效，请检查连接";
    case AUDCLNT_E_UNSUPPORTED_FORMAT:
        return "设备格式不支持，请尝试立体声";
    case AUDCLNT_E_SERVICE_NOT_RUNNING:
        return "Windows 音频服务未运行";
    case E_ACCESSDENIED:
        return "访问被拒绝，请检查系统权限";
    case HRESULT_FROM_WIN32(ERROR_TIMEOUT):
        return "设备响应超时";
    default:
        return QString("设备连接失败 · 0x%1").arg(quint32(f.code), 8, 16, QChar('0'));
    }
}
} // namespace ui
