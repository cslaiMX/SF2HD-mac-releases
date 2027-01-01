#pragma once
// SF2HD replacement music (port of SF2HD 1.0.6 sf2hd_music.cpp).
// Platform-neutral C++: AudioToolbox decodes MP3. No AppKit/UIKit.
#include <cstdint>
#include <string>
#include <vector>

namespace game::music {
enum class Mode { New, Arcade };

struct Config {
    std::string assets;         // SF2HD folder that contains sf2hd/sf2hd.ini and sf2hd/musica/
    Mode mode = Mode::New;
    bool deterministic = false; // headless: the emulation thread waits for the decoder (reproducible)
    std::string wav;            // optional: write the final mixed PCM (effects + music) as WAV
    std::string trace;          // optional: event trace (CSV), same events as the Windows build
};

// Call before constructing game::Engine. The driver reads it in its sound init.
void configure(const Config&);
// Thread-safe. Takes effect at the next audio block on the emulation thread.
void setMode(Mode);
Mode mode();
// True when the ROM, ini and sound program allow replacement music at all.
bool available();

// Decoder used by the background thread, exposed for tests (loop seam, fallback).
class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder&) = delete;
    // Opens an in-memory MP3 (falls back to the file path). Output: 16-bit stereo at `rate` Hz.
    bool open(const std::string& path, std::vector<uint8_t> bytes, int rate);
    void close();
    bool isOpen() const;
    // Reads up to `frames` stereo frames. Returns 0 at end of stream, -1 on error.
    long read(int16_t* out, long frames);
    bool seek(double seconds);

private:
    struct Impl;
    Impl* impl;
};
bool readWhole(const std::string& path, std::vector<uint8_t>& out);
std::string sha256(const std::vector<uint8_t>& bytes);
}
