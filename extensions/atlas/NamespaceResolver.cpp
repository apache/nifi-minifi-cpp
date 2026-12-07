// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include "NamespaceResolver.h"

#include <cctype>
#include <utility>
#include "utils/StringUtils.h"

namespace org::apache::nifi::minifi::extensions::atlas {

void NamespaceResolver::addRule(std::string namespace_name, std::vector<std::regex> patterns) {
  if (patterns.empty() || namespace_name.empty()) {
    return;
  }
  rules_.push_back({std::move(namespace_name), std::move(patterns)});
}

void NamespaceResolver::addRuleFromWhitespaceList(std::string namespace_name, std::string_view whitespace_separated_regexes) {
  std::vector<std::regex> patterns;
  for (const auto& raw : utils::string::splitAndTrimRemovingEmpty(whitespace_separated_regexes, " ")) {
    // A malformed regex throws std::regex_error at construction. That is a configuration
    // bug, and ReportLineageToAtlas::onSchedule catches it to report which dynamic
    // property is at fault before failing the schedule.
    patterns.emplace_back(raw);
  }
  addRule(std::move(namespace_name), std::move(patterns));
}

std::string NamespaceResolver::resolve(std::string_view host) const {
  if (host.empty()) {
    return default_namespace_;
  }
  const std::string host_str{host};
  for (const auto& rule : rules_) {
    for (const auto& pattern : rule.patterns) {
      if (std::regex_match(host_str, pattern)) {
        return rule.namespace_name;
      }
    }
  }
  return default_namespace_;
}

}  // namespace org::apache::nifi::minifi::extensions::atlas
