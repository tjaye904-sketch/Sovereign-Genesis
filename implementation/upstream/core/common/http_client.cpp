#include "http_client.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <mutex>
#include <string_view>

namespace sovereign::common {
namespace {

struct ResponseBuffer {
  std::string body;
  std::size_t limit{0};
  bool exceeded{false};
};

std::size_t WriteResponse(char* data, std::size_t size, std::size_t count,
                          void* context) {
  auto* response = static_cast<ResponseBuffer*>(context);
  if (response == nullptr || (size != 0 && count > static_cast<std::size_t>(-1) / size))
    return 0;
  const auto bytes = size * count;
  if (bytes > response->limit - std::min(response->limit, response->body.size())) {
    response->exceeded = true;
    return 0;
  }
  response->body.append(data, bytes);
  return bytes;
}

bool EnsureCurlInitialized() {
  static std::once_flag once;
  static bool initialized = false;
  std::call_once(once, [] {
    initialized = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
  });
  return initialized;
}

HttpResponse Request(const std::string& url, const std::string* post_body,
                     const HttpRequestOptions& options) {
  HttpResponse response;
  if (url.empty() || url.find('\0') != std::string::npos) {
    response.error = "invalid_http_url";
    return response;
  }
  if (post_body != nullptr && post_body->size() >
      static_cast<std::size_t>(std::numeric_limits<curl_off_t>::max())) {
    response.error = "http_request_body_too_large";
    return response;
  }
  if (!EnsureCurlInitialized()) {
    response.error = "curl_global_initialization_failed";
    return response;
  }
  CURL* curl = curl_easy_init();
  if (curl == nullptr) {
    response.error = "curl_handle_initialization_failed";
    return response;
  }

  ResponseBuffer buffer;
  buffer.limit = options.max_response_bytes;
  curl_slist* headers = nullptr;
  if (post_body != nullptr) {
    headers = curl_slist_append(headers, "Content-Type: application/json");
    if (headers == nullptr) {
      response.error = "curl_header_allocation_failed";
      curl_easy_cleanup(curl);
      return response;
    }
  }

  CURLcode code = CURLE_OK;
  auto setopt = [&](CURLoption option, auto value) {
    if (code == CURLE_OK) code = curl_easy_setopt(curl, option, value);
  };
  setopt(CURLOPT_URL, url.c_str());
  setopt(CURLOPT_NOSIGNAL, 1L);
  const auto timeout_ms = std::clamp<std::int64_t>(options.timeout.count(),
      1, static_cast<std::int64_t>(std::numeric_limits<long>::max()));
  const auto connect_timeout_ms = std::clamp<std::int64_t>(options.connect_timeout.count(),
      1, static_cast<std::int64_t>(std::numeric_limits<long>::max()));
  setopt(CURLOPT_TIMEOUT_MS, static_cast<long>(timeout_ms));
  setopt(CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(connect_timeout_ms));
  setopt(CURLOPT_FOLLOWLOCATION, 0L);
  setopt(CURLOPT_FAILONERROR, options.fail_on_http_error ? 1L : 0L);
  setopt(CURLOPT_WRITEFUNCTION, &WriteResponse);
  setopt(CURLOPT_WRITEDATA, &buffer);
  setopt(CURLOPT_USERAGENT, "Sovereign-OS/2.0");
#if LIBCURL_VERSION_NUM >= 0x075500
  setopt(CURLOPT_PROTOCOLS_STR, "http,https");
#else
  setopt(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
  if (options.ipv4_only) setopt(CURLOPT_IPRESOLVE, static_cast<long>(CURL_IPRESOLVE_V4));
  if (options.no_proxy) setopt(CURLOPT_NOPROXY, "*");
  if (headers != nullptr) setopt(CURLOPT_HTTPHEADER, headers);
  if (post_body != nullptr) {
    setopt(CURLOPT_POST, 1L);
    setopt(CURLOPT_POSTFIELDS, post_body->data());
    setopt(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(post_body->size()));
  } else {
    setopt(CURLOPT_HTTPGET, 1L);
  }

  if (code == CURLE_OK) code = curl_easy_perform(curl);
  (void)curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status_code);
  if (buffer.exceeded) response.error = "http_response_limit_exceeded";
  else if (code != CURLE_OK) response.error = curl_easy_strerror(code);
  else if (options.fail_on_http_error && response.status_code >= 400)
    response.error = "http_status_" + std::to_string(response.status_code);
  else response.ok = true;
  response.body = std::move(buffer.body);

  if (headers != nullptr) curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return response;
}

} // namespace

HttpResponse HttpGet(const std::string& url, const HttpRequestOptions& options) {
  return Request(url, nullptr, options);
}

HttpResponse HttpPostJson(const std::string& url, const std::string& body,
                          const HttpRequestOptions& options) {
  return Request(url, &body, options);
}

} // namespace sovereign::common
