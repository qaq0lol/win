#include "install_splittunnel.h"

#include <filesystem>
#include <spdlog/spdlog.h>

#include "installerenums.h"
#include "../settings.h"
#include "../../../utils/path.h"
#include "../../../utils/utils.h"

using namespace std;

InstallSplitTunnel::InstallSplitTunnel(double weight) : IInstallBlock(weight, L"splittunnel", false)
{
}

int InstallSplitTunnel::executeStep()
{
    int result = 100;

    SC_HANDLE hSCM = NULL;
    SC_HANDLE hService = NULL;

    try {
        error_code ec;
        wstring sourceFile = Path::append(Settings::instance().getPath(), L"splittunnel\\windscribesplittunnel.sys");
        wstring targetFile = Path::append(Utils::getSystemDir(), L"drivers\\windscribesplittunnel.sys");
        filesystem::copy(sourceFile, targetFile, filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            throw system_error(ec, "failed to copy driver to system drivers folder");
        }

        hSCM = ::OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);

        if (hSCM == NULL) {
            throw system_error(::GetLastError(), system_category(), "OpenSCManager");
        }

        const wchar_t *kServiceName = L"WindscribeSplitTunnel";
        const wchar_t *kDisplayName = L"Windscribe Split Tunnel Callout Driver";
        const wchar_t *kBinaryPath = L"\\SystemRoot\\system32\\DRIVERS\\WindscribeSplitTunnel.sys";

        // NOTE: the path we register for the service must use the 'SystemRoot' directive.  Using C:/Windows
        // will cause the service to fail to start with ERROR_PATH_NOT_FOUND, as the kernel is not aware of
        // drive mount letters.
        hService = ::CreateService(hSCM, kServiceName, kDisplayName,
                                   SERVICE_START | DELETE | SERVICE_STOP, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START,
                                   SERVICE_ERROR_NORMAL, kBinaryPath,
                                   L"NDIS", NULL, L"TCPIP", NULL, NULL);
        if (hService == NULL) {
            const DWORD createErr = ::GetLastError();
            if (createErr == ERROR_SERVICE_EXISTS) {
                spdlog::info("InstallSplitTunnel: service already exists, updating configuration");
                hService = ::OpenService(hSCM, kServiceName,
                                         SERVICE_CHANGE_CONFIG | SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
                if (hService == NULL) {
                    throw system_error(::GetLastError(), system_category(), "OpenService");
                }
                SERVICE_STATUS svcStatus{};
                ::ControlService(hService, SERVICE_CONTROL_STOP, &svcStatus);
                if (!::ChangeServiceConfig(hService, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START,
                                           SERVICE_ERROR_NORMAL, kBinaryPath, L"NDIS", NULL, L"TCPIP",
                                           NULL, NULL, kDisplayName)) {
                    throw system_error(::GetLastError(), system_category(), "ChangeServiceConfig");
                }
            } else {
                throw system_error(createErr, system_category(), "CreateService");
            }
        }
    }
    catch (system_error& ex) {
        spdlog::error("InstallSplitTunnel {}", ex.what());
        result = -wsl::ERROR_OTHER;
    }

    if (hService != NULL) {
        ::CloseServiceHandle(hService);
    }

    if (hSCM != NULL) {
        ::CloseServiceHandle(hSCM);
    }

    return result;
}
