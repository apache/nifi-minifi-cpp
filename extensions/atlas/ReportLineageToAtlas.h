// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "AtlasClient.h"
#include "ExtractorDispatcher.h"
#include "FlowPathBuilder.h"
#include "NamespaceResolver.h"
#include "core/PropertyDefinitionBuilder.h"
#include "core/reporting/ReportingTaskBase.h"
#include "minifi-cpp/core/PropertyValidator.h"
#include "minifi-cpp/controllers/SSLContextServiceInterface.h"

namespace org::apache::nifi::minifi::extensions::atlas {

// ReportLineageToAtlas reports the MiNiFi agent's flow topology and per‑event lineage
// edges to Apache Atlas via the REST v2 API. Modeled on NiFi's ReportLineageToAtlas,
// scoped down: REST v2 only (no Kafka hook bus), SimplePath strategy only, Basic auth.
class ReportLineageToAtlas : public core::reporting::ReportingTaskBase {
 public:
  explicit ReportLineageToAtlas(core::reporting::ReportingTaskMetadata metadata)
      : ReportingTaskBase{std::move(metadata)} {}

  EXTENSIONAPI static constexpr const char* Description = "Report flow data set level lineage to Apache Atlas.";

  EXTENSIONAPI static constexpr auto AtlasUrls =
      core::PropertyDefinitionBuilder<>::createProperty("Atlas URLs")
          .withDescription("Comma-separated list of Atlas REST endpoints, e.g. http://atlas:21000")
          .isRequired(true)
          .build();

  EXTENSIONAPI static constexpr auto AtlasUsername =
      core::PropertyDefinitionBuilder<>::createProperty("Atlas Username")
          .withDescription("Username for Atlas HTTP Basic authentication.")
          .isRequired(false)
          .build();

  EXTENSIONAPI static constexpr auto AtlasPassword =
      core::PropertyDefinitionBuilder<>::createProperty("Atlas Password")
          .withDescription("Password for Atlas HTTP Basic authentication.")
          .isSensitive(true)
          .isRequired(false)
          .build();

  EXTENSIONAPI static constexpr auto SSLContext =
      core::PropertyDefinitionBuilder<>::createProperty("SSL Context Service")
          .withDescription("Controller service used for HTTPS Atlas endpoints.")
          .isRequired(false)
          .build();

  EXTENSIONAPI static constexpr auto MiNiFiUrl =
      core::PropertyDefinitionBuilder<>::createProperty("MiNiFi URL for Atlas")
          .withDescription("How this MiNiFi agent identifies itself to Atlas (used as minifi_flow.url).")
          .isRequired(true)
          .build();

  EXTENSIONAPI static constexpr auto DefaultNamespace =
      core::PropertyDefinitionBuilder<>::createProperty("Default Metadata Namespace")
          .withDescription("Atlas metadata namespace used when no hostnamePattern.* rule matches. "
                           "This is the '@cluster' suffix in every qualifiedName.")
          .isRequired(true)
          .build();

  EXTENSIONAPI static constexpr auto FilesystemPathLevel =
      core::PropertyDefinitionBuilder<2>::createProperty("Filesystem Path Level")
          .withDescription("Whether to emit one fs_path entity per file, or per containing directory.")
          .isRequired(true)
          .withDefaultValue("DIRECTORY")
          .withAllowedValues({"FILE", "DIRECTORY"})
          .build();

  EXTENSIONAPI static constexpr auto ProvenanceBatchSize =
      core::PropertyDefinitionBuilder<>::createProperty("Provenance Batch Size")
          .withDescription("Maximum number of provenance events to consume per trigger. 0 means unlimited.")
          .isRequired(true)
          .withValidator(core::StandardPropertyValidators::UNSIGNED_INTEGER_VALIDATOR)
          .withDefaultValue("1000")
          .build();

  EXTENSIONAPI static constexpr auto Properties = std::to_array<core::PropertyReference>({
      AtlasUrls,
      AtlasUsername,
      AtlasPassword,
      SSLContext,
      MiNiFiUrl,
      DefaultNamespace,
      FilesystemPathLevel,
      ProvenanceBatchSize,
  });

  EXTENSIONAPI static constexpr bool SupportsDynamicProperties = true;
  [[nodiscard]] bool supportsDynamicProperties() const override {
    return SupportsDynamicProperties;
  }

  void initialize() override;
  void onSchedule(core::reporting::ReportingTaskContext& context) override;
  void onTrigger(core::reporting::ReportingTaskContext& context) override;

  enum class FsPathLevel { FILE, DIRECTORY };

  // Converts one extracted Dataset into the Atlas entity representing it, applying the
  // path-level policy and resolving the namespace. Static and public so the policy can
  // be unit-tested without driving a whole onTrigger.
  static AtlasEntity datasetToEntity(const Dataset& dataset, FsPathLevel fs_path_level, const NamespaceResolver& namespace_resolver);

  // True for the datasets that describe a port belonging to a *remote* NiFi, which that
  // NiFi also writes. Those are the only entities we share ownership of.
  static bool isRemoteNiFiPort(std::string_view system);

  // Atlas replaces a flow path's inputs/outputs with whatever an update sends and soft-deletes
  // the relationships left out, which also stops classifications from propagating along them.
  // So, like NiFi's reporting task, every update of a flow path resends what it references in
  // Atlas already (`published`). These two merge that into the update.
  //
  // A republished topology owns the minifi_queue references: those of the new topology are
  // kept and the rest are dropped, while every other reference (the datasets reported by
  // lineage) is carried over.
  static void mergePublishedIntoTopology(AtlasEntity& flow_path, const AtlasClient::RefLists& published);
  // A lineage update only ever adds: everything already published is carried over.
  static void mergePublishedIntoLineage(AtlasEntity& flow_path, const AtlasClient::RefLists& published);

 private:
  // Populated in onSchedule from properties.
  std::vector<std::string> atlas_base_urls_;
  std::optional<std::string> atlas_username_;
  std::optional<std::string> atlas_password_;
  std::shared_ptr<controllers::SSLContextServiceInterface> ssl_context_service_;
  std::string minifi_url_;
  NamespaceResolver namespace_resolver_;
  FsPathLevel fs_path_level_ = FsPathLevel::DIRECTORY;
  std::size_t provenance_batch_size_ = 1000;  // 0 means unlimited

  // Persistent across triggers, reset in onSchedule.
  ExtractorDispatcher extractor_dispatcher_;
  bool type_defs_registered_ = false;
  // The topology we last successfully published, and the entities we derived from it.
  // Both are set only after a successful publish, so a failed one is retried next
  // trigger. The Result is kept (not just the topology) because processor_to_path is
  // needed on every trigger to attribute provenance events to a flow path.
  std::optional<core::reporting::FlowTopology> published_topology_;
  std::optional<FlowPathBuilder::Result> published_flow_result_;

  // Names NiFi has given to remote ports, keyed by qualifiedName, so we echo them back
  // instead of overwriting them. Only populated once a name we did not write shows up, so
  // a port we created still gets re-checked until its owner names it.
  std::unordered_map<std::string, std::string> remote_port_names_;

  // Resolves the name to send for a remote port entity: NiFi's, if it has set one.
  std::string resolveRemotePortName(AtlasClient& atlas, const AtlasEntity& entity, const std::string& fallback);
};

}  // namespace org::apache::nifi::minifi::extensions::atlas
