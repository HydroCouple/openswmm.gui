# Connections to AI providers: secret storage, connection settings and the vendors' wire formats.
# Qt Core, Network and QtKeychain only, so its tests build without the rest of SWMMVis.
find_package(Qt6 REQUIRED COMPONENTS Core Network)
include("${CMAKE_CURRENT_LIST_DIR}/FetchQtKeychain.cmake")
add_library(openswmmvis_ai STATIC
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/aiclient.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/aiconnection.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/aiconnections.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/aimessage.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/aiwire.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/credentialstore.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/sseparser.h"
    "${CMAKE_CURRENT_LIST_DIR}/../include/ai/systemcredentialstore.h"
    "${CMAKE_CURRENT_LIST_DIR}/../src/ai/aiclient.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/ai/aiconnection.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/ai/aiconnections.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/ai/aiwire.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/ai/sseparser.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../src/ai/systemcredentialstore.cpp")
set_target_properties(openswmmvis_ai PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)
target_compile_features(openswmmvis_ai PUBLIC cxx_std_20)
target_include_directories(openswmmvis_ai PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../include")
target_link_libraries(openswmmvis_ai PUBLIC Qt6::Core Qt6::Network PRIVATE qt6keychain)
