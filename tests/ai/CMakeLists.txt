# No network: the wire formats talk to a stand-in server on this computer.
find_package(Qt6 REQUIRED COMPONENTS Test)
get_filename_component(_ai_output "${CMAKE_CURRENT_SOURCE_DIR}/../output/ai" ABSOLUTE)
foreach(_test connections client system_store)
    add_executable(test_ai_${_test} test_ai_${_test}.cpp)
    set_target_properties(test_ai_${_test} PROPERTIES AUTOMOC ON)
    target_link_libraries(test_ai_${_test} PRIVATE openswmmvis_ai Qt6::Test)
    target_compile_definitions(test_ai_${_test} PRIVATE
        AI_DATA_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/data"
        AI_OUTPUT_DIRECTORY="${_ai_output}")
    add_test(NAME test_ai_${_test} COMMAND test_ai_${_test})
    set_tests_properties(test_ai_${_test} PROPERTIES LABELS "gui;ai" TIMEOUT 60)
endforeach()

# Preferences → AI providers, with the theme it takes its colors from.
find_package(Qt6 REQUIRED COMPONENTS Widgets)
get_filename_component(_ai_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_executable(test_ai_providers_page test_ai_providers_page.cpp
    "${_ai_root}/include/ui/dialogs/aiproviderspage.h"
    "${_ai_root}/src/ui/dialogs/aiproviderspage.cpp"
    "${_ai_root}/include/ui/theme/thememanager.h"
    "${_ai_root}/src/ui/theme/thememanager.cpp"
    "${_ai_root}/include/ui/theme/chromestyle.h"
    "${_ai_root}/src/ui/theme/chromestyle.cpp")
if(APPLE)
    target_sources(test_ai_providers_page PRIVATE "${_ai_root}/src/platform/systemaccessibility.mm")
    target_link_libraries(test_ai_providers_page PRIVATE "-framework AppKit")
else()
    target_sources(test_ai_providers_page PRIVATE "${_ai_root}/src/platform/systemaccessibility.cpp")
endif()
set_target_properties(test_ai_providers_page PROPERTIES AUTOMOC ON)
target_link_libraries(test_ai_providers_page PRIVATE openswmmvis_ai Qt6::Widgets Qt6::Test)
target_compile_definitions(test_ai_providers_page PRIVATE AI_OUTPUT_DIRECTORY="${_ai_output}")
add_test(NAME test_ai_providers_page COMMAND test_ai_providers_page)
set_tests_properties(test_ai_providers_page PROPERTIES LABELS "gui;ai" TIMEOUT 60
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
