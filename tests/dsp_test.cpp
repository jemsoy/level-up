#include "../Source/Leveler.h"
#include <cstdio>
#include <cstdlib>
int main()
{
    int fails = 0;
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    for (bool protect : { true, false })
    for (bool zero : { false, true })
    {
        // 0.3 s words with 0.2 s gaps: normal, loud (+9), quiet (-9), quiet noise, 4 s held note
        std::vector<float> in; std::vector<std::pair<size_t, size_t>> words;
        auto add = [&] (float db, double secs, bool noise) {
            const float a = std::pow (10.0f, db / 20.0f); const size_t n = (size_t) (secs * sr), s = in.size();
            for (size_t i = 0; i < n; ++i)
                in.push_back (noise ? a * 1.732f * (std::rand() / (float) RAND_MAX * 2 - 1) : a * 1.414f * (float) std::sin (2 * M_PI * 220 * i / sr));
            words.push_back ({ s, n });
            in.insert (in.end(), (size_t) (0.2 * sr), 0.0f);
        };
        for (int i = 0; i < 5; ++i) add (-18, .3, false);
        add (-9, .3, false); add (-27, .3, false); add (-27, .3, true); add (-18, .3, false); add (-18, 4.0, false);
        in.insert (in.end(), (size_t) (2 * sr), 0.0f);

        Leveler l; l.prepare (sr, 1);
        Leveler::Settings st; st.protect = protect; st.zero = zero;
        const size_t shift = zero ? 0 : (size_t) l.latency;
        std::vector<float> out = in;
        for (size_t p = 0; p < out.size(); p += 313)
        {
            float* d[] = { out.data() + p };
            l.process (d, (int) std::min<size_t> (313, out.size() - p), st, [] (Leveler::Frame) {});
        }
        auto gain = [&] (size_t w) {
            double a = 0, b = 0; auto [s, n] = words[w];
            for (size_t i = s + n / 4; i < s + 3 * n / 4; ++i) { a += in[i] * in[i]; b += out[i + shift] * out[i + shift]; }
            return 10 * std::log10 (b / a);
        };
        const double want[] = { 0, 0, 0, 0, 0, -6, 6, protect ? 0.0 : 6.0, 0, 0 };
        std::printf ("%.0f protect=%d zero=%d:", sr, protect, zero);
        for (size_t w = 0; w < words.size(); ++w)
        {
            const double g = gain (w); std::printf (" %.2f", g);
            if (std::abs (g - want[w]) > (zero ? 0.7 : 0.3)) ++fails;
        }
        std::printf ("\n");
    }
    std::printf ("fails %d\n", fails);
    return fails != 0;
}
