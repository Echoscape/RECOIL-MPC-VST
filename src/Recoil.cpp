// Recoil - drum layering for the MPC by ECHOSCAPE (in the spirit of Cableguys Snapback).
// SPDX-License-Identifier: MIT
//
// Recoil listens for hits on the track it sits on and layers two samples onto each one:
//   TRANSIENT  starts on the hit (click, snap, air, sizzle, clap tail ...)
//   SNAPBACK   is placed BEFORE the hit so that it ends exactly on it (reverse swells, suck-ins,
//              spin-ups, stutters). This needs a look-ahead: Recoil delays the track by the
//              Lookahead time and reports that latency to the MPC.
//
// Triggering: Drums / General / Complex detectors, Threshold, Detail, Response, detector Low/High
// cut, a Monitor to hear what the detector hears; or MIDI notes; or both.
// Per layer: Sample, On, Solo, Volume, Pitch, Reverse, Polarity, Shift (+-4 ms), Attack, Decay,
// Low Cut, High Cut, Width (0-200 %), Pan with Follow (match the hit's stereo position), Dynamics.
// Output: Dry, Layers, transient-aware Limiter with ceiling, click-free Bypass, Output.
//
// Samples: 32 built-in ECHOSCAPE layers, your own WAVs in <drive>/Recoil Samples, and the sample
// pools of your saved MPC projects (every "<name>_[ProjectData]" folder on the drive).

#include "mpc_plugin.h"
#include "Effects.h"
#include "dsp/wav.h"

#include <atomic>
#include <condition_variable>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>

using sp::dsp::Svf;

namespace {

constexpr int kMaxFiles = 4096;
constexpr int kFactory = 32;              // 16 transient + 16 snapback, always first in the list
constexpr int kViews = kFactory + 1;      // + "your sample"
constexpr int kVoices = 6;                // overlapping hits per layer
constexpr double kMaxSampleSec = 6.0;

enum G
{
    gOutput = 0, gBypass, gLookahead, gTrigMode, gAlgo, gThreshold, gDetail, gResponse, gDetLow, gDetHigh, gMonitor,
    gDry, gLayers, gLimiter, gCeiling, kGlobals
};
enum L
{
    lOn = 0, lSolo, lSample, lVolume, lPitch, lReverse, lPolarity, lShift, lAttack, lDecay, lLowCut, lHighCut, lWidth,
    lPan, lFollow, lDynamics, kLayerParams
};
constexpr int kLayerBase = kGlobals;
inline int lp (int layer, int p) { return kLayerBase + layer * kLayerParams + p; }
constexpr int kVisBase = kLayerBase + 2 * kLayerParams;
enum V { vTView = 0, vSView, vTSource, vSSource, vHit, vMeter, kVis };
constexpr int kNumParams = kVisBase + kVis;
inline int vp (int v) { return kVisBase + v; }

const double kLookaheadMs[5] = { 0, 50, 100, 200, 400 };
constexpr double kShiftBaseMs = 4.0, kLimiterMs = 1.5;

inline float dbGain (float db) { return db <= -59.5f ? 0.0f : std::pow (10.0f, db / 20.0f); }
inline uint32_t hashText (const std::string& s) { uint32_t h = 2166136261u; for (unsigned char c : s) h = (h ^ c) * 16777619u; return h; }
inline std::string parentDir (const std::string& p) { const size_t i = p.find_last_of ('/'); return (i == std::string::npos || i == 0) ? std::string() : p.substr (0, i); }
inline std::string baseName (const std::string& p) { const size_t i = p.find_last_of ('/'); return i == std::string::npos ? p : p.substr (i + 1); }
inline std::string stem (const std::string& p) { std::string b = baseName (p); const size_t d = b.find_last_of ('.'); return d == std::string::npos ? b : b.substr (0, d); }

bool isWav (const std::string& n)
{
    if (n.size() < 5) return false;
    std::string ext = n.substr (n.size() - 4);
    for (auto& c : ext) c = (char) std::tolower ((unsigned char) c);
    return ext == ".wav";
}

struct Entry { std::string path, name, source; };

void findWavs (const std::string& dir, const std::string& source, std::vector<Entry>& out, int depth = 0)
{
    if (depth > 4 || (int) out.size() >= kMaxFiles) return;
    DIR* d = opendir (dir.c_str());
    if (! d) return;
    std::vector<std::string> found, dirs;
    while (dirent* e = readdir (d))
    {
        const std::string n = e->d_name;
        if (n.empty() || n[0] == '.' || n == "__MACOSX") continue;           // also skips macOS "._" files
        const std::string full = dir + "/" + n;
        struct stat st {};
        if (stat (full.c_str(), &st) != 0) continue;
        if (S_ISDIR (st.st_mode)) dirs.push_back (full);
        else if (isWav (n)) found.push_back (full);
    }
    closedir (d);
    std::sort (found.begin(), found.end());
    std::sort (dirs.begin(), dirs.end());
    for (auto& f : found) if ((int) out.size() < kMaxFiles) out.push_back ({ f, stem (f), source });
    for (auto& s : dirs) findWavs (s, source, out, depth + 1);
}

// MPC projects save their sample pool next to the .xpj as "<project>_[ProjectData]"
void findProjectPools (const std::string& dir, std::vector<std::pair<std::string, std::string>>& pools, int depth = 0)
{
    if (depth > 3 || pools.size() > 256) return;
    DIR* d = opendir (dir.c_str());
    if (! d) return;
    std::vector<std::string> dirs;
    while (dirent* e = readdir (d))
    {
        const std::string n = e->d_name;
        if (n.empty() || n[0] == '.' || n == "VST2 Plugins" || n == "__MACOSX") continue;
        const std::string full = dir + "/" + n;
        struct stat st {};
        if (stat (full.c_str(), &st) != 0 || ! S_ISDIR (st.st_mode)) continue;
        const std::string tag = "_[ProjectData]";
        if (n.size() > tag.size() && n.compare (n.size() - tag.size(), tag.size(), tag) == 0)
            pools.push_back ({ full, n.substr (0, n.size() - tag.size()) });
        else dirs.push_back (full);
    }
    closedir (d);
    std::sort (dirs.begin(), dirs.end());
    for (auto& s : dirs) findProjectPools (s, pools, depth + 1);
}

struct SampleBuf
{
    std::vector<float> l, r;
    double rate = 44100;
    int frames = 0;
};

struct Voice
{
    bool on = false;
    int wait = 0;              // samples until it starts
    double pos = 0, inc = 1;
    int age = 0;
    float gain = 1, gl = 1, gr = 1, env = 0, attInc = 1, decCoef = 1;
    int dir = 1;
};

} // namespace

class Recoil : public mpc::Plugin
{
public:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Recoil";
        info.vendor = "ECHOSCAPE";
        info.uniqueId = MPC_FOURCC ('E', 'R', 'c', 'l');
        info.version = 1000;
        info.isInstrument = false;
        info.numInputs = 2;
        info.numOutputs = 2;
        info.latencySamples = (int) ((200.0 + kShiftBaseMs + kLimiterMs) * 0.001 * 44100.0);
        return info;
    }

    Recoil() : mpc::Plugin (makeInfo())
    {
        scanLibrary();
        using namespace mpc;
        addParam (floatParam  ("output",    "Output",       -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam (boolParam   ("bypass",    "Bypass",       false));
        addParam (choiceParam ("lookahead", "Lookahead",    { "Off", "50 ms", "100 ms", "200 ms", "400 ms" }, 3));
        addParam (choiceParam ("trigmode",  "Trigger",      { "Audio", "MIDI", "Audio + MIDI" }, 0));
        addParam (choiceParam ("algo",      "Algorithm",    { "Drums", "General", "Complex" }, 0));
        addParam (floatParam  ("threshold", "Threshold",    -60.0f, 0.0f, -30.0f, "dB", 1));
        addParam (floatParam  ("detail",    "Detail",       0.0f, 100.0f, 50.0f, "%", 0));
        addParam (logParam    ("response",  "Response",     10.0f, 500.0f, 60.0f, "ms", 0));
        addParam (logParam    ("detlow",    "Det Low Cut",  20.0f, 2000.0f, 20.0f, "Hz", 0));
        addParam (logParam    ("dethigh",   "Det High Cut", 200.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam (boolParam   ("monitor",   "Monitor",      false));
        addParam (floatParam  ("dry",       "Dry",          -60.0f, 6.0f, 0.0f, "dB", 1));
        addParam (floatParam  ("layers",    "Layers",       -60.0f, 6.0f, 0.0f, "dB", 1));
        addParam (boolParam   ("limiter",   "Limiter",      true));
        addParam (floatParam  ("ceiling",   "Ceiling",      -12.0f, 0.0f, -0.3f, "dB", 1));
        const char* tag[2] = { "T ", "S " };
        const char* idt[2] = { "t_", "s_" };
        for (int l = 0; l < 2; ++l)
        {
            auto I = [&] (const char* s) { return keep (std::string (idt[l]) + s); };
            auto N = [&] (const char* s) { return keep (std::string (tag[l]) + s); };
            addParam (boolParam   (I ("on"),     N ("On"),       true));
            addParam (boolParam   (I ("solo"),   N ("Solo"),     false));
            addParam (intParam    (I ("sample"), N ("Sample"),   1, kMaxFiles, l == 0 ? 1 : 17));
            addParam (floatParam  (I ("vol"),    N ("Volume"),   -60.0f, 6.0f, l == 0 ? -6.0f : -8.0f, "dB", 1));
            addParam (floatParam  (I ("pitch"),  N ("Pitch"),    -12.0f, 12.0f, 0.0f, "st", 1));
            addParam (boolParam   (I ("rev"),    N ("Reverse"),  false));
            addParam (boolParam   (I ("pol"),    N ("Polarity"), false));
            addParam (floatParam  (I ("shift"),  N ("Shift"),    -4.0f, 4.0f, 0.0f, "ms", 2));
            addParam (logParam    (I ("att"),    N ("Attack"),   0.1f, 200.0f, 0.1f, "ms", 1));
            addParam (logParam    (I ("dec"),    N ("Decay"),    10.0f, 5000.0f, 5000.0f, "ms", 0));
            addParam (logParam    (I ("lowcut"), N ("Low Cut"),  20.0f, 2000.0f, 20.0f, "Hz", 0));
            addParam (logParam    (I ("hicut"),  N ("High Cut"), 500.0f, 20000.0f, 20000.0f, "Hz", 0));
            addParam (floatParam  (I ("width"),  N ("Width"),    0.0f, 200.0f, 100.0f, "%", 0));
            addParam (floatParam  (I ("pan"),    N ("Pan"),      -100.0f, 100.0f, 0.0f, "", 0));
            addParam (boolParam   (I ("follow"), N ("Pan Follow"), true));
            addParam (floatParam  (I ("dyn"),    N ("Dynamics"), 0.0f, 100.0f, 70.0f, "%", 0));
        }
        std::vector<std::string> views;
        for (int i = 0; i < kFactory; ++i) views.push_back (i < (int) lib_.size() ? lib_[(size_t) i].name : "-");
        views.push_back ("Your sample");
        auto vis = [&] (Param p) { p.automatable = false; addParam (p); };
        vis (choiceParam ("t_view", "T View", views, 0));
        vis (choiceParam ("s_view", "S View", views, 16));
        vis (intParam ("t_source", "T Source", 0, 999, 0));
        vis (intParam ("s_source", "S Source", 0, 999, 0));
        vis (choiceParam ("hit", "Hit", { "0", "1", "2", "3", "4", "5", "6", "7" }, 0));
        vis (choiceParam ("meter", "Meter", { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11" }, 0));
        if (numParams() != kNumParams) mpc::log ("Recoil: parameter count mismatch");

        for (int l = 0; l < 2; ++l) { selectSample (l, getInt (lp (l, lSample)), true); }
        addPresets();
        worker_ = std::thread ([this] { loaderLoop(); });
    }

    ~Recoil() override
    {
        { std::lock_guard<std::mutex> g (loadMutex_); quit_ = true; }
        loadCv_.notify_all();
        if (worker_.joinable()) worker_.join();
        for (int l = 0; l < 2; ++l) delete current_[l].load();
        for (auto& r : retired_) delete r.first;
    }

    // ------------------------------------------------------------ host interface
    bool formatValue (int index, float plain, std::string& out) override
    {
        for (int l = 0; l < 2; ++l)
        {
            if (index == lp (l, lSample))
            {
                const int i = wrap ((int) std::lrint (plain) - 1);
                out = lib_.empty() ? "No samples" : std::to_string (i + 1) + " " + lib_[(size_t) i].name;
                return true;
            }
            if (index == vp (l == 0 ? vTSource : vSSource))
            {
                const int i = wrap (getInt (lp (l, lSample)) - 1);
                out = lib_.empty() ? "-" : lib_[(size_t) i].source;
                return true;
            }
            if (index == lp (l, lDecay) && plain >= 4990.0f) { out = "Hold"; return true; }
            if (index == lp (l, lVolume) && plain <= -59.5f) { out = "Off"; return true; }
            if (index == lp (l, lShift)) { char b[24]; std::snprintf (b, sizeof b, "%+.2f ms", (double) plain); out = b; return true; }
        }
        if (index == gDry || index == gLayers) { if (plain <= -59.5f) { out = "Off"; return true; } }
        return false;
    }

    void parameterChanged (int index, float plain) override
    {
        for (int l = 0; l < 2; ++l)
            if (index == lp (l, lSample)) selectSample (l, (int) std::lrint (plain), false);
        if (index == gLookahead) updateLatency();
    }

    void saveExtraState (std::vector<uint8_t>& out) override
    {
        out.assign ({ 'R', 'C', 'L', '1' });
        for (int l = 0; l < 2; ++l)
        {
            const int i = wrap (getInt (lp (l, lSample)) - 1);
            const std::string n = lib_.empty() ? std::string() : relName (lib_[(size_t) i].path);
            const uint32_t len = (uint32_t) n.size();
            out.insert (out.end(), (const uint8_t*) &len, (const uint8_t*) &len + 4);
            out.insert (out.end(), n.begin(), n.end());
        }
    }
    void loadExtraState (const uint8_t* data, size_t size) override
    {
        holdVis_.store ((int) (sampleRate_ * 3.0), std::memory_order_relaxed);   // keep the restored visual values for a moment
        if (size < 4 || std::memcmp (data, "RCL1", 4) != 0) return;
        size_t at = 4;
        for (int l = 0; l < 2; ++l)
        {
            if (at + 4 > size) return;
            uint32_t len; std::memcpy (&len, data + at, 4); at += 4;
            if (at + len > size) return;
            const std::string n (reinterpret_cast<const char*> (data + at), len); at += len;
            for (size_t i = 0; i < lib_.size(); ++i)
                if (relName (lib_[i].path) == n)
                {
                    if (wrap (getInt (lp (l, lSample)) - 1) != (int) i) { set (lp (l, lSample), (float) (i + 1)); selectSample (l, (int) i + 1, false, false); }
                    break;
                }
        }
    }

    void prepare (double sr, int) override
    {
        sampleRate_ = sr;
        const int maxDelay = (int) ((400.0 + kShiftBaseMs + kLimiterMs) * 0.001 * sr) + 8;
        dryL_.assign ((size_t) maxDelay, 0.0f); dryR_.assign ((size_t) maxDelay, 0.0f);
        limL_.assign (256, 0.0f); limR_.assign (256, 0.0f);
        updateLatency();
        reset();
    }

    void reset() override
    {
        std::fill (dryL_.begin(), dryL_.end(), 0.0f); std::fill (dryR_.begin(), dryR_.end(), 0.0f);
        std::fill (limL_.begin(), limL_.end(), 0.0f); std::fill (limR_.begin(), limR_.end(), 0.0f);
        dryW_ = 0; limW_ = 0; limGain_ = 1;
        for (auto& vs : voices_) for (auto& v : vs) v = Voice();
        for (auto* f : { &detHp_, &detLp_, &b1_, &b2a_, &b2b_, &b3_ }) f->reset();
        for (int l = 0; l < 2; ++l) { hpL_[l].reset(); hpR_[l].reset(); lpL_[l].reset(); lpR_[l].reset(); }
        for (auto& e : fast_) e = 0;
        for (auto& e : slow_) e = 0;
        eL_ = eR_ = 0; prevX_ = 0; levelEnv_ = 0; sinceHit_ = 1 << 30; armed_ = true; refLevel_ = 0.05f; pendCount_ = 0; pendVoice_[0] = pendVoice_[1] = nullptr; hitVis_ = 0; meterEnv_ = 0; bypassMix_ = getBool (gBypass) ? 1.0f : 0.0f;
        clickN_ = 0;
    }

    void process (mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.outputs[1];
        blocks_.fetch_add (1, std::memory_order_release);
        SampleBuf* buf[2] = { current_[0].load (std::memory_order_acquire), current_[1].load (std::memory_order_acquire) };
        updateBlock();

        int ev = 0;
        const int trigMode = getInt (gTrigMode);
        for (int i = 0; i < n; ++i)
        {
            const float xl = inL[i], xr = inR[i];
            // ---- detection on the live (un-delayed) input
            bool trig = false; float hitLevel = 0, hitPan = 0;
            const float d = detect (xl, xr, trig, hitLevel, hitPan);
            while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset <= i)
            {
                const auto& m = ctx.midi[ev++];
                if (m.isNoteOn() && trigMode != 0) { trig = true; hitLevel = std::max (hitLevel, refLevel_ * m.velocity() / 127.0f); hitPan = 0; }
            }
            if (trig) { startHit (buf, hitLevel, hitPan); pendPeak_ = hitLevel; pendCount_ = confirmSamples_; pendMidi_ = hitLevel >= refLevel_ * 0.999f && trigMode != 0; }
            if (pendCount_ > 0)
            {
                pendPeak_ = std::max (pendPeak_, levelEnv_);
                if (--pendCount_ == 0) confirmHit();
            }

            // ---- dry through the look-ahead delay
            const int size = (int) dryL_.size();
            dryL_[(size_t) dryW_] = xl; dryR_[(size_t) dryW_] = xr;
            const int rd = (dryW_ - delaySamples_ + size) % size;
            dryW_ = (dryW_ + 1) % size;
            const float dl = dryL_[(size_t) rd], dr = dryR_[(size_t) rd];

            // ---- layers
            float lay[2][2] = { { 0, 0 }, { 0, 0 } };
            for (int l = 0; l < 2; ++l)
            {
                if (! layerOn_[l] || buf[l] == nullptr || buf[l]->frames < 2) continue;
                const SampleBuf& b = *buf[l];
                float sl = 0, sr = 0;
                for (auto& v : voices_[l])
                {
                    if (! v.on) continue;
                    if (v.wait > 0) { --v.wait; continue; }
                    const int i0 = (int) v.pos;
                    if (i0 < 0 || i0 + 1 >= b.frames) { v.on = false; continue; }
                    const float fr = (float) (v.pos - i0);
                    const float a = b.l[(size_t) i0] + (b.l[(size_t) i0 + 1] - b.l[(size_t) i0]) * fr;
                    const float c = b.r[(size_t) i0] + (b.r[(size_t) i0 + 1] - b.r[(size_t) i0]) * fr;
                    if (v.env < 1.0f && v.age * v.attInc < 1.0f) v.env = std::min (1.0f, v.age * v.attInc + v.attInc);
                    else { v.env = std::min (v.env, 1.0f) * v.decCoef; }
                    if (v.env < 1.0e-4f && v.age > 64) { v.on = false; continue; }
                    sl += a * v.gain * v.gl * v.env; sr += c * v.gain * v.gr * v.env;
                    v.pos += v.inc; ++v.age;
                }
                // width (M/S), filters
                const float m = 0.5f * (sl + sr), s = 0.5f * (sl - sr) * width_[l];
                sl = m + s; sr = m - s;
                double lo, bp, hi;
                if (lowCutOn_[l]) { hpL_[l].tick (sl, lo, bp, hi); sl = (float) hi; hpR_[l].tick (sr, lo, bp, hi); sr = (float) hi; }
                if (highCutOn_[l]) { lpL_[l].tick (sl, lo, bp, hi); sl = (float) lo; lpR_[l].tick (sr, lo, bp, hi); sr = (float) lo; }
                if (std::fabs (sl) < 1.0e-20f) sl = 0.0f;
                if (std::fabs (sr) < 1.0e-20f) sr = 0.0f;
                lay[l][0] = sl * layerGain_[l]; lay[l][1] = sr * layerGain_[l];
            }

            // ---- mix
            float yl, yr;
            if (monitor_)
            {
                const float click = clickN_ > 0 ? ((clickN_-- & 16) ? 0.5f : -0.5f) * (clickN_ / 200.0f) : 0.0f;
                yl = yr = d + click;
            }
            else
            {
                const bool anySolo = solo_[0] || solo_[1];
                const float dryG = anySolo ? 0.0f : dryGain_;
                yl = dl * dryG; yr = dr * dryG;
                for (int l = 0; l < 2; ++l)
                    if (! anySolo || solo_[l]) { yl += lay[l][0] * layersGain_; yr += lay[l][1] * layersGain_; }
            }
            // ---- limiter (fixed 1.5 ms look-ahead, always in the signal path so latency stays constant)
            limiter (yl, yr);
            // ---- click-free bypass against the equally delayed dry signal
            bypassMix_ += (bypassTarget_ - bypassMix_) * 0.003f;
            const float dl2 = limDryL_, dr2 = limDryR_;
            yl = yl + (dl2 - yl) * bypassMix_;
            yr = yr + (dr2 - yr) * bypassMix_;
            outGain_ += 0.002f * (outTarget_ - outGain_);
            yl *= outGain_; yr *= outGain_;
            outL[i] = (std::isfinite (yl) && std::fabs (yl) > 1.0e-20f) ? yl : 0.0f;     // no NaN, no denormals out
            outR[i] = (std::isfinite (yr) && std::fabs (yr) > 1.0e-20f) ? yr : 0.0f;
            meterEnv_ = std::max (meterEnv_ * 0.9997f, std::max (std::fabs (yl), std::fabs (yr)));
        }
        updateVisuals (n);
    }

#ifdef RECOIL_TEST
public:
    std::vector<int> debugHits, debugConfirmed;
    int debugClock = 0;
#endif
private:
    // ------------------------------------------------------------ library
    void scanLibrary()
    {
        findWavs (mpc::contentPath ("Samples/Transient"), "Factory: Transient", lib_);
        findWavs (mpc::contentPath ("Samples/Snapback"), "Factory: Snapback", lib_);
        const std::string vst = parentDir (mpc::pluginFolder());
        if (baseName (vst) == "VST2 Plugins")
        {
            const std::string drive = parentDir (vst);
            findWavs (drive + "/Recoil Samples", "Recoil Samples", lib_);
            std::vector<std::pair<std::string, std::string>> pools;
            findProjectPools (drive, pools);
            for (auto& p : pools) findWavs (p.first, "Pool: " + p.second, lib_);
        }
        mpc::log ("Recoil: %d samples (factory, Recoil Samples, project pools)", (int) lib_.size());
    }
    int wrap (int i) const { const int n = std::max (1, (int) lib_.size()); return ((i % n) + n) % n; }
    static std::string relName (const std::string& p) { return baseName (parentDir (p)) + "/" + baseName (p); }

    // load request (parameter thread); the worker does the reading
    void selectSample (int layer, int value, bool now, bool setVisuals = true)
    {
        if (lib_.empty()) return;
        const int i = wrap (value - 1);
        if (setVisuals)
        {
            set (vp (layer == 0 ? vTView : vSView), (float) (i < kFactory ? i : kFactory));
            set (vp (layer == 0 ? vTSource : vSSource), (float) (hashText (lib_[(size_t) i].source) % 1000u));
        }
        if (now) { publish (layer, loadSample (lib_[(size_t) i].path)); loaded_[layer] = i; return; }
        { std::lock_guard<std::mutex> g (loadMutex_); want_[layer] = i; }
        loadCv_.notify_all();
    }

    static SampleBuf* loadSample (const std::string& path)
    {
        dsp::WavData w;
        if (! dsp::loadWav (path, w) || w.numFrames() < 2) return nullptr;
        auto* b = new SampleBuf();
        b->rate = w.sampleRate;
        b->frames = (int) std::min (w.numFrames(), (size_t) (kMaxSampleSec * w.sampleRate));
        b->l.assign (w.channels[0].begin(), w.channels[0].begin() + b->frames);
        const auto& rc = w.channels.size() > 1 ? w.channels[1] : w.channels[0];
        b->r.assign (rc.begin(), rc.begin() + b->frames);
        b->l.push_back (0); b->r.push_back (0);                 // guard sample for interpolation
        return b;
    }

    void publish (int layer, SampleBuf* b)
    {
        SampleBuf* old = current_[layer].exchange (b, std::memory_order_acq_rel);
        if (old) retired_.push_back ({ old, blocks_.load (std::memory_order_acquire) });
    }

    void loaderLoop()
    {
        std::unique_lock<std::mutex> lock (loadMutex_);
        while (! quit_)
        {
            loadCv_.wait_for (lock, std::chrono::milliseconds (200));
            if (quit_) break;
            for (int l = 0; l < 2; ++l)
            {
                const int w = want_[l];
                if (w < 0 || w == loaded_[l]) continue;
                lock.unlock();
                std::this_thread::sleep_for (std::chrono::milliseconds (120));    // let a turning knob settle
                lock.lock();
                if (want_[l] != w) continue;
                const std::string path = lib_[(size_t) w].path;
                lock.unlock();
                SampleBuf* b = loadSample (path);
                lock.lock();
                publish (l, b);
                loaded_[l] = w;
            }
            // free buffers the audio thread can no longer be using
            const uint64_t now = blocks_.load (std::memory_order_acquire);
            for (size_t k = 0; k < retired_.size();)
                if (now > retired_[k].second + 2) { delete retired_[k].first; retired_.erase (retired_.begin() + (long) k); }
                else ++k;
        }
    }

    // ------------------------------------------------------------ detection
    float detect (float xl, float xr, bool& trig, float& level, float& pan)
    {
        float x = 0.5f * (xl + xr);
        double lo, bp, hi;
        if (detLowOn_) { detHp_.tick (x, lo, bp, hi); x = (float) hi; }
        if (detHighOn_) { detLp_.tick (x, lo, bp, hi); x = (float) lo; }
        eL_ += (std::fabs (xl) > eL_ ? 0.3f : 0.002f) * (std::fabs (xl) - eL_);
        eR_ += (std::fabs (xr) > eR_ ? 0.3f : 0.002f) * (std::fabs (xr) - eR_);
        {
            const float a = std::fabs (x);                               // plain level, for threshold and dynamics
            levelEnv_ += (a > levelEnv_ ? fa_ : lr_) * (a - levelEnv_);
        }
        ++sinceHit_;
#ifdef RECOIL_TEST
        ++debugClock;
#endif
        if (getInt (gTrigMode) == 1) return x;                        // MIDI only
        float ratio = 0, f = 0;
        if (algo_ == 2)                                                // complex: three bands, any can fire
        {
            b1_.tick (x, lo, bp, hi); const float low = (float) lo;
            b2a_.tick (x, lo, bp, hi); b2b_.tick (lo, lo, bp, hi); const float mid = (float) (x - low - hi);
            b3_.tick (x, lo, bp, hi); const float high = (float) hi;
            const float bands[3] = { low, mid * 1.4f, high * 2.0f };
            for (int k = 0; k < 3; ++k)
            {
                const float a = std::fabs (bands[k]);
                fast_[k] += (a > fast_[k] ? fa_ : fr_) * (a - fast_[k]);
                slow_[k] += (a > slow_[k] ? sa_ : sr_) * (a - slow_[k]);
                const float r = fast_[k] / std::max (1.0e-6f, slow_[k]);
                if (r > ratio) { ratio = r; f = fast_[k]; }
            }
        }
        else
        {
            const float emph = algo_ == 0 ? x + 0.8f * (x - prevX_) : x;     // drums: favour the attack
            prevX_ = x;
            const float a = std::fabs (emph);
            fast_[0] += (a > fast_[0] ? fa_ : fr_) * (a - fast_[0]);
            slow_[0] += (a > slow_[0] ? sa_ : sr_) * (a - slow_[0]);
            f = fast_[0];
            ratio = f / std::max (1.0e-6f, slow_[0]);
        }
        if (! armed_ && (ratio < 1.15f || sinceHit_ > responseSamples_ * 4)) armed_ = true;
        const float lv = levelEnv_;
        if (armed_ && sinceHit_ > responseSamples_ && lv > threshLin_ && ratio > ratioK_ && f > 1.0e-5f)
        {
            trig = true; armed_ = false; sinceHit_ = 0;
#ifdef RECOIL_TEST
            debugHits.push_back (debugClock);
#endif
            level = lv;
            pan = (eL_ - eR_) / std::max (1.0e-6f, eL_ + eR_);
        }
        refLevel_ = std::max (refLevel_ * 0.999999f, 1.0e-4f);
        return x;
    }

    // A hit's real size is known a few ms after it starts: keep it if it is loud enough compared
    // with recent hits (Detail), set its layers' level from its peak (Dynamics), or cancel it.
    void confirmHit()
    {
        const bool keep = pendMidi_ || pendPeak_ >= refLevel_ * relK_;
        for (int l = 0; l < 2; ++l)
        {
            Voice* v = pendVoice_[l];
            if (! v || ! v->on) continue;
            if (! keep) { v->on = false; continue; }
            const float rel = std::clamp (pendPeak_ / std::max (1.0e-5f, std::max (refLevel_, pendPeak_)), 0.05f, 1.0f);
            v->gain = (1.0f - dyn_[l] + dyn_[l] * rel) * (polarity_[l] ? -1.0f : 1.0f);
        }
        if (! keep) return;
        refLevel_ = std::max (refLevel_ * 0.97f, pendPeak_);
        if (holdVis_.load (std::memory_order_relaxed) <= 0) hitVis_ = 7;
        clickN_ = 200;
#ifdef RECOIL_TEST
        debugConfirmed.push_back (debugClock);
#endif
    }

    // schedule both layers for a hit detected now (it reaches the output delaySamples_ later)
    void startHit (SampleBuf* buf[2], float level, float pan)
    {
        pendVoice_[0] = pendVoice_[1] = nullptr;
        for (int l = 0; l < 2; ++l)
        {
            if (! layerOn_[l] || buf[l] == nullptr) continue;
            const SampleBuf& b = *buf[l];
            Voice* v = &voices_[l][0];
            for (auto& o : voices_[l]) if (! o.on) { v = &o; break; } else if (o.age > v->age) v = &o;
            *v = Voice();
            v->on = true;
            v->inc = b.rate / sampleRate_ * pitchRatio_[l];
            v->dir = reverse_[l] ? -1 : 1;
            const double lenOut = (b.frames - 1) / v->inc;
            const double hitAt = delaySamples_ + shift_[l];                       // samples until the hit leaves the dry delay
            double start = l == 0 ? hitAt : hitAt - lenOut;                       // snapback ends on the hit
            double skip = 0;
            if (start < 0) { skip = -start * v->inc; start = 0; }                   // not enough look-ahead: start part-way in
            v->wait = (int) std::lrint (start);
            v->pos = reverse_[l] ? (b.frames - 2) - skip : skip;
            if (reverse_[l]) v->inc = -v->inc;
            // dynamics: follow the hit's level relative to recent hits
            const float rel = std::clamp (level / std::max (1.0e-5f, refLevel_), 0.05f, 1.5f);
            v->gain = (1.0f - dyn_[l] + dyn_[l] * rel) * (polarity_[l] ? -1.0f : 1.0f);
            const float p = std::clamp (panBase_[l] + (follow_[l] ? -pan : 0.0f), -1.0f, 1.0f);
            v->gl = std::cos ((p + 1) * 0.785398f) * 1.4142f; v->gr = std::sin ((p + 1) * 0.785398f) * 1.4142f;
            v->attInc = 1.0f / std::max (1.0f, attackSamples_[l]);
            v->env = attackSamples_[l] <= 4 ? 1.0f : 0.0f;
            v->decCoef = decayHold_[l] ? 1.0f : std::exp (-1.0f / std::max (1.0f, decaySamples_[l] * 0.25f));
            pendVoice_[l] = v;
        }
    }

    // ------------------------------------------------------------ limiter
    void limiter (float& l, float& r)
    {
        const int size = (int) limL_.size();
        limL_[(size_t) limW_] = l; limR_[(size_t) limW_] = r;
        const int rd = (limW_ - limiterSamples_ + size) % size;
        // the delayed dry, aligned with the limiter output, is what Bypass crossfades to
        limDryL_ = dryTapL (); limDryR_ = dryTapR ();
        float peak = 0;
        for (int k = 0; k <= limiterSamples_; ++k) { const int i = (limW_ - k + size) % size; peak = std::max (peak, std::max (std::fabs (limL_[(size_t) i]), std::fabs (limR_[(size_t) i]))); }
        limW_ = (limW_ + 1) % size;
        float target = 1.0f;
        if (limiterOn_ && peak > ceilingLin_) target = ceilingLin_ / peak;
        limGain_ = target < limGain_ ? target : limGain_ + (target - limGain_) * 0.0008f;   // instant down, slow release
        l = limL_[(size_t) rd] * limGain_;
        r = limR_[(size_t) rd] * limGain_;
        if (limiterOn_) { l = std::clamp (l, -ceilingLin_, ceilingLin_); r = std::clamp (r, -ceilingLin_, ceilingLin_); }
    }
    float dryTapL() const { const int size = (int) dryL_.size(); return dryL_[(size_t) ((dryW_ - 1 - delaySamples_ - limiterSamples_ + 2 * size) % size)]; }
    float dryTapR() const { const int size = (int) dryR_.size(); return dryR_[(size_t) ((dryW_ - 1 - delaySamples_ - limiterSamples_ + 2 * size) % size)]; }

    // ------------------------------------------------------------ per block
    void updateLatency()
    {
        const double ms = kLookaheadMs[std::clamp (getInt (gLookahead), 0, 4)];
        limiterSamples_ = (int) std::lrint (kLimiterMs * 0.001 * sampleRate_);
        // the dry signal is delayed by look-ahead + shift headroom; the limiter adds its own 1.5 ms
        const int lat = (int) std::lrint ((ms + kShiftBaseMs) * 0.001 * sampleRate_);
        latencyWanted_.store (lat + limiterSamples_, std::memory_order_relaxed);
        delaySamples_ = lat;
        if (lat + limiterSamples_ != reportedLatency_) { reportedLatency_ = lat + limiterSamples_; setLatency (reportedLatency_); }
    }

    void updateBlock()
    {
        const double sr = sampleRate_;
        outTarget_ = dbGain (get (gOutput));
        bypassTarget_ = getBool (gBypass) ? 1.0f : 0.0f;
        algo_ = getInt (gAlgo);
        threshLin_ = dbGain (get (gThreshold));
        ratioK_ = 3.0f - get (gDetail) * 0.0175f;                // detail 0 -> 3.0 (strong hits only), 100 -> 1.25
        {   // and level relative to recent hits: Detail 0 -> -3 dB, 50 -> -14 dB, 100 -> -30 dB (ghost notes)
            const float d = get (gDetail);
            relK_ = std::pow (10.0f, (-3.0f - 0.18f * d - 0.0009f * d * d) / 20.0f);
        }
        lr_ = 1.0f - std::exp (-1.0f / (0.012f * (float) sr));
        confirmSamples_ = std::max (16, (int) (0.003 * sr));        // 3 ms, inside the 4 ms shift room
        responseSamples_ = (int) (get (gResponse) * 0.001 * sr);
        const float fastA = algo_ == 0 ? 0.0002f : 0.001f, fastR = algo_ == 0 ? 0.006f : 0.02f;
        const float slowA = algo_ == 0 ? 0.015f : 0.04f, slowR = algo_ == 0 ? 0.08f : 0.25f;
        fa_ = 1.0f - std::exp (-1.0f / (fastA * (float) sr)); fr_ = 1.0f - std::exp (-1.0f / (fastR * (float) sr));
        sa_ = 1.0f - std::exp (-1.0f / (slowA * (float) sr)); sr_ = 1.0f - std::exp (-1.0f / (slowR * (float) sr));
        const float dlc = get (gDetLow), dhc = get (gDetHigh);
        detLowOn_ = dlc > 21.0f; detHighOn_ = dhc < 19900.0f;
        if (dlc != cDetLow_) { detHp_.set (dlc, 0.707, sr); cDetLow_ = dlc; }
        if (dhc != cDetHigh_) { detLp_.set (dhc, 0.707, sr); cDetHigh_ = dhc; }
        if (! bandsReady_) { b1_.set (200, 0.707, sr); b2a_.set (2000, 0.707, sr); b2b_.set (2000, 0.707, sr); b3_.set (2000, 0.707, sr); bandsReady_ = true; }
        monitor_ = getBool (gMonitor);
        dryGain_ = dbGain (get (gDry));
        layersGain_ = dbGain (get (gLayers));
        limiterOn_ = getBool (gLimiter);
        ceilingLin_ = dbGain (get (gCeiling));
        for (int l = 0; l < 2; ++l)
        {
            layerOn_[l] = getBool (lp (l, lOn));
            solo_[l] = getBool (lp (l, lSolo));
            layerGain_[l] = dbGain (get (lp (l, lVolume)));
            pitchRatio_[l] = std::exp2 (get (lp (l, lPitch)) / 12.0);
            reverse_[l] = getBool (lp (l, lReverse));
            polarity_[l] = getBool (lp (l, lPolarity));
            shift_[l] = get (lp (l, lShift)) * 0.001 * sr;
            attackSamples_[l] = get (lp (l, lAttack)) * 0.001f * (float) sr;
            decayHold_[l] = get (lp (l, lDecay)) >= 4990.0f;
            decaySamples_[l] = get (lp (l, lDecay)) * 0.001f * (float) sr;
            const float lc = get (lp (l, lLowCut)), hc = get (lp (l, lHighCut));
            lowCutOn_[l] = lc > 21.0f; highCutOn_[l] = hc < 19900.0f;
            if (lc != cLow_[l]) { hpL_[l].set (lc, 0.707, sr); hpR_[l].set (lc, 0.707, sr); cLow_[l] = lc; }
            if (hc != cHigh_[l]) { lpL_[l].set (hc, 0.707, sr); lpR_[l].set (hc, 0.707, sr); cHigh_[l] = hc; }
            width_[l] = get (lp (l, lWidth)) * 0.01f;
            panBase_[l] = get (lp (l, lPan)) * 0.01f;
            follow_[l] = getBool (lp (l, lFollow));
            dyn_[l] = get (lp (l, lDynamics)) * 0.01f;
        }
    }

    // Hit flash and output meter for the PERFORM page (values a radio-button "film strip" shows)
    void updateVisuals (int n)
    {
        int hold = holdVis_.load (std::memory_order_relaxed);
        if (hold > 0) { holdVis_.store (std::max (0, hold - n), std::memory_order_relaxed); return; }
        visClock_ += n;
        if (visClock_ < (int) (sampleRate_ * 0.025)) return;
        visClock_ = 0;
        if (hitVis_ > 0) --hitVis_;
        if (hitVis_ != lastHitVis_) { lastHitVis_ = hitVis_; set (vp (vHit), (float) hitVis_); }
        const float db = 20.0f * std::log10 (std::max (1.0e-5f, meterEnv_));
        const int m = std::clamp ((int) ((db + 48.0f) / 4.0f), 0, 11);
        if (m != lastMeter_) { lastMeter_ = m; set (vp (vMeter), (float) m); }
    }

    // ------------------------------------------------------------ presets
    void addPresets()
    {
        struct P { const char* name; int t, s; float tv, sv, tAtt, tDec, sAtt, tLow, sLow, tHigh, sHigh, tWidth, sWidth, sPitch; };
        const P presets[] = {
            //  name                 T   S   Tvol  Svol  Tatt Tdec  Satt  Tlow Slow  Thigh   Shigh  Tw   Sw   Sp
            { "Analog Snap",          1, 18, -8,  -10,  0.1f, 5000, 5,    150, 200,  20000, 12000, 100, 120, 0 },
            { "Vinyl Air",            3, 29, -9,  -12,  0.1f, 5000, 30,   300, 300,  12000, 9000,  120, 160, 0 },
            { "Hyperpop Glitch Hit", 14, 23, -7,  -8,   0.1f, 400,  0.1f, 200, 200,  20000, 20000, 150, 150, 2 },
            { "Tape Rewind Kick",    13, 21, -6,  -10,  0.1f, 300,  10,   20,  100,  6000,  8000,  60,  120, 0 },
            { "Clap Tail Lift",      11, 22, -8,  -9,   0.1f, 5000, 5,    250, 250,  14000, 12000, 140, 170, 0 },
            { "Sizzle Top",           6, 28, -10, -12,  0.1f, 200,  10,   3000, 3000, 20000, 20000, 200, 200, 0 },
            { "Sub Boom",            13, 26, -6,  -9,   0.1f, 600,  20,   20,  20,   2000,  3000,  0,   40,  0 },
            { "Laser Pop",           16, 27, -9,  -10,  0.1f, 300,  1,    400, 300,  20000, 20000, 140, 160, 0 },
            { "Foley Snap",           5, 19, -8,  -11,  0.1f, 5000, 15,   300, 300,  16000, 12000, 120, 140, 0 },
            { "Riser Snare",          4, 25, -9,  -9,   0.1f, 5000, 40,   200, 200,  20000, 14000, 110, 180, 0 },
            { "Granular Rush",        7, 32, -10, -9,   2,    800,  20,   300, 300,  14000, 14000, 160, 200, 0 },
            { "Slushwave Haze",       9, 24, -12, -10,  3,    5000, 40,   500, 300,  8000,  7000,  150, 180, -2 },
            { "Clean Click",          1, 17, -9,  -60,  0.1f, 200,  1,    400, 200,  20000, 20000, 100, 100, 0 },
        };
        for (const auto& p : presets)
        {
            std::vector<float> v ((size_t) numParams());
            for (int i = 0; i < numParams(); ++i) v[(size_t) i] = param (i).def;
            auto L = [&] (int l, int k, float val) { v[(size_t) lp (l, k)] = val; };
            L (0, lSample, (float) p.t); L (1, lSample, (float) p.s);
            L (0, lVolume, p.tv); L (1, lVolume, p.sv);
            L (0, lAttack, p.tAtt); L (0, lDecay, p.tDec); L (1, lAttack, p.sAtt);
            L (0, lLowCut, p.tLow); L (1, lLowCut, p.sLow); L (0, lHighCut, p.tHigh); L (1, lHighCut, p.sHigh);
            L (0, lWidth, p.tWidth); L (1, lWidth, p.sWidth); L (1, lPitch, p.sPitch);
            v[(size_t) vp (vTView)] = (float) (p.t - 1); v[(size_t) vp (vSView)] = (float) (p.s - 1);
            addProgram (p.name, v);
        }
    }

    const char* keep (const std::string& s) { strings_.push_back (std::make_unique<std::string> (s)); return strings_.back()->c_str(); }

    // ------------------------------------------------------------ members
    std::vector<std::unique_ptr<std::string>> strings_;
    std::vector<Entry> lib_;
    double sampleRate_ = 44100.0;
    // loading
    std::atomic<SampleBuf*> current_[2] { { nullptr }, { nullptr } };
    std::vector<std::pair<SampleBuf*, uint64_t>> retired_;
    std::atomic<uint64_t> blocks_ { 0 };
    std::mutex loadMutex_;
    std::condition_variable loadCv_;
    std::thread worker_;
    int want_[2] = { -1, -1 }, loaded_[2] = { -1, -1 };
    bool quit_ = false;
    // delays
    std::vector<float> dryL_, dryR_, limL_, limR_;
    int dryW_ = 0, limW_ = 0, delaySamples_ = 0, limiterSamples_ = 66, reportedLatency_ = -1;
    std::atomic<int> latencyWanted_ { 0 };
    float limGain_ = 1, limDryL_ = 0, limDryR_ = 0;
    // detection
    Svf detHp_, detLp_, b1_, b2a_, b2b_, b3_;
    bool detLowOn_ = false, detHighOn_ = false, bandsReady_ = false, armed_ = true;
    float cDetLow_ = -1, cDetHigh_ = -1;
    float fast_[3] {}, slow_[3] {}, fa_ = 0.1f, fr_ = 0.01f, sa_ = 0.01f, sr_ = 0.001f, prevX_ = 0, eL_ = 0, eR_ = 0;
    Voice* pendVoice_[2] = { nullptr, nullptr };
    float pendPeak_ = 0; int pendCount_ = 0, confirmSamples_ = 132; bool pendMidi_ = false;
    float threshLin_ = 0.03f, ratioK_ = 2.0f, relK_ = 0.1f, refLevel_ = 0.05f, levelEnv_ = 0, lr_ = 0.002f;
    int algo_ = 0, responseSamples_ = 2646, sinceHit_ = 1 << 30;
    // layers
    Voice voices_[2][kVoices];
    Svf hpL_[2], hpR_[2], lpL_[2], lpR_[2];
    float cLow_[2] = { -1, -1 }, cHigh_[2] = { -1, -1 };
    bool layerOn_[2] {}, solo_[2] {}, reverse_[2] {}, polarity_[2] {}, follow_[2] {}, lowCutOn_[2] {}, highCutOn_[2] {}, decayHold_[2] {};
    float layerGain_[2] {}, width_[2] {}, panBase_[2] {}, dyn_[2] {}, attackSamples_[2] {}, decaySamples_[2] {};
    double pitchRatio_[2] = { 1, 1 }, shift_[2] {};
    // output
    bool monitor_ = false, limiterOn_ = true;
    float dryGain_ = 1, layersGain_ = 1, ceilingLin_ = 0.966f, outTarget_ = 1, outGain_ = 1, bypassTarget_ = 0, bypassMix_ = 0;
    int clickN_ = 0;
    // visuals
    std::atomic<int> holdVis_ { 0 };
    int hitVis_ = 0, lastHitVis_ = -1, lastMeter_ = -1, visClock_ = 0;
    float meterEnv_ = 0;
};

MPC_PLUGIN_ENTRY (Recoil)
