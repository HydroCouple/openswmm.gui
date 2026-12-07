# Copyright (c) 2026 Caleb Buahin. All rights reserved.
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(OpenSWMMParticipantsExtension VERSION 1.0.0 LANGUAGES CXX)
find_package(OpenSWMMVisSdk 1.13 CONFIG REQUIRED)
openswmmvis_add_extension(participants_example
    ID org.openswmm.participants-example CAPTION "Run participant example"
    VERSION "${PROJECT_VERSION}" VENDOR "OpenSWMM" LICENSE "GPL-3.0-or-later"
    SOURCES extension.cpp)
