// Theme watching follows Omacut (MIT, David Heinemeier Hansson).
#include "app/theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace {

// Without Omarchy: a dark surface and Omarchy's fallback yellow.
const QHash<QString, QColor> &fallbackColors() {
    static const QHash<QString, QColor> colors{
        {"accent", QColor("#FFD60A")},    {"background", QColor("#0e0e10")}, {"foreground", QColor("#e6e6e9")},
        {"selection", QColor("#3a3a40")}, {"muted", QColor("#5c5c66")},      {"red", QColor("#f7768e")},
        {"green", QColor("#9ece6a")},     {"yellow", QColor("#e0af68")},     {"orange", QColor("#ff9e64")},
        {"blue", QColor("#7aa2f7")},      {"magenta", QColor("#bb9af7")},    {"cyan", QColor("#7dcfff")},
    };
    return colors;
}

// Older and hand-made themes name some colors differently. Each key takes the
// first of its other names the theme has, in the order omarchy-theme-color
// tries them.
const QList<QStringList> &aliases() {
    static const QList<QStringList> aliases{
        {"background", "bg", "color0"},
        {"foreground", "fg", "color7"},
        {"red", "color1"},
        {"green", "color2"},
        {"yellow", "color3"},
        {"blue", "color4"},
        {"magenta", "color5", "purple"},
        {"cyan", "color6"},
        {"muted", "color8", "dark_foreground"},
        {"selection", "selection_background", "color8", "background"},
        {"orange", "yellow"},
    };
    return aliases;
}

double luminance(const QColor &c) {
    auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
}

constexpr qint64 kMaxThemeFileBytes = 1024 * 1024;
constexpr qint64 kMaxHyprctlOutputBytes = 64 * 1024;

QByteArray readBoundedThemeFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    if (!file.isSequential() && file.size() > kMaxThemeFileBytes) {
        return {};
    }
    const QByteArray bytes = file.read(kMaxThemeFileBytes + 1);
    if (bytes.size() > kMaxThemeFileBytes) {
        return {};
    }
    return bytes;
}

int parseShellBaseSize(const QString &path) {
    const QByteArray raw = readBoundedThemeFile(path);
    if (raw.isEmpty()) {
        return 0;
    }
    static const QRegularExpression sectionRe("^\\s*\\[([^\\]]+)\\]\\s*(#.*)?$");
    static const QRegularExpression baseSizeRe("^\\s*base-size\\s*=\\s*([0-9]+(?:\\.[0-9]+)?)\\s*(#.*)?$");
    QString section;
    for (const QByteArray &rawLine : raw.split('\n')) {
        const QString line = QString::fromUtf8(rawLine).trimmed();
        if (line.isEmpty() || line.startsWith('#')) {
            continue;
        }
        if (const auto secMatch = sectionRe.match(line); secMatch.hasMatch()) {
            section = secMatch.captured(1).trimmed().toLower();
            continue;
        }
        if (section == "font") {
            if (const auto match = baseSizeRe.match(line); match.hasMatch()) {
                bool ok = false;
                const double val = match.captured(1).toDouble(&ok);
                if (ok && val >= 8.0) {
                    return std::clamp(static_cast<int>(std::lround(val)), 8, 28);
                }
            }
        }
    }
    return 0;
}

} // namespace

Theme::Theme(const QString &directory, QObject *parent, const QString &hyprctl, const QString &hyprlandEvents,
             const QString &shellConfigPath)
    : QObject(parent),
      m_directory(directory.isEmpty() ? QDir::homePath() + "/.local/state/omarchy/current" : directory),
      m_shellConfigPath(
          !shellConfigPath.isEmpty()
              ? shellConfigPath
              : (directory.isEmpty() ? QDir::homePath() + "/.config/omarchy/shell.toml" : directory + "/shell.toml")) {
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);

    const bool hyprland = directory.isEmpty() && !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE");
    m_hyprctl = !hyprctl.isEmpty() ? hyprctl : (hyprland ? QStandardPaths::findExecutable("hyprctl") : QString());
    m_roundingTimeout.setSingleShot(true);
    m_roundingTimeout.setInterval(500);
    connect(&m_roundingTimeout, &QTimer::timeout, &m_roundingProcess, &QProcess::kill);
    connect(&m_roundingProcess, &QProcess::errorOccurred, this, [this] { m_roundingTimeout.stop(); });
    connect(&m_roundingProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_roundingTimeout.stop();
        const QByteArray stdoutBytes = m_roundingProcess.read(kMaxHyprctlOutputBytes);
        const auto value = QJsonDocument::fromJson(stdoutBytes).object().value("int");
        if (code == 0 && status == QProcess::NormalExit && value.isDouble() && value.toInt(-1) >= 0 &&
            value.toInt() != m_radius) {
            m_radius = value.toInt();
            emit changed();
        }
        if (m_roundingAgain) {
            m_roundingAgain = false;
            refreshRounding();
        }
    });

    const QString events = !hyprlandEvents.isEmpty()
                               ? hyprlandEvents
                               : (hyprland ? qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/" +
                                                 qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE") + "/.socket2.sock"
                                           : QString());
    connect(&m_events, &QLocalSocket::readyRead, this, [this] {
        while (m_events.canReadLine()) {
            if (m_events.readLine().startsWith("configreloaded>>")) {
                refreshRounding();
            }
        }
    });
    connect(&m_events, &QLocalSocket::connected, this, [this] {
        m_reconnect.setInterval(1000);
        refreshRounding();
    });
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1000);
    connect(&m_events, &QLocalSocket::disconnected, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_events, &QLocalSocket::errorOccurred, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_reconnect, &QTimer::timeout, this, [this, events] {
        m_reconnect.setInterval(std::min(m_reconnect.interval() * 2, 60000));
        m_events.abort();
        m_events.connectToServer(events, QIODevice::ReadOnly);
    });
    if (!events.isEmpty()) {
        m_events.connectToServer(events, QIODevice::ReadOnly);
    }
    rebuildColorsMap();
    refreshRounding();
    reload();
}

Theme::~Theme() {
    m_events.disconnect();
    m_roundingProcess.disconnect();
    if (m_roundingProcess.state() != QProcess::NotRunning) {
        m_roundingProcess.kill();
        m_roundingProcess.waitForFinished(1000);
    }
}

void Theme::refreshRounding() {
    if (m_hyprctl.isEmpty()) {
        return;
    }
    if (m_roundingProcess.state() != QProcess::NotRunning) {
        m_roundingAgain = true;
        return;
    }
    m_roundingProcess.start(m_hyprctl, {"-j", "getoption", "decoration:rounding"});
    m_roundingTimeout.start();
}

Theme::Palette Theme::readThemeColors(const QString &path) {
    Palette palette;
    const QByteArray raw = readBoundedThemeFile(path);
    if (raw.isEmpty()) {
        return palette;
    }
    static const QRegularExpression entry(
        "^\\s*([a-z0-9_]+)\\s*=\\s*([\"']?)(#[0-9a-fA-F]{6}|light|dark)\\2\\s*(#.*)?$");
    QHash<QString, QString> modes;
    for (const QByteArray &rawLine : raw.split('\n')) {
        const auto match = entry.match(QString::fromUtf8(rawLine).trimmed());
        if (!match.hasMatch()) {
            continue;
        }
        const QString key = match.captured(1);
        const QString value = match.captured(3);
        if (value.startsWith('#')) {
            palette.colors.insert(key, QColor(value));
        } else {
            modes.insert(key, value);
        }
    }
    for (const QStringList &names : aliases()) {
        for (const QString &name : names.mid(1)) {
            if (!palette.colors.contains(names.first()) && palette.colors.contains(name)) {
                palette.colors.insert(names.first(), palette.colors.value(name));
            }
        }
    }

    QString mode = modes.value("mode", modes.value("theme_type"));
    if (mode.isEmpty() && QFileInfo::exists(QFileInfo(path).absolutePath() + "/light.mode")) {
        mode = "light";
    }
    if (mode.isEmpty() && palette.colors.contains("background")) {
        const QColor background = palette.colors.value("background");
        mode = (background.red() + background.green() + background.blue() > 382) ? "light" : "dark";
    }
    palette.light = (mode == "light");
    return palette;
}

int Theme::readBaseTextSize(const QString &userShellToml, const QString &themeShellToml) {
    if (const int userSize = parseShellBaseSize(userShellToml); userSize > 0) {
        return userSize;
    }
    if (const int themeSize = parseShellBaseSize(themeShellToml); themeSize > 0) {
        return themeSize;
    }
    return 12;
}

QColor Theme::color(const QString &key) const {
    if (const auto it = m_colors.constFind(key); it != m_colors.constEnd()) {
        return *it;
    }
    return fallbackColors().value(key, fallbackColors().value("foreground"));
}

void Theme::rebuildColorsMap() {
    m_colorsMap.clear();
    for (auto it = fallbackColors().begin(); it != fallbackColors().end(); ++it) {
        m_colorsMap.insert(it.key(), it.value());
    }
    for (auto it = m_colors.begin(); it != m_colors.end(); ++it) {
        m_colorsMap.insert(it.key(), it.value());
    }
}

QVariantMap Theme::colors() const {
    return m_colorsMap;
}

QColor Theme::accentForeground() const {
    return luminance(accent()) > 0.179 ? QColor("black") : QColor("white");
}

void Theme::reload() {
    const auto paths = m_watcher.files() + m_watcher.directories();
    if (!paths.isEmpty()) {
        m_watcher.removePaths(paths);
    }

    QString ancestor = m_directory;
    while (!QFileInfo::exists(ancestor) && ancestor != "/") {
        ancestor = QFileInfo(ancestor).absolutePath();
    }
    QString shellAncestor = QFileInfo(m_shellConfigPath).absolutePath();
    while (!QFileInfo::exists(shellAncestor) && shellAncestor != "/") {
        shellAncestor = QFileInfo(shellAncestor).absolutePath();
    }

    QStringList candidates{ancestor,
                           QFileInfo(ancestor).absolutePath(),
                           m_directory,
                           m_directory + "/theme",
                           m_directory + "/theme/colors.toml",
                           m_directory + "/theme/shell.toml",
                           shellAncestor,
                           m_shellConfigPath};
    candidates.removeDuplicates();
    for (const auto &path : candidates) {
        if (QFileInfo::exists(path)) {
            m_watcher.addPath(path);
        }
    }

    const Palette palette = readThemeColors(m_directory + "/theme/colors.toml");
    const bool light = palette.colors.isEmpty() ? false : palette.light;
    const int textSize = readBaseTextSize(m_shellConfigPath, m_directory + "/theme/shell.toml");
    if (palette.colors != m_colors || light != m_light || textSize != m_textSize) {
        m_colors = palette.colors;
        m_light = light;
        m_textSize = textSize;
        rebuildColorsMap();
        emit changed();
    }
}
