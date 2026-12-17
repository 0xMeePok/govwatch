#include "http.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string_view>

namespace gw {
namespace {

constexpr size_t kMaxBody = 8 * 1024 * 1024;  // refuse absurd responses (memory DoS)

size_t on_body(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* resp = static_cast<HttpResponse*>(userdata);
  const size_t n = size * nmemb;
  if (resp->body.size() + n > kMaxBody) return 0;  // makes curl fail the transfer
  resp->body.append(ptr, n);
  return n;
}

size_t on_header(char* buf, size_t size, size_t nitems, void* userdata) {
  auto* resp = static_cast<HttpResponse*>(userdata);
  const size_t n = size * nitems;
  std::string_view line(buf, n);
  if (line.rfind("HTTP/", 0) == 0) {  // new status line (e.g. after 100-continue)
    resp->headers.clear();
    return n;
  }
  const size_t colon = line.find(':');
  if (colon == std::string_view::npos) return n;
  std::string name(line.substr(0, colon));
  std::transform(name.begin(), name.end(), name.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::string_view value = line.substr(colon + 1);
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
  while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' '))
    value.remove_suffix(1);
  resp->headers[name] = std::string(value);
  return n;
}

int on_progress(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  const auto* flag = static_cast<const std::atomic<bool>*>(clientp);
  return (flag && flag->load(std::memory_order_relaxed)) ? 1 : 0;
}

}  // namespace

HttpClient::HttpClient(std::string user_agent, const std::atomic<bool>* abort_flag)
    : h_(curl_easy_init()), user_agent_(std::move(user_agent)), abort_flag_(abort_flag) {
  if (!h_) throw std::runtime_error("curl_easy_init failed");
  curl_easy_setopt(h_, CURLOPT_USERAGENT, user_agent_.c_str());
  curl_easy_setopt(h_, CURLOPT_NOSIGNAL, 1L);
  // Security: HTTPS only, verify certs, never follow redirects.
  curl_easy_setopt(h_, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(h_, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(h_, CURLOPT_FOLLOWLOCATION, 0L);
  curl_easy_setopt(h_, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(h_, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(h_, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
  // Latency: HTTP/2 when offered, no Nagle, keep the connection warm.
  curl_easy_setopt(h_, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_2TLS));
  curl_easy_setopt(h_, CURLOPT_TCP_NODELAY, 1L);
  curl_easy_setopt(h_, CURLOPT_TCP_KEEPALIVE, 1L);
  curl_easy_setopt(h_, CURLOPT_TCP_KEEPIDLE, 30L);
  curl_easy_setopt(h_, CURLOPT_TCP_KEEPINTVL, 15L);
  curl_easy_setopt(h_, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(h_, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
  curl_easy_setopt(h_, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
  curl_easy_setopt(h_, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(kMaxBody));
  curl_easy_setopt(h_, CURLOPT_WRITEFUNCTION, on_body);
  curl_easy_setopt(h_, CURLOPT_HEADERFUNCTION, on_header);
  if (abort_flag_) {
    curl_easy_setopt(h_, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(h_, CURLOPT_XFERINFODATA,
                     const_cast<void*>(static_cast<const void*>(abort_flag_)));
    curl_easy_setopt(h_, CURLOPT_NOPROGRESS, 0L);
  }
}

HttpClient::~HttpClient() { curl_easy_cleanup(h_); }

HttpResponse HttpClient::perform(const std::string& url, long timeout_ms,
                                 const std::vector<std::string>& headers) {
  HttpResponse resp;
  curl_slist* list = nullptr;
  for (const auto& h : headers) list = curl_slist_append(list, h.c_str());
  list = curl_slist_append(list, "Expect:");  // never wait for 100-continue

  curl_easy_setopt(h_, CURLOPT_URL, url.c_str());
  curl_easy_setopt(h_, CURLOPT_HTTPHEADER, list);
  curl_easy_setopt(h_, CURLOPT_TIMEOUT_MS, timeout_ms);
  curl_easy_setopt(h_, CURLOPT_WRITEDATA, &resp);
  curl_easy_setopt(h_, CURLOPT_HEADERDATA, &resp);

  const CURLcode rc = curl_easy_perform(h_);
  curl_easy_setopt(h_, CURLOPT_HTTPHEADER, nullptr);
  curl_slist_free_all(list);

  if (rc != CURLE_OK) {
    resp.error = curl_easy_strerror(rc);
  } else {
    curl_easy_getinfo(h_, CURLINFO_RESPONSE_CODE, &resp.status);
  }
  double total = 0;
  curl_easy_getinfo(h_, CURLINFO_TOTAL_TIME, &total);
  resp.total_ms = total * 1000.0;
  return resp;
}

HttpResponse HttpClient::get(const std::string& url, long timeout_ms,
                             const std::vector<std::string>& headers) {
  curl_easy_setopt(h_, CURLOPT_HTTPGET, 1L);
  return perform(url, timeout_ms, headers);
}

HttpResponse HttpClient::post(const std::string& url, const std::string& body,
                              const std::vector<std::string>& headers, long timeout_ms) {
  curl_easy_setopt(h_, CURLOPT_POST, 1L);
  curl_easy_setopt(h_, CURLOPT_POSTFIELDS, body.data());
  curl_easy_setopt(h_, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
  return perform(url, timeout_ms, headers);
}

}  // namespace gw
