// The numbers a buyer of a plug-in asks for: is it in tune, does it click, how heavy is it.
#include "Engine.h"
#include <chrono>
#include <cstdio>
using namespace drone;
static int failed = 0;
static void check (bool ok, const char* what) { std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what); if (! ok) ++failed; }
static int clicks (const std::vector<double>& x, double sr, double& worst)
{
    const int h = (int) (sr * 0.002), n = (int) x.size(); std::vector<double> d ((size_t) n, 0.0);
    for (size_t i = 2; i < (size_t) n; ++i) d[i] = x[i] - 2 * x[i - 1] + x[i - 2];
    int found = 0; double sum = 0, last = -sr; worst = 0;
    for (int i = 0; i < 2 * h; ++i) sum += d[(size_t) i] * d[(size_t) i];
    for (int i = h; i < n - h - 1; ++i)
    {
        double near = 0; for (int j = i - 2; j <= i + 2; ++j) near += d[(size_t) j] * d[(size_t) j];
        const double r = std::abs (d[(size_t) i]) / std::sqrt (std::max (0.0, sum - near) / (2 * h - 5) + 1e-9);
        worst = std::max (worst, r); if (r > 16 && i - last > sr * 0.01) { ++found; last = i; }
        sum += d[(size_t) (i + h)] * d[(size_t) (i + h)] - d[(size_t) (i - h)] * d[(size_t) (i - h)];
    }
    return found;
}
int main()
{
    double off = 0; char line[200];
    for (double sr : { 44100.0, 48000.0, 96000.0 }) for (double hz : { 65.4, 98.0, 146.83, 220.0, 311.1, 440.0 })
    {
        String s; long long r = 3; s.pluck (hz, 0.5, sr, [&] { r = (r * 16807) % 2147483647; return (double) r / 2147483647.0; });
        for (int i = 0; i < sr * 0.3; ++i) s.next();
        std::vector<float> x ((size_t) (sr * 0.12)); for (auto& v : x) v = (float) s.next();
        const double p = pitch (x.data(), (int) x.size(), sr, 50); off = std::max (off, p > 0 ? std::abs (1200 * std::log2 (p / hz)) : 999.0);
    }
    std::snprintf (line, sizeof line, "strings in tune: worst error %.2f cents", off); check (off < 3, line);
    for (double sr : { 44100.0, 48000.0, 96000.0 }) for (int block : { 32, 128, 512 })
    {
        const int blocks = (int) (sr * 20 / block); std::vector<double> all ((size_t) (blocks * block)); Drone d; Settings p; d.prepare (sr); p.play = true; d.set (p);
        int moves = 0; size_t at = 0; double slow = 0; const auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < blocks; ++b)
        {
            if (b && b % (int) (sr / block / 4) == 0) { const int j = moves++; if (j % 4 == 0) p.key = (j * 5) % 12; else if (j % 4 == 1) p.buzz = (j % 3) / 2.0; else if (j % 4 == 2) p.level = j % 8 == 2 ? 0.2 : 0.9; else p.second = j % 8 == 3 ? 5 : 7; d.set (p); }
            const auto t1 = std::chrono::steady_clock::now(); for (int i = 0; i < block; ++i) all[at++] = d.next();
            slow = std::max (slow, std::chrono::duration<double> (std::chrono::steady_clock::now() - t1).count());
        }
        const double load = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() / 20 * 100; double worst = 0; const int c = clicks (all, sr, worst);
        std::snprintf (line, sizeof line, "%5.0f Hz, buffer %3d: load %.2f%%, slowest block %.0f%% of its time, %d clicks in 20 s with %d knob moves", sr, block, load, slow / (block / sr) * 100, c, moves); check (c == 0 && load < 10, line);
    }
    { Drone d; Settings p; d.prepare (48000); p.play = true; d.set (p); std::vector<double> x (96000); for (auto& v : x) v = d.next(); double w; const int a = clicks (x, 48000, w); for (size_t i = 50000; i < x.size(); ++i) x[i] += 0.05; check (a == 0 && clicks (x, 48000, w) == 1, "the click finder finds a click that was put in"); }
    { const Place t = against (220 * std::pow (2.0, 4 / 12.0), 220); check (t.degree == 4 && std::abs (t.cents - 13.7) < 0.1, "a piano major 3rd reads 14 cents sharp of the pure one"); }
    { // dragging a tuning knob retunes the strings all the time
        Drone d; Settings p; d.prepare (48000); p.play = true; d.set (p); std::vector<double> x (48000 * 10); double w;
        for (size_t i = 0; i < x.size(); ++i) { if (i % 128 == 0 && (i / 48000) % 2) { p.a4 = 430 + (double) ((i / 128) % 17); d.set (p); } x[i] = d.next(); }
        const int c = clicks (x, 48000, w); std::snprintf (line, sizeof line, "A4 moved every 128 samples: %d clicks, worst %.1f of 16", c, w); check (c == 0, line); }
    { // the same drone at every rate: the bass must not get thinner at 96 kHz
        double loud[2] {}; int k = 0;
        for (double sr : { 48000.0, 96000.0 }) { Drone d; Settings p; p.octave = 2; p.buzz = 0; d.prepare (sr); p.play = true; d.set (p); double e = 0; const int n = (int) sr * 20; for (int i = 0; i < n; ++i) { const double v = d.next(); e += v * v; } loud[k++] = 10 * std::log10 (e / n); }
        std::snprintf (line, sizeof line, "level at 96 kHz against 48 kHz: %.1f dB", loud[1] - loud[0]); check (std::abs (loud[1] - loud[0]) < 2, line); }
    return failed;
}
