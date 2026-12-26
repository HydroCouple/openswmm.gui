# Copyright (c) 2026 Caleb Buahin. All rights reserved.
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(OpenSWMMEngineExtension VERSION 1.0.0 LANGUAGES CXX)
find_package(OpenSWMMVisSdk 1.13 CONFIG REQUIRED)
# REQUIRES_ENGINE_ABI checks the SDK's engine headers against its manifest and links
# OpenSWMMVis::Engine, which binds to the engine image the host has already loaded.
openswmmvis_add_extension(engine_example
    ID org.openswmm.engine-example CAPTION "Engine example"
    VERSION "${PROJECT_VERSION}" VENDOR "OpenSWMM" LICENSE "GPL-3.0-or-later"
    SOURCES extension.cpp REQUIRES_ENGINE_ABI)
