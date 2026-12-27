# windows specific packaging
#
# `cmake --install` creates the complete program folder, packaging/windows/ZeroApollo.nsi turns it into a
# single installer. The controller driver is embedded, nothing is downloaded on the user's PC.
install(TARGETS sunshine RUNTIME DESTINATION ".")
install(TARGETS zeroapollo RUNTIME DESTINATION ".")
install(FILES "${WEBVIEW2_LOADER}" DESTINATION ".")

# Hardening: include zlib1.dll (loaded via LoadLibrary() in openssl's libcrypto.a)
install(FILES "${ZLIB}" DESTINATION ".")

# Virtual controller driver
set(VIGEMBUS_INSTALLER "${CMAKE_BINARY_DIR}/ViGEmBus.exe")
file(DOWNLOAD
        "https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe"
        ${VIGEMBUS_INSTALLER}
        EXPECTED_HASH SHA256=89220a7865076b342892f98865f3499fb7c4cfd673159e89d352c360fd014c6a
        TIMEOUT 60
)
install(FILES ${VIGEMBUS_INSTALLER} DESTINATION "drivers/vigembus")

# Virtual display driver
install(DIRECTORY "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/drivers/sudovda" DESTINATION "drivers")

# Tools
install(TARGETS dxgi-info audio-info sunshinesvc RUNTIME DESTINATION "tools")

# Windows setup, used by the installer and by the "Fix" button
install(DIRECTORY "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/scripts/" DESTINATION "scripts")

install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/NOTICE" DESTINATION ".")

# Sunshine assets
install(DIRECTORY "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/assets/"
        DESTINATION "${SUNSHINE_ASSETS_DIR}")

# copy assets (excluding shaders) to build directory, for running without install
file(COPY "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/assets/"
        DESTINATION "${CMAKE_BINARY_DIR}/assets"
        PATTERN "shaders" EXCLUDE)
# use junction for shaders directory
cmake_path(CONVERT "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/assets/shaders"
        TO_NATIVE_PATH_LIST shaders_in_build_src_native)
cmake_path(CONVERT "${CMAKE_BINARY_DIR}/assets/shaders" TO_NATIVE_PATH_LIST shaders_in_build_dest_native)
execute_process(COMMAND cmd.exe /c mklink /J "${shaders_in_build_dest_native}" "${shaders_in_build_src_native}")

find_program(MAKENSIS makensis)
if(MAKENSIS)
    set(ZEROAPOLLO_STAGE "${CMAKE_BINARY_DIR}/stage")
    set(ZEROAPOLLO_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}")
    add_custom_target(installer
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${ZEROAPOLLO_STAGE}"
            COMMAND "${CMAKE_COMMAND}" --install "${CMAKE_BINARY_DIR}" --prefix "${ZEROAPOLLO_STAGE}" --strip
            COMMAND "${MAKENSIS}" -V3 "-DSTAGE=${ZEROAPOLLO_STAGE}" "-DVERSION=${ZEROAPOLLO_VERSION}"
                    "-DOUTFILE=${CMAKE_BINARY_DIR}/ZeroApollo-Setup-${ZEROAPOLLO_VERSION}.exe"
                    "${CMAKE_SOURCE_DIR}/packaging/windows/ZeroApollo.nsi"
            COMMENT "Creating the installer"
            VERBATIM)
endif()
