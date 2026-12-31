add_library(maior_util STATIC
  util/fold.cpp
  util/json.cpp
  util/json_value.cpp
  util/siphash.cpp
  util/utf8.cpp
  util/web_origin.cpp
)
target_include_directories(maior_util PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_util PRIVATE maior_warnings)

add_library(maior_tree STATIC
  tree/builder.cpp
  tree/mount.cpp
  tree/prune.cpp
  tree/tree.cpp
)
target_include_directories(maior_tree PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_tree PRIVATE maior_warnings)

add_library(maior_treemap STATIC treemap/squarified.cpp)
target_include_directories(maior_treemap PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_treemap PRIVATE maior_warnings)

add_library(maior_query STATIC
  query/breakdown.cpp
  query/groups.cpp
  query/metric.cpp
  query/node.cpp
  query/search.cpp
  query/treemap.cpp
)
target_include_directories(maior_query PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_query PUBLIC maior_tree maior_treemap
                      PRIVATE maior_util maior_warnings)

add_library(maior_toml INTERFACE)
target_include_directories(maior_toml SYSTEM INTERFACE ${PROJECT_SOURCE_DIR}/third_party/tomlplusplus)

# Precedence ties go by this order.
set(rule_files developer-tools.toml claude.toml jetbrains.toml jetbrains-internal.toml)
if(APPLE)
  list(PREPEND rule_files macos.toml)
elseif(WIN32)
  list(PREPEND rule_files windows.toml)
else()
  list(PREPEND rule_files linux.toml)
endif()
list(TRANSFORM rule_files PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/rules/builtin/")
list(JOIN rule_files "|" rule_files_arg)
set(MAIOR_RULES_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/builtin_rules.cpp")
add_custom_command(
  OUTPUT "${MAIOR_RULES_SOURCE}"
  COMMAND ${CMAKE_COMMAND} "-DFILES=${rule_files_arg}" "-DOUTPUT=${MAIOR_RULES_SOURCE}"
          -P "${PROJECT_SOURCE_DIR}/cmake/embed_rules.cmake"
  DEPENDS ${rule_files} "${PROJECT_SOURCE_DIR}/cmake/embed_rules.cmake"
  COMMENT "Embedding the built-in rules"
  VERBATIM
)

add_library(maior_rules STATIC
  rules/catalog.cpp
  rules/conditions.cpp
  rules/entities.cpp
  rules/index.cpp
  rules/matcher.cpp
  rules/model.cpp
  rules/pattern.cpp
  rules/probe_read.cpp
  rules/rule_set.cpp
  rules/scope.cpp
  rules/settings.cpp
  rules/template.cpp
  rules/toml_read.cpp
  "${MAIOR_RULES_SOURCE}"
)
target_include_directories(maior_rules PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_rules PUBLIC maior_tree PRIVATE maior_scan maior_toml maior_util maior_warnings)

add_library(maior_ssh STATIC
  ssh/checks.cpp
  ssh/child.cpp
  ssh/host_list.cpp
  ssh/install.cpp
  ssh/remote_command.cpp
)
target_include_directories(maior_ssh PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(maior_ssh PRIVATE MAIOR_VERSION="${MAIOR_VERSION}")
target_link_libraries(maior_ssh PUBLIC maior_scan maior_util PRIVATE maior_warnings)

add_library(maior_api STATIC
  api/access.cpp
  api/api.cpp
  api/delete_body.cpp
  api/json_body.cpp
  api/params.cpp
  api/rules_body.cpp
  api/set_parts.cpp
  api/search_body.cpp
  api/source_body.cpp
  api/static_files.cpp
  api/status_body.cpp
  api/tree_body.cpp
)
target_include_directories(maior_api PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_api PUBLIC maior_query maior_rules maior_store maior_util
                      PRIVATE maior_ssh maior_warnings)

add_library(maior_httplib INTERFACE)
target_include_directories(maior_httplib SYSTEM INTERFACE
  ${PROJECT_SOURCE_DIR}/third_party/cpp-httplib)

add_library(maior_http STATIC http/server.cpp)
# The client of the Unix socket forward of an SSH host. Windows uses a private stream.
if(WIN32)
  target_sources(maior_http PRIVATE http/unix_client_windows.cpp)
else()
  target_sources(maior_http PRIVATE http/unix_client.cpp)
endif()
target_include_directories(maior_http PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_http PUBLIC maior_api PRIVATE maior_httplib maior_warnings)

add_library(maior_scan STATIC
  scan/cross.cpp
  scan/os.cpp
  scan/records.cpp
  scan/scan.cpp
  scan/thread_pool.cpp
  scan/timing.cpp
  scan/track.cpp
  scan/walk.cpp
)
if(NOT WIN32)
  target_sources(maior_scan PRIVATE scan/posix.cpp scan/posix_process.cpp scan/posix_session.cpp)
endif()
if(APPLE)
  target_sources(maior_scan PRIVATE scan/attr_buffer.cpp scan/macos.cpp scan/macos_alert.cpp)
  target_link_libraries(maior_scan PUBLIC "-framework CoreFoundation")
elseif(WIN32)
  target_sources(maior_scan PRIVATE
    scan/windows_rule_paths.cpp
    scan/windows.cpp scan/windows_links.cpp scan/windows_alert.cpp scan/windows_process.cpp scan/windows_session.cpp)
  target_sources(maior_scan PRIVATE mft/protocol.cpp scan/windows_mft_pipe.cpp scan/windows_mft_client.cpp)
  add_library(maior_ntfs_records STATIC mft/ntfs.cpp mft/reader.cpp mft/catalog.cpp scan/windows_mft_scope.cpp)
  target_link_libraries(maior_ntfs_records PUBLIC maior_scan PRIVATE maior_warnings)
  add_executable(maior-ntfs WIN32 scan/windows_mft_reader.cpp)
  target_link_libraries(maior-ntfs PRIVATE maior_ntfs_records maior_warnings)
  maior_program(maior-ntfs)
  # mincore: the interrupt time clocks of Windows 10.
  target_link_libraries(maior_scan PUBLIC ntdll shell32 ole32 ws2_32 mincore advapi32 comctl32 user32)
else()
  target_sources(maior_scan PRIVATE scan/linux.cpp)
endif()
target_include_directories(maior_scan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_scan PUBLIC maior_util PRIVATE maior_warnings)

add_library(maior_store STATIC
  store/protected_paths.cpp
  store/shape.cpp
  store/shape_map.cpp
)
target_include_directories(maior_store PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_store PUBLIC maior_tree maior_treemap maior_scan maior_util
                      PRIVATE maior_warnings)

add_library(maior_removal STATIC
  removal/channel.cpp
  removal/confirm_relay.cpp
  removal/delete_set.cpp
  removal/dialog.cpp
  removal/protection.cpp
  removal/question_json.cpp
  removal/remove.cpp
  removal/serial_confirmation.cpp
  removal/set_folders.cpp
  removal/target.cpp
)
target_include_directories(maior_removal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_removal PUBLIC maior_scan maior_util PRIVATE maior_warnings)

set(MAIOR_WEB_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/web_assets.cpp")
set(web_dist "")
set(web_built "")
if(MAIOR_WEB_DIST)
  set(web_dist "${MAIOR_WEB_DIST}")
  file(GLOB_RECURSE web_built CONFIGURE_DEPENDS "${web_dist}/*")
elseif(MAIOR_WEB)
  set(web "${PROJECT_SOURCE_DIR}/web")
  set(web_dist "${PROJECT_BINARY_DIR}/web/dist")
  set(web_built "${PROJECT_BINARY_DIR}/web/built.stamp")
  # The stamp is inside node_modules, so a removed node_modules installs again.
  set(web_installed "${web}/node_modules/.maior-installed")
  cmake_path(GET MAIOR_NODE PARENT_PATH node_dir)
  set(pnpm ${CMAKE_COMMAND} -E env --modify "PATH=path_list_prepend:${node_dir}" "${MAIOR_PNPM}")

  add_custom_command(
    OUTPUT "${web_installed}"
    COMMAND ${pnpm} install --frozen-lockfile
    COMMAND ${CMAKE_COMMAND} -E touch "${web_installed}"
    DEPENDS "${web}/package.json" "${web}/pnpm-lock.yaml"
    WORKING_DIRECTORY "${web}"
    COMMENT "pnpm install (web)"
    VERBATIM
  )

  file(GLOB_RECURSE web_sources CONFIGURE_DEPENDS "${web}/src/*" "${web}/public/*" "${web}/mock/*")
  # A removed or renamed source changes this list and so builds the UI again.
  set(web_source_list "${PROJECT_BINARY_DIR}/web/sources.txt")
  file(CONFIGURE OUTPUT "${web_source_list}" CONTENT "${web_sources}")
  add_custom_command(
    OUTPUT "${web_built}"
    COMMAND ${pnpm} build --outDir "${web_dist}"
    COMMAND ${CMAKE_COMMAND} -E touch "${web_built}"
    DEPENDS ${web_sources} "${web_source_list}" "${web_installed}"
            "${web}/index.html" "${web}/vite.config.ts" "${web}/tsconfig.json"
    WORKING_DIRECTORY "${web}"
    COMMENT "pnpm build (web)"
    VERBATIM
  )
endif()

include("${PROJECT_SOURCE_DIR}/cmake/linux-hosts.cmake")

add_custom_command(
  OUTPUT "${MAIOR_WEB_SOURCE}"
  COMMAND ${CMAKE_COMMAND} "-DDIST=${web_dist}" "-DOUTPUT=${MAIOR_WEB_SOURCE}"
          -P "${PROJECT_SOURCE_DIR}/cmake/embed_web.cmake"
  DEPENDS ${web_built} "${PROJECT_SOURCE_DIR}/cmake/embed_web.cmake"
  COMMENT "Embedding the web UI"
  VERBATIM
)

add_library(maior_server STATIC
  server/agent_review.cpp
  server/delete_job.cpp
  server/delete_log.cpp
  server/guided_pass.cpp
  server/last_scan.cpp
  server/live_folder.cpp
  server/live_items.cpp
  server/live_map.cpp
  server/live_tracker.cpp
  server/map_server.cpp
  server/mount_scan.cpp
  server/quick_pass.cpp
  server/rule_files.cpp
  server/rule_work.cpp
  server/scan_estimate.cpp
  server/scan_tree.cpp
  server/service.cpp
  server/set_store.cpp
  server/set_file.cpp
  server/set_job.cpp
  server/ssh_sources.cpp
  server/ssh_stream.cpp
  server/ssh_tunnel.cpp
  server/state_file.cpp
  server/system.cpp
  server/token_file.cpp
  "${MAIOR_WEB_SOURCE}"
)
if(WIN32)
  target_sources(maior_server PRIVATE server/ssh_pipe.cpp)
endif()
target_include_directories(maior_server PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_server
  PUBLIC maior_http maior_api maior_removal maior_scan maior_store maior_tree
  PRIVATE maior_ssh maior_warnings)

add_library(maior_cli STATIC
  cli/args.cpp
  cli/report.cpp
  cli/ssh.cpp
  cli/summary.cpp
  cli/summary_json.cpp
)
target_include_directories(maior_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(maior_cli PRIVATE MAIOR_VERSION="${MAIOR_VERSION}")
target_link_libraries(maior_cli PUBLIC maior_removal maior_scan maior_ssh maior_util
                      PRIVATE maior_warnings)

add_library(maior_bench STATIC
  bench/bench.cpp
  bench/report.cpp
  bench/tools.cpp
)
target_include_directories(maior_bench PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(maior_bench PUBLIC maior_cli PRIVATE maior_warnings)

add_library(maior_runner STATIC
  runner/bench_report.cpp
  runner/client.cpp
  runner/lock.cpp
  runner/paths.cpp
  runner/probe.cpp
  runner/protocol.cpp
  runner/serve.cpp
)
target_include_directories(maior_runner PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(maior_runner PRIVATE MAIOR_VERSION="${MAIOR_VERSION}")
target_link_libraries(maior_runner PUBLIC maior_bench PRIVATE maior_warnings)

set(MAIOR_COMMIT "" CACHE STRING "Commit that the runner reports; set by install-runner.sh")
# The runner is off on Windows (os::kFeatures.runner), and its lock and state files need file
# modes: the program is not built there.
if(NOT WIN32)
  add_executable(maior-runner runner/main.cpp)
  target_link_libraries(maior-runner PRIVATE maior_runner maior_warnings)
  if(MAIOR_COMMIT)
    target_compile_definitions(maior-runner PRIVATE MAIOR_COMMIT="${MAIOR_COMMIT}")
  endif()
endif()

add_library(maior_sessions STATIC cli/session.cpp cli/session_command.cpp cli/review_command.cpp)
target_link_libraries(maior_sessions PUBLIC maior_server PRIVATE maior_warnings)

add_executable(maior cli/main.cpp cli/runner_command.cpp cli/serve_command.cpp)
target_link_libraries(maior PRIVATE maior_runner maior_server maior_sessions maior_warnings)
if(WIN32)
  set(reader_stamp "${CMAKE_CURRENT_BINARY_DIR}/maior_reader_sha256.h")
  set(stamp_script "${PROJECT_SOURCE_DIR}/cmake/ntfs-hash.cmake")
  add_custom_command(OUTPUT "${reader_stamp}"
    COMMAND "${CMAKE_COMMAND}" "-DREADER=$<TARGET_FILE:maior-ntfs>" "-DOUTPUT=${reader_stamp}" -P "${stamp_script}"
    DEPENDS maior-ntfs "${stamp_script}" VERBATIM)
  target_sources(maior PRIVATE "${reader_stamp}")
  target_include_directories(maior PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(maior_scan PUBLIC bcrypt)
endif()

if(MAIOR_WINDOWS_DESKTOP)
  include("${PROJECT_SOURCE_DIR}/cmake/windows-desktop.cmake")
endif()

if(MAIOR_LINUX_DESKTOP)
  configure_file("${PROJECT_SOURCE_DIR}/desktop/linux/atlas-maior" "${CMAKE_CURRENT_BINARY_DIR}/atlas-maior"
    @ONLY NEWLINE_STYLE UNIX
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
  configure_file("${PROJECT_SOURCE_DIR}/docs/brand/icon/light/atlas-light-128.png"
                 "${CMAKE_CURRENT_BINARY_DIR}/atlas-maior.png" COPYONLY)
endif()

# The benchmark compares with du and other tools of macOS and Linux, run by /bin/sh: not on
# Windows yet.
if(NOT WIN32)
  add_executable(maior-bench bench/main.cpp)
  target_link_libraries(maior-bench PRIVATE maior_runner maior_warnings)
endif()

foreach(program IN ITEMS maior maior-runner maior-bench)
  if(TARGET ${program})
    maior_program(${program})
  endif()
endforeach()
