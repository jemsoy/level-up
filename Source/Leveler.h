// Live version of the extension's word leveler. Plain C++, no JUCE.
// Normally audio is delayed by 1.5 s so that each word is measured before it is heard.
// Zero delay mode has no latency and adjusts each word while it is being heard.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

struct Leveler
{
    static constexpr int latencyFrames = 150;  // 10 ms each
    static constexpr int gapFrames = 8, padFrames = 3, history = 32;
    static constexpr int maxWord = latencyFrames - padFrames - 2;
    static constexpr float autoTarget = -36.5f; // targets below this mean "use the typical word level"

    struct Settings { float down = 3, up = 3, attack = 1, release = 40; bool protect = true, zero = false;
                      float sensitivity = -40, maxCut = 24, maxBoost = 6, target = -37, music = 0; }; // music: 0 to 1 // down/up 7 = off
    struct Frame { float inPeak = 0, gainDb = 0; };

    double sr = 48000;
    int size = 480, latency = 72000, channels = 2;

    void prepare (double sampleRate, int numChannels)
    {
        sr = sampleRate;
        channels = std::max (1, numChannels);
        size = (int) std::lround (sr * 0.01);
        latency = size * latencyFrames;
        delay.assign ((size_t) channels, std::vector<float> ((size_t) latency, 0.0f));
        mono.assign ((size_t) latency, 0.0f);
        energy.assign ((size_t) channels, 0.0);
        step = std::max (1, (int) std::lround (sr / 8000.0));
        work.reserve ((size_t) latency / (size_t) step + 1);
        levels.reserve (history);
        sorted.reserve (history);
        reset();
    }

    void reset()
    {
        for (auto& d : delay) std::fill (d.begin(), d.end(), 0.0f);
        std::fill (mono.begin(), mono.end(), 0.0f);
        std::fill (energy.begin(), energy.end(), 0.0);
        std::fill (std::begin (gains), std::end (gains), 0.0f);
        std::fill (std::begin (peaks), std::end (peaks), 0.0f);
        std::fill (std::begin (lifts), std::end (lifts), 0.0f);
        levels.clear();
        musicPower = 0; musicNow = musicUsual = 0; musicHeard = false; lift = 0;
        pos = 0; inFrame = 0; frame = 0; wordStart = -1; lastVoiced = 0; voiced = 0;
        power = 0; inPeak = 0; now = 0; liveDb = 0; voice = false; zero = false;
    }

    // Processes in place. onFrame is called once for every 10 ms that is heard.
    template <typename OnFrame>
    void process (float* const* data, int numSamples, const Settings& s, OnFrame&& onFrame,
                  const float* const* side = nullptr, int sideChannels = 0)
    {
        if (s.zero != zero) // switching modes: forget the word in progress
        {
            zero = s.zero;
            wordStart = -1;
            liveDb = 0;
            std::fill (std::begin (gains), std::end (gains), 0.0f);
        }
        // without look-ahead the gain moves while you listen, so very fast changes would click
        const float shortest = zero ? 15.0f : 0.1f;
        const float rise = (float) std::exp (-1000.0 / (sr * std::max (shortest, s.attack)));
        const float fall = (float) std::exp (-1000.0 / (sr * std::max (shortest, s.release)));

        for (int i = 0; i < numSamples; ++i)
        {
            // the sample leaving the delay line, and its gain
            const long long heard = frame * size + inFrame - latency;
            float target = 0;
            if (zero) target = liveDb;
            else if (heard >= 0) target = gains[(heard / size) % ring];
            now = target + (now - target) * (std::abs (target) > std::abs (now) ? rise : fall);
            const float g = std::pow (10.0f, now / 20.0f);

            float sum = 0;
            for (int c = 0; c < channels; ++c)
            {
                const float in = data[c][i];
                sum += in;
                energy[(size_t) c] += (double) in * in;
                inPeak = std::max (inPeak, std::abs (in));
                data[c][i] = (zero ? in : delay[(size_t) c][(size_t) pos]) * g;
                delay[(size_t) c][(size_t) pos] = in;
            }
            mono[(size_t) pos] = sum;
            for (int c = 0; c < sideChannels; ++c)
                musicPower += (double) side[c][i] * side[c][i] / sideChannels;
            if (++pos == latency) pos = 0;

            if (++inFrame == size)
            {
                finishFrame (s);
                const long long h = frame - latencyFrames - 1;
                if (zero) onFrame (Frame { peaks[(frame - 1) % ring], now });
                else if (h >= 0) onFrame (Frame { peaks[h % ring], gains[h % ring] });
            }
        }
    }

private:
    static constexpr int ring = latencyFrames * 2;
    std::vector<std::vector<float>> delay;
    std::vector<float> mono, work, levels, sorted;
    std::vector<double> energy;
    float gains[ring] {}, peaks[ring] {}, lifts[ring] {};
    double musicPower = 0;
    float musicNow = 0, musicUsual = 0, lift = 0;
    bool musicHeard = false;
    int pos = 0, inFrame = 0, step = 6, voiced = 0;
    long long frame = 0, wordStart = -1, lastVoiced = 0;
    double power = 0;
    float inPeak = 0, now = 0, liveDb = 0;
    bool zero = false, voice = false;

    void finishFrame (const Settings& s)
    {
        double p = 0;
        for (auto& e : energy) { p = std::max (p, e / size); e = 0; }
        peaks[frame % ring] = inPeak;
        gains[frame % ring] = 0;
        inPeak = 0;
        inFrame = 0;
        const bool loud = p >= std::pow (10.0, s.sensitivity / 10.0);
        followMusic (s);

        if (loud)
        {
            if (wordStart < 0) { wordStart = frame; power = 0; voiced = 0; voice = false; }
            lastVoiced = frame;
            power += p;
            ++voiced;
        }
        ++frame;

        if (wordStart >= 0)
        {
            const bool ended = frame - 1 - lastVoiced >= gapFrames;
            if (ended || (! zero && frame - wordStart >= maxWord))
                finishWord (s);
            else if (zero)
                follow (s);
        }
    }

    float typicalWith (float fallback)
    {
        if (levels.empty()) return fallback;
        sorted.assign (levels.begin(), levels.end());
        std::sort (sorted.begin(), sorted.end());
        return sorted[sorted.size() / 2];
    }

    // zero delay: judge the word from what has been heard of it so far
    void follow (const Settings& s)
    {
        if (voiced < 3) return;
        // nothing is boosted until it has shown a pitch
        if (s.protect && ! voice && voiced >= 8 && voiced % 4 == 0 && frame - wordStart < maxWord)
            voice = pitched (wordStart, lastVoiced + 1);
        const float db = (float) (10.0 * std::log10 (power / voiced));
        float g = gainForWord (db, s, s.protect && ! voice, lift);
        if (voiced < 8) g = std::min (g, 0.0f);
        liveDb = g;
    }

    // lifts the vocal when the backing track is louder than it usually is, and lowers it when quieter
    void followMusic (const Settings& s)
    {
        const double p = musicPower / size;
        musicPower = 0;
        if (p > 1.0e-6) // -60 dB: silence in the backing track is ignored
        {
            const float db = (float) (10.0 * std::log10 (p));
            if (! musicHeard) { musicHeard = true; musicNow = musicUsual = db; }
            musicNow += (db - musicNow) * 0.02f;       // about half a second
            musicUsual += (db - musicUsual) * 0.0005f;  // about 20 seconds
        }
        lift = musicHeard ? s.music * std::clamp (musicNow - musicUsual, -6.0f, 6.0f) : 0.0f;
        lifts[frame % ring] = lift;
    }

    float gainForWord (float db, const Settings& s, bool breath, float musicLift)
    {
        const float typical = typicalWith (db);
        const float aim = s.target > autoTarget ? s.target : typical;
        const float d = db - aim;
        const bool noBoost = breath || (s.protect && db - typical < -18);
        float g = 0;
        if (d > s.down && s.down < 7) g = s.down - d;
        else if (d < -s.up && s.up < 7 && ! noBoost) g = -s.up - d;
        g += noBoost ? std::min (0.0f, musicLift) : musicLift;
        return std::clamp (g, -s.maxCut, s.maxBoost);
    }

    void finishWord (const Settings& s)
    {
        const long long end = lastVoiced + 1;
        const float db = (float) (10.0 * std::log10 (power / voiced));
        const bool breath = s.protect && ! (zero && voice) && ! pitched (wordStart, end);

        if (! breath)
        {
            if ((int) levels.size() == history) levels.erase (levels.begin());
            levels.push_back (db);
        }
        const long long from = std::max (0LL, wordStart - padFrames);
        const long long to = std::min (frame, end + padFrames);
        float musicLift = 0;
        for (long long f = from; f < to; ++f) musicLift += lifts[f % ring];
        const float g = gainForWord (db, s, breath, musicLift / (float) std::max (1LL, to - from));
        if (! zero)
            for (long long f = from; f < to; ++f) gains[f % ring] = g;
        liveDb = 0;
        wordStart = -1;
    }

    // a sung or spoken word has a repeating pitch; a breath is mostly noise
    bool pitched (long long first, long long last)
    {
        const long long newest = frame * size;
        const int back = (int) (newest - first * size);
        const int count = (int) ((last - first) * size) / step;
        if (back > latency || count < 2) return true;
        work.clear();
        int at = (pos - back + latency) % latency;
        for (int i = 0; i < count; ++i)
        {
            float v = 0;
            for (int j = 0; j < step; ++j) { v += mono[(size_t) at]; if (++at == latency) at = 0; }
            work.push_back (v);
        }

        const int len = (int) std::lround ((sr / step) * 0.04);
        const int frames = std::max (1, count / len);
        const int need = std::max (1, (int) std::ceil (frames * 0.2));
        int found = 0;
        for (int f = 0; f < frames && found < need; ++f)
        {
            const int a = f * len, n = std::min (len, count - a);
            bool dipped = false;
            for (int lag = 2; lag <= n / 2 && lag <= 115; ++lag)
            {
                float xy = 0, xx = 0, yy = 0;
                for (int i = a; i < a + n - lag; ++i)
                {
                    xy += work[(size_t) i] * work[(size_t) (i + lag)];
                    xx += work[(size_t) i] * work[(size_t) i];
                    yy += work[(size_t) (i + lag)] * work[(size_t) (i + lag)];
                }
                const float m = std::sqrt (xx * yy);
                const float r = m > 0 ? xy / m : 0;
                if (r < 0.3f) dipped = true;
                else if (dipped && r > 0.6f) { ++found; break; }
            }
        }
        return found >= need;
    }
};
