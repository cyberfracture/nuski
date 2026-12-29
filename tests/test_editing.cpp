// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/editing/checkpoint.h>
#include <nuski/editing/pages.h>
#include <nuski/editing/text.h>
#include <random>
#include <stdexcept>
using namespace nuski::editing;
namespace {
void require(bool condition) {
  if (!condition)
    throw std::runtime_error("editing regression");
}
void checkpoints() {
  const auto path = std::filesystem::temp_directory_path() /
                    ("nuski-test-" + nuski::core::uuidV4());
  Checkpoint draft(path, 1024);
  draft.write("1", "first");
  draft.write("2", "second");
  require(draft.read()->text == "second");
  std::ofstream(path, std::ios::binary) << "interrupted";
  auto previous = draft.read();
  require(previous && previous->recovered && previous->text == "first");
  draft.write("3", "third");
  require(draft.read()->text == "third");
  draft.clear();
  require(!draft.exists());
}
void pages() {
  std::string source(TextPage::block - 1, 'a');
  source += "🌾\r\nanother\n";
  auto read = [&](std::uint64_t offset, std::uint64_t length) {
    return source.substr(offset, length);
  };
  auto first = TextPage::load(source.size(), 0, read);
  auto second = TextPage::load(source.size(), first.end, read);
  require(first.text.ends_with("\r\n") && first.end == second.start &&
          first.text + second.text == source);
  PieceBuffer big(std::uint64_t{9} << 30);
  big.replace(big.size() - 10, big.size(), "done");
  require(big.spans().size() == 2 && big.spans()[1].text == "done");
  PieceBuffer pieces(source.size());
  std::mt19937 gen(2026);
  std::string reference = source;
  for (int i = 0; i < 2000; ++i) {
    auto a = gen() % (reference.size() + 1), b = gen() % (reference.size() + 1);
    if (b < a)
      std::swap(a, b);
    std::string replacement = gen() % 2 ? "x\ny" : "";
    reference.replace(a, b - a, replacement);
    pieces.replace(a, b, replacement);
    std::string materialized;
    for (auto &part : pieces.spans())
      materialized +=
          part.original() ? source.substr(part.offset, part.length) : part.text;
    require(reference == materialized);
  }
}
void incremental() {
  Lines actual;
  std::string model;
  std::mt19937 rng(47);
  for (unsigned n = 0; n < 3000; ++n) {
    auto a = rng() % (model.size() + 1), b = rng() % (model.size() + 1);
    if (a > b)
      std::swap(a, b);
    std::string replacement = rng() % 2 ? "a\nbc\n" : "x";
    model.replace(a, b - a, replacement);
    actual.replace(a, b, replacement);
    Lines expected;
    expected.reset(model);
    require(expected.count() == actual.count());
    for (size_t i = 0; i <= model.size(); ++i)
      require(expected.lineAt(i) == actual.lineAt(i));
  }
}
} // namespace
int main() {
  incremental();
  checkpoints();
  pages();
  auto p = plan("one two three", {{{8, 13}, "c"}, {{3, 0}, "a"}});
  require(p.text == "a two c" && p.carets.back().cursor == 7);
  require(transformLines("b\na\nb\n", LineAction::Unique) == "b\na\n");
  require(transformLines("a\nb", LineAction::Reverse) == "b\na");
  require(plan("a", {{{1, 1}, "b"}, {{1, 1}, "b"}}).text == "b");
  try {
    plan("\xc3\xa9", {{{1, 2}, ""}});
    return 1;
  } catch (const std::out_of_range &) {
  }
}
