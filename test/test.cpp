#include "PluginEditor.h"
#include <cstdio>
#include <map>

static float hz (const std::vector<float>& x, double sr)   // autocorrelation peak
{
    const int a = (int) x.size() / 2, n = 8192; double best = -1e18; int bt = 100; std::vector<double> c (700);
    for (int t = 60; t < 650; ++t) { double s = 0; for (int i = 0; i < n; ++i) s += x[a+i] * x[a+i+t]; c[t] = s; if (s > best) best = s; }
    for (int t = 61; t < 649; ++t) if (c[t] > 0.9 * best && c[t] >= c[t-1] && c[t] >= c[t+1]) { bt = t; break; }
    const double d = c[bt-1] - 2*c[bt] + c[bt+1];
    return (float) (sr / (bt + 0.5 * (c[bt-1] - c[bt+1]) / d));
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const double sr = 48000;
    auto run = [&] (std::map<juce::String, float> set, std::vector<float>* right = nullptr)
    {
        TrueNoteProcessor p;
        for (auto& kv : set) { auto* q = p.apvts.getParameter (kv.first); q->setValueNotifyingHost (q->convertTo0to1 (kv.second)); }
        p.setRateAndBufferSizeDetails (sr, 256); p.prepareToPlay (sr, 256);
        std::vector<float> outL; double ph = 0; juce::MidiBuffer mb;
        for (int b = 0; b < 400; ++b)
        {
            juce::AudioBuffer<float> buf (2, 256);
            for (int i = 0; i < 256; ++i)
            {
                ph += 2 * juce::MathConstants<double>::pi * 228.0 / sr;   // 37 cents sharp of A3
                float s = 0; for (int k = 1; k <= 8; ++k) s += (float) (std::sin (k * ph) / k) * 0.2f;
                buf.setSample (0, i, s); buf.setSample (1, i, s);
            }
            p.processBlock (buf, mb);
            for (int i = 0; i < 256; ++i) { outL.push_back (buf.getSample (0, i)); if (right) right->push_back (buf.getSample (1, i)); }
        }
        return outL;
    };
    auto rms = [] (const std::vector<float>& x) { double s = 0; for (size_t i = x.size()/2; i < x.size(); ++i) s += x[i]*x[i]; return std::sqrt (s / (x.size()/2)); };

    printf ("input 228.0 Hz\n");
    printf ("speed100 %.1f (want 220.0)\n", hz (run ({{"speed",100},{"freedom",0}}), sr));
    printf ("flex0    %.1f (want 228)\n",   hz (run ({{"speed",100},{"flex",0},{"freedom",0}}), sr));
    printf ("free100  %.1f (want 228)\n",   hz (run ({{"speed",100},{"freedom",100}}), sr));
    printf ("mix0     %.1f (want 228)\n",   hz (run ({{"mix",0}}), sr));
    printf ("robot100 %.1f rms %.3f\n",     hz (run ({{"robot",100}}), sr), rms (run ({{"robot",100}})));
    std::vector<float> r;
    auto l = run ({{"h1on",1},{"h1int",7},{"h1pan",-100}}, &r);
    printf ("pan -100: L %.3f R %.3f (L must be larger)\n", rms (l), rms (r));
    r.clear(); l = run ({{"h1on",1},{"h1int",7},{"h1pan",100}}, &r);
    printf ("pan +100: L %.3f R %.3f (R must be larger)\n", rms (l), rms (r));

    TrueNoteProcessor p;
    p.apvts.getParameter ("speed")->setValueNotifyingHost (0.f);
    p.resetToDefaults();
    printf ("reset speed=%.0f (want 70)\n", p.apvts.getRawParameterValue ("speed")->load());

    if (argc > 1)
    {
        std::unique_ptr<juce::AudioProcessorEditor> e (p.createEditor());
        p.setRateAndBufferSizeDetails (sr, 256); p.prepareToPlay (sr, 256);
        double ph = 0; juce::MidiBuffer mb;
        for (int b = 0; b < 200; ++b)
        {
            juce::AudioBuffer<float> buf (2, 256);
            for (int i = 0; i < 256; ++i)
            {
                ph += 2 * juce::MathConstants<double>::pi * 223.0 / sr;
                float s = 0; for (int k = 1; k <= 20; ++k) s += (float) (std::sin (k * ph) / k) * (k == 3 || k == 4 ? 0.5f : 0.15f);
                buf.setSample (0, i, s); buf.setSample (1, i, s);
            }
            p.processBlock (buf, mb);
        }
        for (int i = 0; i < 20; ++i) static_cast<TrueNoteEditor*> (e.get())->refresh();
        auto img = e->createComponentSnapshot (e->getLocalBounds());
        juce::File f (argv[1]); f.deleteFile(); juce::FileOutputStream os (f);
        juce::PNGImageFormat().writeImageToStream (img, os);
    }
}
