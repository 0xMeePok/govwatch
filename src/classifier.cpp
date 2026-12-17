#include "classifier.hpp"

#include <algorithm>
#include <cctype>

namespace gw {

std::string Classifier::normalize(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  out.push_back(' ');
  for (char ch : text) {
    const auto c = static_cast<unsigned char>(ch);
    if (c < 0x80 && std::isalnum(c)) {
      out.push_back(static_cast<char>(std::tolower(c)));
    } else if (out.back() != ' ') {
      out.push_back(' ');
    }
  }
  if (out.back() != ' ') out.push_back(' ');
  return out;
}

Classifier::Term Classifier::make_term(const std::string& raw, double weight) {
  Term t;
  std::string s = raw;
  if (!s.empty() && s.back() == '*') {
    t.prefix = true;
    s.pop_back();
  }
  std::string n = normalize(s);  // " buy back "
  t.text = n.size() >= 2 ? n.substr(1, n.size() - 2) : std::string();
  t.weight = weight;
  return t;
}

Classifier::Classifier(const ClassifierConfig& cfg) : cfg_(cfg) {
  for (const auto& [phrase, w] : cfg.terms) {
    auto t = make_term(phrase, w);
    if (!t.text.empty()) terms_.push_back(std::move(t));
  }
  for (const auto& p : cfg.ignore_phrases) {
    auto t = make_term(p, 0);
    if (!t.text.empty()) ignore_.push_back(std::move(t));
  }
  for (const auto& p : cfg.negators) {
    auto t = make_term(p, 0);
    if (!t.text.empty()) negators_.push_back(std::move(t));
  }
}

namespace {

// Finds " term" (prefix) or " term " (whole word) from `from`. Returns the
// index of the leading space and sets `end` to the index of the space that
// terminates the matched word.
size_t find_term(const std::string& norm, const std::string& text, bool prefix, size_t from,
                 size_t& end) {
  const std::string needle = " " + text + (prefix ? "" : " ");
  const size_t pos = norm.find(needle, from);
  if (pos == std::string::npos) return pos;
  end = prefix ? norm.find(' ', pos + needle.size()) : pos + needle.size() - 1;
  if (end == std::string::npos) end = norm.size() - 1;
  return pos;
}

}  // namespace

std::string Classifier::mask_ignored(std::string norm) const {
  for (const auto& ig : ignore_) {
    size_t from = 0, end = 0;
    for (size_t pos; (pos = find_term(norm, ig.text, ig.prefix, from, end)) != std::string::npos;) {
      std::fill(norm.begin() + static_cast<std::ptrdiff_t>(pos) + 1,
                norm.begin() + static_cast<std::ptrdiff_t>(end), ' ');
      from = end;
    }
  }
  return norm;
}

bool Classifier::negated_before(const std::string& norm, size_t pos) const {
  // Walk back `negation_window` words from the space at `pos`.
  size_t i = pos;
  for (int words = 0; words < cfg_.negation_window && i > 0;) {
    while (i > 0 && norm[i] == ' ') --i;
    if (norm[i] == ' ') break;
    while (i > 0 && norm[i] != ' ') --i;
    ++words;
  }
  const std::string window = norm.substr(i, pos - i + 1);
  for (const auto& n : negators_) {
    size_t end = 0;
    if (find_term(window, n.text, n.prefix, 0, end) != std::string::npos) return true;
  }
  return false;
}

void Classifier::score_part(const std::string& norm, double part_weight, bool is_title,
                            Classification& out) const {
  const char* where = is_title ? "title:" : "body:";
  for (const auto& t : terms_) {
    int positive = 0, negated = 0;
    size_t from = 0, end = 0;
    for (size_t pos; (pos = find_term(norm, t.text, t.prefix, from, end)) != std::string::npos;) {
      if (negated_before(norm, pos)) ++negated;
      else ++positive;
      from = end;
    }
    positive = std::min(positive, cfg_.max_hits_per_term);
    if (positive > 0) {
      out.score += positive * t.weight * part_weight;
      out.hits.push_back(where + t.text + (positive > 1 ? " x" + std::to_string(positive) : ""));
      if (is_title) out.title_hit = true;
    }
    if (negated > 0) {
      out.hits.push_back(std::string(where) + "!" + t.text);
      if (is_title) out.title_negated = true;
    }
  }
}

Classification Classifier::classify(std::string_view title, std::string_view body) const {
  Classification out;
  score_part(mask_ignored(normalize(title)), cfg_.title_weight, true, out);
  if (!body.empty()) score_part(mask_ignored(normalize(body)), cfg_.body_weight, false, out);
  return out;
}

}  // namespace gw
