#include "common.h"
#include "core/di.h"
#include <libtwl/gfx/gfx.h>
#include <libtwl/ipc/ipcFifoSystem.h>
#include <libtwl/ipc/ipcSync.h>
#include <libtwl/rtos/rtosIrq.h>
#include <libtwl/rtos/rtosThread.h>
#include "services/process/ProcessManager.h"
#include "logger/PlainLogger.h"
#include "logger/NocashOutputStream.h"
#include "logger/SemihostingOutputStream.h"
#include "logger/NitroEmulatorOutputStream.h"
#include "logger/PicoAgbAdapterOutputStream.h"
#include "logger/NullLogger.h"
#include "logger/ThreadSafeLogger.h"
#include "dsiSdIpc.h"
#include "dldiIpc.h"
#include "fat/ff.h"
#include "services/settings/JsonAppSettingsService.h"
#include "App.h"
#include "core/Environment.h"
#include "rng/RandomGenerator.h"
#include "rng/LinearCongruentialGenerator.h"
#include "rng/ThreadSafeRandomGenerator.h"
#include "NotoSansJP-Regular-10_nft2.h"
#include "NotoSansJP-Medium-7_5_nft2.h"
#include "NotoSansJP-Medium-10_nft2.h"
#include "NotoSansJP-Medium-11_nft2.h"
#include "gui/font/nitroFont2.h"
#include <nds/arm9/console.h>
#include "core/StringUtil.h"
#include "picoLoaderBootstrap.h"
#include "PicoLoaderProcess.h"
#include "rtcIpc.h"

ProcessManager gProcessManager;
ILogger* gLogger;
FATFS gFatFs;
RandomGenerator* gRandomGenerator;

static void initLogger()
{
    std::unique_ptr<IOutputStream> outputStream;
    if (Environment::IsIsNitroEmulator() && Environment::SupportsAgbSemihosting())
    {
        outputStream = std::make_unique<NitroEmulatorOutputStream>();
    }
    else if (Environment::SupportsJtagSemihosting())
    { 
        outputStream = std::make_unique<SemihostingOutputStream>();
    }
    else if (Environment::HasPicoAgbAdapter())
    {
        outputStream = std::make_unique<PicoAgbAdapterOutputStream>();
    }
    else if (Environment::SupportsNocashPrint())
    { 
        outputStream = std::make_unique<NocashOutputStream>();
    }
    else
    {
        gLogger = new NullLogger();
        return;
    }
    gLogger = new ThreadSafeLogger(std::make_unique<PlainLogger>(LogLevel::All, std::move(outputStream)));
}

static void initRandomGenerator()
{
    u64 seed = gTickCounter.GetValue() + 1430287ULL;
    rtc_datetime_t dateTime;
    rtc_readDateTime(&dateTime);
    seed = seed * 7302013ULL + dateTime.date.year;
    seed = seed * 7302013ULL + dateTime.date.month;
    seed = seed * 7302013ULL + dateTime.date.monthDay;
    seed = seed * 7302013ULL + dateTime.time.hour;
    seed = seed * 7302013ULL + dateTime.time.minute;
    seed = seed * 7302013ULL + dateTime.time.second;
    gRandomGenerator = new ThreadSafeRandomGenerator<LinearCongruentialGenerator>(seed);
}

static bool mountDldi()
{
    FRESULT res = f_mount(&gFatFs, "fat:", 1);
    if (res != FR_OK)
    {
        LOG_ERROR("dldi mount failed: %d\n", res);
        return false;
    }
    f_chdrive("fat:");
    return true;
}

static bool mountDsiSd()
{
    FRESULT res = f_mount(&gFatFs, "sd:", 1);
    if (res != FR_OK)
    {
        LOG_ERROR("dsi sd mount failed: %d\n", res);
        return false;
    }
    f_chdrive("sd:");
    return true;
}

static bool mountSemihosting()
{
    FRESULT res = f_mount(&gFatFs, "pc:", 1);
    if (res != FR_OK)
    {
        LOG_ERROR("pc sd mount failed: %d\n", res);
        return false;
    }
    f_chdrive("pc:");
    return true;
}

static bool mountAgbSemihosting()
{
    FRESULT res = f_mount(&gFatFs, "pc2:", 1);
    if (res != FR_OK)
    {
        LOG_ERROR("pc2 sd mount failed: %d\n", res);
        return false;
    }
    f_chdrive("pc2:");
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

int main(int argc, char* argv[])
{
    REG_MASTER_BRIGHT = 0x4010;
    REG_MASTER_BRIGHT_SUB = 0x4010;

    bool dldiInitSuccessful = false;
    Environment::Initialize();

    heap_init();

    rtos_initIrq();
    rtos_startMainThread();

    // Insert bkpt #0 instruction in prefetch abort and data abort vectors for debugging purposes
    *(vu32*)0x0100000C = 0xE1200070;
    *(vu32*)0x01000010 = 0xE1200070;

    ipc_initFifoSystem();
    if (Environment::IsDsiMode())
        dsisd_init();

    VBlank::Init();
    initLogger();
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

    LOG_DEBUG("ARM9 Start\n");
    if (Environment::IsDsiMode())
        LOG_DEBUG("Running in DSi mode\n");
    if (Environment::IsIsNitroEmulator())
        LOG_DEBUG("Running on IS-NITRO-EMULATOR\n");
    if (Environment::SupportsJtagSemihosting())
        LOG_DEBUG("JTAG semihosting supported\n");
    if (Environment::SupportsAgbSemihosting())
        LOG_DEBUG("AGB semihosting supported\n");
    if (Environment::SupportsNocashPrint())
        LOG_DEBUG("Nocash print supported\n");
    if (Environment::HasPicoAgbAdapter())
        LOG_DEBUG("Pico Agb Adapter connected\n");

    if (shouldMountDsiSd(argc, argv, dldiInitSuccessful))
    {
        mountDsiSd();
        pload_setBootDrive(PLOAD_BOOT_DRIVE_DSI_SD);
    }
    else if (Environment::SupportsAgbSemihosting())
    {
        mountAgbSemihosting();
        pload_setBootDrive(PLOAD_BOOT_DRIVE_AGB_SEMIHOSTING);
    }
    else if (Environment::SupportsJtagSemihosting())
    {
        mountSemihosting();
    }

    initRandomGenerator();

    // todo: make sure _pico folder exists
    // maybe warn if important files are missing as well?

    REG_MASTER_BRIGHT = 0;
    REG_MASTER_BRIGHT_SUB = 0;
    consoleDemoInit();
    iprintf("Milestone 1: PicoBoot Cycle\n");
    iprintf("DLDI init: %s\n", dldiInitSuccessful ? "OK" : "FAIL");

    const char* targetRom = "/roms/game0.nds";
    FILINFO fno;
    FRESULT frRom = f_stat(targetRom, &fno);
    FRESULT frPl9 = f_stat("/_pico/picoLoader9.bin", &fno);
    FRESULT frPl7 = f_stat("/_pico/picoLoader7.bin", &fno);
    FRESULT frBios = f_stat("/_pico/biosnds7.rom", &fno);
    iprintf("ROM %s: %d\n", targetRom, frRom);
    iprintf("picoLoader9.bin: %d\n", frPl9);
    iprintf("picoLoader7.bin: %d\n", frPl7);
    iprintf("biosnds7.rom: %d\n", frBios);

    if (frRom != FR_OK || frPl9 != FR_OK || frPl7 != FR_OK)
    {
        iprintf("ERROR: Missing required file!\n");
        while (true) { swiWaitForVBlank(); }
    }

    iprintf("Launching %s...\n", targetRom);
    for (int i = 0; i < 30; i++) { swiWaitForVBlank(); }

    auto loadParams = pload_getLoadParams();
    loadParams->savePath[0] = 0;
    loadParams->arguments[0] = 0;
    loadParams->argumentsLength = 0;
    StringUtil::Copy(loadParams->romPath, targetRom, sizeof(loadParams->romPath));
    pload_setCheatData(nullptr);

    gProcessManager.Goto<PicoLoaderProcess>();
    gProcessManager.MainLoop();
    return 0;
}