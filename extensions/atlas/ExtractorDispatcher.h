// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#pragma once

#include <memory>
#include <vector>

#include "DatasetExtractor.h"

namespace org::apache::nifi::minifi::extensions::atlas {

// ExtractorDispatcher routes a provenance event to the first extractor that
// matches by componentType regex, transit-URI regex.
// First hit wins, matching NiFi's SimpleFlowPathLineage dispatch.
class ExtractorDispatcher {
 public:
  // Constructs a dispatcher with the built-in extractor set.
  ExtractorDispatcher();

  DatasetReferences dispatch(const provenance::ProvenanceEventRecord& event) const;

 private:
  std::vector<std::unique_ptr<DatasetExtractor>> extractors_;
};

}  // namespace org::apache::nifi::minifi::extensions::atlas
