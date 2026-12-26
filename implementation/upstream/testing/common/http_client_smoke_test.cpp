#include "http_client.hpp"
#include "test_require.hpp"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#endif

#ifndef _WIN32
namespace {

bool ReadHttpRequest(int fd, std::string& request) {
  std::size_t expected = 0;
  bool have_headers = false;
  char buffer[4096];
  while (!have_headers || request.size() < expected) {
    const auto count = ::recv(fd, buffer, sizeof(buffer), 0);
    if (count <= 0) return false;
    request.append(buffer, static_cast<std::size_t>(count));
    const auto header_end = request.find("\r\n\r\n");
    if (header_end != std::string::npos && !have_headers) {
      have_headers = true;
      expected = header_end + 4;
      std::size_t line_start = request.find("\r\n") + 2;
      while (line_start < header_end) {
        const auto line_end = request.find("\r\n", line_start);
        if (line_end == std::string::npos || line_end > header_end) break;
        const auto line = request.substr(line_start, line_end - line_start);
        constexpr const char* prefix = "Content-Length:";
        if (line.rfind(prefix, 0) == 0) {
          try { expected += static_cast<std::size_t>(std::stoull(line.substr(std::strlen(prefix)))); }
          catch (...) { return false; }
        }
        line_start = line_end + 2;
      }
    }
  }
  return true;
}

bool SendHttpResponse(int fd, int status, const std::string& body) {
  const std::string reason = status == 200 ? "OK" : (status == 302 ? "Found" : "Service Unavailable");
  const std::string location = status == 302 ? "Location: file:///etc/passwd\r\n" : "";
  const std::string response = "HTTP/1.1 " + std::to_string(status) + " " + reason +
      "\r\n" + location + "Content-Type: application/json\r\nContent-Length: " +
      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  std::size_t offset = 0;
  while (offset < response.size()) {
    const auto count = ::send(fd, response.data() + offset, response.size() - offset, 0);
    if (count <= 0) return false;
    offset += static_cast<std::size_t>(count);
  }
  return true;
}

} // namespace

int main() {
  using namespace sovereign::common;
  const int listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  REQUIRE(listener >= 0);
  int reuse = 1;
  REQUIRE(::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  REQUIRE(::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
  REQUIRE(::listen(listener, 4) == 0);
  socklen_t address_size = sizeof(address);
  REQUIRE(::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &address_size) == 0);
  const auto port = ntohs(address.sin_port);

  std::atomic<bool> server_ok{true};
  std::thread server([&] {
    for (int index = 0; index < 5; ++index) {
      pollfd ready{listener, POLLIN, 0};
      if (::poll(&ready, 1, 5000) <= 0) { server_ok = false; return; }
      const int client = ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
      if (client < 0) { server_ok = false; return; }
      std::string request;
      if (!ReadHttpRequest(client, request)) {
        server_ok = false;
        ::close(client);
        return;
      }
      const auto line_end = request.find("\r\n");
      const auto first_line = request.substr(0, line_end);
      int status = 200;
      std::string body = "{\"ok\":true}";
      if (first_line.find("GET /health ") == 0) {
        body = "{\"health\":\"ok\"}";
      } else if (first_line.find("POST /embedding ") == 0) {
        const auto header_end = request.find("\r\n\r\n");
        const auto sent_body = request.substr(header_end + 4);
        if (sent_body != "{\"prompt\":\"test\"}") server_ok = false;
        body = "{\"embedding\":[1,0]}";
      } else if (first_line.find("GET /error ") == 0) {
        status = 503;
        body = "unavailable";
      } else if (first_line.find("GET /large ") == 0) {
        body.assign(128, 'x');
      } else if (first_line.find("GET /redirect ") == 0) {
        status = 302;
        body = "redirect-not-followed";
      } else {
        server_ok = false;
      }
      if (!SendHttpResponse(client, status, body)) server_ok = false;
      ::close(client);
    }
  });

  HttpRequestOptions options;
  options.timeout = std::chrono::seconds(3);
  options.connect_timeout = std::chrono::seconds(1);
  options.no_proxy = true;
  options.ipv4_only = true;
  const std::string base = "http://127.0.0.1:" + std::to_string(port);

  const auto get = HttpGet(base + "/health", options);
  REQUIRE(get.ok);
  REQUIRE(get.status_code == 200);
  REQUIRE(get.body == "{\"health\":\"ok\"}");

  const auto post = HttpPostJson(base + "/embedding", "{\"prompt\":\"test\"}", options);
  REQUIRE(post.ok);
  REQUIRE(post.status_code == 200);
  REQUIRE(post.body == "{\"embedding\":[1,0]}");

  auto strict = options;
  strict.fail_on_http_error = true;
  const auto error = HttpGet(base + "/error", strict);
  REQUIRE(!error.ok);
  REQUIRE(error.status_code == 503);

  auto bounded = options;
  bounded.max_response_bytes = 16;
  const auto large = HttpGet(base + "/large", bounded);
  REQUIRE(!large.ok);
  REQUIRE(large.error == "http_response_limit_exceeded");

  const auto redirect = HttpGet(base + "/redirect", options);
  REQUIRE(redirect.ok);
  REQUIRE(redirect.status_code == 302);
  REQUIRE(redirect.body == "redirect-not-followed");

  const auto file_url = HttpGet("file:///etc/passwd", options);
  REQUIRE(!file_url.ok);

  server.join();
  ::close(listener);
  REQUIRE(server_ok.load());
  return 0;
}
#else
int main() { return 0; }
#endif
