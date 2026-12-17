#pragma once

#include "http.hpp"
#include "sources/source.hpp"

namespace gw {

// Snapshot space (off-chain voting), polled via the hub GraphQL API.
// Proposals arrive with title + body in one response, so there is no
// second fetch before classification.
class SnapshotSource : public Source {
 public:
  using Source::Source;
  ~SnapshotSource() override { join(); }
  void start() override;

 private:
  void run();
  bool poll(HttpClient& http);
};

}  // namespace gw
