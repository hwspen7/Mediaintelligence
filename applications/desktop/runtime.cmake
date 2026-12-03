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
    COMMAND "${CMAKE_COMMAND}" -E env
      --unset=QT_PLUGIN_PATH --unset=QT_QPA_PLATFORM_PLUGIN_PATH
      "PATH=${qt_bin};$ENV{PATH}"
      "${qt_deploy}" "$<IF:$<CONFIG:Debug>,--debug,--release>"
      --force --no-translations --no-compiler-runtime
      --plugindir "${plugin_dir}" "$<TARGET_FILE:${target}>"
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
