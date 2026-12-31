#pragma once
#include "ui/Appearance.h"
#include <QByteArray>
#include <functional>
#include <map>

namespace ui {
struct Saved {
    QString name;
    int volume = 100, previous = 100;
    bool checked = false;
};
struct Preferences {
    ThemeMode appearance = ThemeMode::System;
    ar::LatencyMode mode = ar::LatencyMode::Automatic;
    ar::Id source;
    std::map<ar::Id, Saved> devices;
    QByteArray geometry;

    void load(const QString& path);
    bool save(const QString& path) const;
    void remember(const std::vector<ar::Device>& catalog);
    std::vector<Entry> entries(const std::vector<ar::Device>& catalog) const;
    ar::Plan plan(uint64_t generation, ar::LatencyMode active) const;
};
QString report(const ar::Snapshot& snapshot);
bool settingsDialog(QWidget* owner, Preferences& preferences, ar::Router& router,
                    const std::function<void(ThemeMode)>& previewTheme);
} // namespace ui
