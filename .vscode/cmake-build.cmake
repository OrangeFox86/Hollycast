#[[
    Runs an initial configure if needed, then runs the build.
    Skipping configure on incremental builds saves a significant amount of time.
]]

cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED PRESET OR NOT DEFINED BINARY_DIR)
    message(FATAL_ERROR "PRESET and BINARY_DIR are required")
endif()

get_filename_component(source_dir "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# CMakeUserPresets.json defines presets such as 'default' which we expect caller to pass for the PRESET argument.
if(NOT EXISTS "${source_dir}/CMakeUserPresets.json")
    message(FATAL_ERROR "CMakeUserPresets.json is missing. Run the VS Code task 'Copy CMakeUserPresets.json' first.")
endif()

# Run configure only if certain well-known files are not present
if(NOT EXISTS "${source_dir}/${BINARY_DIR}/CMakeCache.txt"
        OR NOT EXISTS "${source_dir}/${BINARY_DIR}/cmake_install.cmake")
    execute_process(COMMAND "${CMAKE_COMMAND}" --preset "${PRESET}"
        WORKING_DIRECTORY "${source_dir}" COMMAND_ERROR_IS_FATAL ANY)
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" --build --preset "${PRESET}"
    WORKING_DIRECTORY "${source_dir}" COMMAND_ERROR_IS_FATAL ANY)
