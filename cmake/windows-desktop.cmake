# Windows-only. The ordinary CLI does not need the SDK or a web runtime.
set(webview_version 1.0.4443.33)
set(webview_hash a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b)
set(webview_package "microsoft.web.webview2.${webview_version}.nupkg")
set(MAIOR_WEBVIEW2_PACKAGE "${PROJECT_SOURCE_DIR}/build/dependencies/${webview_package}"
    CACHE FILEPATH "Pinned Microsoft.Web.WebView2 NuGet package for an offline build")
if(NOT EXISTS "${MAIOR_WEBVIEW2_PACKAGE}")
  file(DOWNLOAD
    "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${webview_version}/${webview_package}"
    "${MAIOR_WEBVIEW2_PACKAGE}" EXPECTED_HASH "SHA256=${webview_hash}"
    TLS_VERIFY ON TIMEOUT 120)
endif()
file(SHA256 "${MAIOR_WEBVIEW2_PACKAGE}" downloaded)
if(NOT downloaded STREQUAL webview_hash)
  message(FATAL_ERROR "Wrong WebView2 SDK. Expected Microsoft.Web.WebView2 ${webview_version}.")
endif()
set(sdk "${PROJECT_BINARY_DIR}/_deps/webview2-${webview_version}")
file(ARCHIVE_EXTRACT INPUT "${MAIOR_WEBVIEW2_PACKAGE}" DESTINATION "${sdk}"
     PATTERNS "build/native/include/*" "build/native/x64/WebView2LoaderStatic.lib"
              "LICENSE.txt" "NOTICE.txt")

add_library(maior_desktop STATIC
  scan/windows_desktop.cpp
  scan/windows_home.cpp
  scan/windows_map.cpp
  scan/windows_places.cpp
  scan/windows_places_paint.cpp
  scan/windows_recent.cpp
  scan/windows_webview.cpp)
target_include_directories(maior_desktop SYSTEM PUBLIC "${sdk}/build/native/include")
target_link_libraries(maior_desktop PUBLIC maior_scan maior_removal user32 ole32 shell32 shlwapi version
  comctl32 gdi32 dwmapi uxtheme
  "${sdk}/build/native/x64/WebView2LoaderStatic.lib" PRIVATE maior_warnings)

set(MAIOR_WIN_VERSION "0,0,0,0")
if(MAIOR_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
  set(MAIOR_WIN_VERSION "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},0")
endif()
configure_file("${PROJECT_SOURCE_DIR}/cmake/windows-version.rc.in"
               "${CMAKE_CURRENT_BINARY_DIR}/windows-version.rc" @ONLY)
add_executable(AtlasMaior WIN32 scan/windows_window.cpp
  "${PROJECT_SOURCE_DIR}/cmake/utf8.manifest" "${CMAKE_CURRENT_BINARY_DIR}/windows-version.rc")
target_link_libraries(AtlasMaior PRIVATE maior_desktop maior_warnings)
add_dependencies(AtlasMaior maior)
configure_file("${sdk}/LICENSE.txt" "${PROJECT_BINARY_DIR}/licenses/WebView2-LICENSE.txt" COPYONLY)
configure_file("${sdk}/NOTICE.txt" "${PROJECT_BINARY_DIR}/licenses/WebView2-NOTICE.txt" COPYONLY)
