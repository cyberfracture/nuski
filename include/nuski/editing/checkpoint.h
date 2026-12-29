// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fstream>
#include <nuski/core/fs.h>
#include <optional>
#include <stdexcept>
namespace nuski::editing {
// A private checkpoint with a checksummed previous generation. Metadata must
// fit on a single line. Failure to publish never clears the last valid copy.
class Checkpoint {
public:
  struct Record {
    std::string metadata, text;
    bool recovered{};
  };
  Checkpoint(std::filesystem::path path, std::size_t limit,
             std::string legacy = {})
      : legacy_(std::move(legacy)), path_(std::move(path)), backup_(path_),
        limit_(limit) {
    backup_ += ".bak";
  }
  bool exists() const {
    return std::filesystem::exists(path_) || std::filesystem::exists(backup_);
  }
  void clear() const {
    std::filesystem::remove(backup_);
    std::filesystem::remove(path_);
  }
  std::optional<Record> read() const {
    if (auto r = load(path_))
      return r;
    if (auto r = load(backup_)) {
      r->recovered = true;
      return r;
    }
    if (exists())
      throw std::runtime_error(
          "No intact recovery checkpoint. Both files have been preserved.");
    return {};
  }
  void write(std::string_view metadata, std::string_view text) const {
    if (metadata.size() > 512 || metadata.find('\n') != metadata.npos ||
        text.size() > limit_)
      throw std::length_error("Checkpoint exceeds its storage limit");
    auto data = encode(metadata, text);
    auto old = read();
    if (!old)
      store(backup_, data);
    else if (!old->recovered) {
      if (old->metadata == metadata && old->text == text)
        return;
      store(backup_, encode(old->metadata, old->text));
    }
    store(path_, data);
  }

private:
  static void store(const std::filesystem::path &p, std::string_view data) {
    std::string problem;
    if (!core::AtomicFile::write(p, data, &problem, true))
      throw std::runtime_error("Checkpoint failed. " + problem);
  }
  static std::string encode(std::string_view metadata, std::string_view text) {
    auto payload = std::string(metadata) + "\n";
    payload.append(text);
    auto hash = core::sha256(payload);
    payload.insert(metadata.size(), " " + hash);
    return payload;
  }
  std::optional<Record> load(const std::filesystem::path &p) const {
    if (!std::filesystem::is_regular_file(p))
      return {};
    auto size = std::filesystem::file_size(p);
    if (size > limit_ + 578)
      return {};
    std::ifstream in(p, std::ios::binary);
    std::string s(static_cast<std::size_t>(size), '\0');
    if (!in.read(s.data(), static_cast<std::streamsize>(s.size())))
      return {};
    return decode(std::move(s));
  }
  std::optional<Record> decode(std::string s) const {
    auto n = s.find('\n');
    if (n < 65 && !legacy_.empty() && s.starts_with(legacy_))
      return Record{s.substr(0, n), s.substr(n + 1), false};
    if (n == s.npos || n < 65 || n > 577 || s[n - 65] != ' ')
      return {};
    auto hash = s.substr(n - 64, 64);
    s.erase(n - 65, 65);
    if (core::sha256(s) != hash)
      return {};
    return Record{s.substr(0, n - 65), s.substr(n - 64), false};
  }
  std::string legacy_;
  std::filesystem::path path_, backup_;
  std::size_t limit_{};
};
} // namespace nuski::editing
