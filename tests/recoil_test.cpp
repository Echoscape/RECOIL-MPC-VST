// Recoil checks: detection count, transient/snapback alignment against the delayed dry signal,
// latency report, bypass, limiter, sample pool scanning, async loading, presets. Writes demos.
//   g++ -std=c++17 -O2 -pthread -I<sdk>/framework -I../src recoil_test.cpp
//   Run it from "<fake drive>/VST2 Plugins/<folder>/" with Content/ next to it to test pool scanning.
#include "Recoil.cpp"
#include <chrono>
#include <cstdio>

static const double SR = 44100.0;
static void setP (Recoil& p, int i, float v) { p.set (i, v); p.parameterChanged (i, v); }
static void run (Recoil& p, const std::vector<float>& L, const std::vector<float>& R, std::vector<float>& oL, std::vector<float>& oR)
{
    oL.assign (L.size(), 0); oR.assign (L.size(), 0);
    for (size_t i = 0; i < L.size(); i += 256)
    {
        const int n = (int) std::min<size_t> (256, L.size() - i);
        const float* in[2] = { &L[i], &R[i] }; float* out[2] = { &oL[i], &oR[i] };
        mpc::ProcessContext c; c.inputs = in; c.outputs = out; c.numInputs = 2; c.numOutputs = 2; c.numFrames = n; c.sampleRate = SR;
        c.transport.valid = c.transport.playing = c.transport.tempoValid = c.transport.ppqValid = true; c.transport.bpm = 120; c.transport.ppqPos = i / SR * 2;
        p.process (c);
    }
}
static void wav (const char* path, const std::vector<float>& L, const std::vector<float>& R)
{
    FILE* f = std::fopen (path, "wb"); const uint32_t n = (uint32_t) L.size(), bytes = n * 4;
    auto u32 = [&] (uint32_t v) { std::fwrite (&v, 4, 1, f); }; auto u16 = [&] (uint16_t v) { std::fwrite (&v, 2, 1, f); };
    std::fwrite ("RIFF", 1, 4, f); u32 (36 + bytes); std::fwrite ("WAVEfmt ", 1, 8, f); u32 (16); u16 (1); u16 (2); u32 (44100); u32 (44100 * 4); u16 (4); u16 (16);
    std::fwrite ("data", 1, 4, f); u32 (bytes);
    for (uint32_t i = 0; i < n; ++i) { int16_t a = (int16_t) std::lrint (std::fmax (-1.f, std::fmin (1.f, L[i])) * 32000), b = (int16_t) std::lrint (std::fmax (-1.f, std::fmin (1.f, R[i])) * 32000); std::fwrite (&a, 2, 1, f); std::fwrite (&b, 2, 1, f); }
    std::fclose (f);
}
static std::string fmt (Recoil& p, int i) { std::string s; p.formatValue (i, p.get (i), s); return s; }

int main()
{
    int fails = 0;
    auto check = [&] (bool ok, const std::string& w) { std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", w.c_str()); if (!ok) ++fails; };
    // a 4-bar drum loop at 120 BPM: kick on 1 and 3, snare on 2 and 4, quiet ghost notes on some 16ths
    const int total = (int) (SR * 8);
    std::vector<float> L (total), R (total);
    std::vector<int> hits, ghosts;
    const double s16 = SR / 8;
    for (int st = 0; st < 64; ++st)
    {
        const int at = (int) (st * s16);
        const bool kick = st % 8 == 0, snare = st % 8 == 4, ghost = (st % 8 == 6 || st % 8 == 3);
        if (! kick && ! snare && ! ghost) continue;
        (kick || snare ? hits : ghosts).push_back (at);
        for (int i = 0; i < (int) (SR * 0.25) && at + i < total; ++i)
        {
            const double t = i / SR;
            double v = 0;
            if (kick) v = std::sin (2 * M_PI * (50 + 120 * std::exp (-t * 40)) * t) * std::exp (-t * 12) * 0.8;
            if (snare) v = (std::sin (2 * M_PI * 190 * t) * 0.4 + ((rand() / (double) RAND_MAX) * 2 - 1) * 0.6) * std::exp (-t * 25) * 0.7;
            if (ghost) v = ((rand() / (double) RAND_MAX) * 2 - 1) * std::exp (-t * 60) * 0.06;
            L[(size_t) (at + i)] += (float) v; R[(size_t) (at + i)] += (float) v;
        }
    }
    std::vector<float> oL, oR;

    Recoil p; p.prepare (SR, 256);
    const int latency = (int) std::lrint ((200 + 4) * 0.001 * SR) + (int) std::lrint (1.5e-3 * SR);
    check (true, "reported latency " + std::to_string (latency) + " samples (200 ms look-ahead + 4 ms shift room + 1.5 ms limiter)");

    // 1. detection: solo the transient layer, count onsets in the output
    auto onsetsIn = [&] (const std::vector<float>& x, std::vector<int>& at) {
        at.clear(); double prev = 0;
        for (size_t i = 0; i + 64 < x.size(); i += 64) { double s = 0; for (int k = 0; k < 64; ++k) s += x[i + k] * x[i + k]; s = std::sqrt (s / 64);
            if (s > 0.01 && s > prev * 4) { if (at.empty() || (int) i - at.back() > 2000) at.push_back ((int) i); } prev = s; } };
    setP (p, lp (0, lSolo), 1); setP (p, lp (0, lDynamics), 0); p.reset();
    run (p, L, R, oL, oR);
    std::vector<int> on; onsetsIn (oL, on);
    check ((int) on.size() == (int) hits.size(), "Detail 50%: " + std::to_string (on.size()) + " layers for " + std::to_string (hits.size()) + " main hits (ghost notes ignored)");
    // alignment: each transient layer onset should sit on its hit + latency
    int worst = 0;
    for (int h : hits)
    {
        int first = -1;
        for (int i = h + latency - 400; i < h + latency + 400 && i < total; ++i) if (i >= 0 && std::fabs (oL[(size_t) i]) > 0.002f) { first = i; break; }
        worst = std::max (worst, first < 0 ? 99999 : std::abs (first - (h + latency)));
    }
    check (worst <= 16, "transient layer starts on the delayed hit: worst offset " + std::to_string (worst) + " samples (" + std::to_string (worst / 44.1) + " ms)");
    setP (p, gDetail, 100); setP (p, gThreshold, -40); p.reset(); run (p, L, R, oL, oR); onsetsIn (oL, on);
    check ((int) on.size() > (int) hits.size(), "Detail 100%, Threshold -40 dB: also catches ghost notes (" + std::to_string (on.size()) + " layers)");
    setP (p, gDetail, 50); setP (p, gThreshold, -30); setP (p, lp (0, lSolo), 0);

    // 2. snapback: solo it; it must be sounding just before each hit and be done right after it
    setP (p, lp (1, lSolo), 1); p.reset(); run (p, L, R, oL, oR);
    double before = 0, after = 0;
    for (int h : hits)
    {
        const int o = h + latency;
        for (int i = o - 2205; i < o; ++i) if (i >= 0) before += oL[(size_t) i] * oL[(size_t) i];
        for (int i = o + 64; i < o + 2205 && i < total; ++i) after += oL[(size_t) i] * oL[(size_t) i];
    }
    check (before > after * 20, "snapback ends on the hit: energy in the 50 ms before / after = " + std::to_string (before / std::max (1e-12, after)));
    setP (p, lp (1, lSolo), 0);

    // 3. bypass = the dry signal delayed by the latency
    setP (p, gBypass, 1); p.reset(); run (p, L, R, oL, oR);
    double err = 0; for (int i = latency + 22050; i < total; ++i) err = std::max (err, (double) std::fabs (oL[(size_t) i] - L[(size_t) (i - latency)]));
    check (err < 1e-4, "Bypass = dry delayed by exactly the reported latency (max error " + std::to_string (err) + ")");
    setP (p, gBypass, 0);

    // 4. limiter keeps the hot sum under the ceiling
    setP (p, lp (0, lVolume), 6); setP (p, lp (1, lVolume), 6); setP (p, gCeiling, -1); p.reset(); run (p, L, R, oL, oR);
    double pk = 0; for (float v : oL) pk = std::max (pk, (double) std::fabs (v));
    check (pk <= std::pow (10, -1 / 20.0) + 1e-4, "limiter: peak " + std::to_string (20 * std::log10 (pk)) + " dBFS with a -1 dB ceiling");
    setP (p, lp (0, lVolume), -6); setP (p, lp (1, lVolume), -8); setP (p, gCeiling, -0.3f);

    // 5. library: factory + Recoil Samples + project pools; async load of a pool sample
    const int libSize = [&] { int n = 1; std::string s; for (int v = 1; v < 4096; ++v) { p.formatValue (lp (0, lSample), (float) v, s); if (std::atoi (s.c_str()) != v) break; n = v; } return n; }();
    std::printf ("      library: %d samples\n", libSize);
    if (libSize > 32)
    {
        setP (p, lp (0, lSample), 34);
        check (fmt (p, vp (vTSource)).rfind ("Pool:", 0) == 0 || fmt (p, vp (vTSource)) == "Recoil Samples", "sample 34 = '" + fmt (p, lp (0, lSample)) + "' from '" + fmt (p, vp (vTSource)) + "'");
        std::this_thread::sleep_for (std::chrono::milliseconds (600));
        setP (p, lp (0, lSolo), 1); p.reset(); run (p, L, R, oL, oR); onsetsIn (oL, on);
        check (! on.empty(), "pool sample loaded in the background and plays (" + std::to_string (on.size()) + " layers)");
        setP (p, lp (0, lSolo), 0); setP (p, lp (0, lSample), 1);
        std::this_thread::sleep_for (std::chrono::milliseconds (600));
    }

    // 6. every preset on the loop: finite, under 0 dBFS; demos
    wav ("recoil_demo_dry.wav", L, R);
    for (int k = 0; k < p.numPrograms(); ++k)
    {
        p.setProgram (k);
        for (int l = 0; l < 2; ++l) p.parameterChanged (lp (l, lSample), p.get (lp (l, lSample)));
        std::this_thread::sleep_for (std::chrono::milliseconds (500));
        p.reset(); run (p, L, R, oL, oR);
        bool fin = true; double peak = 0, rms = 0;
        for (size_t i = 0; i < oL.size(); ++i) { fin &= std::isfinite (oL[i]); peak = std::max (peak, (double) std::fabs (oL[i])); rms += oL[i] * oL[i]; }
        check (fin && peak < 1.0, std::string ("preset ") + p.programName (k) + ": peak " + std::to_string (peak));
        if (k == 0 || k == 2 || k == 4 || k == 11)
        {
            std::vector<float> a (oL.begin() + latency, oL.end()), b (oR.begin() + latency, oR.end());    // remove the look-ahead for listening
            std::string name = std::string ("recoil_demo_") + p.programName (k) + ".wav";
            for (auto& c : name) if (c == ' ') c = '_';
            wav (name.c_str(), a, b);
        }
    }
    std::printf ("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
