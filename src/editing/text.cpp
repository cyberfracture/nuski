// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <algorithm>
#include <nuski/editing/text.h>
#include <stdexcept>
#include <unordered_set>
namespace nuski::editing {
using namespace std;
size_t Selection::start() const noexcept { return min(anchor, cursor); }
size_t Selection::end() const noexcept { return max(anchor, cursor); }
namespace {
bool boundary(string_view text, size_t at) {
  return at == text.size() ||
         (at < text.size() &&
          (static_cast<unsigned char>(text[at]) & 192) != 128);
}
void append(Splice &result, const Change &change, string_view source) {
  const auto a = change.range.start(), b = change.range.end();
  if (!boundary(source, a) || !boundary(source, b))
    throw out_of_range("Invalid source byte boundary");
  if (a < result.end)
    return;
  result.text += source.substr(result.end, a - result.end);
  result.text += change.text;
  result.end = b;
  const auto p = result.start + result.text.size();
  result.carets.push_back({p, p});
}
vector<string_view> split(string_view s) {
  vector<string_view> rows;
  while (!s.empty()) {
    auto n = s.find('\n');
    rows.push_back(s.substr(0, n));
    if (n == s.npos)
      break;
    s.remove_prefix(n + 1);
  }
  return rows;
}
void reorder(vector<string_view> &rows, LineAction action) {
  unordered_set<string_view> seen;
  switch (action) {
  case LineAction::Sort:
    sort(rows.begin(), rows.end());
    break;
  case LineAction::Descending:
    sort(rows.rbegin(), rows.rend());
    break;
  case LineAction::Reverse:
    reverse(rows.begin(), rows.end());
    break;
  case LineAction::Unique:
    erase_if(rows, [&](auto row) { return !seen.insert(row).second; });
    break;
  case LineAction::RemoveEmpty:
    erase_if(rows,
             [](auto row) { return row.find_first_not_of(" \t") == row.npos; });
    break;
  default:
    break;
  }
}
string adjust(string_view row, LineAction action, string_view prefix,
              bool remove) {
  switch (action) {
  case LineAction::TrimEnd:
    return string(row.substr(0, row.find_last_not_of(" \t") + 1));
  case LineAction::ToggleComment:
    if (row.empty())
      return {};
    if (!remove)
      return string(prefix) + string(row);
    return string(row.substr(prefix.size()));
  case LineAction::Indent:
    return string(prefix) + string(row);
  case LineAction::Outdent:
    if (row.starts_with('\t'))
      return string(row.substr(1));
    return string(row.substr(
        min({row.size(), row.find_first_not_of(' '), prefix.size()})));
  default:
    return string(row);
  }
}
} // namespace
Splice plan(string_view source, vector<Change> changes) {
  if (changes.empty())
    return {};
  stable_sort(changes.begin(), changes.end(), [](const auto &l, const auto &r) {
    return l.range.start() < r.range.start();
  });
  Splice result;
  result.start = result.end = changes.front().range.start();
  Selection prior{string::npos, string::npos};
  for (const auto &c : changes) {
    if (c.range.empty() && c.range == prior && !result.carets.empty())
      continue;
    append(result, c, source);
    prior = c.range;
  }
  return result;
}
string transformLines(string_view text, LineAction action, string_view prefix) {
  auto rows = split(text);
  reorder(rows, action);
  bool remove = all_of(rows.begin(), rows.end(), [prefix](auto row) {
    return row.empty() || row.starts_with(prefix);
  });
  string out;
  for (size_t i = 0; i < rows.size(); ++i) {
    if (i)
      out += action == LineAction::Join ? ' ' : '\n';
    out += adjust(rows[i], action, prefix, remove);
  }
  if (!rows.empty() && text.ends_with('\n'))
    out += '\n';
  return out;
}
void Lines::reset(string_view source) {
  offsets_.assign(1, 0);
  size_ = source.size();
  for (size_t i = 0; i < source.size(); ++i)
    if (source[i] == '\n')
      offsets_.push_back(i + 1);
}
void Lines::replace(size_t first, size_t last, string_view inserted) {
  if (first > last || last > size_)
    throw out_of_range("Invalid line splice");
  vector<size_t> starts;
  for (size_t i = 0; i < inserted.size(); ++i)
    if (inserted[i] == '\n')
      starts.push_back(first + i + 1);
  auto a = upper_bound(offsets_.begin(), offsets_.end(), first);
  auto b = upper_bound(a, offsets_.end(), last);
  if (last - first != inserted.size())
    for (auto it = b; it != offsets_.end(); ++it)
      *it = *it - (last - first) + inserted.size();
  auto pos = offsets_.erase(a, b);
  offsets_.insert(pos, starts.begin(), starts.end());
  size_ = size_ - (last - first) + inserted.size();
}
size_t Lines::lineAt(size_t position) const noexcept {
  return static_cast<size_t>(
             upper_bound(offsets_.begin(), offsets_.end(), position) -
             offsets_.begin()) -
         1;
}
size_t Lines::start(size_t line) const noexcept {
  return line < offsets_.size() ? offsets_[line] : size_;
}
} // namespace nuski::editing
