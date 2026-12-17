#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>

typedef void CURL;

namespace gw {

struct HttpResponse {
  long status = 0;
  std::string body;
  std::string error;                          // transport error (empty if we got a response)
  std::map<std::string, std::string> headers; // lower-cased names
  double total_ms = 0;

  bool ok() const { return error.empty() && status >= 200 && status < 300; }
  std::string header(const std::string& lower_name) const {
    auto it = headers.find(lower_name);
    return it == headers.end() ? std::string() : it->second;
  }
};

// One persistent libcurl easy handle. Reusing it keeps the TCP+TLS
// connection (and HTTP/2 session) warm, which is the single biggest latency
// win over opening a fresh connection per request.
//
// Not thread-safe: give each thread its own HttpClient.
class HttpClient {
 public:
  // `abort_flag` (optional) cancels in-flight transfers when it becomes true.
  explicit HttpClient(std::string user_agent, const std::atomic<bool>* abort_flag = nullptr);
  ~HttpClient();
  HttpClient(const HttpClient&) = delete;
  HttpClient& operator=(const HttpClient&) = delete;

  HttpResponse get(const std::string& url, long timeout_ms,
                   const std::vector<std::string>& headers = {});
  HttpResponse post(const std::string& url, const std::string& body,
                    const std::vector<std::string>& headers, long timeout_ms);

 private:
  HttpResponse perform(const std::string& url, long timeout_ms,
                       const std::vector<std::string>& headers);

  CURL* h_;
  std::string user_agent_;
  const std::atomic<bool>* abort_flag_;
};

}  // namespace gw
