// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include "ExtractorDispatcher.h"

#include "extractors/FilePathExtractor.h"
#include "extractors/SiteToSitePortExtractor.h"

namespace org::apache::nifi::minifi::extensions::atlas {

ExtractorDispatcher::ExtractorDispatcher() {
  // Registration order sets tie-break priority; we register the more specific
  // (componentType-matched) extractors first, then the URI-matched ones. Order
  // matters only when both a componentType and a URI regex would fire — but the
  // dispatch walks by-componentType FIRST regardless.
  extractors_.push_back(std::make_unique<extractors::SiteToSitePortExtractor>());
  extractors_.push_back(std::make_unique<extractors::FilePathExtractor>());
}

DatasetReferences ExtractorDispatcher::dispatch(const provenance::ProvenanceEventRecord& event) const {
  const auto component_type = event.getComponentType();

  // Pass 1: componentType regex. Most specific, e.g. a RemoteProcessGroupPort's provenance
  // event shouldn't fall through to a generic URI matcher.
  for (const auto& extractor : extractors_) {
    if (const auto pattern = extractor->componentTypePattern()) {
      if (std::regex_match(component_type, pattern->get())) {
        return extractor->extract(event);
      }
    }
  }
  // Pass 2: transit URI regex, for events whose componentType we don't recognize
  // but whose URI scheme identifies the external system (e.g. file:/).
  if (const auto transit_uri = event.getTransitUri(); !transit_uri.empty()) {
    for (const auto& extractor : extractors_) {
      if (const auto pattern = extractor->transitUriPattern()) {
        if (std::regex_match(transit_uri, pattern->get())) {
          return extractor->extract(event);
        }
      }
    }
  }
  return {};
}

}  // namespace org::apache::nifi::minifi::extensions::atlas
