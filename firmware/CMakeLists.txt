cmake_minimum_required(VERSION 3.16)

# Version = short commit (+ "-dirty" with uncommitted changes), the same in local and GitHub builds,
# so homepi can tell whether the Tab5 runs the latest release (not git describe: tags would change it)
execute_process(COMMAND git rev-parse --short=7 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE TAB5_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE TAB5_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT TAB5_COMMIT AND EXISTS ${CMAKE_CURRENT_LIST_DIR}/version.txt)
    # GitHub Actions writes it: git may refuse the checkout inside the build container
    file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/version.txt TAB5_COMMIT LIMIT_COUNT 1)
endif()
if(NOT TAB5_COMMIT)
    set(TAB5_COMMIT "unknown")
endif()
if(TAB5_DIRTY)
    set(PROJECT_VER "${TAB5_COMMIT}-dirty")
else()
    set(PROJECT_VER "${TAB5_COMMIT}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(tab5)
