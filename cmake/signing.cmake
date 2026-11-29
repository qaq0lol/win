# ------------------------------------------------------------------------------
# Common Code Signing Configuration
# ------------------------------------------------------------------------------

# Common build directories
set(BUILD_EXE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build-exe")
set(BUILD_TEMP_DIR "${CMAKE_BINARY_DIR}/temp")
set(BUILD_INSTALLER_FILES "${BUILD_TEMP_DIR}/InstallerFiles")

# ------------------------------------------------------------------------------
# Windows Signing Configuration
# ------------------------------------------------------------------------------

if(WIN32)
    # The Visual Studio build environment puts the Windows SDK's signtool on PATH.
    find_program(SIGNTOOL signtool)
    set(SIGNING_CERT "${CMAKE_CURRENT_SOURCE_DIR}/tools/signing/code_signing.der")
    set(SIGNING_TIMESTAMP "http://timestamp.digicert.com")
    set(WINDOWS_CERT_SUBJECT_NAME "Windscribe Limited")

    if(SIGN_APP OR SIGN_INSTALLER OR SIGN_BOOTSTRAP)
        if(NOT SIGNTOOL)
            message(FATAL_ERROR "signtool not found in the Windows SDK. Cannot sign.")
        endif()

        if(NOT EXISTS "${SIGNING_CERT}")
            message(FATAL_ERROR "Signing certificate not found at ${SIGNING_CERT}. Cannot sign.")
        endif()

        if(NOT DEFINED ENV{WINDOWS_SIGNING_TOKEN_PASSWORD} OR "$ENV{WINDOWS_SIGNING_TOKEN_PASSWORD}" STREQUAL "")
            message(FATAL_ERROR "WINDOWS_SIGNING_TOKEN_PASSWORD environment variable is not set. Cannot sign.")
        endif()

        if(NOT DEFINED ENV{CONTAINER_NAME} OR "$ENV{CONTAINER_NAME}" STREQUAL "")
            message(FATAL_ERROR "CONTAINER_NAME environment variable is not set. Cannot sign.")
        endif()
    endif()

    set(WINDOWS_SIGN_PARAMS
        /fd SHA256
        /td SHA256
        /tr "${SIGNING_TIMESTAMP}"
        /f "${SIGNING_CERT}"
        /csp "eToken Base Cryptographic Provider"
        /kc "[{{$ENV{WINDOWS_SIGNING_TOKEN_PASSWORD}}}]=$ENV{CONTAINER_NAME}"
        /n "${WINDOWS_CERT_SUBJECT_NAME}"
    )
endif()

function(ws_setup_windows_signing_targets)
    if(NOT WIN32)
        return()
    endif()

    if(SIGN_APP)
        add_custom_target(sign-app ALL)
        if(TARGET copy-app-artifacts)
            add_dependencies(sign-app copy-app-artifacts)
        endif()
        if(TARGET prep-installer-windows)
            add_dependencies(prep-installer-windows sign-app)
        endif()

        add_custom_command(TARGET sign-app
            COMMAND powershell -NoProfile -Command
                "$files = Get-ChildItem -Path '${BUILD_INSTALLER_FILES}' -Include '*.exe','*.dll' -File; \
                 if (-not $files) { Write-Error 'No .exe or .dll files found to sign'; exit 1 }; \
                 foreach ($f in $files) { \
                     Write-Host ('Signing ' + $f.Name); \
                     & '${SIGNTOOL}' sign /fd SHA256 /td SHA256 /tr '${SIGNING_TIMESTAMP}' /f '${SIGNING_CERT}' /csp 'eToken Base Cryptographic Provider' /kc ('[{{' + $env:WINDOWS_SIGNING_TOKEN_PASSWORD + '}}]=' + $env:CONTAINER_NAME) /n '${WINDOWS_CERT_SUBJECT_NAME}' $f.FullName; \
                     if ($LASTEXITCODE -ne 0) { Write-Error ('Failed to sign ' + $f.FullName + ' (exit code ' + $LASTEXITCODE + ')'); exit $LASTEXITCODE } \
                 }"
            COMMENT "Signing Windows executables and DLLs..."
            VERBATIM
        )
    endif()

    if(SIGN_INSTALLER)
        add_custom_target(sign-installer ALL)
        if(TARGET ${WS_WIN_INSTALLER_TARGET})
            add_dependencies(sign-installer ${WS_WIN_INSTALLER_TARGET})
        endif()
        if(TARGET prep-bootstrap)
            add_dependencies(prep-bootstrap sign-installer)
        endif()

        add_custom_command(TARGET sign-installer
            COMMAND ${CMAKE_COMMAND} -E echo "Signing installer..."
            COMMAND "${SIGNTOOL}" sign ${WINDOWS_SIGN_PARAMS} "${CMAKE_BINARY_DIR}/src/installer/${INSTALLER_TYPE}/windows/installer/${WS_WIN_INSTALLER_TARGET}.exe"
            VERBATIM
        )
    endif()

    if(SIGN_BOOTSTRAP)
        add_custom_target(sign-bootstrap ALL)
        if(TARGET ${WS_WIN_BOOTSTRAP_TARGET})
            add_dependencies(sign-bootstrap ${WS_WIN_BOOTSTRAP_TARGET})
        endif()
        if(TARGET deploy)
            add_dependencies(deploy sign-bootstrap)
        endif()

        add_custom_command(TARGET sign-bootstrap
            COMMAND "${SIGNTOOL}" sign ${WINDOWS_SIGN_PARAMS} "${CMAKE_BINARY_DIR}/src/installer/${INSTALLER_TYPE}/windows/bootstrap/${WS_PRODUCT_NAME_LOWER}_installer.exe"
            COMMENT "Signing bootstrap..."
            VERBATIM
        )
    endif()
endfunction()

# ------------------------------------------------------------------------------
# macOS Signing Configuration
# ------------------------------------------------------------------------------

if(APPLE)
    # Extract Development Team ID from executable_signature_defs.h
    if(NOT DEFINED DEVELOPMENT_TEAM OR DEVELOPMENT_TEAM STREQUAL "")
        set(SIGNATURE_DEFS_FILE "${CMAKE_CURRENT_SOURCE_DIR}/src/client/client-common/utils/executable_signature/executable_signature_defs.h")
        if(EXISTS "${SIGNATURE_DEFS_FILE}")
            file(READ "${SIGNATURE_DEFS_FILE}" SIGNATURE_DEFS)
            if(SIGNATURE_DEFS MATCHES "MACOS_CERT_TEAM_ID \"([A-Z0-9]+)\"")
                set(DEVELOPMENT_TEAM "${CMAKE_MATCH_1}" CACHE STRING "Apple Development Team ID")
                message(STATUS "Extracted DEVELOPMENT_TEAM: ${DEVELOPMENT_TEAM}")
            else()
                message(FATAL_ERROR "Could not extract DEVELOPMENT_TEAM from ${SIGNATURE_DEFS_FILE}")
            endif()
        else()
            message(FATAL_ERROR "Could not find ${SIGNATURE_DEFS_FILE}")
        endif()
    endif()

    # Find codesign utility
    find_program(CODESIGN_EXECUTABLE codesign)
    if(NOT CODESIGN_EXECUTABLE)
        message(FATAL_ERROR "codesign not found. Code signing is required on macOS.")
    endif()
endif()

# ------------------------------------------------------------------------------
# Linux Signing Configuration
# ------------------------------------------------------------------------------
#
# Linux package signing rides along with the SIGN_APP option (the same flag Windows uses
# to gate Authenticode signing). The actual signing logic lives in packaging_linux.cmake
# because it runs as a post-build step on each package output; this file just owns the
# Windows/macOS signing setup. See cmake/packaging_linux.cmake for the DEB / RPM hooks
# and `LINUX_SIGNING_MASTER_FINGERPRINTS` in executable_signature_defs.h for the
# compile-time trust anchor used by the helper-side verifier.
