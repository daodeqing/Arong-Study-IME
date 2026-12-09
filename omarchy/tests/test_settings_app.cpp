#include "app/app_translator.h"
#include "app/backend.h"
#include "app/theme.h"
#include "core/config.h"
#include "core/fcitx_ini.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <thread>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int countLines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? static_cast<int>(file.readAll().count('\n')) : 0;
}

QQuickItem *findItemByName(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name) {
            return child;
        }
        if (auto *found = findItemByName(child, name)) {
            return found;
        }
    }
    return nullptr;
}

QString createFakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    writeFile(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8() +
                           "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QStringList extractPlaceholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();) {
        found << it.next().captured();
    }
    found.sort();
    return found;
}

// Walks every QML/C++ source token-by-token to collect every qsTr()/tr() literal.
QMap<QString, bool> collectTranslatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : (escaped == 'x' ? 2 : 0);
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits > 0 && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : (escaped == 't' ? QChar('\t') : escaped);
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace()) {
                ++i;
            }
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0) {
                    break;
                }
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0) {
                    break;
                }
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_')) {
                    ++i;
                }
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(') {
                    continue;
                }
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0;
                int commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{') {
                        ++depth;
                    } else if ((d == ')' || d == ']' || d == '}') && depth-- == 0) {
                        break;
                    } else if (d == ',' && depth == 0) {
                        ++commas;
                    }
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

class LocalMockOpenAiServer {
public:
    LocalMockOpenAiServer() {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            return;
        }
        int opt = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
            ::listen(listen_fd_, 16) != 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            return;
        }

        socklen_t len = sizeof(addr);
        if (::getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len) == 0) {
            port_ = ntohs(addr.sin_port);
        }

        worker_ = std::thread([this] { ServeLoop(); });
    }

    ~LocalMockOpenAiServer() {
        stop_.store(true);
        if (listen_fd_ >= 0) {
            ::shutdown(listen_fd_, SHUT_RDWR);
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    int Port() const {
        return port_;
    }

private:
    void ServeLoop() {
        while (!stop_.load()) {
            sockaddr_in client_addr{};
            socklen_t client_len = sizeof(client_addr);
            const int client_fd = ::accept(listen_fd_, reinterpret_cast<sockaddr *>(&client_addr), &client_len);
            if (client_fd < 0) {
                break;
            }
            std::string req(4096, '\0');
            const ssize_t n = ::recv(client_fd, req.data(), req.size(), 0);
            if (n > 0) {
                req.resize(static_cast<std::size_t>(n));
                std::string body;
                if (req.find("GET /v1/models") != std::string::npos) {
                    body =
                        R"({"object":"list","data":[{"id":"qwen2.5:7b"},{"id":"deepseek-chat"},{"id":"gpt-4o-mini"}]})";
                } else if (req.find("POST /v1/chat/completions") != std::string::npos) {
                    body =
                        R"({"choices":[{"finish_reason":"stop","message":{"content":"Hello, the weather is nice today."}}]})";
                } else {
                    body = R"({"error":{"message":"not found"}})";
                }
                const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                                         std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                const ssize_t written = ::send(client_fd, resp.data(), resp.size(), 0);
                (void)written;
            }
            ::close(client_fd);
        }
    }

    int listen_fd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

} // namespace

class SettingsAppTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Material"));
    }

    void backendLoadsAndSavesAllFieldsWithSymlinkWriteThrough() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path cfgRoot = dir.filePath("config").toStdString();
        const std::filesystem::path dotfilesDir = dir.filePath("dotfiles").toStdString();
        std::filesystem::create_directories(cfgRoot / "arong-study-ime");
        std::filesystem::create_directories(cfgRoot / "fcitx5");
        std::filesystem::create_directories(dotfilesDir);

        const auto realToml = dotfilesDir / "config.toml";
        const auto linkToml = cfgRoot / "arong-study-ime" / "config.toml";
        arong_study::Config seed;
        seed.provider = "local";
        seed.endpoint = "http://127.0.0.1:8317/v1";
        seed.model = "qwen3";
        QVERIFY(arong_study::SaveConfigAtomic(realToml, seed));
        std::filesystem::create_symlink(realToml, linkToml);

        const auto realFcitx = dotfilesDir / "fcitx-config";
        const auto linkFcitx = cfgRoot / "fcitx5" / "config";
        QVERIFY(arong_study::SetFcitxActiveByDefault(realFcitx, false));
        std::filesystem::create_symlink(realFcitx, linkFcitx);

        arong_study::AppOptions opts;
        opts.config_root = cfgRoot;
        opts.state_root = dir.filePath("state").toStdString();
        opts.enable_dbus = false;

        arong_study::SettingsBackend backend(opts);
        QVERIFY(!backend.dirty());
        QCOMPARE(backend.model(), QString("qwen3"));
        QVERIFY(!backend.fcitxActiveByDefault());

        // Edit every new advanced & prompt field
        backend.setPromptId(QStringLiteral("custom_2"));
        backend.setPromptCustom1(QStringLiteral("Prompt slot one"));
        backend.setPromptCustom2(QStringLiteral("Translate formally."));
        backend.setPromptCustom3(QStringLiteral("Prompt slot three"));
        backend.setPageSize(8);
        backend.setPunctuationLock(QStringLiteral("chinese"));
        backend.setSchema(QStringLiteral("shuangpin"));
        backend.setShuangpinSchema(QStringLiteral("zhongwenzhixing"));
        backend.setDebounceMs(120);
        backend.setConnectTimeoutMs(4000);
        backend.setRequestTimeoutMs(30000);
        backend.setFcitxActiveByDefault(true);
        QVERIFY(backend.dirty());

        QVERIFY(backend.saveAndApply());
        QVERIFY(!backend.dirty());
        QVERIFY(!backend.saveFeedbackError());

        // Symlinks preserved and target files updated with 0600 on config.toml
        QVERIFY(std::filesystem::is_symlink(linkToml));
        QVERIFY(std::filesystem::is_symlink(linkFcitx));
        struct stat st {};
        QCOMPARE(::stat(realToml.c_str(), &st), 0);
        QCOMPARE(static_cast<int>(st.st_mode & 0777), 0600);

        const arong_study::Config saved = arong_study::LoadConfig(realToml);
        QCOMPARE(saved.prompt_id, std::string("custom_2"));
        QCOMPARE(saved.prompt_custom_1, std::string("Prompt slot one"));
        QCOMPARE(saved.prompt_custom_2, std::string("Translate formally."));
        QCOMPARE(saved.prompt_custom_3, std::string("Prompt slot three"));
        QCOMPARE(saved.page_size, 8);
        QCOMPARE(saved.punctuation_lock, std::string("chinese"));
        QCOMPARE(saved.schema, std::string("shuangpin"));
        QCOMPARE(saved.shuangpin_schema, std::string("zhongwenzhixing"));
        QCOMPARE(saved.debounce_ms, 120);
        QCOMPARE(saved.connect_timeout_ms, 4000);
        QCOMPARE(saved.request_timeout_ms, 30000);
        QVERIFY(arong_study::ReadFcitxActiveByDefault(realFcitx));
    }

    void backendDirtyTracksContentEquality() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        arong_study::AppOptions opts;
        opts.config_root = dir.filePath("config").toStdString();
        opts.state_root = dir.filePath("state").toStdString();
        opts.enable_dbus = false;

        arong_study::SettingsBackend backend(opts);
        QVERIFY(!backend.dirty());
        const QString origModel = backend.model();

        backend.setModel(QStringLiteral("temporary-edit"));
        QVERIFY(backend.dirty());

        // Reverting to the saved content clears dirty without needing a save.
        backend.setModel(origModel);
        QVERIFY(!backend.dirty());
    }

    void backendFetchesFiltersAndTestsLocalMockApi() {
        LocalMockOpenAiServer server;
        QVERIFY(server.Port() > 0);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        arong_study::AppOptions opts;
        opts.config_root = dir.filePath("config").toStdString();
        opts.state_root = dir.filePath("state").toStdString();
        opts.enable_dbus = false;

        arong_study::SettingsBackend backend(opts);
        backend.onEndpointEdited(QString("http://127.0.0.1:%1/v1").arg(server.Port()));
        QVERIFY(backend.proxyBypassActive());

        backend.fetchModels();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.fetchingModels(), 5000);
        QVERIFY(backend.fetchOk());
        QCOMPARE(backend.fetchedModels().size(), 3);

        backend.setModelFilter(QStringLiteral("deepseek"));
        QCOMPARE(backend.filteredModels(), QStringList{QStringLiteral("deepseek-chat")});

        backend.selectModel(backend.filteredModels().first());
        QCOMPARE(backend.model(), QStringLiteral("deepseek-chat"));

        backend.testConnection();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.testingConnection(), 5000);
        QVERIFY(backend.testOk());
        QVERIFY(backend.testResultText().contains(QStringLiteral("Hello, the weather is nice today.")));
    }

    void themeFallsBackReadsPaletteAndShellTextSize() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            Theme fallback(dir.path());
            QCOMPARE(fallback.accent(), QColor("#FFD60A"));
            QCOMPARE(fallback.accentForeground(), QColor("black"));
            QVERIFY(!fallback.light());
            QCOMPARE(fallback.radius(), 0);
            QCOMPARE(fallback.textSize(), 12);
        }

        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(writeFile(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                             "accent = \"#112233\"\n"
                                                             "bg = #fafafa # paper\n"
                                                             "foreground = '#202020'\n"
                                                             "color1 = \"#aa0000\"\n"));
        QVERIFY(writeFile(dir.path() + "/shell.toml", "[font]\nbase-size = 15\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
        QCOMPARE(theme.textSize(), 15);
    }

    void themeAsksHyprlandOnlyOnReloadAndReconnects() {
        QTemporaryDir dir, hypr;
        QVERIFY(dir.isValid());
        QVERIFY(hypr.isValid());
        const QString command = createFakeHyprctl(hypr.path());
        QVERIFY(writeFile(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(countLines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(writeFile(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(250);
        QCOMPARE(countLines(hypr.filePath("calls")), 2);

        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(80);
        QCOMPARE(countLines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        hyprland->flush();
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(countLines(hypr.filePath("calls")), 3);
    }

    void translatorFollowsLanguageFallbacksAndPlurals() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            AppTranslator fallback(dir.path() + "/language", dir.path());
            QCOMPARE(fallback.language(), QString("en"));
            QVERIFY(fallback.translate("Main", "Save").isNull());
        }

        QVERIFY(writeFile(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(writeFile(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(writeFile(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));
        AppTranslator regional(dir.path() + "/language", dir.path());
        QCOMPARE(regional.language(), QString("pt-BR"));
        QCOMPARE(regional.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(regional.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(regional.translate("Main", "Quit").isNull());

        // First pick creates the parent directory after startup.
        QTemporaryDir firstPickDir;
        QVERIFY(writeFile(firstPickDir.path() + "/zh-CN.json", R"({"Save": "保存"})"));
        AppTranslator watcher(firstPickDir.path() + "/omarchy/language", firstPickDir.path());
        QVERIFY(QDir(firstPickDir.path()).mkpath("omarchy"));
        QVERIFY(writeFile(firstPickDir.path() + "/omarchy/language", "zh-CN\n"));
        QTRY_COMPARE(watcher.translate("Main", "Save"), QString("保存"));

        // CLDR plural forms
        QTemporaryDir pluralDir;
        QVERIFY(writeFile(pluralDir.path() + "/language", "ru\n"));
        QVERIFY(
            writeFile(pluralDir.path() + "/en.json", R"({"%Ln models": {"one": "%Ln model", "other": "%Ln models"}})"));
        QVERIFY(writeFile(
            pluralDir.path() + "/ru.json",
            R"({"%Ln models": {"one": "%Ln модель", "few": "%Ln модели", "many": "%Ln моделей", "other": "%Ln модели"}})"));
        AppTranslator plurals(pluralDir.path() + "/language", pluralDir.path());
        QCOMPARE(plurals.translate("Main", "%Ln models", nullptr, 21), QString("%Ln модель"));
        QCOMPARE(plurals.translate("Main", "%Ln models", nullptr, 22), QString("%Ln модели"));
        QCOMPARE(plurals.translate("Main", "%Ln models", nullptr, 25), QString("%Ln моделей"));
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/app/Main.qml")).absolutePath();
        QVERIFY(!sources.isEmpty());
        QStringList problems;
        const QMap<QString, bool> used = collectTranslatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined()) {
                problems << "missing from en.json: " + it.key();
            } else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"} ||
                                      value.toObject().value("other").toString() != it.key())) {
                problems << "counted, so needs its one and other forms: " + it.key();
            } else if (!it.value() && value.toString() != it.key()) {
                problems << "should be itself: " + it.key();
            }
        }
        for (const QString &key : english.keys()) {
            if (!used.contains(key)) {
                problems << "in en.json but no source translates it: " + key;
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/app/i18n/en.json")).absolutePath();
        QVERIFY(!folder.isEmpty());
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty()) {
                problems << code + ": not a JSON object, or empty";
            }
            QSet<QString> categories{"other", AppTranslator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n) {
                categories << AppTranslator::pluralCategory(code, n);
            }
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty()) {
                        problems << where + "needs a translation";
                    } else if (extractPlaceholders(it.value().toString()) != extractPlaceholders(it.key())) {
                        problems << where + "has other placeholders than the English";
                    }
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = extractPlaceholders(source.toObject().value("other").toString());
                    for (const QString &category : categories) {
                        if (forms.value(category).toString().isEmpty()) {
                            problems << where + "needs its " + category + " form";
                        }
                    }
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = extractPlaceholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other") {
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        }
                        if (has != needed) {
                            problems << where + form.key() + " has other placeholders than the English";
                        }
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAnswersKeyboardAndHasZeroWarnings() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppTranslator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        arong_study::AppOptions opts;
        opts.config_root = dir.filePath("config").toStdString();
        opts.state_root = dir.filePath("state").toStdString();
        opts.enable_dbus = false;
        arong_study::SettingsBackend backend(opts);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) {
                warnings << error.toString();
            }
        });
        engine.rootContext()->setContextProperty(QStringLiteral("translator"), &translator);
        engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
        engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
        QVERIFY(!engine.rootObjects().isEmpty());

        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window != nullptr);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Ctrl+2 switches to Input & Translation, Ctrl+3 switches to Prompts
        auto *stack = findItemByName(window->contentItem(), QStringLiteral("sectionStack"));
        QVERIFY(stack != nullptr);
        QCOMPARE(stack->property("currentIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
        QTRY_COMPARE(stack->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_3, Qt::ControlModifier);
        QTRY_COMPARE(stack->property("currentIndex").toInt(), 2);

        // Save button uses high-contrast accentForeground on Material highlighted button
        auto *saveButton = findItemByName(window->contentItem(), QStringLiteral("saveButton"));
        QVERIFY(saveButton != nullptr);
        auto *saveContent = saveButton->property("contentItem").value<QQuickItem *>();
        QVERIFY(saveContent != nullptr);
        QCOMPARE(saveContent->property("color").value<QColor>(), theme.accentForeground());

        // F1 toggles shortcut overlay; Escape closes it cleanly
        auto *overlay = window->findChild<QObject *>(QStringLiteral("shortcutOverlay"));
        QVERIFY(overlay != nullptr);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(overlay->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!overlay->property("visible").toBool());

        // Making a change and pressing Ctrl+W opens DiscardDialog (Escape keeps editing safely)
        backend.setModel(QStringLiteral("unsaved-model"));
        QVERIFY(backend.dirty());
        auto *discardDialog = window->findChild<QObject *>(QStringLiteral("discardDialog"));
        QVERIFY(discardDialog != nullptr);
        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(discardDialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!discardDialog->property("visible").toBool());
        QVERIFY(window->isVisible());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void qmlEnforcesPlainTextAndHttpsPrivacyGuard() {
        // 1. Static check: zero bare Label/Text declarations across app QML outside PlainLabel.qml
        const QString appSourcePath = QFileInfo(QFINDTESTDATA("../src/app/Main.qml")).absolutePath();
        QVERIFY(!appSourcePath.isEmpty());
        const QDir appDir(appSourcePath);
        static const QRegularExpression bareTextRe(QStringLiteral("(^|[^A-Za-z0-9_])(Label|Text)\\s*\\{"));
        QStringList violations;
        for (const QFileInfo &info : appDir.entryInfoList({"*.qml"}, QDir::Files)) {
            if (info.fileName() == QStringLiteral("PlainLabel.qml")) {
                continue;
            }
            QFile file(info.filePath());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
            for (int i = 0; i < lines.size(); ++i) {
                const QString trimmed = lines[i].trimmed();
                if (trimmed.startsWith(QLatin1String("//"))) {
                    continue;
                }
                if (bareTextRe.match(lines[i]).hasMatch()) {
                    violations << QStringLiteral("%1:%2: %3").arg(info.fileName()).arg(i + 1).arg(trimmed);
                }
            }
        }
        QVERIFY2(violations.isEmpty(), qPrintable(violations.join('\n')));

        // 2. Runtime check: HTML-shaped payloads stay PlainText and public plaintext http:// is blocked on save
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppTranslator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        arong_study::AppOptions opts;
        opts.config_root = dir.filePath("config").toStdString();
        opts.state_root = dir.filePath("state").toStdString();
        opts.enable_dbus = false;
        arong_study::SettingsBackend backend(opts);

        // Fresh default is opt-in (sentenceTranslation == false)
        QVERIFY(!backend.sentenceTranslation());
        QVERIFY(backend.privacyDisclosureText().contains(QStringLiteral("OFF")));

        // Enabling opt-in discloses target host; public http:// is rejected on save
        backend.setSentenceTranslation(true);
        backend.onEndpointEdited(QStringLiteral("http://api.example.com/v1"));
        QVERIFY(!backend.saveAndApply());
        QVERIFY(backend.saveFeedbackError());
        QVERIFY(backend.saveFeedbackText().contains(QStringLiteral("https://")));

        backend.onEndpointEdited(QStringLiteral("https://api.example.com/v1"));
        QVERIFY(backend.privacyDisclosureText().contains(QStringLiteral("api.example.com")));
        QVERIFY(backend.saveAndApply());
        QVERIFY(!backend.saveFeedbackError());

        // Inject rich-text payload into bindings and verify rendered Labels stay Text.PlainText (0)
        backend.setModel(QStringLiteral("<img src=\"https://example.invalid/x\"><b>bold</b>"));

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("translator"), &translator);
        engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
        engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window != nullptr);

        for (const char *name :
             {"privacyDisclosureLabel", "dbusStatusLabel", "endpointPreviewLabel", "testResultLabel"}) {
            auto *item = findItemByName(window->contentItem(), QLatin1String(name));
            QVERIFY2(item != nullptr, name);
            QCOMPARE(item->property("textFormat").toInt(), static_cast<int>(Qt::PlainText));
        }

        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(SettingsAppTests)
#include "test_settings_app.moc"
