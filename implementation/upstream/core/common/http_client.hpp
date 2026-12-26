#pragma once

#include <chrono>
#include <cstddef>
#include <string>

namespace sovereign::common {

struct HttpRequestOptions {
  std::chrono::milliseconds timeout{30000};
  std::chrono::milliseconds connect_timeout{5000};
  std::size_t max_response_bytes{8 * 1024 * 1024};
  bool fail_on_http_error{false};
  bool ipv4_only{false};
  bool no_proxy{false};
};

struct HttpResponse {
  bool ok{false};
  long status_code{0};
  std::string body;
  std::string error;
};

HttpResponse HttpGet(const std::string& url,
                     const HttpRequestOptions& options = {});
HttpResponse HttpPostJson(const std::string& url, const std::string& body,
                          const HttpRequestOptions& options = {});

} // namespace sovereign::common
