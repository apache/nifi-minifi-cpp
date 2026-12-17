// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include <filesystem>
#include <string>
#include "unit/Catch.h"
#include "utils/file/PathUtils.h"

namespace fs = org::apache::nifi::minifi::utils::file;

namespace {

// Each platform's path grammar is tested on that platform only: a std::filesystem::path carries
// the grammar of the platform it was compiled for, and Windows CI runs these tests too.
std::string uriOf(const std::filesystem::path& path) {
  const auto uri = fs::pathToUri(path);
  REQUIRE(uri.has_value());
  return *uri;
}

}  // namespace

TEST_CASE("file::globToRegex works", "[globToRegex]") {
  REQUIRE(fs::globToRegex("").empty());
  REQUIRE(fs::globToRegex("NoSpecialChars") == "NoSpecialChars");
  REQUIRE(fs::globToRegex("ReplaceDot.txt") == "ReplaceDot\\.txt");
  REQUIRE(fs::globToRegex("Replace.Multiple.Dots...txt") == "Replace\\.Multiple\\.Dots\\.\\.\\.txt");
  REQUIRE(fs::globToRegex("ReplaceAsterisk.*") == "ReplaceAsterisk\\..*");
  REQUIRE(fs::globToRegex("Replace*Multiple*Asterisks") == "Replace.*Multiple.*Asterisks");
  REQUIRE(fs::globToRegex("ReplaceQuestionMark?.txt") == "ReplaceQuestionMark.\\.txt");
}

TEST_CASE("file::pathToUri resolves a relative path against the current directory", "[pathToUri]") {
  // Compared against the explicitly-resolved path rather than a literal, so the test does not
  // depend on where it is run from.
  CHECK(fs::pathToUri("rel/f.txt") == fs::pathToUri(std::filesystem::current_path() / "rel/f.txt"));
}

TEST_CASE("file::pathToUri rejects an empty path", "[pathToUri]") {
  CHECK(!fs::pathToUri("").has_value());
}

#ifndef WIN32
TEST_CASE("file::pathToUri gives a POSIX path the empty authority", "[pathToUri]") {
  CHECK(uriOf("/home/user/file.txt") == "file:///home/user/file.txt");
  CHECK(uriOf("/") == "file:///");
}

TEST_CASE("file::pathToUri escapes POSIX characters that would change the URI's meaning", "[pathToUri]") {
  CHECK(uriOf("/tmp/a b#c%d?e") == "file:///tmp/a%20b%23c%25d%3Fe");
}

TEST_CASE("file::pathToUri percent-encodes POSIX non-ASCII one byte at a time", "[pathToUri]") {
  CHECK(uriOf("/tmp/caf\xc3\xa9.txt") == "file:///tmp/caf%C3%A9.txt");
  // A POSIX file name is a byte string and need not be valid UTF-8. These bytes must survive
  // verbatim rather than being transcoded or replaced, or the URI names a different file.
  CHECK(uriOf("/tmp/\xffraw") == "file:///tmp/%FFraw");
}

TEST_CASE("file::pathToUri treats a backslash as an ordinary POSIX file name character", "[pathToUri]") {
  CHECK(uriOf("/tmp/back\\slash.txt") == "file:///tmp/back%5Cslash.txt");
}

TEST_CASE("file::pathToUri keeps the unreserved set literal and escapes sub-delimiters", "[pathToUri]") {
  CHECK(uriOf("/tmp/a-b_c.d~e") == "file:///tmp/a-b_c.d~e");
  CHECK(uriOf("/tmp/a+b&c(d)") == "file:///tmp/a%2Bb%26c%28d%29");
}

TEST_CASE("file::pathToUri keeps a colon literal, since it is a valid pchar", "[pathToUri]") {
  CHECK(uriOf("/tmp/a:b.txt") == "file:///tmp/a:b.txt");
}

TEST_CASE("file::pathToUri does not read a leading POSIX colon as a drive letter", "[pathToUri]") {
  CHECK(uriOf("/:colonroot/f") == "file:///:colonroot/f");
}

TEST_CASE("file::pathToUri passes a POSIX path through as given", "[pathToUri]") {
  CHECK(uriOf("/tmp/../x/f") == "file:///tmp/../x/f");
  CHECK(uriOf("/tmp/dir/") == "file:///tmp/dir/");
}
#endif

#ifdef WIN32
TEST_CASE("file::pathToUri keeps the colon in a Windows drive-letter path", "[pathToUri]") {
  CHECK(uriOf(R"(C:\Users\user\file.txt)") == "file:///C:/Users/user/file.txt");
  CHECK(uriOf(R"(C:\)") == "file:///C:/");
}

TEST_CASE("file::pathToUri upper-cases the Windows drive letter, so one file yields one URI", "[pathToUri]") {
  CHECK(uriOf(R"(c:\Temp\x)") == "file:///C:/Temp/x");
}

TEST_CASE("file::pathToUri escapes Windows path characters the same way as POSIX ones", "[pathToUri]") {
  CHECK(uriOf(R"(C:\dir\a b.txt)") == "file:///C:/dir/a%20b.txt");
}

TEST_CASE("file::pathToUri encodes characters outside the ANSI code page as UTF-8", "[pathToUri]") {
  // path::generic_string() would convert UTF-16 through the ANSI code page and replace these
  // characters with '?', so the URI has to be built from the wide string instead.
  CHECK(uriOf(std::filesystem::path{L"C:\\dir\\日本.txt"}) == "file:///C:/dir/%E6%97%A5%E6%9C%AC.txt");
}

TEST_CASE("file::pathToUri puts a UNC host in the authority", "[pathToUri]") {
  CHECK(uriOf(R"(\\server\share\file.txt)") == "file://server/share/file.txt");
}

TEST_CASE("file::pathToUri lower-cases the UNC host, which is case-insensitive", "[pathToUri]") {
  CHECK(uriOf(R"(\\SERVER\share\f)") == "file://server/share/f");
}

TEST_CASE("file::pathToUri strips a Windows extended-length prefix rather than reading it as a host", "[pathToUri]") {
  CHECK(uriOf(R"(\\?\C:\long\p)") == "file:///C:/long/p");
  CHECK(uriOf(R"(\\?\UNC\server\share\f)") == "file://server/share/f");
  CHECK(uriOf(R"(\\.\C:\x)") == "file:///C:/x");
}

TEST_CASE("file::pathToUri rejects a Windows device path, which does not name a file", "[pathToUri]") {
  CHECK(!fs::pathToUri(R"(\\.\PhysicalDrive0)").has_value());
}
#endif
