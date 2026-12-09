// arong-study-app — native Qt Quick settings application for Arong Study IME on Omarchy.

#include "app/app_translator.h"
#include "app/backend.h"
#include "app/theme.h"

#include <iostream>
#include <string_view>

#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#ifndef ARONG_STUDY_VERSION
#define ARONG_STUDY_VERSION "0.9.2"
#endif

namespace {

void PrintUsage() {
    std::cout << "Usage: arong-study-app [OPTIONS]\n\n"
              << "Native Qt Quick desktop settings application for Arong Study IME.\n\n"
              << "Options:\n"
              << "  --config-root <dir>   Override XDG config root\n"
              << "  --state-root <dir>    Override XDG state root\n"
              << "  --no-dbus             Disable Fcitx5 D-Bus queries and reload calls\n"
              << "  --version, -V         Print version\n"
              << "  --help, -h            Show this help message\n";
}

bool ShortcutMatchesKey(QObject *shortcut, const QKeySequence &key) {
    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") != 0 ||
        !shortcut->property("enabled").toBool()) {
        return false;
    }
    if (const QString seq = shortcut->property("sequence").toString(); !seq.isEmpty() && QKeySequence(seq) == key) {
        return true;
    }
    const QVariant sequencesVar = shortcut->property("sequences");
    if (sequencesVar.canConvert<QVariantList>()) {
        for (const QVariant &item : sequencesVar.toList()) {
            if (QKeySequence(item.toString()) == key) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int main(int argc, char **argv) {
    arong_study::AppOptions opts;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            PrintUsage();
            return 0;
        }
        if (arg == "--version" || arg == "-V") {
            std::cout << "arong-study-app " << ARONG_STUDY_VERSION << '\n';
            return 0;
        }
        if (arg == "--config-root") {
            if (i + 1 >= argc) {
                std::cerr << "arong-study-app: --config-root requires a directory argument\n";
                return 2;
            }
            opts.config_root = argv[++i];
        } else if (arg == "--state-root") {
            if (i + 1 >= argc) {
                std::cerr << "arong-study-app: --state-root requires a directory argument\n";
                return 2;
            }
            opts.state_root = argv[++i];
        } else if (arg == "--no-dbus") {
            opts.enable_dbus = false;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "arong-study-app: unknown option: " << arg << '\n';
            return 2;
        }
    }

    if (!opts.config_root.empty()) {
        opts.enable_dbus = false;
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("arong-study-app"));
    app.setApplicationVersion(QStringLiteral(ARONG_STUDY_VERSION));

    // Matches the window to arong-study-ime.desktop so Wayland app_id, dock
    // focus, and launcher icon all resolve to the same entry.
    app.setDesktopFileName(QStringLiteral("arong-study-ime"));
    app.setWindowIcon(
        QIcon::fromTheme(QStringLiteral("arong-study-ime"), QIcon(QStringLiteral(":/arong-study-ime.svg"))));

    QQuickStyle::setStyle(QStringLiteral("Material"));

    AppTranslator translator;
    app.installTranslator(&translator);

    Theme theme;
    arong_study::SettingsBackend backend(opts);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &AppTranslator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&translator, &AppTranslator::changed, &backend,
                     &arong_study::SettingsBackend::retranslateDynamicText);
    engine.rootContext()->setContextProperty(QStringLiteral("translator"), &translator);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }

    // `omarchy agent look app` runs the app offscreen with these set, to inspect
    // every screen and dialog across themes and languages without a display.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
            window != nullptr && size.size() == 2) {
            window->resize(size[0].toInt(), size[1].toInt());
        }
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (ShortcutMatchesKey(shortcut, key)) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS")
                              ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS")
                              : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
                window->grabWindow().save(shot);
            }
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
