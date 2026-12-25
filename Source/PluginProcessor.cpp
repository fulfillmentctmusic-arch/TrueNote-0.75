#include "PluginProcessor.h"
#include "PluginEditor.h"

using P = juce::AudioProcessorValueTreeState;

juce::AudioProcessorValueTreeState::ParameterLayout TrueNoteProcessor::layout()
{
    P::ParameterLayout l;
    auto knob = [&] (const juce::String& id, const juce::String& name, float lo, float hi, float def)
    { l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 2 }, name,
                 juce::NormalisableRange<float> (lo, hi, 1.f), def)); };
    auto choice = [&] (const juce::String& id, const juce::String& name, juce::StringArray items, int def)
    { l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 2 }, name, items, def)); };
    auto toggle = [&] (const juce::String& id, const juce::String& name)
    { l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 2 }, name, false)); };

    juce::StringArray r, s;
    for (auto& x : tn::ranges) r.add (x.name);
    for (auto& x : tn::scales) s.add (x.name);
    choice ("range", "Voice range", r, 7);
    choice ("key", "Key", { "C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B" }, 0);
    choice ("scale", "Scale", s, 0);
    toggle ("autokey", "Auto Key");
    knob ("speed", "Speed", 0, 100, 70);
    knob ("flex", "Flex Tune", 0, 100, 100);
    knob ("freedom", "Freedom", 0, 100, 20);
    knob ("robot", "Robot", 0, 100, 0);
    knob ("vibspeed", "Vibrato Speed", 0, 100, 50);
    knob ("vibdepth", "Vibrato Depth", 0, 100, 0);
    knob ("mix", "Mix", 0, 100, 100);
    const int degree[] = { 2, 4, 7 };          // default: 3rd, 5th, octave
    for (int i = 0; i < 3; ++i)
    {
        const juce::String n (i + 1);
        toggle ("h" + n + "on", "Harmony " + n + " On");
        choice ("h" + n + "int", "Harmony " + n + " Interval",
                { "Unison (1)","2nd","3rd","4th","5th","6th","7th","Octave (8)" }, degree[i]);
        choice ("h" + n + "dir", "Harmony " + n + " Direction", { "Above", "Below" }, i == 2 ? 1 : 0);
        knob ("h" + n + "pan", "Harmony " + n + " Pan", -100, 100, i == 0 ? -50.f : i == 1 ? 50.f : 0.f);
        knob ("h" + n + "lvl", "Harmony " + n + " Level", 0, 100, 70);
    }
    return l;
}

TrueNoteProcessor::TrueNoteProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "TrueNote", layout()) {}

bool TrueNoteProcessor::isBusesLayoutSupported (const BusesLayout& b) const
{
    const auto in = b.getMainInputChannelSet(), o = b.getMainOutputChannelSet();
    auto ok = [] (const juce::AudioChannelSet& c)
    { return c == juce::AudioChannelSet::mono() || c == juce::AudioChannelSet::stereo(); };
    return ok (in) && ok (o) && in.size() <= o.size();
}

void TrueNoteProcessor::prepareToPlay (double rate, int)
{
    sr = rate;
    decim = juce::jmax (1, (int) (sr / 22000.0));
    hop = (int) (sr * 0.005);
    range = -1;
    configureRange ((int) get ("range"));
    setLatencySamples (latency.load());
}

void TrueNoteProcessor::configureRange (int r)
{
    range = r;
    maxPeriod = (int) std::ceil (sr / tn::ranges[r].lo);
    latency = 3 * maxPeriod + 32;
    input.fill (0); comb.fill (0); dry[0].fill (0); dry[1].fill (0);
    for (auto& o : out) o.fill (0);
    now = 0; numMarks = 0; hopCount = 0; voiced = false; targetNote = -1;
    detectedMidi = -1; correction = 0; period = (float) (sr / 200.0);
    for (int v = 0; v < voices; ++v) { synth[v] = 0; ratio[v] = 1; }
    const int tauMax = maxPeriod / decim + 2;
    frame.assign ((size_t) tauMax * 3, 0.f);
    diff.assign ((size_t) tauMax + 1, 0.f);
}

// YIN pitch detection on a decimated copy of the input
void TrueNoteProcessor::detect()
{
    const int tauMax = (int) diff.size() - 1, w = 2 * tauMax, len = w + tauMax;
    const double rate = sr / decim;
    const int tauMin = juce::jmax (2, (int) (rate / tn::ranges[range].hi));
    if (now < (juce::int64) len * decim) return;

    float energy = 0;
    for (int i = 0; i < len; ++i)
    {
        float s = 0;
        for (int k = 0; k < decim; ++k) s += input[(size_t) ((now - (juce::int64) (len - i) * decim + k) & wrap)];
        frame[(size_t) i] = s / (float) decim;
        energy += frame[(size_t) i] * frame[(size_t) i];
    }
    if (energy / (float) len < 1.0e-6f) { voiced = false; return; }   // about -60 dB gate

    float sum = 0; diff[0] = 1;
    for (int t = 1; t <= tauMax; ++t)
    {
        float d = 0;
        for (int i = 0; i < w; ++i) { const float x = frame[(size_t) i] - frame[(size_t) (i + t)]; d += x * x; }
        sum += d;
        diff[(size_t) t] = sum > 0 ? d * (float) t / sum : 1.f;
    }
    int best = -1;
    for (int t = tauMin; t < tauMax; ++t)
        if (diff[(size_t) t] < 0.18f)
        {
            while (t + 1 < tauMax && diff[(size_t) (t + 1)] < diff[(size_t) t]) ++t;
            best = t; break;
        }
    if (best < 0) { voiced = false; return; }

    const float a = diff[(size_t) best - 1], b = diff[(size_t) best], c = diff[(size_t) best + 1];
    const float den = a - 2 * b + c;
    const float tau = (float) best + (std::abs (den) > 1.0e-9f ? 0.5f * (a - c) / den : 0.f);
    period = juce::jlimit (8.f, (float) maxPeriod, tau * (float) decim);
    detectedMidi = 69.f + 12.f * std::log2 ((float) sr / period / 440.f);
    if (! voiced) { smoothMidi = detectedMidi; targetNote = -1; }
    voiced = true;
}

void TrueNoteProcessor::updateAutoKey (float midi)
{
    for (auto& c : chroma) c *= 0.999f;                       // roughly a 5 second memory
    chroma[((juce::roundToInt (midi) % 12) + 12) % 12] += 1.f;

    static const float maj[] = { 6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f };
    static const float mnr[] = { 6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f };
    float best = -2; int key = 0, scale = 0;
    for (int s = 0; s < 2; ++s)
        for (int k = 0; k < 12; ++k)
        {
            const float* prof = s == 0 ? maj : mnr;
            float mx = 0, my = 0, xy = 0, xx = 0, yy = 0;
            for (int i = 0; i < 12; ++i) { mx += chroma[i] / 12.f; my += prof[i] / 12.f; }
            for (int i = 0; i < 12; ++i)
            {
                const float x = chroma[(i + k) % 12] - mx, y = prof[i] - my;
                xy += x * y; xx += x * x; yy += y * y;
            }
            const float r = xy / std::sqrt (xx * yy + 1.0e-9f);
            if (r > best) { best = r; key = k; scale = s; }
        }
    autoKey = key;
    autoScale = best > 0.55f ? scale : 2;                     // 2 = Chromatic
}

// pitch-synchronous marks, aligned by waveform similarity
void TrueNoteProcessor::addMark()
{
    const int p = juce::roundToInt (voiced ? period : (float) (sr / 200.0));
    const juce::int64 last = numMarks > 0 ? marks[(numMarks - 1) & 63] : 0;
    juce::int64 next = last + p;
    if (voiced && numMarks > 0)
    {
        float best = -1.0e30f; const int s = p / 5, half = p / 2; juce::int64 pick = next;
        for (int d = -s; d <= s; ++d)
        {
            float c = 0;
            for (int k = -half; k < half; k += 2)
                c += input[(size_t) ((next + d + k) & wrap)] * input[(size_t) ((last + k) & wrap)];
            if (c > best) { best = c; pick = next + d; }
        }
        next = pick;
    }
    marks[numMarks++ & 63] = next;
}

void TrueNoteProcessor::addGrain (int v, double centre)
{
    juce::int64 mark = marks[(numMarks - 1) & 63], prev = 0;
    double bd = 1.0e18;
    for (int i = juce::jmax (0, numMarks - 64); i < numMarks; ++i)
    {
        const double d = std::abs ((double) marks[i & 63] - centre);
        if (d < bd) { bd = d; mark = marks[i & 63]; prev = i > 0 ? marks[(i - 1) & 63] : 0; }
    }
    const int p = juce::jlimit (8, maxPeriod, (int) (mark - prev));
    const juce::int64 dest = (juce::int64) std::llround (centre) + latency.load();
    const float g = 1.f / juce::jmax (1.f, ratio[v]);
    for (int k = -p; k < p; ++k)
    {
        const float win = 0.5f + 0.5f * std::cos (juce::MathConstants<float>::pi * (float) k / (float) p);
        if (dest + k >= now)
            out[v][(size_t) ((dest + k) & wrap)] += g * win * input[(size_t) ((mark + k) & wrap)];
    }
}

void TrueNoteProcessor::processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    if ((int) get ("range") != range) { configureRange ((int) get ("range")); triggerAsyncUpdate(); }

    const int inCh = getTotalNumInputChannels(), outCh = getTotalNumOutputChannels();
    const float robot = get ("robot") / 100.f, speed = get ("speed") / 100.f, flex = get ("flex") / 100.f,
                freedom = get ("freedom") / 100.f * (1.f - robot), mix = get ("mix") / 100.f,
                vibHz = get ("vibspeed") * 0.09f, vibCents = vibHz > 0 ? get ("vibdepth") * 1.2f : 0.f;
    const bool autoOn = get ("autokey") > 0.5f;

    bool on[3], above[3]; int degree[3]; float level[3], gl[3], gr[3];
    for (int h = 0; h < 3; ++h)
    {
        const juce::String n (h + 1);
        on[h] = get ("h" + n + "on") > 0.5f;
        above[h] = get ("h" + n + "dir") < 0.5f;
        degree[h] = (int) get ("h" + n + "int") + 1;
        level[h] = get ("h" + n + "lvl") / 100.f;
        const float a = (get ("h" + n + "pan") + 100.f) / 200.f * juce::MathConstants<float>::halfPi;
        gl[h] = std::cos (a); gr[h] = std::sin (a);      // hard left / right at -100 / +100
    }

    // Speed 0 = 600 ms glide, 100 = instant. Robot pushes toward instant.
    const float tau = 0.6f * std::pow (1.f - speed, 3.f) * (1.f - robot);

    for (int i = 0; i < buf.getNumSamples(); ++i)
    {
        const float l = inCh > 0 ? buf.getSample (0, i) : 0.f, r = inCh > 1 ? buf.getSample (1, i) : l;
        const auto idx = (size_t) (now & wrap);
        input[idx] = 0.5f * (l + r); dry[0][idx] = l; dry[1][idx] = r;

        if (++hopCount >= hop)
        {
            hopCount = 0;
            detect();
            const int key = autoOn ? autoKey : (int) get ("key");
            const int scale = autoOn ? autoScale : (int) get ("scale");
            const int mask = tn::scales[scale].mask;
            shownKey = key; shownScale = scale;
            const float dt = (float) hop / (float) sr;
            vibPhase = std::fmod (vibPhase + juce::MathConstants<float>::twoPi * vibHz * dt,
                                  juce::MathConstants<float>::twoPi);
            if (voiced)
            {
                if (autoOn) updateAutoKey (detectedMidi);
                const int near = tn::nearestNote (detectedMidi, key, mask);
                // hysteresis stops flickering between two notes; none in robot mode
                if (targetNote < 0 || ! tn::inScale (targetNote, key, mask)
                    || std::abs (detectedMidi - (float) near) + 0.2f * (1.f - robot)
                         < std::abs (detectedMidi - (float) targetNote))
                    targetNote = near;

                smoothMidi += (detectedMidi - smoothMidi) * (1.f - std::exp (-dt / 0.12f));
                const float off = std::abs (smoothMidi - (float) targetNote);
                // Flex: capture window from 5 cents (0) to everything (100)
                const float window = 0.05f + 2.95f * juce::jmax (flex, robot);
                const float capture = juce::jlimit (0.f, 1.f, (window - off) / 0.15f + 1.f);
                // Freedom keeps the singer's own drift and vibrato
                const float natural = (float) targetNote + freedom * (detectedMidi - (float) targetNote);
                const float want = capture * (natural - detectedMidi);
                const float coeff = tau > 0 ? 1.f - std::exp (-dt / tau) : 1.f;
                // glide the output pitch, so the singer's movement is what gets slowed
                correction += (want - correction) * coeff;
            }
            else correction = 0;

            const float vib = std::sin (vibPhase) * vibCents / 100.f;
            const float lead = detectedMidi + correction + vib;
            ratio[0] = voiced ? std::pow (2.f, (lead - detectedMidi) / 12.f) : 1.f;
            for (int h = 0; h < 3; ++h)
            {
                const int semis = voiced ? tn::harmonyOffset (targetNote, key, mask, degree[h], above[h]) : 0;
                const float detune = degree[h] == 1 ? 0.08f * (float) (h - 1) + 0.05f : 0.f; // double effect
                ratio[h + 1] = voiced ? juce::jlimit (0.25f, 4.f,
                                   std::pow (2.f, (correction + vib + (float) semis + detune) / 12.f)) : 1.f;
            }
            shownInput = voiced ? detectedMidi : -1.f;
            shownTarget = voiced ? (float) targetNote : -1.f;
        }

        const juce::int64 horizon = now - 2 * maxPeriod;
        while ((numMarks == 0 ? 0 : marks[(numMarks - 1) & 63]) + 2 * maxPeriod < now)
            addMark();
        for (int v = 0; v < voices; ++v)
            while (numMarks > 0 && synth[v] <= (double) horizon)
            {
                addGrain (v, synth[v]);
                synth[v] += (voiced ? period : (float) (sr / 200.0)) / ratio[v];
            }

        const auto read = (size_t) ((now - latency.load()) & wrap);
        float lead = out[0][idx]; out[0][idx] = 0;
        if (robot > 0 && voiced && targetNote >= 0)   // metallic resonance tuned to the note
        {
            const double delay = sr / (440.0 * std::pow (2.0, (targetNote - 69) / 12.0));
            const float fb = 0.75f * robot;
            lead = lead * (1.f - 0.55f * fb) + fb * comb[(size_t) ((now - (juce::int64) std::llround (delay)) & wrap)];
        }
        comb[idx] = lead;

        float wetL = lead, wetR = lead;
        for (int h = 0; h < 3; ++h)
        {
            const float goal = on[h] && voiced ? level[h] : 0.f;
            harmonyGain[h] += 0.002f * (goal - harmonyGain[h]);
            const float s = out[h + 1][idx] * harmonyGain[h]; out[h + 1][idx] = 0;
            if (outCh > 1) { wetL += s * gl[h] * 1.2f; wetR += s * gr[h] * 1.2f; }
            else wetL += s;
        }

        mixSmooth += 0.002f * (mix - mixSmooth);
        buf.setSample (0, i, dry[0][read] + mixSmooth * (wetL - dry[0][read]));
        if (outCh > 1) buf.setSample (1, i, dry[1][read] + mixSmooth * (wetR - dry[1][read]));
        scope[(size_t) (now & (scopeSize - 1))].store (0.5f * (buf.getSample (0, i) + buf.getSample (outCh > 1 ? 1 : 0, i)), std::memory_order_relaxed);
        scopePos.store ((int) ((now + 1) & (scopeSize - 1)), std::memory_order_relaxed);
        ++now;
    }
}

void TrueNoteProcessor::resetToDefaults()
{
    for (auto* p : getParameters())
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->getDefaultValue());
        p->endChangeGesture();
    }
    for (auto& c : chroma) c = 0;
    autoKey = 0; autoScale = 2;
}

void TrueNoteProcessor::getStateInformation (juce::MemoryBlock& d)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary (*xml, d);
}

void TrueNoteProcessor::setStateInformation (const void* d, int n)
{
    if (auto xml = getXmlFromBinary (d, n))
        if (xml->hasTagName (apvts.state.getType())) apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* TrueNoteProcessor::createEditor() { return new TrueNoteEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TrueNoteProcessor(); }
