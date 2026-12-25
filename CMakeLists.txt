cmake_minimum_required(VERSION 3.21)

project(SprintSneakContextual VERSION 1.1 LANGUAGES CXX)

if(DEFINED ENV{SKYRIM_MODS_FOLDER} AND IS_DIRECTORY "$ENV{SKYRIM_MODS_FOLDER}")
    set(OUTPUT_FOLDER "$ENV{SKYRIM_MODS_FOLDER}/${PROJECT_NAME}")
endif()

set(BUILD_TESTS OFF CACHE BOOL "Build unit tests for CommonLibVR." FORCE)

add_subdirectory(
    ${CMAKE_CURRENT_SOURCE_DIR}/extern/CommonLibVR-ng
    ${CMAKE_BINARY_DIR}/_deps/CommonLibVR-ng-build
)

get_target_property(COMMONLIB_SRC_DIR CommonLibSSE SOURCE_DIR)

include(${COMMONLIB_SRC_DIR}/cmake/CommonLibSSE.cmake)

include(cmake/CollectFiles.cmake)
include(cmake/headerlist.cmake)
include(cmake/sourcelist.cmake)

add_commonlibsse_plugin(${PROJECT_NAME} SOURCES ${headers} ${sources})

target_include_directories(${PROJECT_NAME}
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/InputManagerAPI
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/TrueDirectionalMovementAPI
        ${CMAKE_CURRENT_SOURCE_DIR}/extern/Detours
)


target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23) 
# Recognition diagnostics (include/Diagnostics.h). The DEBUG macro of PCH.h is also set in Release.
target_compile_definitions(${PROJECT_NAME} PRIVATE $<$<CONFIG:Debug>:SSC_DIAGNOSTICS>)
target_precompile_headers(${PROJECT_NAME} PRIVATE include/PCH.h) 

include(cmake/detours.cmake)

if(DEFINED OUTPUT_FOLDER)
    set(DLL_FOLDER "${OUTPUT_FOLDER}/SKSE/Plugins")

    message(STATUS "SKSE plugin output folder: ${DLL_FOLDER}")

    add_custom_command(
        TARGET "${PROJECT_NAME}"
        POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${DLL_FOLDER}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${DLL_FOLDER}/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
        VERBATIM
    )
endif()

# Standalone unit tests for the SprintIntent and SprintDirection state machines (standard library only, no CommonLib).
option(SSC_BUILD_TESTS "Build the state machine unit tests" OFF)
if(SSC_BUILD_TESTS)
    add_executable(SprintIntentTests tests/SprintIntentTests.cpp)
    target_include_directories(SprintIntentTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_features(SprintIntentTests PRIVATE cxx_std_23)

    add_executable(SprintDirectionTests tests/SprintDirectionTests.cpp)
    target_include_directories(SprintDirectionTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_features(SprintDirectionTests PRIVATE cxx_std_23)
endif()
