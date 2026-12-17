// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#pragma once

#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <utility>

#include "DatasetExtractor.h"

namespace org::apache::nifi::minifi::extensions::atlas::extractors {

// Local filesystem: matched on transit URI (^file:/.*). Whether the identifier is
// the file or its containing directory is controlled by the reporting task's
// "Filesystem Path Level" property (dispatcher passes it via ExtractorContext).
// This extractor emits the file path; the reporting task collapses it to a
// directory at serialize time if configured to.
class FilePathExtractor : public DatasetExtractor {
 public:
  std::optional<std::reference_wrapper<const std::regex>> transitUriPattern() const override {
    static const std::regex pattern{"^file:/.*"};
    return std::cref(pattern);
  }

  DatasetReferences extract(const provenance::ProvenanceEventRecord& event) const override {
    DatasetReferences refs;
    const auto parsed = parseFileUri(event.getTransitUri());
    if (!parsed) return refs;

    Dataset ds{.system = "file", .identifier = parsed->path, .host = parsed->host, .attributes = {}};
    ds.attributes["name"] = parsed->path;
    ds.attributes["path"] = parsed->path;
    if (event.getEventType() == provenance::ProvenanceEventRecord::SEND) {
      refs.outputs.push_back(std::move(ds));
    } else {
      refs.inputs.push_back(std::move(ds));
    }
    return refs;
  }

  struct FileUri {
    std::string host;
    std::string path;
  };

  // Splits a file URI (RFC 8089) into its host and its percent-decoded path, the same way
  // NiFi's FilePath analyzer does through java.net.URI. Both "file:///abs/path" and the
  // authority-less "file:/abs/path" are accepted; a missing or empty authority means the
  // local host. The path keeps its own leading slashes, so "file:////x" is the POSIX path "//x"
  // and "file://server/share/x" is "/share/x" on host "server".
  static std::optional<FileUri> parseFileUri(std::string_view uri) {
    constexpr std::string_view scheme = "file:";
    if (!uri.starts_with(scheme)) return std::nullopt;
    uri.remove_prefix(scheme.size());
    // pathToUri percent-encodes '?' and '#', so a literal one starts a query or fragment.
    uri = uri.substr(0, uri.find_first_of("?#"));

    std::string_view host;
    if (uri.starts_with("//")) {
      uri.remove_prefix(2);
      const auto path_start = uri.find('/');
      host = uri.substr(0, path_start);
      uri = path_start == std::string_view::npos ? std::string_view{} : uri.substr(path_start);
    }
    if (uri.empty()) return std::nullopt;

    return FileUri{
        .host = host.empty() ? std::string{"localhost"} : percentDecode(host),
        .path = percentDecode(uri)};
  }

 private:
  // Decodes %XX escapes once. A '%' that does not start a valid escape is kept literally.
  static std::string percentDecode(std::string_view encoded) {
    const auto hex_value = [](const char ch) -> int {
      if (ch >= '0' && ch <= '9') return ch - '0';
      if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
      if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
      return -1;
    };
    std::string decoded;
    decoded.reserve(encoded.size());
    for (std::size_t i = 0; i < encoded.size(); ++i) {
      if (encoded[i] == '%' && i + 2 < encoded.size()) {
        const int high = hex_value(encoded[i + 1]);
        const int low = hex_value(encoded[i + 2]);
        if (high >= 0 && low >= 0) {
          decoded += static_cast<char>(high * 16 + low);
          i += 2;
          continue;
        }
      }
      decoded += encoded[i];
    }
    return decoded;
  }
};

}  // namespace org::apache::nifi::minifi::extensions::atlas::extractors
