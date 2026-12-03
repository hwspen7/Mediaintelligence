# Script mode: keep the semicolon-separated Windows PATH out of MSBuild arguments.
if(DEFINED MEDIA_QT_DEPLOY_TOOL)
  unset(ENV{QT_PLUGIN_PATH})
  unset(ENV{QT_QPA_PLATFORM_PLUGIN_PATH})
  set(ENV{PATH} "${MEDIA_QT_BIN};$ENV{PATH}")
  execute_process(
    COMMAND "${MEDIA_QT_DEPLOY_TOOL}" "${MEDIA_QT_DEPLOY_MODE}"
      --force --no-translations --no-compiler-runtime
      --plugindir "${MEDIA_QT_PLUGIN_DIR}" "${MEDIA_QT_EXECUTABLE}"
    RESULT_VARIABLE deployment_result)
  if(NOT deployment_result STREQUAL "0")
    message(FATAL_ERROR "Qt runtime deployment failed: ${deployment_result}")
  endif()
  return()
endif()

# Deploy the Qt runtime from the SDK selected by find_package, not from PATH.
function(media_deploy_desktop_runtime target)
  if(NOT WIN32)
    return()
  endif()
  get_filename_component(qt_sdk "${Qt6_DIR}/../../.." ABSOLUTE)
  set(qt_bin "${qt_sdk}/bin")
  set(qt_deploy "${qt_bin}/windeployqt.exe")
  if(NOT EXISTS "${qt_deploy}")
    message(FATAL_ERROR "Qt deployment tool missing: ${qt_deploy}")
  endif()
  set(plugin_suffix "$<$<CONFIG:Debug>:d>")
  set(plugin_dir "$<TARGET_FILE_DIR:${target}>/qt-plugins")
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
      "${plugin_dir}/platforms" "${plugin_dir}/sqldrivers"
    COMMAND "${CMAKE_COMMAND}"
      "-DMEDIA_QT_DEPLOY_TOOL=${qt_deploy}"
      "-DMEDIA_QT_BIN=${qt_bin}"
      "-DMEDIA_QT_DEPLOY_MODE=$<IF:$<CONFIG:Debug>,--debug,--release>"
      "-DMEDIA_QT_PLUGIN_DIR=${plugin_dir}"
      "-DMEDIA_QT_EXECUTABLE=$<TARGET_FILE:${target}>"
      -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${qt_sdk}/plugins/sqldrivers/qsqlite${plugin_suffix}.dll"
      "${plugin_dir}/sqldrivers/"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${qt_sdk}/plugins/platforms/qwindows${plugin_suffix}.dll"
      "${qt_sdk}/plugins/platforms/qoffscreen${plugin_suffix}.dll"
      "${plugin_dir}/platforms/"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/theme/qt.conf"
      "$<TARGET_FILE_DIR:${target}>/qt.conf"
    VERBATIM
    COMMENT "Deploying matching Qt runtime and SQLite/platform plugins")
endfunction()
