#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "config.hpp"

namespace gw {

struct Classification {
  double score = 0;
  bool title_hit = false;      // a positive term appeared (un-negated) in the title
  bool title_negated = false;  // e.g. "Pause the ARB buyback" — possibly bearish
  std::vector<std::string> hits;  // human-readable, e.g. "title:buyback", "body:!burn"
};

// Keyword scorer. Deliberately regex-free: input is attacker-controlled forum
// text, so matching is linear-time substring search on a normalized copy
// (no catastrophic backtracking). Runs in microseconds.
class Classifier {
 public:
  explicit Classifier(const ClassifierConfig& cfg);
  Classification classify(std::string_view title, std::string_view body) const;

  // Lower-case ASCII, every non-alphanumeric run -> one space, padded with a
  // space on both ends so " term " boundary checks work at the edges.
  static std::string normalize(std::string_view text);

 private:
  struct Term {
    std::string text;  // normalized, no trailing '*'
    bool prefix = false;
    double weight = 0;
  };
  static Term make_term(const std::string& raw, double weight);
  void score_part(const std::string& norm, double part_weight, bool is_title, Classification& out) const;
  bool negated_before(const std::string& norm, size_t pos) const;
  std::string mask_ignored(std::string norm) const;

  ClassifierConfig cfg_;
  std::vector<Term> terms_;
  std::vector<Term> ignore_;
  std::vector<Term> negators_;
};

}  // namespace gw
