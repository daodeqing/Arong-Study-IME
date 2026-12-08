#include "app/settings_window.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>

namespace {

int g_failures = 0;

void Expect(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) Expect(static_cast<bool>(expr), #expr, __LINE__)

class MockApiServer {
public:
    MockApiServer() {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            return;
        }
        int yes = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listen_fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
            ::listen(listen_fd_, 8) != 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            return;
        }
        socklen_t len = sizeof(addr);
        if (::getsockname(listen_fd_, reinterpret_cast<sockaddr *>(&addr), &len) == 0) {
            port_ = ntohs(addr.sin_port);
        }
        running_.store(true);
        thread_ = std::thread(&MockApiServer::ServeLoop, this);
    }

    ~MockApiServer() {
        running_.store(false);
        if (listen_fd_ >= 0) {
            ::shutdown(listen_fd_, SHUT_RDWR);
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    int Port() const noexcept {
        return port_;
    }

private:
    void ServeLoop() {
        while (running_.load()) {
            sockaddr_in client_addr{};
            socklen_t len = sizeof(client_addr);
            const int client_fd = ::accept(listen_fd_, reinterpret_cast<sockaddr *>(&client_addr), &len);
            if (client_fd < 0) {
                break;
            }
            std::string req;
            char buf[4096];
            std::size_t header_end = std::string::npos;
            while (req.size() < 65536) {
                const ssize_t n = ::recv(client_fd, buf, sizeof(buf), 0);
                if (n <= 0) {
                    break;
                }
                req.append(buf, static_cast<std::size_t>(n));
                header_end = req.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    break;
                }
            }
            if (header_end != std::string::npos) {
                const std::string headers = req.substr(0, header_end);
                std::size_t content_length = 0;
                std::size_t pos = 0;
                while (pos < headers.size()) {
                    const std::size_t nl = headers.find("\r\n", pos);
                    const std::string line =
                        nl == std::string::npos ? headers.substr(pos) : headers.substr(pos, nl - pos);
                    if (line.rfind("Content-Length:", 0) == 0 || line.rfind("content-length:", 0) == 0) {
                        content_length = static_cast<std::size_t>(std::strtoul(line.c_str() + 15, nullptr, 10));
                    }
                    if (nl == std::string::npos) {
                        break;
                    }
                    pos = nl + 2;
                }
                const std::size_t body_start = header_end + 4;
                while (req.size() - body_start < content_length && req.size() < 131072) {
                    const ssize_t n = ::recv(client_fd, buf, sizeof(buf), 0);
                    if (n <= 0) {
                        break;
                    }
                    req.append(buf, static_cast<std::size_t>(n));
                }

                const std::size_t sp1 = req.find(' ');
                const std::size_t sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
                const std::string method = sp1 == std::string::npos ? "" : req.substr(0, sp1);
                const std::string path =
                    (sp1 != std::string::npos && sp2 != std::string::npos) ? req.substr(sp1 + 1, sp2 - sp1 - 1) : "";

                std::string body;
                if (method == "GET" && path == "/v1/models") {
                    body =
                        R"({"object":"list","data":[{"id":"deepseek-chat"},{"id":"gpt-4o-mini"},{"id":"qwen2.5:7b"}]})";
                } else if (method == "POST" && path == "/v1/chat/completions") {
                    body = R"({"choices":[{"finish_reason":"stop","message":{"content":"Mock translation ok."}}]})";
                } else {
                    body = R"({"error":{"message":"not found"}})";
                }

                const bool ok =
                    (method == "GET" && path == "/v1/models") || (method == "POST" && path == "/v1/chat/completions");
                const std::string resp =
                    std::string(ok ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n") +
                    "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nConnection: close\r\n\r\n" + body;
                std::size_t sent = 0;
                while (sent < resp.size()) {
                    const ssize_t n = ::send(client_fd, resp.data() + sent, resp.size() - sent, 0);
                    if (n <= 0) {
                        break;
                    }
                    sent += static_cast<std::size_t>(n);
                }
            }
            ::shutdown(client_fd, SHUT_RDWR);
            ::close(client_fd);
        }
    }

    int listen_fd_ = -1;
    int port_ = 0;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

bool PumpUntilIdle(arong_study::SettingsWindow &win, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents();
        if (!win.IsWorkerBusy()) {
            QCoreApplication::processEvents();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

int main(int argc, char **argv) {
    using namespace arong_study;

    qputenv("QT_QPA_PLATFORM", QByteArray("offscreen"));
    QApplication app(argc, argv);

    const std::filesystem::path tempRoot =
        std::filesystem::temp_directory_path() / ("arong-settings-app-test-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);

    const std::filesystem::path cfgRoot = tempRoot / "config";
    const std::filesystem::path stateRoot = tempRoot / "state";
    const std::filesystem::path cfgPath = DefaultConfigPath(cfgRoot);

    // Seed config with non-default hidden fields that must be preserved after GUI save.
    Config seed;
    seed.page_size = 8;
    seed.prompt_id = "custom_1";
    seed.prompt_custom_1 = "Preserve this custom prompt.";
    seed.provider = "local";
    seed.endpoint = "http://127.0.0.1:8317/v1";
    seed.model = "old-model";
    std::string seedErr;
    EXPECT(SaveConfigAtomic(cfgPath, seed, &seedErr));

    MockApiServer server;
    EXPECT(server.Port() > 0);
    const std::string base = "http://127.0.0.1:" + std::to_string(server.Port()) + "/v1";

    {
        AppOptions opts;
        opts.config_root = cfgRoot;
        opts.state_root = stateRoot;
        opts.enable_dbus = false;

        SettingsWindow win(opts);

        auto *providerCombo = win.findChild<QComboBox *>(QStringLiteral("providerCombo"));
        auto *endpointEdit = win.findChild<QLineEdit *>(QStringLiteral("endpointEdit"));
        auto *endpointPreview = win.findChild<QLabel *>(QStringLiteral("endpointPreviewLabel"));
        auto *apiKeyEdit = win.findChild<QLineEdit *>(QStringLiteral("apiKeyEdit"));
        auto *toggleKeyBtn = win.findChild<QPushButton *>(QStringLiteral("toggleKeyButton"));
        auto *modelCombo = win.findChild<QComboBox *>(QStringLiteral("modelCombo"));
        auto *fetchBtn = win.findChild<QPushButton *>(QStringLiteral("fetchModelsButton"));
        auto *modelFilterEdit = win.findChild<QLineEdit *>(QStringLiteral("modelFilterEdit"));
        auto *modelList = win.findChild<QListWidget *>(QStringLiteral("modelListWidget"));
        auto *testBtn = win.findChild<QPushButton *>(QStringLiteral("testConnectionButton"));
        auto *testResultView = win.findChild<QPlainTextEdit *>(QStringLiteral("testResultView"));
        auto *saveBtn = win.findChild<QPushButton *>(QStringLiteral("saveButton"));

        EXPECT(providerCombo != nullptr);
        EXPECT(endpointEdit != nullptr);
        EXPECT(endpointPreview != nullptr);
        EXPECT(apiKeyEdit != nullptr);
        EXPECT(toggleKeyBtn != nullptr);
        EXPECT(modelCombo != nullptr);
        EXPECT(fetchBtn != nullptr);
        EXPECT(modelFilterEdit != nullptr);
        EXPECT(modelList != nullptr);
        EXPECT(testBtn != nullptr);
        EXPECT(testResultView != nullptr);
        EXPECT(saveBtn != nullptr);

        // Toggle password visibility
        EXPECT(apiKeyEdit->echoMode() == QLineEdit::Password);
        toggleKeyBtn->click();
        EXPECT(apiKeyEdit->echoMode() == QLineEdit::Normal);
        toggleKeyBtn->click();
        EXPECT(apiKeyEdit->echoMode() == QLineEdit::Password);

        // Typing a LAN URL while on 'local' auto-switches provider to 'custom' & previews proxy bypass
        endpointEdit->setText(QStringLiteral("http://192.168.1.50:8317/v1"));
        emit endpointEdit->textEdited(endpointEdit->text());
        EXPECT(providerCombo->currentData().toString() == QStringLiteral("custom"));
        EXPECT(endpointPreview->text().contains(QStringLiteral("直连绕过系统代理")));

        // Enter mock server URL (with trailing /chat/completions to test normalization) & optional key
        endpointEdit->setText(QString::fromStdString(base + "/chat/completions"));
        emit endpointEdit->textEdited(endpointEdit->text());
        apiKeyEdit->setText(QStringLiteral("sk-gui-test-key"));
        EXPECT(endpointPreview->text().contains(QString::fromStdString(base + "/models")));

        // Fetch models asynchronously
        fetchBtn->click();
        EXPECT(PumpUntilIdle(win, std::chrono::seconds(5)));
        EXPECT(!modelFilterEdit->isHidden());
        EXPECT(!modelList->isHidden());
        EXPECT(modelList->count() == 3);

        // Search filter and click-select a model
        modelFilterEdit->setText(QStringLiteral("qwen"));
        QCoreApplication::processEvents();
        EXPECT(modelList->count() == 1);
        EXPECT(modelList->item(0)->text() == QStringLiteral("qwen2.5:7b"));
        emit modelList->itemClicked(modelList->item(0));
        EXPECT(modelCombo->currentText() == QStringLiteral("qwen2.5:7b"));

        // Test live connectivity against current unsaved form values
        testBtn->click();
        EXPECT(PumpUntilIdle(win, std::chrono::seconds(5)));
        const QString testOut = testResultView->toPlainText();
        EXPECT(testOut.contains(QStringLiteral("HTTP 200")));
        EXPECT(testOut.contains(QStringLiteral("Mock translation ok.")));

        // Save and verify 0600 permissions + normalized URL + preserved hidden fields
        saveBtn->click();
        QCoreApplication::processEvents();

        struct stat st {};
        EXPECT(::stat(cfgPath.c_str(), &st) == 0);
        EXPECT((st.st_mode & 0777) == 0600);

        const Config saved = LoadConfig(cfgPath);
        EXPECT(saved.provider == "custom");
        EXPECT(saved.endpoint == base);
        EXPECT(saved.token == "sk-gui-test-key");
        EXPECT(saved.model == "qwen2.5:7b");
        EXPECT(saved.page_size == 8);
        EXPECT(saved.prompt_id == "custom_1");
        EXPECT(saved.prompt_custom_1 == "Preserve this custom prompt.");
    }

    std::filesystem::remove_all(tempRoot, ec);

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_settings_app passed\n";
    return EXIT_SUCCESS;
}
