// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>

#include "c2/C2DisconnectedSinceFile.h"
#include "catch2/generators/catch_generators.hpp"
#include "Defaults.h"
#include "unit/Catch.h"
#include "unit/TestBase.h"
#include "utils/Environment.h"
#include "utils/StringUtils.h"
#include "utils/TimeUtil.h"
#include "utils/file/FileUtils.h"

using namespace std::literals::chrono_literals;

namespace org::apache::nifi::minifi::test {

class C2DisconnectedSinceFileTestFixture {
 public:
  C2DisconnectedSinceFileTestFixture() {
    LogTestController::getInstance().setDebug<c2::C2DisconnectedSinceFile>();
    minifi::utils::Environment::setEnvironmentVariable(std::string{MINIFI_HOME_ENV_KEY}.c_str(), minifi_home_.string().c_str());
  }

  C2DisconnectedSinceFileTestFixture(C2DisconnectedSinceFileTestFixture&&) = delete;
  C2DisconnectedSinceFileTestFixture(const C2DisconnectedSinceFileTestFixture&) = delete;
  C2DisconnectedSinceFileTestFixture& operator=(C2DisconnectedSinceFileTestFixture&&) = delete;
  C2DisconnectedSinceFileTestFixture& operator=(const C2DisconnectedSinceFileTestFixture&) = delete;

  ~C2DisconnectedSinceFileTestFixture() {
    minifi::utils::Environment::unsetEnvironmentVariable(std::string{MINIFI_HOME_ENV_KEY}.c_str());
    LogTestController::getInstance().reset();
  }

 protected:
  TestController test_controller_;
  std::filesystem::path minifi_home_ = test_controller_.createTempDirectory();
  std::filesystem::path file_path_ = minifi_home_ / c2::C2DisconnectedSinceFile::FileName;
};

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Reading a missing file returns nothing", "[c2disconnectedsincefile]") {
  const c2::C2DisconnectedSinceFile file;
  CHECK_FALSE(file.read());
  CHECK_FALSE(std::filesystem::exists(file_path_));
}

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Written time can be read back with second precision", "[c2disconnectedsincefile]") {
  const c2::C2DisconnectedSinceFile file;
  const auto disconnected_since = std::chrono::steady_clock::now() - 1h;
  file.write(disconnected_since);

  const auto content = minifi::utils::file::get_content(file_path_);
  CHECK(std::regex_match(content, std::regex{R"(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z)"}));
  const auto written_time = minifi::utils::timeutils::parseRfc3339(content);
  REQUIRE(written_time);
  CHECK(std::chrono::abs(*written_time - (std::chrono::system_clock::now() - 1h)) <= 2s);
  const auto read_back = file.read();
  REQUIRE(read_back);
  CHECK(std::chrono::abs(*read_back - disconnected_since) <= 2s);
  CHECK_FALSE(std::filesystem::exists(minifi_home_ / "c2_disconnected_since.tmp"));
}

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Writing replaces the previous time", "[c2disconnectedsincefile]") {
  const c2::C2DisconnectedSinceFile file;
  file.write(std::chrono::steady_clock::now() - 2h);
  const auto disconnected_since = std::chrono::steady_clock::now() - 1h;
  file.write(disconnected_since);

  const auto read_back = file.read();
  REQUIRE(read_back);
  CHECK(std::chrono::abs(*read_back - disconnected_since) <= 2s);
}

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Surrounding whitespace is ignored", "[c2disconnectedsincefile]") {
  std::ofstream{file_path_} << " " << minifi::utils::timeutils::getDateTimeStr(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now() - 1h)) << "\n";

  const auto read_back = c2::C2DisconnectedSinceFile{}.read();
  REQUIRE(read_back);
  CHECK(std::chrono::abs(*read_back - (std::chrono::steady_clock::now() - 1h)) <= 2s);
}

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Timestamps with a UTC offset are accepted", "[c2disconnectedsincefile]") {
  const auto one_hour_ago = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now() - 1h);
  std::ofstream{file_path_} << date::format("%FT%T+01:00", one_hour_ago + 1h);

  const auto read_back = c2::C2DisconnectedSinceFile{}.read();
  REQUIRE(read_back);
  CHECK(std::chrono::abs(*read_back - (std::chrono::steady_clock::now() - 1h)) <= 2s);
}

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Removing deletes the file", "[c2disconnectedsincefile]") {
  const c2::C2DisconnectedSinceFile file;
  file.write(std::chrono::steady_clock::now());
  REQUIRE(std::filesystem::exists(file_path_));

  file.remove();
  CHECK_FALSE(std::filesystem::exists(file_path_));
  CHECK_FALSE(file.read());

  file.remove();
  CHECK_FALSE(LogTestController::getInstance().contains("Failed to remove", 0ms));
}

TEST_CASE_METHOD(C2DisconnectedSinceFileTestFixture, "Invalid or out of range content is ignored", "[c2disconnectedsincefile]") {
  const std::string content = GENERATE("", "yesterday", "1797500465", "2026-13-01T00:00:00Z", "2026-12-17T09:41:05", "20261217T094105Z", "9999-12-31T23:59:59Z",
      "99999-12-31T23:59:59Z");
  std::ofstream{file_path_} << content;

  CHECK_FALSE(c2::C2DisconnectedSinceFile{}.read());
  CHECK(LogTestController::getInstance().contains(fmt::format("Invalid timestamp '{}'", content), 0ms));
}

}  // namespace org::apache::nifi::minifi::test
