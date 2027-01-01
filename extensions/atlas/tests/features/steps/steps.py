# SPDX-License-Identifier: Apache-2.0
# SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
# SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

import importlib.util
import shlex
import sys
import time
from pathlib import Path

from behave import given, then, when
from containers.atlas_server_container import AtlasServerContainer
from minifi_behave.core.helpers import wait_for_condition
from minifi_behave.core.minifi_test_context import MinifiTestContext

# Register shared step modules. Same convention every extension uses.
from minifi_behave.steps import (
    checking_steps,  # noqa: F401
    configuration_steps,  # noqa: F401
    core_steps,  # noqa: F401
    flow_building_steps,  # noqa: F401
)


def _load_module_from_path(name: str, path: Path):
    """Load a Python file directly by path so we don't have to fight behave's implicit
    `sys.path` layout (which only adds the current feature's dir, not siblings')."""
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot load {name} from {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def _atlas(context: MinifiTestContext) -> AtlasServerContainer:
    atlas = getattr(context, "atlas", None)
    assert isinstance(atlas, AtlasServerContainer), (
        "Shared Atlas server was not set up in before_all (see environment.py)."
    )
    return atlas


# --- Setup ----------------------------------------------------------------------------------------


@given("an Atlas server is available")
def atlas_server_is_available(context: MinifiTestContext):
    # The single shared Atlas is booted once in before_all and connected to this scenario's
    # network in before_scenario, so this step only asserts it is up (no per-scenario deploy).
    assert _atlas(context).is_active(), (
        "Shared Atlas server is not reachable - see extensions/atlas/tests/features/README.md."
    )


@given('the "{reporting_task_name}" reporting task is configured for the Atlas server')
def configure_atlas_reporting_task(context: MinifiTestContext, reporting_task_name: str):
    """Sugar step that fills in the Atlas RT properties for the current scenario.

    Uses `context.scenario_id` as the metadata namespace so every scenario ends up with its own
    slice of the Atlas graph (`@<scenario_id>` suffix on every qualifiedName)."""
    atlas = _atlas(context)
    flow_definition = context.get_or_create_default_minifi_container().flow_definition
    reporting_task = flow_definition.get_reporting_task(reporting_task_name)
    if reporting_task is None:
        raise AssertionError(f"ReportingTask '{reporting_task_name}' not found in the MiNiFi flow.")
    reporting_task.add_property("Atlas URLs", atlas.in_network_url)
    reporting_task.add_property("Atlas Username", AtlasServerContainer.USERNAME)
    reporting_task.add_property("Atlas Password", AtlasServerContainer.PASSWORD)
    reporting_task.add_property("MiNiFi URL for Atlas", f"http://minifi-{context.scenario_id}:8080/nifi")
    reporting_task.add_property("Default Metadata Namespace", context.scenario_id)
    reporting_task.add_property("Filesystem Path Level", "FILE")


# --- Assertions -----------------------------------------------------------------------------------


@then(
    'a "{type_name}" entity with qualified name "{qualified_name}" exists in Atlas within {timeout_seconds:d} seconds'
)
def entity_exists(context: MinifiTestContext, type_name: str, qualified_name: str, timeout_seconds: int):
    atlas = _atlas(context)
    entity = atlas.wait_for_entity(type_name, qualified_name, float(timeout_seconds), context=context)
    assert entity is not None, (
        f"No {type_name} with qualifiedName '{qualified_name}' appeared within {timeout_seconds}s."
    )


@then(
    'a "{type_name}" entity with qualified name ending in "{qn_suffix}" exists in Atlas within {timeout_seconds:d} seconds'
)
def entity_with_qn_suffix_exists(context: MinifiTestContext, type_name: str, qn_suffix: str, timeout_seconds: int):
    """Existence check when the full qualifiedName isn't predictable (e.g. contains an auto-generated UUID)."""
    atlas = _atlas(context)

    def _found() -> bool:
        for entity in atlas.search_entities(type_name):
            if entity.get("attributes", {}).get("qualifiedName", "").endswith(qn_suffix):
                return True
        return False

    ok = wait_for_condition(
        condition=_found, timeout_seconds=float(timeout_seconds), bail_condition=lambda: False, context=context
    )
    assert ok, f"No {type_name} with qualifiedName ending in '{qn_suffix}' appeared within {timeout_seconds}s."


@then(
    'the "{type_name}" entity with qualified name "{qualified_name}" has attribute "{attr_name}" equal to "{attr_value}"'
)
def entity_attribute_equals(
    context: MinifiTestContext, type_name: str, qualified_name: str, attr_name: str, attr_value: str
):
    atlas = _atlas(context)
    entity = atlas.find_entity_by_qn(type_name, qualified_name)
    assert entity is not None, f"No {type_name} with qualifiedName '{qualified_name}' present in Atlas."
    actual = entity.get("attributes", {}).get(attr_name)
    assert str(actual) == attr_value, (
        f"Attribute '{attr_name}' on {type_name}('{qualified_name}'): expected '{attr_value}', got '{actual}'."
    )


def _find_entity_by_attr(atlas: AtlasServerContainer, type_name: str, attr_name: str, attr_value: str) -> dict | None:
    """Locate the first entity of `type_name` whose `attr_name` equals `attr_value`.

    Topology entities (nifi_flow, nifi_flow_path, nifi_queue) have UUID-bearing qualifiedNames
    that a scenario can't predict, so we match on a stable attribute (usually `name`) instead.
    Because each scenario has its own metadata namespace, search_entities returns only this
    scenario's entities of the type - so the match is unambiguous. Basic-search hits carry a
    trimmed attribute set, so fall back to the full entity when the attribute isn't in the hit."""
    for hit in atlas.search_entities(type_name):
        if hit.get("attributes", {}).get(attr_name) == attr_value:
            return atlas.get_entity(hit["guid"])
        # Attribute not surfaced by basic search - fetch the full entity and re-check.
        entity = atlas.get_entity(hit["guid"])
        if entity is not None and entity.get("attributes", {}).get(attr_name) == attr_value:
            return entity
    return None


@then(
    'a "{type_name}" entity with attribute "{attr_name}" equal to "{attr_value}" exists in Atlas within {timeout_seconds:d} seconds'
)
def entity_with_attribute_exists(
    context: MinifiTestContext, type_name: str, attr_name: str, attr_value: str, timeout_seconds: int
):
    """Existence check for entities whose qualifiedName isn't predictable (topology entities),
    matched on a stable attribute value instead."""
    atlas = _atlas(context)
    ok = wait_for_condition(
        condition=lambda: _find_entity_by_attr(atlas, type_name, attr_name, attr_value) is not None,
        timeout_seconds=float(timeout_seconds),
        bail_condition=lambda: False,
        context=context,
    )
    assert ok, f"No {type_name} with attribute '{attr_name}'='{attr_value}' appeared within {timeout_seconds}s."


def _active_refs(entity: dict, ref_list_attr: str) -> list[dict]:
    """The references of `ref_list_attr` (e.g. inputs) whose relationship is active.

    Do not use entity["attributes"][ref_list_attr] for this: Atlas keeps listing references
    there after their relationship has been soft-deleted (which happens when an update leaves
    them out), even though they no longer take part in e.g. classification propagation."""
    refs = (entity.get("relationshipAttributes") or {}).get(ref_list_attr) or []
    return [ref for ref in refs if ref.get("relationshipStatus") == "ACTIVE"]


def _ref_summary(refs: list[dict]) -> list[str]:
    return [f"{ref.get('typeName')}('{ref.get('qualifiedName') or ref.get('displayText')}')" for ref in refs]


def _entity_ref_list_contains(refs, ref_type: str, ref_qn: str) -> bool:
    return any(ref.get("typeName") == ref_type and ref.get("qualifiedName") == ref_qn for ref in refs or [])


def _entity_ref_list_contains_named(refs, ref_type: str, ref_name: str) -> bool:
    return any(ref.get("typeName") == ref_type and ref.get("displayText") == ref_name for ref in refs or [])


@then(
    'the "{type_name}" entity with qualified name "{qualified_name}" has an input of type "{ref_type}" with qualified name "{ref_qn}"'
)
def entity_has_input(context: MinifiTestContext, type_name: str, qualified_name: str, ref_type: str, ref_qn: str):
    atlas = _atlas(context)
    entity = atlas.find_entity_by_qn(type_name, qualified_name)
    assert entity is not None, f"No {type_name} with qualifiedName '{qualified_name}' present in Atlas."
    inputs = _active_refs(entity, "inputs")
    assert _entity_ref_list_contains(inputs, ref_type, ref_qn), (
        f"{type_name}('{qualified_name}').inputs does not contain a {ref_type}('{ref_qn}'). "
        f"Active: {_ref_summary(inputs)}"
    )


@then(
    'the "{type_name}" entity with qualified name "{qualified_name}" has an output of type "{ref_type}" with qualified name "{ref_qn}"'
)
def entity_has_output(context: MinifiTestContext, type_name: str, qualified_name: str, ref_type: str, ref_qn: str):
    atlas = _atlas(context)
    entity = atlas.find_entity_by_qn(type_name, qualified_name)
    assert entity is not None, f"No {type_name} with qualifiedName '{qualified_name}' present in Atlas."
    outputs = _active_refs(entity, "outputs")
    assert _entity_ref_list_contains(outputs, ref_type, ref_qn), (
        f"{type_name}('{qualified_name}').outputs does not contain a {ref_type}('{ref_qn}'). "
        f"Active: {_ref_summary(outputs)}"
    )


def _wait_for_ref_on_named_entity(
    context: MinifiTestContext,
    type_name: str,
    name: str,
    ref_list_attr: str,
    ref_type: str,
    ref_matches,
    ref_description: str,
    timeout_seconds: int,
):
    """Poll until the entity of `type_name` named `name` has an active `ref_list_attr`
    relationship to a `ref_type` entity accepted by `ref_matches`. Used for lineage edges on
    minifi_flow_path, whose qualifiedName embeds a UUID (so we find it by name) and whose
    inputs/outputs are filled on a later reporting cycle than the topology itself (so we poll
    rather than fetch once)."""
    atlas = _atlas(context)
    last: list[object] = [None]

    def _found() -> bool:
        entity = _find_entity_by_attr(atlas, type_name, "name", name)
        if entity is None:
            return False
        refs = _active_refs(entity, ref_list_attr)
        last[0] = _ref_summary(refs)
        return ref_matches(refs, ref_type)

    ok = wait_for_condition(
        condition=_found, timeout_seconds=float(timeout_seconds), bail_condition=lambda: False, context=context
    )
    assert ok, (
        f"{type_name} named '{name}' did not have an active {ref_list_attr} {ref_type}({ref_description}) "
        f"within {timeout_seconds}s. Last seen active {ref_list_attr}: {last[0]}"
    )


@then(
    'the "{type_name}" entity named "{name}" has an input of type "{ref_type}" with qualified name "{ref_qn}" within {timeout_seconds:d} seconds'
)
def entity_named_has_input(
    context: MinifiTestContext, type_name: str, name: str, ref_type: str, ref_qn: str, timeout_seconds: int
):
    _wait_for_ref_on_named_entity(
        context,
        type_name,
        name,
        "inputs",
        ref_type,
        lambda refs, t: _entity_ref_list_contains(refs, t, ref_qn),
        f"'{ref_qn}'",
        timeout_seconds,
    )


@then(
    'the "{type_name}" entity named "{name}" has an output of type "{ref_type}" with qualified name "{ref_qn}" within {timeout_seconds:d} seconds'
)
def entity_named_has_output(
    context: MinifiTestContext, type_name: str, name: str, ref_type: str, ref_qn: str, timeout_seconds: int
):
    _wait_for_ref_on_named_entity(
        context,
        type_name,
        name,
        "outputs",
        ref_type,
        lambda refs, t: _entity_ref_list_contains(refs, t, ref_qn),
        f"'{ref_qn}'",
        timeout_seconds,
    )


@then(
    'the "{type_name}" entity named "{name}" has an output of type "{ref_type}" named "{ref_name}" within {timeout_seconds:d} seconds'
)
def entity_named_has_output_named(
    context: MinifiTestContext, type_name: str, name: str, ref_type: str, ref_name: str, timeout_seconds: int
):
    """For outputs whose qualifiedName embeds a UUID, e.g. the minifi_queue entities."""
    _wait_for_ref_on_named_entity(
        context,
        type_name,
        name,
        "outputs",
        ref_type,
        lambda refs, t: _entity_ref_list_contains_named(refs, t, ref_name),
        f"named '{ref_name}'",
        timeout_seconds,
    )


@when('a file "{file_name}" with the content "{content}" is placed in "{directory}"')
def place_named_file_in_running_container(context: MinifiTestContext, file_name: str, content: str, directory: str):
    """Like the framework's step of the same kind, but with a given file name, so that the
    resulting fs_path qualifiedName is known. Written under a hidden name and renamed, so that
    GetFile never picks up a half-written file."""
    container = context.get_or_create_default_minifi_container()
    target = f"{directory}/{file_name}"
    hidden = f"{directory}/.{file_name}.tmp"
    command = f"mkdir -p {shlex.quote(directory)} && printf %s {shlex.quote(content)} > {shlex.quote(hidden)} && mv {shlex.quote(hidden)} {shlex.quote(target)}"
    exit_code, output = container.exec_run(f"sh -c {shlex.quote(command)}")
    assert exit_code == 0, f"Could not place '{target}' in the MiNiFi container: {output}"


@then(
    'a "{type_name}" entity for the RemoteProcessGroup "{rpg_name}" input port "{port_name}" exists in Atlas in namespace "{namespace}" within {timeout_seconds:d} seconds'
)
def s2s_input_port_entity_exists(
    context: MinifiTestContext, type_name: str, rpg_name: str, port_name: str, namespace: str, timeout_seconds: int
):
    """Assert the Site-to-Site port entity is keyed on the remote port's UUID (the RPG port's
    id, which the receiving instance shares) rather than the volatile transit URI. We resolve
    that id straight from the flow definition so we can spell the exact qualifiedName
    (<port-uuid>@<namespace>) - the value cross-instance stitching depends on."""
    qualified_name = _rpg_input_port_qn(context, rpg_name, port_name, namespace)
    atlas = _atlas(context)
    entity = atlas.wait_for_entity(type_name, qualified_name, float(timeout_seconds), context=context)
    assert entity is not None, (
        f"No {type_name} with qualifiedName '{qualified_name}' (RemoteProcessGroup '{rpg_name}' "
        f"input port '{port_name}') appeared within {timeout_seconds}s."
    )


def _rpg_input_port_qn(context: MinifiTestContext, rpg_name: str, port_name: str, namespace: str) -> str:
    flow_definition = context.get_or_create_default_minifi_container().flow_definition
    port_id = flow_definition.get_input_port_id_of_rpg(rpg_name, port_name)
    return f"{port_id}@{namespace}"


def _entity_name(atlas: AtlasServerContainer, type_name: str, qualified_name: str) -> str | None:
    entity = atlas.find_entity_by_qn(type_name, qualified_name)
    return None if entity is None else entity.get("attributes", {}).get("name")


@then(
    'the "{type_name}" entity for the RemoteProcessGroup "{rpg_name}" input port "{port_name}" in namespace "{namespace}" is named "{name}" within {timeout_seconds:d} seconds'
)
def s2s_input_port_entity_named(
    context: MinifiTestContext,
    type_name: str,
    rpg_name: str,
    port_name: str,
    namespace: str,
    name: str,
    timeout_seconds: int,
):
    qualified_name = _rpg_input_port_qn(context, rpg_name, port_name, namespace)
    atlas = _atlas(context)
    last: list[object] = [None]

    def _named() -> bool:
        last[0] = _entity_name(atlas, type_name, qualified_name)
        return last[0] == name

    ok = wait_for_condition(
        condition=_named, timeout_seconds=float(timeout_seconds), bail_condition=lambda: False, context=context
    )
    assert ok, (
        f"{type_name}('{qualified_name}') is not named '{name}' within {timeout_seconds}s, it is named '{last[0]}'."
    )


@then(
    'the "{type_name}" entity for the RemoteProcessGroup "{rpg_name}" input port "{port_name}" in namespace "{namespace}" is still named "{name}" after {seconds:d} seconds'
)
def s2s_input_port_entity_still_named(
    context: MinifiTestContext, type_name: str, rpg_name: str, port_name: str, namespace: str, name: str, seconds: int
):
    qualified_name = _rpg_input_port_qn(context, rpg_name, port_name, namespace)
    time.sleep(seconds)
    actual = _entity_name(_atlas(context), type_name, qualified_name)
    assert actual == name, (
        f"{type_name}('{qualified_name}') was renamed back to '{actual}' instead of staying '{name}'."
    )


@when(
    'the "{type_name}" entity for the RemoteProcessGroup "{rpg_name}" input port "{port_name}" in namespace "{namespace}" is renamed to "{name}" in Atlas'
)
def rename_s2s_input_port_entity(
    context: MinifiTestContext, type_name: str, rpg_name: str, port_name: str, namespace: str, name: str
):
    """Stands in for the receiving NiFi's reporting task renaming its port."""
    qualified_name = _rpg_input_port_qn(context, rpg_name, port_name, namespace)
    assert _atlas(context).set_entity_name(type_name, qualified_name, name), (
        f"Could not rename {type_name}('{qualified_name}')."
    )
