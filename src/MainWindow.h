#pragma once
#include "ui/Controls.h"
#include "ui/Settings.h"

#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>
#include <map>
#include <memory>

class QLabel;
class QDialog;
class QMenu;
class QFrame;
class QScrollArea;
class QVBoxLayout;

class MainWindow final : public QWidget {
public:
    explicit MainWindow(QString settingsPath = {}, std::unique_ptr<ar::Router> router = {}, bool tray = true);
    ~MainWindow() override;
    void sync();
    void restoreWindow();

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void closeEvent(QCloseEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;

private:
    void setup();
    void setupTray();
    bool trayReady() const;
    void checkTray();
    void updateTheme();
    void persist();
    void rebuild();
    void updateView();
    void updateMeter();
    void chooseSource(const ar::Id& id);
    void toggleOutput(const ar::Id& id, bool checked);
    void setVolume(const ar::Id& id, int volume);
    void apply();
    void toggleSession();
    void stop();
    void confirmExit();
    void minimize();
    void settings();
    Qt::Edges edgesAt(QPoint pos) const;

    QString path_;
    ui::Preferences prefs_;
    ui::ThemeMode displayTheme_ = ui::ThemeMode::System;
    std::unique_ptr<ar::Router> engine_;
    ar::Snapshot view_;
    uint64_t generation_ = 0;
    ar::LatencyMode activeMode_ = ar::LatencyMode::Automatic;
    bool want_ = false, everConnected_ = false, initialSize_ = true, closing_ = false;
    ar::Tick lastRefresh_ = 0;
    QTimer meter_, saveTimer_, hiddenTimer_;
    ui::SourceButton* source_{};
    QLabel *brandIcon_{}, *notice_{}, *count_{}, *status_{}, *caption_{}, *symbol_{};
    QWidget *rowBody_{}, *footer_{};
    QScrollArea* scroll_{};
    ui::Button *toggle_{}, *refresh_{};
    QDialog* exitPrompt_{};
    std::map<ar::Id, ui::OutputRow*> rows_;
    QSystemTrayIcon* tray_{};
    QAction *trayToggle_{}, *trayExit_{};
};
