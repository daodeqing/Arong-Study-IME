#include "app/settings_window.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

#include <QApplication>
#include <QIcon>

#ifndef ARONG_STUDY_VERSION
#define ARONG_STUDY_VERSION "0.9.2"
#endif

namespace {

void PrintUsage() {
    std::cout << "Usage: arong-study-app [OPTIONS]\n\n"
              << "Native Qt6 desktop settings application for Arong Study IME.\n\n"
              << "Options:\n"
              << "  --config-root <dir>   Override XDG config root\n"
              << "  --state-root <dir>    Override XDG state root\n"
              << "  --no-dbus             Disable Fcitx5 D-Bus queries and reload calls\n"
              << "  --version, -V         Print version\n"
              << "  --help, -h            Show this help message\n";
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

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("arong-study-app"));
    QApplication::setApplicationDisplayName(QStringLiteral("阿龍学习输入法"));
    QApplication::setApplicationVersion(QStringLiteral(ARONG_STUDY_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("arong-study-ime"));
    QApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("arong-study-ime")));

    arong_study::SettingsWindow window(opts);
    window.show();
    return app.exec();
}
