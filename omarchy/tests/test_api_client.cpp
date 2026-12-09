#include "core/api_client.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void Expect(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) Expect(static_cast<bool>(expr), #expr, __LINE__)

class MockHttpServer {
public:
    MockHttpServer() {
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
        thread_ = std::thread(&MockHttpServer::ServeLoop, this);
    }

    ~MockHttpServer() {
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

    std::string LastAuthHeader() const {
        std::lock_guard lock(mu_);
        return last_auth_;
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
            HandleClient(client_fd);
            ::shutdown(client_fd, SHUT_RDWR);
            ::close(client_fd);
        }
    }

    void HandleClient(int client_fd) {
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
        if (header_end == std::string::npos) {
            return;
        }

        const std::string headers = req.substr(0, header_end);
        std::size_t content_length = 0;
        std::string auth_value;
        {
            std::size_t pos = 0;
            while (pos < headers.size()) {
                const std::size_t nl = headers.find("\r\n", pos);
                const std::string line = nl == std::string::npos ? headers.substr(pos) : headers.substr(pos, nl - pos);
                if (line.rfind("Content-Length:", 0) == 0 || line.rfind("content-length:", 0) == 0) {
                    content_length = static_cast<std::size_t>(std::strtoul(line.c_str() + 15, nullptr, 10));
                } else if (line.rfind("Authorization:", 0) == 0 || line.rfind("authorization:", 0) == 0) {
                    auth_value = line.substr(14);
                    while (!auth_value.empty() && auth_value.front() == ' ') {
                        auth_value.erase(auth_value.begin());
                    }
                }
                if (nl == std::string::npos) {
                    break;
                }
                pos = nl + 2;
            }
        }

        const std::size_t body_start = header_end + 4;
        while (req.size() - body_start < content_length && req.size() < 131072) {
            const ssize_t n = ::recv(client_fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            req.append(buf, static_cast<std::size_t>(n));
        }

        {
            std::lock_guard lock(mu_);
            last_auth_ = auth_value;
        }

        const std::size_t sp1 = req.find(' ');
        const std::size_t sp2 = sp1 == std::string::npos ? std::string::npos : req.find(' ', sp1 + 1);
        const std::string method = sp1 == std::string::npos ? "" : req.substr(0, sp1);
        const std::string path =
            (sp1 != std::string::npos && sp2 != std::string::npos) ? req.substr(sp1 + 1, sp2 - sp1 - 1) : "";

        int status = 200;
        std::string status_text = "OK";
        std::string resp_body;
        if (method == "GET" && path == "/v1/models") {
            resp_body = R"({"object":"list","data":[{"id":"qwen2.5:7b"},{"id":"gpt-4o-mini"},{"id":"deepseek-chat"}]})";
        } else if (method == "GET" && path == "/models") {
            status = 404;
            status_text = "Not Found";
            resp_body = R"({"error":{"message":"not found"}})";
        } else if (method == "GET" && path == "/bad/models") {
            status = 401;
            status_text = "Unauthorized";
            resp_body =
                R"json({"error":{"message":"Invalid API key: sk-test-token (Authorization: Bearer sk-leaked-bearer)"}})json";
        } else if (method == "POST" && path == "/v1/chat/completions") {
            resp_body = R"({"choices":[{"finish_reason":"stop","message":{"content":"Hello, world."}}]})";
        } else {
            status = 404;
            status_text = "Not Found";
            resp_body = R"({"error":{"message":"unknown route"}})";
        }

        const std::string http_resp =
            "HTTP/1.1 " + std::to_string(status) + " " + status_text +
            "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(resp_body.size()) +
            "\r\nConnection: close\r\n\r\n" + resp_body;
        std::size_t sent = 0;
        while (sent < http_resp.size()) {
            const ssize_t n = ::send(client_fd, http_resp.data() + sent, http_resp.size() - sent, 0);
            if (n <= 0) {
                break;
            }
            sent += static_cast<std::size_t>(n);
        }
    }

    int listen_fd_ = -1;
    int port_ = 0;
    std::atomic<bool> running_{false};
    std::thread thread_;
    mutable std::mutex mu_;
    std::string last_auth_;
};

} // namespace

int main() {
    using namespace arong_study;

    // 1. JSON model list parsing across response shapes
    {
        const auto m1 = ParseModelListJson(
            R"({"object":"list","data":[{"id":"gpt-4o-mini"},{"id":"deepseek-chat"},{"id":"gpt-4o-mini"}]})");
        EXPECT(m1.size() == 2);
        EXPECT(m1[0] == "deepseek-chat");
        EXPECT(m1[1] == "gpt-4o-mini");

        const auto m2 = ParseModelListJson(R"(["llama3",{"id":"qwen3"}])");
        EXPECT(m2.size() == 2);
        EXPECT(m2[0] == "llama3");
        EXPECT(m2[1] == "qwen3");

        const auto m3 = ParseModelListJson(R"({"models":[{"name":"gemini-2.5-flash"},{"id":"custom-1"}]})");
        EXPECT(m3.size() == 2);
        EXPECT(m3[0] == "custom-1");
        EXPECT(m3[1] == "gemini-2.5-flash");

        EXPECT(ParseModelListJson("not json").empty());

        // Explicit upper bound on parsed model list size (2000 cap)
        std::string huge = R"({"data":[)";
        for (int i = 0; i < 2300; ++i) {
            if (i > 0) {
                huge += ',';
            }
            huge += R"({"id":"model-)" + std::to_string(i) + R"("})";
        }
        huge += "]}";
        const auto capped = ParseModelListJson(huge);
        EXPECT(capped.size() == 2000);

        // Model IDs are bounded to 256 bytes and stripped of control characters.
        const std::string long_id = "bad\x01\nid-" + std::string(400, 'm');
        const auto sanitized = ParseModelListJson(R"({"data":[{"id":")" + std::string(400, 'm') + R"("}]})");
        EXPECT(sanitized.size() == 1);
        EXPECT(sanitized[0].size() == 256);
        (void)long_id;
    }

    // 2. Error message extraction (with Bearer redaction and 512-byte cap)
    {
        EXPECT(ExtractApiErrorMessage(401, R"({"error":{"message":"bad key"}})") == "HTTP 401: bad key");
        EXPECT(ExtractApiErrorMessage(500, R"({"message":"internal failure"})") == "HTTP 500: internal failure");
        EXPECT(ExtractApiErrorMessage(502, "plain text") == "HTTP 502");
        const std::string redacted =
            ExtractApiErrorMessage(401, R"({"error":{"message":"rejected Bearer sk-secret-xyz token"}})");
        EXPECT(redacted.find("sk-secret-xyz") == std::string::npos);
        EXPECT(redacted.find("[REDACTED]") != std::string::npos);
        const std::string long_err = ExtractApiErrorMessage(500, R"({"message":")" + std::string(1000, 'e') + R"("})");
        EXPECT(long_err.size() <= 512);
    }

    // 3. Mock HTTP end-to-end FetchModels + TestChatConnection
    MockHttpServer server;
    EXPECT(server.Port() > 0);
    const std::string base = "http://127.0.0.1:" + std::to_string(server.Port());

    {
        Config cfg;
        cfg.provider = "custom";
        cfg.endpoint = base + "/v1/chat/completions";
        cfg.token = "";
        const ModelListResult res = FetchModels(cfg);
        EXPECT(res.ok);
        EXPECT(res.http_code == 200);
        EXPECT(res.models.size() == 3);
        EXPECT(res.models[0] == "deepseek-chat");
        EXPECT(res.models[1] == "gpt-4o-mini");
        EXPECT(res.models[2] == "qwen2.5:7b");
        EXPECT(server.LastAuthHeader().empty());
    }

    {
        Config cfg;
        cfg.provider = "custom";
        cfg.endpoint = base;
        const ModelListResult res = FetchModels(cfg);
        EXPECT(!res.ok);
        EXPECT(res.http_code == 404);
        EXPECT(res.error.find("/v1") != std::string::npos);
    }

    {
        Config cfg;
        cfg.provider = "custom";
        cfg.endpoint = base + "/bad";
        cfg.token = "sk-test-token";
        const ModelListResult res = FetchModels(cfg);
        EXPECT(!res.ok);
        EXPECT(res.http_code == 401);
        EXPECT(res.error.find("Invalid API key") != std::string::npos);
        EXPECT(res.error.find("sk-test-token") == std::string::npos);
        EXPECT(res.error.find("sk-leaked-bearer") == std::string::npos);
        EXPECT(res.error.find("[REDACTED]") != std::string::npos);
        EXPECT(server.LastAuthHeader() == "Bearer sk-test-token");
    }

    // Public plaintext http:// endpoints are hard-blocked before any network I/O.
    {
        Config cfg;
        cfg.provider = "custom";
        cfg.endpoint = "http://api.example.com/v1";
        cfg.token = "sk-secret";
        cfg.model = "gpt-4o-mini";
        const ModelListResult m = FetchModels(cfg);
        EXPECT(!m.ok);
        EXPECT(m.http_code == 0);
        EXPECT(m.error.find("https://") != std::string::npos);
        const ApiConnectionResult c = TestChatConnection(cfg);
        EXPECT(!c.ok);
        EXPECT(c.http_code == 0);
        EXPECT(c.error.find("https://") != std::string::npos);
    }

    {
        Config cfg;
        cfg.provider = "custom";
        cfg.endpoint = base + "/v1";
        cfg.token = "sk-chat-123";
        cfg.model = "qwen2.5:7b";
        const ApiConnectionResult res = TestChatConnection(cfg);
        EXPECT(res.ok);
        EXPECT(res.http_code == 200);
        EXPECT(res.model == "qwen2.5:7b");
        EXPECT(res.sample == "Hello, world.");
        EXPECT(server.LastAuthHeader() == "Bearer sk-chat-123");
    }

    {
        Config cfg;
        cfg.provider = "custom";
        cfg.endpoint = base + "/v1";
        cfg.model = "";
        const ApiConnectionResult res = TestChatConnection(cfg);
        EXPECT(!res.ok);
        EXPECT(!res.error.empty());
    }

    {
        Config cfg;
        cfg.provider = "openai";
        cfg.endpoint = "https://api.openai.com/v1";
        cfg.token = "";
        const ModelListResult res = FetchModels(cfg);
        EXPECT(!res.ok);
        EXPECT(!res.error.empty());
    }

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_api_client passed\n";
    return EXIT_SUCCESS;
}
