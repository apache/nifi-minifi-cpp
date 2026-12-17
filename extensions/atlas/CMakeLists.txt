# SPDX-License-Identifier: Apache-2.0
# SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
# SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

if (NOT (ENABLE_ALL OR MINIFI_EXTENSION_ATLAS))
    return()
endif()

include(${CMAKE_SOURCE_DIR}/extensions/ExtensionHeader.txt)

file(GLOB SOURCES "*.cpp")

add_minifi_library(minifi-atlas SHARED ${SOURCES})
target_include_directories(minifi-atlas PUBLIC ${CMAKE_SOURCE_DIR}/extensions/atlas)

target_link_libraries(minifi-atlas ${LIBMINIFI})

register_extension(minifi-atlas "ATLAS EXTENSIONS" ATLAS-EXTENSIONS "This enables Apache Atlas lineage reporting support" "extensions/atlas/tests")
