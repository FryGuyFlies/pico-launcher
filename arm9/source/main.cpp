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
    
    #define DEBUG_CYCLE 0  // Change to 0 once tested for completely silent boots; 1 makes it Active

#if DEBUG_CYCLE
    consoleDemoInit();
    printf("PicoBoot Cycle\n");
    printf("DLDI init: %s\n", dldiInitSuccessful ? "OK" : "FAIL");
#endif

    const char* const targets[6] = {
        "/roms/Sonic_Rush0.nds",   // state 0
        "/videos/RVidK.nds",       // state 1 -> video 0 (Pika.rvid)
        "/roms/Sonic_Rush1.nds",   // state 2
        "/videos/RVidK.nds",       // state 3 -> video 1 (wob.rvid)
        "/roms/Sonic_Rush2.nds",   // state 4
        "/videos/RVidK.nds"        // state 5 -> video 2 (SoFast.rvid)
    };

    f_mkdir("/_cycle");

    unsigned char state = 0;
    static FIL fp;
    UINT br = 0;
    UINT bw = 0;

    if (f_open(&fp, "/_cycle/state.bin", FA_READ) == FR_OK)
    {
        if (f_read(&fp, &state, 1, &br) != FR_OK || br != 1 || state >= 6)
            state = 0;
        f_close(&fp);
    }

    // Save next state BEFORE launching (since reboot powers off immediately)
    unsigned char nextState = (unsigned char)((state + 1) % 6);
    if (f_open(&fp, "/_cycle/state.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        f_write(&fp, &nextState, 1, &bw);
        f_sync(&fp);
        f_close(&fp);
    }

    // If this boot is a video step (states 1, 3, 5), record which video (0, 1, 2)
    if ((state & 1) != 0)
    {
        unsigned char videoIdx = (unsigned char)(state / 2);
        if (f_open(&fp, "/_cycle/video.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
        {
            f_write(&fp, &videoIdx, 1, &bw);
            f_sync(&fp);
            f_close(&fp);
        }
#if DEBUG_CYCLE
        printf("Video index: %d\n", (int)videoIdx);
#endif
    }

    const char* targetRom = targets[state];

#if DEBUG_CYCLE
    printf("State: %d -> Next: %d\n", (int)state, (int)nextState);
    printf("Target: %s\n", targetRom);
#endif

    FILINFO fno;
    FRESULT frRom = f_stat(targetRom, &fno);
    FRESULT frPl9 = f_stat("/_pico/picoLoader9.bin", &fno);
    FRESULT frPl7 = f_stat("/_pico/picoLoader7.bin", &fno);

    if (frRom != FR_OK || frPl9 != FR_OK || frPl7 != FR_OK)
    {
#if !DEBUG_CYCLE
        consoleDemoInit();
#endif
        printf("ERROR: Missing file!\n");
        printf("Target %s: %d\n", targetRom, frRom);
        printf("picoLoader9.bin: %d\n", frPl9);
        printf("picoLoader7.bin: %d\n", frPl7);
        while (true) { }
    }

#if DEBUG_CYCLE
    printf("Launching...\n");
    for (volatile int i = 0; i < 5000000; i++) { }
#endif

    auto loadParams = pload_getLoadParams();
    loadParams->savePath[0] = 0;
    loadParams->arguments[0] = 0;
    loadParams->argumentsLength = 0;
    StringUtil::Copy(loadParams->romPath, targetRom, sizeof(loadParams->romPath));
    pload_setCheatData(nullptr);

//    printf("Calling PicoLoader...\n");
    PicoLoaderProcess().Run();
    return 0;
}
