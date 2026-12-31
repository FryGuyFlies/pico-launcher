#include <string.h>
#include <stdio.h>
#include "common.h"
#include "core/di.h"
#include <nds/arm9/console.h>
#include <nds/arm9/video.h>
#include <libtwl/gfx/gfx.h>
#include <libtwl/ipc/ipcFifoSystem.h>
#include <libtwl/ipc/ipcSync.h>
#include <libtwl/rtos/rtosIrq.h>
#include <libtwl/rtos/rtosThread.h>
#include "logger/NullLogger.h"
#include "dsiSdIpc.h"
#include "dldiIpc.h"
#include "fat/ff.h"
#include "core/Environment.h"
#include "core/StringUtil.h"
#include "picoLoaderBootstrap.h"
#include "PicoLoaderProcess.h"
#include "rtcIpc.h"

static NullLogger sNullLogger;
ILogger* gLogger = &sNullLogger;
FATFS gFatFs;

static bool mountDldi()
{
    FRESULT res = f_mount(&gFatFs, "fat:", 1);
    if (res != FR_OK)
        return false;
    f_chdrive("fat:");
    return true;
}

static bool mountDsiSd()
{
    FRESULT res = f_mount(&gFatFs, "sd:", 1);
    if (res != FR_OK)
        return false;
    f_chdrive("sd:");
    return true;
}

static bool shouldMountDsiSd(int argc, char* argv[], bool dldiInitSuccessfull)
{
    if (!Environment::IsDsiMode())
        return false;
    if (argc == 0)
        return !dldiInitSuccessfull;
    if (argv[0][0] == 'f' && argv[0][1] == 'a' && argv[0][2] == 't' && argv[0][3] == ':')
        return false;
    return true;
}

extern "C" int main(int argc, char* argv[])
{
    REG_MASTER_BRIGHT = 0x4010;
    REG_MASTER_BRIGHT_SUB = 0x4010;

    bool dldiInitSuccessful = false;
    Environment::Initialize();

    heap_init();

    rtos_initIrq();
    rtos_startMainThread();

    ipc_initFifoSystem();
    if (Environment::IsDsiMode())
        dsisd_init();

    VBlank::Init();
    gTickCounter.Start();

    while (ipc_getArm7SyncBits() != 7);

    rtc_init();

    if (argc >= 1)
    {
        pload_setLauncherPath(argv[0]);
    }

    memset(&gFatFs, 0, sizeof(gFatFs));
    if (dldi_init())
    {
        mountDldi();
        pload_setBootDrive(PLOAD_BOOT_DRIVE_DLDI);
        dldiInitSuccessful = true;
    }

    if (shouldMountDsiSd(argc, argv, dldiInitSuccessful))
    {
        mountDsiSd();
        pload_setBootDrive(PLOAD_BOOT_DRIVE_DSI_SD);
    }

    REG_MASTER_BRIGHT = 0;
    REG_MASTER_BRIGHT_SUB = 0;
    consoleDemoInit();
    printf("Milestone 1: PicoBoot Cycle\n");
    printf("DLDI init: %s\n", dldiInitSuccessful ? "OK" : "FAIL");

    const char* targetRom = "/roms/game0.nds";
    FILINFO fno;
    FRESULT frRom = f_stat(targetRom, &fno);
    FRESULT frPl9 = f_stat("/_pico/picoLoader9.bin", &fno);
    FRESULT frPl7 = f_stat("/_pico/picoLoader7.bin", &fno);
    FRESULT frBios = f_stat("/_pico/biosnds7.rom", &fno);
    printf("ROM %s: %d\n", targetRom, frRom);
    printf("picoLoader9.bin: %d\n", frPl9);
    printf("picoLoader7.bin: %d\n", frPl7);
    printf("biosnds7.rom: %d\n", frBios);

    if (frRom != FR_OK || frPl9 != FR_OK || frPl7 != FR_OK)
    {
        printf("ERROR: Missing required file!\n");
        while (true) { }
    }

    printf("Launching %s...\n", targetRom);
    for (volatile int i = 0; i < 5000000; i++) { }

    auto loadParams = pload_getLoadParams();
    loadParams->savePath[0] = 0;
    loadParams->arguments[0] = 0;
    loadParams->argumentsLength = 0;
    StringUtil::Copy(loadParams->romPath, targetRom, sizeof(loadParams->romPath));
    pload_setCheatData(nullptr);

    printf("Calling PicoLoader...\n");
    PicoLoaderProcess().Run();
    return 0;
}
