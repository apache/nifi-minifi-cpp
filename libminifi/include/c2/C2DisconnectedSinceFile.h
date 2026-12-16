// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

#include "minifi-cpp/core/logging/Logger.h"

namespace org::apache::nifi::minifi::c2 {

class C2DisconnectedSinceFile {
 public:
  static constexpr std::string_view FileName = "c2_disconnected_since.txt";

  C2DisconnectedSinceFile();

  [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> read() const;
  void write(std::chrono::steady_clock::time_point disconnected_since) const;
  void remove() const;

 private:
  std::filesystem::path path_;
  std::shared_ptr<core::logging::Logger> logger_;
};

}  // namespace org::apache::nifi::minifi::c2
