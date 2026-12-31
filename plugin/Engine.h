// Drone Coach engine: the same maths as docs/core.js, written for an audio callback.
// No allocation, no locks and no system calls after construction.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace drone
{
constexpr double pi = 3.14159265358979323846;
constexpr std::array<double, 12> ratios { 1.0, 16.0 / 15, 9.0 / 8, 6.0 / 5, 5.0 / 4, 4.0 / 3, 45.0 / 32, 3.0 / 2, 8.0 / 5, 5.0 / 3, 16.0 / 9, 15.0 / 8 };
inline double keyHz (int key, int octave, double a4) { return a4 * std::pow (2.0, (key - 9) / 12.0 + (octave - 4)); }

struct Settings
{
    int key = 2, octave = 3, second = 7;
    double speed = 1.15, buzz = 0.35, level = 0.7, a4 = 440.0;
    bool play = false;
};

class String
{
public:
    static constexpr int size = 16384; // the lowest note at 192 kHz still fits
    bool on = false;
    int age = 0;

    template <typename Random> void pluck (double hz, double velocity, double sampleRate, Random&& random)
    {
        sr = sampleRate;
        loss = std::pow (0.001, 1.0 / (hz * 5.5));
        const double total = sr / hz - 0.5; // the averaging filter adds half a sample
        n = std::clamp ((int) std::floor (total - 0.2), 4, size);
        const double d = total - n;
        ap = (1 - d) / (1 + d);
        // One loop of soft noise. It is filtered twice round so its end meets its start, then read back
        // at the true (fractional) period. Without both steps the string clicks once per cycle.
        const double k = 1 - std::exp (-2 * pi * std::clamp (hz * 5, 500.0, 2200.0) / sr);
        double lp = 0, lp2 = 0, mean = 0, peak = 1e-6;
        for (int i = 0; i < n; ++i) noise[(size_t) i] = random() * 2 - 1;
        for (int i = 0; i < 2 * n; ++i) { lp += k * (noise[(size_t) (i % n)] - lp); lp2 += k * (lp - lp2); soft[(size_t) (i % n)] = lp2; }
        for (int i = 0; i < n; ++i) mean += soft[(size_t) i] / n;
        for (int i = 0; i < n; ++i) { soft[(size_t) i] -= mean; peak = std::max (peak, std::abs (soft[(size_t) i])); }
        const double scale = n / (total + 0.5), gain = velocity / peak;
        const auto at = [&] (int i)
        {
            const double t = i * scale; const int f = (int) std::floor (t); const double u = t - f;
            const auto q = [&] (int j) { return soft[(size_t) ((((f + j) % n) + n) % n)]; };
            const double y0 = q (-1), y1 = q (0), y2 = q (1), y3 = q (2);
            return gain * (y1 + 0.5 * u * (y2 - y0 + u * (2 * y0 - 5 * y1 + 4 * y2 - y3 + u * (3 * (y1 - y2) + y3 - y0))));
        };
        for (int i = 0; i < n; ++i) buf[(size_t) i] = at (i);
        last = apX = apY = at (-201); // the loop filters start as if the string had always been moving
        for (int i = -200; i < 0; ++i) { const double x = at (i), avg = 0.5 * (x + last) * loss; last = x; apY = ap * (avg - apY) + apX; apX = avg; }
        pos = 0; age = 0; fade = 1; fadeStep = 0; on = true;
        attack = (int) std::lround (sr * 0.008);
    }
    void release (double seconds) { if (on && fadeStep == 0) fadeStep = 1.0 / (seconds * sr); }
    double next()
    {
        const double x = buf[(size_t) pos], avg = 0.5 * (x + last) * loss;
        last = x;
        const double y = ap * (avg - apY) + apX;
        apX = avg; apY = y;
        buf[(size_t) pos] = y;
        if (++pos >= n) pos = 0;
        double g = age < attack ? 0.5 - 0.5 * std::cos (pi * age / attack) : 1.0;
        ++age;
        if (fadeStep > 0)
        {
            fade -= fadeStep;
            if (fade <= 0) { on = false; return 0; }
            g *= fade * fade * (3 - 2 * fade);
        }
        return x * g;
    }

private:
    std::vector<double> buf = std::vector<double> ((size_t) size), noise = std::vector<double> ((size_t) size), soft = std::vector<double> ((size_t) size);
    double sr = 48000, loss = 1, ap = 0, last = 0, apX = 0, apY = 0, fade = 1, fadeStep = 0;
    int n = 4, pos = 0, attack = 1;
};

class Drone
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (auto& v : voices) v.on = false;
        level = 0; buzz = p.buzz; step = wait = 0; dc = dcX = 0;
        smooth = 1 - std::exp (-1.0 / (0.02 * sr));
        dcR = std::exp (-240.0 / sr); // 38 Hz at every sample rate
    }
    void set (const Settings& s)
    {
        const bool retuned = s.key != p.key || s.octave != p.octave || s.second != p.second || s.a4 != p.a4;
        if (retuned) { for (auto& v : voices) v.release (0.12); wait = step = 0; }
        if (s.play && ! p.play) wait = step = 0;
        if (! s.play && p.play) for (auto& v : voices) v.release (0.5);
        p = s;
    }
    double next()
    {
        if (p.play && --wait <= 0) wait = (int) std::lround (pluck() ? p.speed * sr * 0.8 : sr * 0.005);
        buzz += smooth * (p.buzz - buzz);
        level += smooth * (p.level - level);
        double x = 0;
        for (auto& v : voices) if (v.on) x += v.next();
        const double y = x * (1 - 0.5 * buzz) + buzz * 0.32 * std::tanh (7 * x); // the bridge buzz
        dc = y - dcX + dcR * dc; dcX = y;
        return std::tanh (dc * level * 0.75);
    }
    bool silent() const { return std::none_of (voices.begin(), voices.end(), [] (const String& v) { return v.on; }); }

private:
    double random() { seed = (seed * 16807) % 2147483647; return (double) seed / 2147483647.0; }
    // false when every string is still sounding: wait a moment, cutting one off would click
    bool pluck()
    {
        const double root = keyHz (p.key, p.octave, p.a4);
        const std::array<double, 4> hz { root * ratios[(size_t) p.second] / 2, root, root, root / 2 };
        String* free = nullptr;
        for (auto& v : voices)
        {
            if (! v.on && free == nullptr) free = &v;
            if (v.on && v.age > sr * p.speed * 5) v.release (0.4);
        }
        if (free == nullptr) return false;
        free->pluck (hz[(size_t) step], 0.5, sr, [this] { return random(); });
        step = (step + 1) % 4;
        return true;
    }
    std::array<String, 10> voices;
    Settings p;
    double sr = 48000, smooth = 0.001, buzz = 0.35, level = 0, dc = 0, dcX = 0, dcR = 0.995;
    int step = 0, wait = 0;
    long long seed = 7;
};

// Pitch of one voice or instrument, 0 when there is no clear note. Runs on the screen thread, never in the callback.
inline double pitch (const float* x, int n, double sr, double lo = 65, double hi = 1100)
{
    double e = 0;
    for (int i = 0; i < n; ++i) e += (double) x[i] * x[i];
    if (std::sqrt (e / n) < 0.006) return 0;
    const int maxLag = std::min ((int) (sr / lo), n / 2), minLag = std::max (2, (int) (sr / hi)), w = n - maxLag;
    std::vector<double> d ((size_t) maxLag + 1, 0.0);
    double best = 0;
    for (int l = minLag - 1; l <= maxLag; ++l)
    {
        double ac = 0, m = 0;
        for (int i = 0; i < w; ++i) { const double a = x[i], b = x[i + l]; ac += a * b; m += a * a + b * b; }
        d[(size_t) l] = m > 0 ? 2 * ac / m : 0;
        if (l >= minLag && l < maxLag) best = std::max (best, d[(size_t) l]);
    }
    if (best < 0.82) return 0;
    for (size_t l = (size_t) minLag; l < (size_t) maxLag; ++l)
        if (d[l] > 0.9 * best && d[l] >= d[l - 1] && d[l] > d[l + 1])
        {
            const double q = 2 * (d[l - 1] - 2 * d[l] + d[l + 1]);
            return sr / ((double) l + (q != 0 ? (d[l - 1] - d[l + 1]) / q : 0));
        }
    return 0;
}

struct Place { int degree = 0; double cents = 0; };
inline Place against (double hz, double rootHz)
{
    double c = std::fmod (1200 * std::log2 (hz / rootHz), 1200.0);
    if (c < 0) c += 1200;
    Place best { 0, 1e9 };
    for (int i = 0; i < 12; ++i)
        for (double e : { c - 1200 * std::log2 (ratios[(size_t) i]), i == 0 ? c - 1200 : 1e9 })
            if (std::abs (e) < std::abs (best.cents)) best = { i, e };
    return best;
}
} // namespace drone
