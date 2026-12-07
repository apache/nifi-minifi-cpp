# SPDX-License-Identifier: Apache-2.0
# SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
# SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

file(GLOB ATLAS_TESTS "*.cpp")

SET(ATLAS_TEST_COUNT 0)
FOREACH(testfile ${ATLAS_TESTS})
    get_filename_component(testfilename "${testfile}" NAME_WE)
    add_minifi_executable("${testfilename}" "${testfile}")
    target_include_directories(${testfilename} PRIVATE BEFORE "${CMAKE_SOURCE_DIR}/extensions/atlas")
    target_include_directories(${testfilename} BEFORE PRIVATE "${CIVETWEB_INCLUDE_DIRS}")
    target_compile_definitions(${testfilename} PRIVATE "MINIFI_EXTENSION_GROUP_NAME=org.apache.nifi.minifi.test")

    createTests("${testfilename}")
    target_link_libraries(${testfilename} Catch2WithMain civetweb::civetweb-cpp minifi-atlas)
    MATH(EXPR ATLAS_TEST_COUNT "${ATLAS_TEST_COUNT}+1")
    add_test(NAME "${testfilename}" COMMAND "${testfilename}" WORKING_DIRECTORY ${TEST_DIR})
    set_tests_properties("${testfilename}" PROPERTIES LABELS "atlas;memchecked")
ENDFOREACH()
message("-- Finished building ${ATLAS_TEST_COUNT} Atlas related test file(s)...")
