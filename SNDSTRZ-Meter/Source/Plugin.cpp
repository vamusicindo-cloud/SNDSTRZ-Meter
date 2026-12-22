#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

static float dB (float g) { return juce::Decibels::gainToDecibels (g, -100.0f); }
static float lufs (double e) { return e > 1e-10 ? float (-0.691 + 10.0 * std::log10 (e)) : -100.0f; }
static void pushMax (std::atomic<float>& a, float v) { auto c = a.load(); while (v > c && ! a.compare_exchange_weak (c, v)) {} }

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double run (double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

class Meter : public juce::AudioProcessor {
public:
    std::atomic<float> peak[2] {}, rms[2] {}, mom { -100 }, shortT { -100 }, integ { -100 },
                       maxM { -100 }, maxS { -100 }, maxPk { 0 }, maxTP { 0 }, corr { 0 };
    std::atomic<bool> resetFlag { false };
    std::atomic<int> target { 1 };

    Meter() : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)) {}

    bool isBusesLayoutSupported (const BusesLayout& l) const override {
        auto in = l.getMainInputChannelSet();
        return in == l.getMainOutputChannelSet() && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }

    void prepareToPlay (double fs, int block) override {
        const double pi = juce::MathConstants<double>::pi;
        double K = std::tan (pi * 1681.974450955533 / fs), Q = 0.7071752369554196;
        double Vh = std::pow (10.0, 3.999843853973347 / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        double a0 = 1 + K / Q + K * K;
        Biquad shelf { (Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                       2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 };
        K = std::tan (pi * 38.13547087602444 / fs); Q = 0.5003270373238773; a0 = 1 + K / Q + K * K;
        Biquad hp { 1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 };
        for (int c = 0; c < 2; ++c) { f1[c] = shelf; f2[c] = hp; ms[c] = 0; }
        smooth = std::exp (-1.0 / (0.3 * fs));
        hop = juce::roundToInt (fs * 0.1);
        maxBlock = juce::jmax (1, block);
        os.initProcessing ((size_t) maxBlock);
        clearStats();
    }
    void releaseResources() override {}

    using AudioProcessor::processBlock;
    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override {   // audio tidak diubah
        juce::ScopedNoDenormals noDenormals;
        if (resetFlag.exchange (false)) clearStats();
        const int ch = juce::jmin (2, buf.getNumChannels()), n = buf.getNumSamples();
        if (ch == 0 || n == 0) return;

        for (int c = 0; c < ch; ++c) {
            float m = buf.getMagnitude (c, 0, n);
            pushMax (peak[c], m); pushMax (maxPk, m); pushMax (maxTP, m);
        }
        for (int s = 0; s < n; s += maxBlock) {                                        // true peak 4x
            juce::dsp::AudioBlock<const float> in (buf.getArrayOfReadPointers(), (size_t) ch, (size_t) s,
                                                   (size_t) juce::jmin (maxBlock, n - s));
            auto up = os.processSamplesUp (in);
            for (int c = 0; c < ch; ++c)
                for (size_t i = 0; i < up.getNumSamples(); ++i)
                    pushMax (maxTP, std::abs (up.getChannelPointer ((size_t) c)[i]));
        }
        for (int i = 0; i < n; ++i) {
            double x[2] {};
            for (int c = 0; c < ch; ++c) {
                x[c] = buf.getSample (c, i);
                ms[c] = smooth * ms[c] + (1 - smooth) * x[c] * x[c];
                double k = f2[c].run (f1[c].run (x[c]));
                sum += k * k;
            }
            if (ch == 2) lr = smooth * lr + (1 - smooth) * x[0] * x[1];
            if (++count >= hop) endHop();
        }
        for (int c = 0; c < 2; ++c) rms[c] = (float) std::sqrt (ms[ch == 2 ? c : 0]);
        const double d = std::sqrt (ms[0] * ms[1]);
        corr = ch == 1 ? 1.0f : (d > 1e-9 ? (float) (lr / d) : 0.0f);
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& d) override { juce::MemoryOutputStream (d, false).writeInt (target.load()); }
    void setStateInformation (const void* d, int size) override {
        if (size >= 4) target = juce::jlimit (1, 4, juce::MemoryInputStream (d, (size_t) size, false).readInt());
    }

private:
    Biquad f1[2], f2[2];
    juce::dsp::Oversampling<float> os { 2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple };
    double ms[2] {}, lr = 0, smooth = 0, sum = 0, ring[30] {}, histSum[1000] {};
    int histN[1000] {}, hop = 4800, count = 0, pos = 0, hops = 0, maxBlock = 512;

    void clearStats() {
        std::fill_n (ring, 30, 0.0); std::fill_n (histSum, 1000, 0.0); std::fill_n (histN, 1000, 0);
        sum = 0; count = pos = hops = 0;
        mom = shortT = integ = maxM = maxS = -100.0f; maxPk = maxTP = 0.0f;
    }
    double average (int len) const {
        double e = 0;
        for (int i = 1; i <= len; ++i) e += ring[(pos - i + 30) % 30];
        return e / len;
    }
    void endHop() {                                                                    // tiap 100 ms
        ring[pos] = sum / count; pos = (pos + 1) % 30; sum = 0; count = 0; ++hops;
        const double m = average (4);
        mom = lufs (m); shortT = lufs (average (30));
        pushMax (maxM, mom); pushMax (maxS, shortT);
        if (hops < 4 || lufs (m) <= -70.0f) return;                                    // gate absolut
        const int bin = juce::jlimit (0, 999, (int) ((lufs (m) + 70.0f) * 10.0f));
        histSum[bin] += m; ++histN[bin];
        auto mean = [this] (int from) {
            double e = 0; long long k = 0;
            for (int i = from; i < 1000; ++i) { e += histSum[i]; k += histN[i]; }
            return k > 0 ? e / (double) k : 0.0;
        };
        const float gate = lufs (mean (0)) - 10.0f;                                    // gate relatif
        integ = lufs (mean (juce::jlimit (0, 999, (int) ((gate + 70.0f) * 10.0f))));
    }
};

const juce::Colour gold (0xffd4af37), pale (0xfff6e3a1), dim (0xff8c7a45), card (0xff12100a), red (0xffe5484d);
static juce::String num (float v) { return v <= -99.0f ? juce::String ("-inf") : juce::String (v, 1); }
static juce::FontOptions font (float h, bool b = false) { return juce::FontOptions (h, b ? juce::Font::bold : juce::Font::plain); }

struct Panel : juce::Component, juce::Timer {
    Meter& p;
    juce::TextButton reset { "Reset" };
    juce::ComboBox target;
    float level[2] { -100, -100 }, hold[2] { -100, -100 };
    int age[2] {};

    Panel (Meter& m) : p (m) {
        target.addItemList ({ "-14 LUFS  Spotify / YouTube", "-16 LUFS  Apple Music",
                              "-23 LUFS  EBU R128", "-9 LUFS  Club" }, 1);
        target.setSelectedId (p.target, juce::dontSendNotification);
        target.onChange = [this] { p.target = target.getSelectedId(); };
        reset.onClick = [this] { p.resetFlag = true; hold[0] = hold[1] = -100; };
        addAndMakeVisible (target); addAndMakeVisible (reset);
        target.setBounds (170, 454, 250, 30); reset.setBounds (436, 454, 100, 30);
        startTimerHz (30);
    }
    void timerCallback() override {
        for (int c = 0; c < 2; ++c) {
            const float v = dB (p.peak[c].exchange (0.0f));
            level[c] = juce::jmax (v, level[c] - 0.7f);
            if (v >= hold[c]) { hold[c] = v; age[c] = 0; }
            else if (++age[c] > 60) hold[c] -= 0.7f;
        }
        repaint();
    }
    static float yFor (float v) { return juce::jmap (juce::jlimit (-60.0f, 6.0f, v), -60.0f, 6.0f, 400.0f, 80.0f); }

    void text (juce::Graphics& g, const juce::String& s, int x, int y, int w, int h, float size,
               juce::Colour col, bool bold = false, juce::Justification j = juce::Justification::centred) {
        g.setColour (col); g.setFont (font (size, bold)); g.drawText (s, x, y, w, h, j);
    }
    void cell (juce::Graphics& g, int x, int y, const char* name, const juce::String& value,
               const juce::String& sub, juce::Colour col = pale) {
        g.setColour (card); g.fillRoundedRectangle ((float) x, (float) y, 178.0f, 102.0f, 4.0f);
        text (g, name, x, y + 8, 178, 18, 14, dim);
        text (g, value, x, y + 28, 178, 44, 36, col, true);
        text (g, sub, x, y + 76, 178, 18, 13, dim);
    }
    void paint (juce::Graphics& g) override {
        g.fillAll (juce::Colours::black);
        text (g, "SNDSTRZ Meter", 24, 18, 320, 36, 30, gold, true, juce::Justification::centredLeft);
        g.setColour (gold); g.fillRect (24, 62, 512, 1);
        const bool clip = p.maxPk >= 1.0f || p.maxTP > 1.0f;
        g.setColour (clip ? red : card); g.fillRoundedRectangle (466, 22, 70, 26, 4);
        text (g, "CLIP", 466, 22, 70, 26, 14, clip ? juce::Colours::white : dim, true);

        for (int v : { 6, 0, -6, -12, -18, -24, -36, -48, -60 })
            text (g, juce::String (v), 14, (int) yFor ((float) v) - 7, 30, 14, 12, dim);
        for (int c = 0; c < 2; ++c) {
            const float x = c == 0 ? 52.0f : 104.0f;
            for (float v = -60.0f; v < 6.0f; v += 1.5f) {
                g.setColour (v < level[c] ? (v >= 0 ? red : v >= -6 ? pale : gold) : card);
                g.fillRect (x, yFor (v + 1.5f) + 1, 42.0f, yFor (v) - yFor (v + 1.5f) - 2);
            }
            g.setColour (juce::Colours::white); g.fillRect (x, yFor (dB (p.rms[c])), 42.0f, 2.0f);
            g.setColour (pale); g.fillRect (x, yFor (hold[c]), 42.0f, 2.0f);
            text (g, c == 0 ? "L" : "R", (int) x, 406, 42, 16, 14, gold, true);
            text (g, num (hold[c]), (int) x, 424, 42, 16, 12, dim);
        }

        static const float targets[] { -14, -16, -23, -9 };
        const float i = p.integ, tp = dB (p.maxTP), l = dB (p.rms[0]), r = dB (p.rms[1]);
        const float diff = i - targets[juce::jlimit (1, 4, p.target.load()) - 1];
        cell (g, 170, 80, "Integrated (LUFS)", num (i),
              i <= -99 ? juce::String ("-") : (diff > 0 ? "+" : "") + juce::String (diff, 1) + " LU dari target", gold);
        cell (g, 358, 80, "True peak max (dBTP)", num (tp), "batas aman -1.0", tp > -1.0f ? red : pale);
        cell (g, 170, 189, "Momentary (LUFS)", num (p.mom), "max " + num (p.maxM));
        cell (g, 358, 189, "Short term (LUFS)", num (p.shortT), "max " + num (p.maxS));
        cell (g, 170, 298, "RMS (dBFS)", num (juce::jmax (l, r)), "L " + num (l) + "   R " + num (r));
        cell (g, 358, 298, "Peak max (dBFS)", num (dB (p.maxPk)), "sample peak");

        g.setColour (card); g.fillRect (170, 424, 366, 8);
        g.setColour (dim); g.fillRect (353, 420, 1, 16);
        g.setColour (p.corr < 0 ? red : gold);
        g.fillRect (170.0f + (p.corr + 1.0f) * 180.0f, 420.0f, 6.0f, 16.0f);
        text (g, "-1          Correlation          +1", 170, 437, 366, 14, 12, dim);
    }
};

struct Editor : juce::AudioProcessorEditor {
    juce::LookAndFeel_V4 lf;
    Panel panel;
    Editor (Meter& m) : AudioProcessorEditor (m), panel (m) {
        lf.setColour (juce::ComboBox::backgroundColourId, card);
        lf.setColour (juce::ComboBox::textColourId, gold);
        lf.setColour (juce::ComboBox::outlineColourId, dim);
        lf.setColour (juce::ComboBox::arrowColourId, gold);
        lf.setColour (juce::PopupMenu::backgroundColourId, card);
        lf.setColour (juce::PopupMenu::textColourId, pale);
        lf.setColour (juce::PopupMenu::highlightedBackgroundColourId, gold);
        lf.setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::black);
        lf.setColour (juce::TextButton::buttonColourId, gold);
        lf.setColour (juce::TextButton::textColourOffId, juce::Colours::black);
        setLookAndFeel (&lf);
        addAndMakeVisible (panel);
        panel.setSize (560, 500);
        setResizable (true, true);
        setResizeLimits (420, 375, 1120, 1000);
        getConstrainer()->setFixedAspectRatio (1.12);
        setSize (560, 500);
    }
    ~Editor() override { setLookAndFeel (nullptr); }
    void resized() override { panel.setTransform (juce::AffineTransform::scale ((float) getWidth() / 560.0f)); }
};

juce::AudioProcessorEditor* Meter::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Meter(); }
