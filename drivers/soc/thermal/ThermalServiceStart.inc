// SPDX-License-Identifier: BSD-2-Clause-Patent
bool Sm8750Thermal::start(IOService *provider) {
    if (!IOService::start(provider) || !prepareHardware()) return false;
    if (fastSwitchReady) {
        registerPerfcontrol();
        taskDemand = true;
    }
    startPolling();
    return true;
}
