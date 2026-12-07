// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include "ReportLineageToAtlas.h"

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "AtlasClient.h"
#include "FlowPathBuilder.h"
#include "core/Resource.h"
#include "minifi-cpp/Exception.h"
#include "minifi-cpp/core/ProcessContext.h"
#include "utils/ParsingUtils.h"
#include "utils/StringUtils.h"

namespace org::apache::nifi::minifi::extensions::atlas {

namespace {

constexpr const char* MINIFI_FLOW_PATH = "minifi_flow_path";
constexpr const char* MINIFI_QUEUE = "minifi_queue";
constexpr std::array<std::string_view, 2> FLOW_PATH_REF_ATTRIBUTES{"inputs", "outputs"};

// Maps the extractor's neutral system name to the Atlas entity type this
// reporting task chose to represent it with.
std::string atlasTypeFor(const Dataset& dataset) {
  if (dataset.system == "file") {
    return "fs_path";
  }
  // The remote port's real kind, agreed on by both instances so their entities merge in Atlas:
  // a SEND targets a remote input port, a RECEIVE pulls from a remote output port.
  if (dataset.system == "site-to-site-input-port") {
    return "nifi_input_port";
  }
  if (dataset.system == "site-to-site-output-port") {
    return "nifi_output_port";
  }
  return dataset.system;
}

// Reduces a filesystem path to its containing directory, i.e. strips the last
// component. Applied only when Filesystem Path Level = DIRECTORY.
std::string dirOf(std::string_view path) {
  const auto last_slash = path.rfind('/');
  if (last_slash == std::string::npos) {
    return std::string{path};
  }
  return std::string{path.substr(0, last_slash + 1)};
}

}  // namespace

void ReportLineageToAtlas::initialize() {
  setSupportedProperties(Properties);
}

AtlasEntity ReportLineageToAtlas::datasetToEntity(const Dataset& dataset, FsPathLevel fs_path_level, const NamespaceResolver& namespace_resolver) {
  AtlasEntity entry;
  entry.type_name = atlasTypeFor(dataset);
  entry.string_attributes = dataset.attributes;
  std::string identifier = dataset.identifier;
  if (dataset.system == "file" && fs_path_level == FsPathLevel::DIRECTORY) {
    identifier = dirOf(identifier);
    // The entity now describes the directory, not the file, so `path` has to follow
    // `name`. Leaving it as the file path would make the directory entity's `path`
    // whichever file happened to be seen last, since Atlas upserts by qualifiedName.
    entry.string_attributes["name"] = identifier;
    entry.string_attributes["path"] = identifier;
  }
  const auto namespace_name = namespace_resolver.resolve(dataset.host.value_or(""));
  entry.qualified_name = identifier + "@" + namespace_name;
  // Atlas' base "Asset" trait declares `name` as mandatory. Every dataset type we emit
  // (fs_path, nifi_input_port, nifi_output_port)
  // inherits from Asset, so a missing name gets the whole bulk POST rejected with
  // "mandatory attribute value missing in type Asset". Use the identifier as a
  // sensible default when the extractor didn't already supply a `name`.
  if (!entry.string_attributes.contains("name")) {
    entry.string_attributes["name"] = identifier;
  }
  return entry;
}

void ReportLineageToAtlas::mergePublishedIntoTopology(AtlasEntity& flow_path, const AtlasClient::RefLists& published) {
  for (const auto attribute : FLOW_PATH_REF_ATTRIBUTES) {
    const auto published_it = published.find(std::string{attribute});
    if (published_it == published.end() || published_it->second.empty()) {
      continue;
    }
    // Set even when it ends up empty, so that dropping the last queue clears the attribute,
    // which an update leaves untouched when it is absent.
    auto& refs = flow_path.ref_list_attributes[std::string{attribute}];
    for (const auto& ref : published_it->second) {
      if (ref.type_name != MINIFI_QUEUE) {
        refs.insert(ref);
      }
    }
  }
}

void ReportLineageToAtlas::mergePublishedIntoLineage(AtlasEntity& flow_path, const AtlasClient::RefLists& published) {
  for (const auto attribute : FLOW_PATH_REF_ATTRIBUTES) {
    if (const auto published_it = published.find(std::string{attribute}); published_it != published.end() && !published_it->second.empty()) {
      flow_path.ref_list_attributes[std::string{attribute}].insert(published_it->second.begin(), published_it->second.end());
    }
  }
}

bool ReportLineageToAtlas::isRemoteNiFiPort(std::string_view system) {
  return system == "site-to-site-input-port" || system == "site-to-site-output-port";
}

std::string ReportLineageToAtlas::resolveRemotePortName(AtlasClient& atlas, const AtlasEntity& entity, const std::string& fallback) {
  if (const auto cached = remote_port_names_.find(entity.qualified_name); cached != remote_port_names_.end()) {
    return cached->second;
  }
  auto existing = atlas.getEntityName(entity.type_name, entity.qualified_name);
  if (!existing) {
    // Couldn't tell — send the fallback rather than skip the entity, and don't cache, so
    // the next trigger tries again.
    logger_->log_debug("Could not read the current name of '{}': {}", entity.qualified_name, existing.error());
    return fallback;
  }
  // No name yet, or the only name there is the one we put there: the owner hasn't named
  // this port, so keep the fallback and keep checking. Caching here would freeze our
  // placeholder in place and overwrite NiFi's name once it finally sets one.
  if (!*existing || (*existing)->empty() || **existing == fallback) {
    return fallback;
  }
  logger_->log_debug("Preserving existing name '{}' for remote port '{}'", **existing, entity.qualified_name);
  return remote_port_names_.emplace(entity.qualified_name, **existing).first->second;
}

void ReportLineageToAtlas::onSchedule(core::reporting::ReportingTaskContext& context) {
  atlas_base_urls_.clear();
  if (auto atlas_urls = context.getProperty(AtlasUrls); atlas_urls && !atlas_urls->empty()) {
    atlas_base_urls_ = utils::string::splitAndTrimRemovingEmpty(*atlas_urls, ",");
  }
  if (atlas_base_urls_.empty()) {
    throw Exception(PROCESS_SCHEDULE_EXCEPTION, "Atlas URLs property is required");
  }

  atlas_username_ = std::nullopt;
  if (auto username = context.getProperty(AtlasUsername); username && !username->empty()) {
    atlas_username_ = *username;
  }
  atlas_password_ = std::nullopt;
  if (auto password = context.getProperty(AtlasPassword); password && !password->empty()) {
    atlas_password_ = *password;
  }

  ssl_context_service_ = nullptr;
  if (auto service_name = context.getProperty(SSLContext); service_name && !service_name->empty()) {
    auto service = context.getControllerService(*service_name, uuid_);
    if (!service) {
      throw Exception(PROCESS_SCHEDULE_EXCEPTION, "SSL Context Service '" + *service_name + "' not found");
    }
    ssl_context_service_ = std::dynamic_pointer_cast<controllers::SSLContextServiceInterface>(service);
    if (!ssl_context_service_) {
      throw Exception(PROCESS_SCHEDULE_EXCEPTION, "SSL Context Service '" + *service_name + "' is not an SSLContextServiceInterface");
    }
  }

  if (auto minifi_url = context.getProperty(MiNiFiUrl); minifi_url) {
    minifi_url_ = *minifi_url;
  }

  namespace_resolver_ = NamespaceResolver{};
  if (auto default_namespace = context.getProperty(DefaultNamespace); default_namespace && !default_namespace->empty()) {
    namespace_resolver_.setDefaultNamespace(*default_namespace);
  } else {
    throw Exception(PROCESS_SCHEDULE_EXCEPTION, "Default Metadata Namespace property is required");
  }
  // Dynamic properties: hostnamePattern.<ns> = <regex1> <regex2> ...
  for (const auto& key : context.getDynamicPropertyKeys()) {
    static constexpr std::string_view prefix = "hostnamePattern.";
    if (!key.starts_with(prefix)) {
      continue;
    }
    const auto namespace_name = key.substr(prefix.size());
    if (namespace_name.empty()) {
      continue;
    }
    if (auto value = context.getRawDynamicProperty(key); value) {
      try {
        namespace_resolver_.addRuleFromWhitespaceList(namespace_name, *value);
      } catch (const std::regex_error& err) {
        // std::regex_error is a std::logic_error, not a minifi Exception, so without this
        // it escapes onSchedule as a bare "Unexpected end of regex" with no hint as to
        // which property is malformed.
        throw Exception(PROCESS_SCHEDULE_EXCEPTION, "Invalid regex in dynamic property '" + key + "': " + err.what());
      }
    }
  }

  if (auto path_level = context.getProperty(FilesystemPathLevel); path_level) {
    fs_path_level_ = (*path_level == "FILE") ? FsPathLevel::FILE : FsPathLevel::DIRECTORY;
  }
  if (auto batch_size = context.getProperty(ProvenanceBatchSize); batch_size) {
    const auto parsed = parsing::parseIntegral<std::size_t>(*batch_size);
    if (!parsed) {
      throw Exception(PROCESS_SCHEDULE_EXCEPTION, "Invalid Provenance Batch Size '" + *batch_size + "', it must be a non-negative integer");
    }
    provenance_batch_size_ = *parsed;
  }

  // Start every schedule from a clean slate: re-register the typedefs and republish the
  // topology on the first trigger instead of trusting what an earlier schedule left behind,
  // which may describe an Atlas that has since been wiped or replaced.
  type_defs_registered_ = false;
  published_topology_.reset();
  published_flow_result_.reset();
  remote_port_names_.clear();
  logger_->log_info("ReportLineageToAtlas scheduled: atlas={} namespace={} batch={} paths={}",
      atlas_base_urls_.front(), namespace_resolver_.defaultNamespace(),
      provenance_batch_size_ == 0 ? std::string{"unlimited"} : std::to_string(provenance_batch_size_),
      fs_path_level_ == FsPathLevel::DIRECTORY ? "DIRECTORY" : "FILE");
}

void ReportLineageToAtlas::onTrigger(core::reporting::ReportingTaskContext& context) {
  // 1. Fresh AtlasClient per trigger — matches NiFi's design, keeps auth state
  //    scoped, and makes each trigger independently recoverable.
  AtlasClient atlas{{
      .base_urls = atlas_base_urls_,
      .username = atlas_username_,
      .password = atlas_password_,
      .ssl_context_service = ssl_context_service_,
      .logger = logger_,
  }};

  // 2. Ensure both typedef bundles exist, on the first successful trigger. The flag is
  //    set only on success: latching it after a partial registration would leave the
  //    schema incomplete with no further attempt to repair it, and every later publish
  //    would fail with "Type ENTITY ... does not exist".
  if (!type_defs_registered_) {
    if (auto res = atlas.registerTypeDefs(); !res) {
      logger_->log_error("Failed to register Atlas typedefs: {}", res.error());
      context.yield();
      return;
    }
    type_defs_registered_ = true;
  }

  // 3. Snapshot the flow topology and translate it into Atlas entities. The flow rarely
  //    changes, so skip both the translation and the (blocking) publish while it matches
  //    what we last published successfully. The caches are updated only on success, so a
  //    failed publish is retried on the next trigger.
  auto topology = context.getFlowTopology();
  if (!published_topology_ || *published_topology_ != topology) {
    auto flow_result = FlowPathBuilder::build(topology, namespace_resolver_.defaultNamespace(), minifi_url_);
    // Keep the lineage already published on these paths, see mergePublishedIntoTopology.
    std::vector<std::string> path_qualified_names;
    for (const auto& entity : flow_result.entities) {
      if (entity.type_name == MINIFI_FLOW_PATH) {
        path_qualified_names.push_back(entity.qualified_name);
      }
    }
    const auto published = atlas.getRefLists(MINIFI_FLOW_PATH, path_qualified_names, FLOW_PATH_REF_ATTRIBUTES);
    if (!published) {
      logger_->log_error("Failed to read the published flow paths from Atlas: {}", published.error());
      context.yield();
      return;
    }
    for (auto& entity : flow_result.entities) {
      if (const auto published_it = published->find(entity.qualified_name); entity.type_name == MINIFI_FLOW_PATH && published_it != published->end()) {
        mergePublishedIntoTopology(entity, published_it->second);
      }
    }
    if (auto res = atlas.createOrUpdateEntities(flow_result.entities); !res) {
      logger_->log_error("Failed to publish flow topology to Atlas: {}", res.error());
      context.yield();
      return;
    }
    logger_->log_info("Published flow topology to Atlas: {} entities", flow_result.entities.size());
    published_flow_result_ = std::move(flow_result);
    published_topology_ = std::move(topology);
  } else {
    logger_->log_debug("Flow topology unchanged since last publish; skipping republish");
  }
  const auto& flow_result = *published_flow_result_;

  // 4. Consume provenance events, dispatch each through the extractors, and
  //    accumulate inputs/outputs per owning flow_path. Persist the cursor so
  //    a restart resumes where we left off.
  auto repo = context.getProvenanceRepository();
  if (!repo) {
    logger_->log_error("No provenance repository available; cannot report lineage edges");
    context.yield();
    return;
  }
  auto* state_manager = context.getStateManager();
  if (!state_manager) {
    logger_->log_error("No state manager available; cannot checkpoint provenance cursor");
    context.yield();
    return;
  }

  std::string cursor_str;
  {
    std::unordered_map<std::string, std::string> state;
    if (state_manager->get(state) && state.contains("cursor")) {
      cursor_str = state.at("cursor");
    }
  }
  auto cursor = repo->cursorFromString(cursor_str);
  if (!cursor_str.empty() && !cursor) {
    logger_->log_warn("Failed to parse persisted cursor; starting from beginning");
    cursor = repo->cursorFromString("");
  }

  const auto max_events = provenance_batch_size_ == 0 ? std::numeric_limits<std::size_t>::max() : provenance_batch_size_;
  auto batch_result = repo->getEvents(max_events, cursor.get());
  if (!batch_result) {
    logger_->log_error("Failed to read provenance events: {}", batch_result.error());
    context.yield();
    return;
  }
  const auto& events = batch_result.value();
  if (events.empty()) {
    logger_->log_debug("No new provenance events");
    return;
  }

  std::unordered_map<std::string, AtlasEntity> external_entities;
  // For each event, look up the owning flow path (via componentId) and append
  // the extracted Datasets to that path's accumulated inputs/outputs.
  std::unordered_map<std::string, std::unordered_set<AtlasEntity::Reference>> path_inputs;
  std::unordered_map<std::string, std::unordered_set<AtlasEntity::Reference>> path_outputs;
  for (const auto& event : events) {
    if (!event) {
      continue;
    }
    const auto refs = extractor_dispatcher_.dispatch(*event);
    if (refs.empty()) {
      continue;
    }
    const auto proc_it = flow_result.processor_to_path.find(event->getComponentId());
    if (proc_it == flow_result.processor_to_path.end()) {
      // Event from a processor no longer in the flow (deleted since last trigger?). Skip.
      continue;
    }
    const auto& path_qn = proc_it->second.flow_path_qualified_name;
    const auto convert = [&](const Dataset& dataset) {
      auto entry = datasetToEntity(dataset, fs_path_level_, namespace_resolver_);
      // A remote port belongs to the NiFi on the other end, which describes it too. Atlas
      // demands Asset.name on update as well as create, so we cannot simply leave it out;
      // instead hand back the name that NiFi has already set, when it has set one.
      if (isRemoteNiFiPort(dataset.system)) {
        entry.string_attributes["name"] = resolveRemotePortName(atlas, entry, entry.string_attributes["name"]);
      }
      external_entities[entry.qualified_name] = entry;
      return AtlasEntity::Reference{entry.type_name, entry.qualified_name};
    };
    for (const auto& input : refs.inputs) {
      path_inputs[path_qn].insert(convert(input));
    }
    for (const auto& output : refs.outputs) {
      path_outputs[path_qn].insert(convert(output));
    }
  }

  // 5. Build the updates: one minifi_flow_path per path that saw new events, carrying
  //    everything it references in Atlas already plus the datasets of this batch, since
  //    Atlas replaces the inputs/outputs an update sends (see mergePublishedIntoLineage).
  //    A failed read stops here, before the cursor moves, so the batch is retried.
  std::vector<std::string> touched_paths;
  for (const auto& path_refs : {std::cref(path_inputs), std::cref(path_outputs)}) {
    for (const auto& [path_qn, _] : path_refs.get()) {
      if (std::ranges::find(touched_paths, path_qn) == touched_paths.end()) {
        touched_paths.push_back(path_qn);
      }
    }
  }
  const auto published = atlas.getRefLists(MINIFI_FLOW_PATH, touched_paths, FLOW_PATH_REF_ATTRIBUTES);
  if (!published) {
    logger_->log_error("Failed to read the published flow paths from Atlas: {}", published.error());
    context.yield();
    return;
  }

  std::unordered_map<std::string, AtlasEntity> updates;
  const auto touch_path = [&](const std::string& path_qn) -> AtlasEntity& {
    if (const auto update_it = updates.find(path_qn); update_it != updates.end()) {
      return update_it->second;
    }
    auto entity_it = std::ranges::find_if(flow_result.entities, [&](const AtlasEntity& entity) {
      return entity.qualified_name == path_qn;
    });
    auto& update = updates.emplace(path_qn, *entity_it).first->second;
    if (const auto published_it = published->find(path_qn); published_it != published->end()) {
      mergePublishedIntoLineage(update, published_it->second);
    }
    return update;
  };

  for (auto& [path_qn, refs] : path_inputs) {
    touch_path(path_qn).ref_list_attributes["inputs"].insert(refs.begin(), refs.end());
  }
  for (auto& [path_qn, refs] : path_outputs) {
    touch_path(path_qn).ref_list_attributes["outputs"].insert(refs.begin(), refs.end());
  }

  // Send external entities first, then path partial updates.
  std::vector<AtlasEntity> to_publish;
  to_publish.reserve(external_entities.size() + updates.size());
  for (auto& [_, entity] : external_entities) {
    to_publish.push_back(std::move(entity));
  }
  for (auto& [_, entity] : updates) {
    to_publish.push_back(std::move(entity));
  }

  if (!to_publish.empty()) {
    if (auto res = atlas.createOrUpdateEntities(to_publish); !res) {
      logger_->log_error("Failed to publish lineage updates to Atlas: {}", res.error());
      context.yield();
      return;
    }
    logger_->log_debug("Published lineage updates to Atlas: {} entities", to_publish.size());
  }

  // 6. Advance the cursor.
  if (cursor) {
    std::unordered_map<std::string, std::string> state{{"cursor", cursor->toString()}};
    if (!state_manager->set(state)) {
      logger_->log_error("Failed to persist provenance cursor");
    }
  }
}

REGISTER_RESOURCE(ReportLineageToAtlas, ReportingTask);

}  // namespace org::apache::nifi::minifi::extensions::atlas
