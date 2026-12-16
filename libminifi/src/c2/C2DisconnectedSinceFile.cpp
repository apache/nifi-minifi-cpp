// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include "c2/C2DisconnectedSinceFile.h"

#include <fstream>
#include <string>

#include "core/logging/LoggerFactory.h"
#include "utils/Locations.h"
#include "utils/StringUtils.h"
#include "utils/file/FileUtils.h"

namespace org::apache::nifi::minifi::c2 {

C2DisconnectedSinceFile::C2DisconnectedSinceFile()
    : path_(utils::getMinifiDir() / FileName),
      logger_(core::logging::LoggerFactory<C2DisconnectedSinceFile>::getLogger()) {}

std::optional<std::chrono::system_clock::time_point> C2DisconnectedSinceFile::read() const {
  std::error_code ec;
  if (!std::filesystem::exists(path_, ec)) {
    if (ec) {
      logger_->log_error("Failed to check whether {} exists: {}", path_, ec.message());
    }
    return std::nullopt;
  }
  const auto content = utils::file::get_content(path_);
  const auto unix_timestamp = utils::string::parseNumber<int64_t>(utils::string::trim(std::string_view{content}));
  const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()).time_since_epoch().count();
  if (!unix_timestamp || *unix_timestamp < 0 || *unix_timestamp > now) {
    logger_->log_warn("Invalid unix timestamp '{}' in {}, ignoring it", content, path_);
    return std::nullopt;
  }
  return std::chrono::system_clock::time_point{std::chrono::seconds{*unix_timestamp}};
}

void C2DisconnectedSinceFile::write(std::chrono::system_clock::time_point disconnected_since) const {
  const auto unix_timestamp = std::chrono::floor<std::chrono::seconds>(disconnected_since.time_since_epoch()).count();
  auto tmp_path = path_;
  tmp_path += ".tmp";
  {
    std::ofstream file{tmp_path, std::ios::trunc};
    file << unix_timestamp;
    file.close();
    if (!file) {
      logger_->log_error("Failed to write C2 disconnection time to {}", tmp_path);
      return;
    }
  }
  std::error_code ec;
  std::filesystem::rename(tmp_path, path_, ec);
  if (ec) {
    logger_->log_error("Failed to move {} to {}: {}", tmp_path, path_, ec.message());
  }
}

void C2DisconnectedSinceFile::remove() const {
  std::error_code ec;
  std::filesystem::remove(path_, ec);
  if (ec) {
    logger_->log_error("Failed to remove {}: {}", path_, ec.message());
  }
}

}  // namespace org::apache::nifi::minifi::c2
