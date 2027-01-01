#include "presentation.h"
#include "cps.h"
#include "unzip.h"
#include <stdexcept>
#include <chrono>
#include <zlib.h>

TCHAR szAppHiscorePath[MAX_PATH]{}, szAppSamplesPath[MAX_PATH]{}, szAppHDDPath[MAX_PATH]{};
TCHAR szAppBlendPath[MAX_PATH]{}, szAppEEPROMPath[MAX_PATH]{};
// Required by shared FBNeo code for disabled features.
bool bDoIpsPatch = false;
void IpsApplyPatches(UINT8*, char*) {}
int kNetVersion = 0;
INT32 Cps2Volume = 0, Cps2DisableDigitalVolume = 0;
UINT16 Cps2VolumeStates[40]{};
INT32 is_netgame_or_recording() { return 0; }

namespace {
unzFile archive;
int loadRom(UINT8* dest, INT32* written, INT32 index) {
    BurnRomInfo info{};
    char* name = nullptr;
    if (BurnDrvGetRomInfo(&info, index) || BurnDrvGetRomName(&name, index, 0) ||
        unzLocateFile(archive, name, 2) != UNZ_OK) return 1;
    unz_file_info details{};
    if (unzGetCurrentFileInfo(archive, &details, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK ||
        details.uncompressed_size != info.nLen || details.crc != info.nCrc ||
        unzOpenCurrentFile(archive) != UNZ_OK) return 1;
    int count = unzReadCurrentFile(archive, dest, info.nLen);
    if (unzCloseCurrentFile(archive) != UNZ_OK || count != int(info.nLen) ||
        crc32(0, dest, info.nLen) != info.nCrc) return 1;
    if (written) *written = count;
    return 0;
}
game::Snapshot* target;
game::Engine* activeEngine;
}

void Sf2hdProyectiles(const unsigned char* ram) {
    if (activeEngine) activeEngine->recordProjectiles(ram);
}

void Sf2hdFrameHook() {
    if (activeEngine) activeEngine->recordProjectiles(CpsRamFF);
    if (!target) return;
    auto start = std::chrono::steady_clock::now();
    if (activeEngine)
        target->capture(activeEngine->projectileBlues(), activeEngine->projectileOld(),
                        activeEngine->projectileNotes());
    else
        target->capture();
    target->captureMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
}

namespace game {
Engine::Engine(const std::string& rom) : native(width * height) {
    archive = unzOpen(rom.c_str());
    if (!archive) throw std::runtime_error("Cannot open ROM: " + rom);
    BurnLibInit();
    nBurnDrvActive = 0;
    BurnExtLoadRom = loadRom;
    BurnHighCol = [](int r, int g, int b, int) -> UINT32 { return (r << 16) | (g << 8) | b; };
    nBurnBpp = 4;
    nBurnPitch = width * nBurnBpp;
    nBurnSoundRate = 48000;
    for (int i = 0; i < inputs.size(); ++i) {
        BurnInputInfo input{};
        BurnDrvGetInputInfo(&input, i);
        inputs[i] = input.pVal;
    }
    BurnDIPInfo dip{};
    for (int i = 0; !BurnDrvGetDIPInfo(&dip, i); ++i) {
        if (dip.nFlags != 0xff) continue;
        BurnInputInfo input{};
        BurnDrvGetInputInfo(&input, dip.nInput);
        *input.pVal = (*input.pVal & ~dip.nMask) | (dip.nSetting & dip.nMask);
    }
    int error = BurnDrvInit();
    unzClose(archive);
    archive = nullptr;
    BurnExtLoadRom = nullptr;
    if (error) {
        BurnLibExit();
        throw std::runtime_error("sf2ce initialization failed. Check World 920513 ROM names, sizes and CRCs.");
    }
    samples.resize(nBurnSoundLen * 2);
    pBurnSoundOut = samples.data();
    pBurnDraw = reinterpret_cast<UINT8*>(native.data());
}

Engine::~Engine() {
    BurnDrvExit();
    BurnLibExit();
    pBurnSoundOut = nullptr;
    pBurnDraw = nullptr;
}

double Engine::fps() const { return nBurnFPS / 100.0; }

void Engine::recordProjectiles(const unsigned char* ram) {
    if (!ram) return;
    sf2hd::fx::apuntar([ram](unsigned a) { return int(ram[(a & 0xffff) ^ 1]); }, proyNotas);
    for (int k = 0; k < 8; ++k) {
        const unsigned s = 0x98b6u - unsigned(k) * 0xc0u;
        if (!ram[s ^ 1]) continue;
        const unsigned dueno = (unsigned(ram[(s + 0x26) ^ 1]) << 8) | ram[(s + 0x27) ^ 1];
        if (dueno != 0x83be && dueno != 0x86be) continue;
        if (ram[(s + 0x13) ^ 1] == 1) proyAzules &= ~(1u << k);
        else proyAzules |= 1u << k;
        proyViejas &= ~(1u << k);
        for (int j = 0; j < 8; ++j) {
            const unsigned q = 0x98b6u - unsigned(j) * 0xc0u;
            if (j != k && !ram[q ^ 1] &&
                (((unsigned(ram[(q + 0x26) ^ 1]) << 8) | ram[(q + 0x27) ^ 1]) == dueno))
                proyViejas |= 1u << j;
        }
    }
}

void Engine::step(uint32_t keys, Snapshot* capture) {
    keys = trainer.begin(keys);
    for (int i = 0; i < inputs.size(); ++i) *inputs[i] = (keys >> i) & 1;
    if (forcedStage >= 0 && CpsRamFF) CpsRamFF[(0xff89bf & 0xffff) ^ 1] = (UINT8)forcedStage;
    target = capture;
    activeEngine = this;
    ++nCurrentFrame;
    int error = BurnDrvFrame();
    activeEngine = nullptr;
    target = nullptr;
    if (error) throw std::runtime_error("CPS1 frame failed");
    trainer.end();
    for (auto& pixel : native) pixel |= 0xff000000;
}
}
