/* PCM input for atracdenc without libsndfile: 16-bit PCM WAV files only (what `skaudio clip` writes).
 * Replaces atracdenc's src/pcm_io_sndfile.cpp in the WebAssembly build (web/build_site.py); same
 * interface (atracdenc src/wav.h), samples as floats in [-1, 1) like libsndfile's normalised reads.
 * atracdenc is LGPL-2.1-or-later; this file is under the same licence. */
#include "wav.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {

uint32_t Rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
uint16_t Rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

class TPCMIOWav : public IPCMProviderImpl {
public:
    explicit TPCMIOWav(const std::string& path) {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) throw std::runtime_error("unable to open input file '" + path + "'");
        std::vector<uint8_t> d;
        uint8_t buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
        std::fclose(f);
        if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4))
            throw std::runtime_error("'" + path + "' is not a WAV file");
        int fmt = 0, bits = 0;
        const uint8_t* data = nullptr;
        size_t dlen = 0;
        for (size_t o = 12; o + 8 <= d.size();) {
            uint32_t len = Rd32(&d[o + 4]);
            const uint8_t* p = &d[o + 8];
            if (!std::memcmp(&d[o], "fmt ", 4) && len >= 16) {
                fmt = Rd16(p);
                Channels = Rd16(p + 2);
                Rate = Rd32(p + 4);
                bits = Rd16(p + 14);
            } else if (!std::memcmp(&d[o], "data", 4)) {
                data = p;
                dlen = o + 8 + len > d.size() ? d.size() - o - 8 : len;
            }
            o += 8 + (size_t)len + (len & 1);
        }
        if (fmt != 1 || bits != 16 || !data || !Channels)
            throw std::runtime_error("'" + path + "': only 16-bit PCM WAV input is supported");
        Frames = dlen / (2 * Channels);
        Samples.resize(Frames * Channels);
        for (size_t i = 0; i < Samples.size(); i++) Samples[i] = (int16_t)Rd16(data + 2 * i) / 32768.0f;
    }
    size_t GetChannelsNum() const override { return Channels; }
    size_t GetSampleRate() const override { return Rate; }
    size_t GetTotalSamples() const override { return Frames; }
    size_t Read(TPCMBuffer& buf, size_t sz) override {
        size_t n = Frames - Pos < sz ? Frames - Pos : sz;
        std::memcpy(buf[0], &Samples[Pos * Channels], n * Channels * sizeof(float));
        Pos += n;
        return n;
    }
    size_t Write(const TPCMBuffer&, size_t) override { throw std::runtime_error("decoding to WAV is not built in"); }

private:
    size_t Channels = 0, Rate = 0, Frames = 0, Pos = 0;
    std::vector<float> Samples;
};

}  // namespace

IPCMProviderImpl* CreatePCMIOReadImpl(const std::string& path) { return new TPCMIOWav(path); }

IPCMProviderImpl* CreatePCMIOWriteImpl(const std::string&, int, int) {
    throw std::runtime_error("decoding to WAV is not built in");
}
