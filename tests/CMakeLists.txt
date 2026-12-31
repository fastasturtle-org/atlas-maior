include(FetchContent)
FetchContent_Declare(Catch2
  URL https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.1.tar.gz
  URL_HASH SHA256=d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d
  SYSTEM
)
FetchContent_MakeAvailable(Catch2)
list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)

add_library(maior_test_support STATIC
  support/files.cpp
  support/fixture.cpp
  support/ports.cpp
  support/temp_dir.cpp
)
target_include_directories(maior_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# run_command knows the binary, to keep it out of the real home.
target_compile_definitions(maior_test_support PRIVATE MAIOR_BINARY="$<TARGET_FILE:maior>")
target_link_libraries(maior_test_support PRIVATE maior_httplib maior_warnings)

# One label per binary. A binary whose tests start threads has the label "threads": the tsan
# preset runs only those.
function(maior_add_tests name)
  cmake_parse_arguments(ARG "" "LABEL" "SOURCES;LIBRARIES" ${ARGN})
  add_executable(${name} ${ARG_SOURCES})
  maior_program(${name})
  target_link_libraries(${name} PRIVATE
    ${ARG_LIBRARIES} maior_test_support maior_warnings Catch2::Catch2WithMain)
  # Tests tagged [macos], [linux] or [windows] need that system (its rule group, its file times);
  # tests tagged [posix] need macOS or Linux (file modes, signals, POSIX tools).
  if(APPLE)
    set(spec "~[linux]~[windows]")
  elseif(WIN32)
    set(spec "~[macos]~[linux]~[posix]")
  else()
    set(spec "~[macos]~[windows]")
  endif()
  catch_discover_tests(${name} TEST_SPEC "${spec}" DISCOVERY_MODE PRE_TEST
                       PROPERTIES LABELS "${ARG_LABEL}")
endfunction()

add_library(maior_test_trees STATIC support/sample_tree.cpp)
target_include_directories(maior_test_trees PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_test_trees PUBLIC maior_tree PRIVATE maior_warnings)

maior_add_tests(tree_tests
  LABEL tree
  SOURCES tree/mount_test.cpp tree/prune_test.cpp tree/tree_test.cpp
  LIBRARIES maior_test_trees
)

maior_add_tests(treemap_tests
  LABEL treemap
  SOURCES treemap/squarified_test.cpp
  LIBRARIES maior_treemap
)

maior_add_tests(query_tests
  LABEL query
  SOURCES
    query/age_test.cpp
    query/breakdown_test.cpp
    query/groups_test.cpp
    query/node_test.cpp
    query/search_test.cpp
    query/treemap_test.cpp
  LIBRARIES maior_query maior_test_trees
)

maior_add_tests(api_tests
  LABEL threads
  SOURCES
    api/api_test.cpp
    api/golden_test.cpp
    api/rules_api_test.cpp
    api/search_api_test.cpp
    api/set_api_test.cpp
    api/set_map_test.cpp
    rules/rule_trees.cpp
  LIBRARIES maior_api maior_test_trees
)

maior_add_tests(http_tests
  LABEL threads
  SOURCES http/server_test.cpp
  LIBRARIES maior_http maior_httplib
)

maior_add_tests(server_tests
  LABEL threads
  SOURCES
    server/delete_log_test.cpp
    server/guided_pass_test.cpp
    server/last_scan_test.cpp
    server/live_map_test.cpp
    server/map_server_test.cpp
    server/mount_scan_test.cpp
    server/scan_estimate_test.cpp
    server/scan_tree_test.cpp
    server/service_test.cpp
    server/service_start_test.cpp
    server/set_file_test.cpp
    server/set_store_test.cpp
    server/ssh_stream_start_test.cpp
    server/token_file_test.cpp
  LIBRARIES maior_server maior_httplib maior_test_trees
)
add_executable(set_writer tools/set_writer.cpp)
maior_program(set_writer)
target_link_libraries(set_writer PRIVATE maior_server maior_warnings)
add_dependencies(server_tests set_writer)
target_compile_definitions(server_tests PRIVATE MAIOR_WEB=$<BOOL:${MAIOR_WEB}>
  SET_WRITER="$<TARGET_FILE:set_writer>")

add_executable(fake-ssh-install ssh/fake_install.cpp)
maior_program(fake-ssh-install)
target_link_libraries(fake-ssh-install PRIVATE maior_warnings)
maior_add_tests(ssh_tests
  LABEL server
  SOURCES ssh/checks_test.cpp ssh/install_test.cpp
  LIBRARIES maior_server maior_ssh
)
target_compile_definitions(ssh_tests PRIVATE FAKE_SSH_INSTALL="$<TARGET_FILE:fake-ssh-install>")
add_dependencies(ssh_tests fake-ssh-install)

if(WIN32)
  add_executable(fake-ssh-stream tools/fake_ssh_stream.cpp)
  maior_program(fake-ssh-stream)
  target_link_libraries(fake-ssh-stream PRIVATE maior_server maior_ssh maior_test_support maior_warnings)
  maior_add_tests(ssh_stream_tests
    LABEL threads
    SOURCES server/ssh_stream_test.cpp server/windows_hosts_test.cpp
    LIBRARIES maior_server maior_ssh maior_httplib
  )
  target_compile_definitions(ssh_stream_tests PRIVATE FAKE_SSH_STREAM="$<TARGET_FILE:fake-ssh-stream>")
  add_dependencies(ssh_stream_tests fake-ssh-stream)
else()
  add_executable(fake-ssh tools/fake_ssh.cpp)
  maior_add_tests(ssh_source_tests
    LABEL threads
    SOURCES server/ssh_source_test.cpp
    LIBRARIES maior_server maior_ssh maior_httplib maior_test_trees
  )
  target_compile_definitions(ssh_source_tests PRIVATE
    FAKE_SSH="$<TARGET_FILE:fake-ssh>" MAIOR_BINARY="$<TARGET_FILE:maior>")
  add_dependencies(ssh_source_tests fake-ssh maior)
endif()

maior_add_tests(delete_tests
  LABEL threads
  SOURCES server/delete_test.cpp
  LIBRARIES maior_server
)

maior_add_tests(agent_review_tests
  LABEL threads
  SOURCES server/agent_review_test.cpp
  LIBRARIES maior_server
)

maior_add_tests(set_delete_tests
  LABEL threads
  SOURCES server/set_delete_test.cpp
  LIBRARIES maior_server
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Exercise the real scanner and removal with synthetic mount metadata, without mounting anything.
  foreach(binary IN ITEMS delete_tests server_tests ssh_source_tests)
    target_sources(${binary} PRIVATE support/linux_mount.cpp)
    target_link_options(${binary} PRIVATE LINKER:--wrap=statx)
  endforeach()
  target_sources(delete_tests PRIVATE server/linux_mount_test.cpp)
endif()

maior_add_tests(rules_service_tests
  LABEL threads
  SOURCES server/rules_service_test.cpp
  LIBRARIES maior_server
)

maior_add_tests(search_thread_tests
  LABEL threads
  SOURCES server/search_swap_test.cpp
  LIBRARIES maior_server maior_test_trees
)

maior_add_tests(util_tests
  LABEL util
  SOURCES
    util/arg_reader_test.cpp
    util/buffer_test.cpp
    util/fd_test.cpp
    util/fold_test.cpp
    util/function_ref_test.cpp
    util/json_test.cpp
    util/json_value_test.cpp
    util/saturate_test.cpp
    util/unix_time_test.cpp
    util/utf8_test.cpp
    util/web_origin_test.cpp
  LIBRARIES maior_util
)

maior_add_tests(os_tests
  LABEL os
  SOURCES scan/process_test.cpp scan/statx_mount_test.cpp scan/timing_test.cpp
  LIBRARIES maior_scan
)
if(APPLE)
  target_sources(os_tests PRIVATE scan/attr_buffer_test.cpp scan/macos_test.cpp)
elseif(WIN32)
  target_sources(os_tests PRIVATE scan/windows_test.cpp)
  maior_add_tests(ntfs_tests
    LABEL scan
    SOURCES mft/ntfs_test.cpp mft/records.cpp mft/protocol_test.cpp
    LIBRARIES maior_ntfs_records
  )
else()
  target_sources(os_tests PRIVATE scan/linux_test.cpp)
endif()

maior_add_tests(scan_tests
  LABEL threads
  SOURCES
    scan/boundaries_test.cpp
    scan/cross_test.cpp
    scan/errors_test.cpp
    scan/file_mode_test.cpp
    scan/thread_pool_test.cpp
    scan/track_test.cpp
    scan/walk_test.cpp
  LIBRARIES maior_scan
)

maior_add_tests(removal_tests
  LABEL removal
  SOURCES
    removal/delete_set_test.cpp
    removal/dialog_test.cpp
    removal/protection_test.cpp
    removal/question_json_test.cpp
    removal/set_folders_test.cpp
  LIBRARIES maior_removal
)

maior_add_tests(confirm_tests
  LABEL threads
  SOURCES removal/channel_test.cpp removal/confirm_relay_test.cpp
  LIBRARIES maior_server
)
# Delete is off on Windows, and these tests make and read their trees with POSIX calls.
if(NOT WIN32)
  target_sources(removal_tests PRIVATE removal/remove_test.cpp removal/target_test.cpp)
endif()

maior_add_tests(session_tests
  LABEL threads
  SOURCES scan/session_test.cpp cli/session_command_test.cpp
  LIBRARIES maior_sessions maior_httplib
)
target_compile_definitions(session_tests PRIVATE MAIOR_BINARY="$<TARGET_FILE:maior>")
add_dependencies(session_tests maior)

if(MAIOR_WINDOWS_DESKTOP)
  maior_add_tests(desktop_tests
    LABEL threads
    SOURCES desktop/windows_test.cpp desktop/windows_recent_test.cpp desktop/windows_places_test.cpp
    LIBRARIES maior_desktop
  )
  set_target_properties(desktop_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/src")
  target_compile_definitions(desktop_tests PRIVATE MAIOR_BINARY="$<TARGET_FILE:maior>")
  add_dependencies(desktop_tests AtlasMaior)
endif()

if(MAIOR_LINUX_DESKTOP)
  set(linux_test /usr/bin/python3 -IB "${CMAKE_CURRENT_SOURCE_DIR}/desktop/linux_test.py"
                 "$<TARGET_FILE_DIR:maior>/atlas-maior")
  add_test(NAME linux_desktop_headless COMMAND ${linux_test} --headless)
  add_test(NAME linux_desktop_window COMMAND ${linux_test} --xvfb)
  set_tests_properties(linux_desktop_headless linux_desktop_window PROPERTIES TIMEOUT 120)
endif()

maior_add_tests(cli_tests
  LABEL threads
  SOURCES
    cli/args_test.cpp
    cli/confirm_channel_test.cpp
    cli/home_guard_test.cpp
    cli/report_test.cpp
    cli/runner_command_test.cpp
    cli/scan_command_test.cpp
    cli/serve_command_test.cpp
    cli/ssh_command_test.cpp
  LIBRARIES maior_runner maior_httplib
)
target_compile_definitions(cli_tests PRIVATE
  FAKE_SSH_INSTALL="$<TARGET_FILE:fake-ssh-install>"
  MAIOR_BINARY="$<TARGET_FILE:maior>" MAIOR_VERSION="${MAIOR_VERSION}")
add_dependencies(cli_tests maior fake-ssh-install)
if(WIN32)
  add_executable(fake-ssh-cli tools/fake_ssh_cli.cpp)
  target_link_libraries(fake-ssh-cli PRIVATE maior_warnings)
  target_compile_definitions(cli_tests PRIVATE FAKE_SSH_CLI="$<TARGET_FILE:fake-ssh-cli>")
  add_dependencies(cli_tests fake-ssh-cli)
endif()

maior_add_tests(bench_tests
  LABEL bench
  SOURCES bench/report_test.cpp bench/tools_test.cpp
  LIBRARIES maior_bench
)

# Not on Windows: there is no maior-runner there (src/CMakeLists.txt).
if(NOT WIN32)
  maior_add_tests(runner_tests
    LABEL threads
    SOURCES
      runner/bench_report_test.cpp
      runner/client_test.cpp
      runner/lock_test.cpp
      runner/probe_test.cpp
      runner/protocol_test.cpp
      runner/runner_env.cpp
      runner/serve_map_test.cpp
      runner/serve_test.cpp
    LIBRARIES maior_runner maior_httplib
  )
  target_compile_definitions(runner_tests PRIVATE
    MAIOR_RUNNER_BINARY="$<TARGET_FILE:maior-runner>" MAIOR_BINARY="$<TARGET_FILE:maior>")
  add_dependencies(runner_tests maior-runner maior)
endif()

set(EMBED_DIST "${CMAKE_CURRENT_BINARY_DIR}/embed_dist")
set(EMBED_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/embed_assets.cpp")
add_custom_command(
  OUTPUT "${EMBED_SOURCE}"
  COMMAND ${CMAKE_COMMAND} "-DOUT=${EMBED_DIST}" -P "${CMAKE_CURRENT_SOURCE_DIR}/embed/make_dist.cmake"
  COMMAND ${CMAKE_COMMAND} "-DDIST=${EMBED_DIST}" "-DOUTPUT=${EMBED_SOURCE}"
          -P "${PROJECT_SOURCE_DIR}/cmake/embed_web.cmake"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/embed/make_dist.cmake" "${PROJECT_SOURCE_DIR}/cmake/embed_web.cmake"
  VERBATIM
)
maior_add_tests(embed_tests
  LABEL server
  SOURCES embed/embed_test.cpp "${EMBED_SOURCE}"
)
target_include_directories(embed_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")

maior_add_tests(rules_tests
  LABEL rules
  SOURCES
    rules/claude_rules_test.cpp
    rules/builtin_test.cpp
    rules/entity_test.cpp
    rules/jetbrains_test.cpp
    rules/load_test.cpp
    rules/matcher_test.cpp
    rules/pattern_test.cpp
    rules/probe_test.cpp
    rules/reference_test.cpp
    rules/rule_trees.cpp
  LIBRARIES maior_rules maior_test_trees
)
if(WIN32)
  target_sources(rules_tests PRIVATE rules/windows_test.cpp)
endif()


# By hand: rules_bench "[.bench]" (also "[.folder]", "[.entity]"),
# MAIOR_RULES_BENCH_ROOT=<folder> rules_bench "[.real]", MAIOR_RULES_BENCH_DUMP=<file> "[.entity-dump]".
# It counts memory with malloc_size, which only macOS has.
if(APPLE)
  add_executable(rules_bench rules/matcher_bench.cpp rules/rule_trees.cpp)
  target_link_libraries(rules_bench PRIVATE
    maior_server maior_layout maior_test_support maior_test_trees maior_warnings
    Catch2::Catch2WithMain)
endif()

# Real file trees on disk from named presets (support/disk_tree.h), and a tool that makes them
# for checks by hand: maior-maketree --list.
add_library(maior_test_disk STATIC support/disk_presets.cpp support/disk_tree.cpp)
target_include_directories(maior_test_disk PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_test_disk PUBLIC maior_util maior_scan PRIVATE maior_warnings)

# The tool marks its folders with an extended attribute in the macOS API.
if(APPLE)
  add_executable(maior-maketree tools/maketree.cpp)
  target_link_libraries(maior-maketree PRIVATE maior_test_disk maior_util maior_warnings)
endif()

maior_add_tests(disk_tests
  LABEL threads
  SOURCES
    disk/maketree_test.cpp
    disk/rules_test.cpp
    disk/scan_test.cpp
    disk/search_test.cpp
    rules/rule_trees.cpp
  LIBRARIES maior_test_disk maior_server maior_test_trees
)

# A tree like a home folder at any size, in memory (support/synthetic_tree.h).
target_sources(maior_test_trees PRIVATE support/synthetic_tree.cpp)
target_link_libraries(maior_test_trees PRIVATE maior_util)
# By hand: query_tests "[.bench]".
target_sources(query_tests PRIVATE query/scale_bench.cpp)

# Tree layouts under test (docs/tree-layouts.md): a dump of a real tree, the candidates, the
# properties each must have, and layout-bench.
add_library(maior_layout STATIC
  layout/candidates.cpp
  layout/edge_trees.cpp
  layout/fields.cpp
  layout/stats.cpp
  layout/structure.cpp
  layout/tree_dump.cpp
)
target_include_directories(maior_layout PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_layout PUBLIC maior_query maior_rules maior_test_trees
                      PRIVATE maior_warnings)

maior_add_tests(layout_tests
  LABEL layout
  SOURCES layout/layout_test.cpp
  LIBRARIES maior_layout maior_test_disk maior_server
)

add_executable(layout-bench layout/bench_main.cpp layout/bench_run.cpp)
target_link_libraries(layout-bench PRIVATE
  maior_layout maior_server maior_bench maior_warnings)
maior_program(layout-bench)

maior_add_tests(store_tests
  LABEL store
  SOURCES store/shape_test.cpp
  LIBRARIES maior_store maior_test_trees
)

# Run shape-bench <nodes>... to benchmark synthetic trees.
add_executable(shape-bench store/shape_bench.cpp)
target_link_libraries(shape-bench PRIVATE maior_store maior_test_trees maior_test_support
                      maior_warnings)
maior_program(shape-bench)
