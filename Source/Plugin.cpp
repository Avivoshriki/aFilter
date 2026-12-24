#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

using APVTS = juce::AudioProcessorValueTreeState;
using Filter = juce::dsp::StateVariableTPTFilter<float>;

static APVTS::ParameterLayout createLayout()
{
    auto range = [] (float lo, float hi, float centre, float step)
    {
        juce::NormalisableRange<float> r (lo, hi, step);
        r.setSkewForCentre (centre);
        return r;
    };
    auto param = [] (const char* id, const char* name, juce::NormalisableRange<float> r, float def)
    {
        return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name, r, def);
    };
    juce::NormalisableRange<float> gainRange (-70.0f, 36.0f, 0.1f);
    gainRange.setSkewForCentre (0.0f);   // 0 dB in the middle of the knob

    // true logarithmic frequency scale: equal knob travel per octave
    juce::NormalisableRange<float> freqRange (
        20.0f, 20000.0f,
        [] (float lo, float hi, float p) { return lo * std::pow (hi / lo, p); },
        [] (float lo, float hi, float v) { return std::log (v / lo) / std::log (hi / lo); },
        [] (float lo, float hi, float v) { return juce::jlimit (lo, hi, std::round (v)); });

    return { param ("gain", "Gain", gainRange, 0.0f),
             param ("hp",  "High Pass", freqRange, 20.0f),
             param ("lp",  "Low Pass",  freqRange, 20000.0f),
             param ("res", "Res",       range (0.5f, 8.0f, 1.5f, 0.01f), 0.707f),
             std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "slope", 1 }, "Slope",
                                                           juce::StringArray { "12", "24" }, 0) };
}

class FilterProcessor : public juce::AudioProcessor
{
public:
    FilterProcessor()
        : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo())
                                           .withOutput ("Out", juce::AudioChannelSet::stereo())) {}

    APVTS state { *this, nullptr, "state", createLayout() };

    void prepareToPlay (double sampleRate, int blockSize) override
    {
        maxHz = (float) (sampleRate * 0.49);
        juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) blockSize, 2 };

        for (auto* f : { &hp1, &hp2 }) { f->prepare (spec); f->setType (juce::dsp::StateVariableTPTFilterType::highpass); }
        for (auto* f : { &lp1, &lp2 }) { f->prepare (spec); f->setType (juce::dsp::StateVariableTPTFilterType::lowpass); }

        hpHz.reset (sampleRate, 0.02);  lpHz.reset (sampleRate, 0.02);
        res.reset (sampleRate, 0.02);   steep.reset (sampleRate, 0.02);
        hpHz.setCurrentAndTargetValue (get ("hp"));
        lpHz.setCurrentAndTargetValue (get ("lp"));
        res.setCurrentAndTargetValue (get ("res"));
        steep.setCurrentAndTargetValue (get ("slope"));
        gain.reset (sampleRate, 0.02);
        hpOn.reset (sampleRate, 0.02);
        lpOn.reset (sampleRate, 0.02);
        hpOn.setCurrentAndTargetValue (get ("hp") > 20.5f ? 1.0f : 0.0f);
        lpOn.setCurrentAndTargetValue (get ("lp") < 19999.5f ? 1.0f : 0.0f);
        gain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (get ("gain"), -70.0f));
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        hpHz.setTargetValue (get ("hp"));
        lpHz.setTargetValue (get ("lp"));
        res.setTargetValue (get ("res"));
        steep.setTargetValue (get ("slope"));
        gain.setTargetValue (juce::Decibels::decibelsToGain (get ("gain"), -70.0f));
        // automatic bypass at the ends of the knobs
        hpOn.setTargetValue (get ("hp") > 20.5f ? 1.0f : 0.0f);
        lpOn.setTargetValue (get ("lp") < 19999.5f ? 1.0f : 0.0f);

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float h = juce::jmin (hpHz.getNextValue(), maxHz);
            const float l = juce::jmin (lpHz.getNextValue(), maxHz);
            const float q = res.getNextValue();
            const float mix = steep.getNextValue();   // 0 = 12 dB, 1 = 24 dB

            hp1.setCutoffFrequency (h);  hp2.setCutoffFrequency (h);
            lp1.setCutoffFrequency (l);  lp2.setCutoffFrequency (l);
            hp1.setResonance (q);        lp1.setResonance (q);   // hp2/lp2 keep 0.707

            const float g = gain.getNextValue();
            const float hpMix = hpOn.getNextValue();
            const float lpMix = lpOn.getNextValue();

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                float x = buffer.getSample (ch, i);
                const float a = hp1.processSample (ch, x);
                const float highPassed = a + mix * (hp2.processSample (ch, a) - a);
                x += hpMix * (highPassed - x);   // filters keep running, so no clicks
                const float b = lp1.processSample (ch, x);
                const float lowPassed = b + mix * (lp2.processSample (ch, b) - b);
                x += lpMix * (lowPassed - x);
                buffer.setSample (ch, i, juce::jlimit (-2.0f, 2.0f, x * g));   // safety ceiling: +6 dBFS
            }
        }
    }

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                 { return true; }
    const juce::String getName() const override     { return "aFilter"; }
    bool acceptsMidi() const override               { return false; }
    bool producesMidi() const override              { return false; }
    double getTailLengthSeconds() const override    { return 0.0; }
    int getNumPrograms() override                   { return 1; }
    int getCurrentProgram() override                { return 0; }
    void setCurrentProgram (int) override           {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void releaseResources() override                {}

    void getStateInformation (juce::MemoryBlock& data) override
    {
        if (auto xml = state.copyState().createXml())
            copyXmlToBinary (*xml, data);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            state.replaceState (juce::ValueTree::fromXml (*xml));
    }

private:
    float get (const char* id) const { return state.getRawParameterValue (id)->load(); }

    Filter hp1, hp2, lp1, lp2;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> hpHz, lpHz;
    juce::SmoothedValue<float> res, steep, gain, hpOn, lpOn;
    float maxHz = 20000.0f;
};

// ===== "Purple Filter" interface =====
struct PurpleLook : juce::LookAndFeel_V4
{
    PurpleLook()
    {
        setColour (juce::TextButton::textColourOffId, juce::Colour (0xffaaaaaa));
        setColour (juce::TextButton::textColourOnId,  juce::Colour (0xffffd23a));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider& slider) override
    {
        const auto c = juce::Rectangle<int> (x, y, w, h).toFloat().getCentre();
        const float r = (float) juce::jmin (w, h) * 0.5f;
        const float u = r / 44.0f;
        const float angle = start + pos * (end - start);
        const bool bipolar = slider.getName() == "gain";

        auto disc = [&] (float radius, juce::uint32 colour)
        {
            g.setColour (juce::Colour (colour));
            g.fillEllipse (c.x - radius, c.y - radius, radius * 2.0f, radius * 2.0f);
        };

        disc (r, 0xff1d1d1f);

        juce::Path arc;
        const float from = bipolar ? (start + end) * 0.5f : start;
        arc.addCentredArc (c.x, c.y, 38.0f * u, 38.0f * u, 0.0f,
                           juce::jmin (from, angle), juce::jmax (from, angle), true);
        g.setColour (juce::Colour (0xffffd23a));
        g.strokePath (arc, juce::PathStrokeType (5.0f * u, juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
        disc (32.0f * u, 0xffe9e9e6);
        disc (18.0f * u, 0xffcfcfcb);

        g.setColour (juce::Colour (0xff1d1d1f));
        g.drawLine ({ c.getPointOnCircumference (20.0f * u, angle),
                      c.getPointOnCircumference (30.0f * u, angle) }, 4.0f * u);

        if (slider.getName() == "hp" || slider.getName() == "lp")   // frequency inside the big knobs
        {
            g.setColour (juce::Colour (0xff48484c));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (juce::String (juce::roundToInt (slider.getValue())),
                        juce::Rectangle<float> (36.0f * u, 14.0f).withCentre (c),
                        juce::Justification::centred, false);
        }
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                               bool over, bool) override
    {
        g.setColour (juce::Colour (over ? 0xff2e2e2e : 0xff222222));
        g.fillRoundedRectangle (b.getLocalBounds().toFloat(), 4.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int) override
    {
        return juce::Font (juce::FontOptions (13.0f));
    }
};

class FilterEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit FilterEditor (FilterProcessor& p)
        : AudioProcessorEditor (p), proc (p),
          slope (*p.state.getParameter ("slope"), [this] (float v)
          {
              (v < 0.5f ? b12 : b24).setToggleState (true, juce::dontSendNotification);
          })
    {
        setLookAndFeel (&look);
        setup (hp, "hp");
        setup (lp, "lp");
        setup (res, "res");
        setup (gain, "gain");
        gain.slider.setDoubleClickReturnValue (true, 0.0);

        b12.setClickingTogglesState (true);
        b24.setClickingTogglesState (true);
        b12.setRadioGroupId (1);
        b24.setRadioGroupId (1);
        addAndMakeVisible (b12);
        addAndMakeVisible (b24);
        b12.onClick = [this] { slope.setValueAsCompleteGesture (0.0f); };
        b24.onClick = [this] { slope.setValueAsCompleteGesture (1.0f); };
        slope.sendInitialUpdate();

        setOpaque (true);
        setSize (560, 270);
        startTimerHz (30);
    }

    ~FilterEditor() override { setLookAndFeel (nullptr); }

    void paint (juce::Graphics& g) override
    {
        g.drawImage (background, getLocalBounds().toFloat());
        drawCurve (g);
        drawValueBox (g, res.slider, 2);
        drawValueBox (g, gain.slider, 1);
    }

    void resized() override
    {
        hp.slider.setBounds   (31, 36, 88, 88);
        lp.slider.setBounds   (441, 36, 88, 88);
        res.slider.setBounds  (51, 201, 48, 48);
        gain.slider.setBounds (461, 201, 48, 48);
        b12.setBounds (202, 202, 66, 30);
        b24.setBounds (292, 202, 66, 30);
        renderBackground();
    }

private:
    struct Knob
    {
        juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
        std::unique_ptr<APVTS::SliderAttachment> link;
    };

    void setup (Knob& k, const char* id)
    {
        k.slider.setName (id);
        k.link = std::make_unique<APVTS::SliderAttachment> (proc.state, id, k.slider);
        addAndMakeVisible (k.slider);
    }

    float value (const char* id) const { return proc.state.getRawParameterValue (id)->load(); }

    void timerCallback() override
    {
        const std::array<float, 5> now { value ("hp"), value ("lp"), value ("res"), value ("slope"), value ("gain") };
        if (now != shown) { shown = now; repaint(); }
    }

    // value read-out above the small knobs
    void drawValueBox (juce::Graphics& g, const juce::Slider& s, int decimals)
    {
        const double v = s.getValue();
        juce::String text = decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v));
        if (s.getName() == "gain" && v > 0.05)
            text = "+" + text;

        const bool large = s.getWidth() > 60;
        const float h = large ? 18.0f : 14.0f;
        auto box = juce::Rectangle<float> (large ? 52.0f : 40.0f, h)
                       .withCentre ({ (float) s.getBounds().getCentreX(), (float) s.getY() - h * 0.5f - 2.0f });

        g.setColour (juce::Colour (0xffe4e0f4));   // no box: text sits on the purple
        g.setFont (juce::FontOptions (large ? 12.0f : 10.0f));
        g.drawText (text, box, juce::Justification::centred, false);
    }

    static float freqToX (float f) { return 165.0f + 230.0f * std::log10 (f / 20.0f) / 3.0f; }

    void drawCurve (juce::Graphics& g)
    {
        const double sr = proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0;
        auto warp = [sr] (double f) { return std::tan (juce::MathConstants<double>::pi * juce::jmin (f, sr * 0.49) / sr); };
        const double hpW = warp (value ("hp")), lpW = warp (value ("lp")), q = value ("res");
        const bool steep = value ("slope") > 0.5f;

        auto magnitude = [] (double w, double Q, bool high)
        {
            const double d = std::sqrt ((1.0 - w * w) * (1.0 - w * w) + (w / Q) * (w / Q));
            return (high ? w * w : 1.0) / d;
        };

        juce::Path curve;
        for (int i = 0; i <= 230; ++i)
        {
            const double f = 20.0 * std::pow (1000.0, i / 230.0);
            const double a = warp (f) / hpW, b = warp (f) / lpW;
            double m = 1.0;
            if (value ("hp") > 20.5f)
                m *= magnitude (a, q, true) * (steep ? magnitude (a, 0.70710678, true) : 1.0);
            if (value ("lp") < 19999.5f)
                m *= magnitude (b, q, false) * (steep ? magnitude (b, 0.70710678, false) : 1.0);

            const float db = (float) juce::Decibels::gainToDecibels (m, -100.0);
            const float y = juce::jmap (db, 21.0f, -36.0f, 22.0f, 142.0f);
            if (i == 0) curve.startNewSubPath (165.0f, y);
            else        curve.lineTo (165.0f + (float) i, y);
        }

        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (156, 20, 248, 126);
        g.setColour (juce::Colour (0xffffd23a));
        g.strokePath (curve, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved));
    }

    void renderBackground()   // drawn once, at 2x for sharp screens
    {
        background = juce::Image (juce::Image::RGB, 1120, 540, true);
        juce::Graphics g (background);
        g.addTransform (juce::AffineTransform::scale (2.0f));

        g.setColour (juce::Colour (0xff575756));  g.fillRect (0, 0, 560, 180);
        g.setColour (juce::Colour (0xff473886));  g.fillRect (0, 180, 560, 90);

        juce::Random rnd (7);   // brushed aluminium, very light
        for (float y = 0.0f; y < 270.0f; y += 0.5f)
            for (float x = -rnd.nextFloat() * 80.0f; x < 560.0f;)
            {
                const float len = 30.0f + rnd.nextFloat() * 110.0f;
                const float a = rnd.nextFloat() * 0.035f;
                g.setColour ((rnd.nextBool() ? juce::Colours::white : juce::Colours::black).withAlpha (a));
                g.fillRect (x, y, len, 0.5f);
                x += len;
            }

        // embossed divider
        g.setColour (juce::Colour (0xff6b6b69));  g.fillRect (0, 175, 560, 2);
        g.setColour (juce::Colour (0xff232225));  g.fillRect (0, 177, 560, 4);
        g.setColour (juce::Colour (0xff62549e));  g.fillRect (0, 181, 560, 2);

        // soft 3D edges
        const auto black = juce::Colours::black, white = juce::Colours::white;
        juce::ColourGradient sides (black.withAlpha (0.32f), 0, 0, black.withAlpha (0.32f), 560, 0, false);
        sides.addColour (0.025, black.withAlpha (0.17f));
        sides.addColour (0.06,  black.withAlpha (0.07f));
        sides.addColour (0.13,  black.withAlpha (0.0f));
        sides.addColour (0.87,  black.withAlpha (0.0f));
        sides.addColour (0.94,  black.withAlpha (0.07f));
        sides.addColour (0.975, black.withAlpha (0.17f));
        g.setGradientFill (sides);
        g.fillRect (0, 0, 560, 270);

        juce::ColourGradient top (white.withAlpha (0.12f), 0, 0, white.withAlpha (0.0f), 0, 22, false);
        g.setGradientFill (top);
        g.fillRect (0, 0, 560, 22);
        juce::ColourGradient bottom (black.withAlpha (0.0f), 0, 238, black.withAlpha (0.28f), 0, 270, false);
        bottom.addColour (0.6, black.withAlpha (0.1f));
        g.setGradientFill (bottom);
        g.fillRect (0, 238, 560, 32);

        // screen
        g.setColour (juce::Colour (0xff111214));
        g.fillRoundedRectangle (150.0f, 16.0f, 260.0f, 148.0f, 10.0f);
        g.setColour (juce::Colour (0xff3a3a39));
        g.drawRoundedRectangle (150.0f, 16.0f, 260.0f, 148.0f, 10.0f, 3.0f);

        g.setColour (juce::Colour (0xff64666b));
        g.setFont (juce::FontOptions (9.0f));
        const float freqs[] = { 20.0f, 100.0f, 500.0f, 1000.0f, 3000.0f, 10000.0f, 20000.0f };
        const char* names[] = { "20", "100", "500", "1k", "3k", "10k", "20k" };
        for (int i = 0; i < 7; ++i)
            g.drawText (names[i], juce::Rectangle<float> (24.0f, 12.0f).withCentre ({ freqToX (freqs[i]), 154.0f }),
                        juce::Justification::centred, false);

        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (13.0f));
        g.drawText ("High pass", 15, 139, 120, 18, juce::Justification::centred);
        g.drawText ("Low pass", 425, 139, 120, 18, juce::Justification::centred);
        g.drawText ("Res", 15, 251, 120, 16, juce::Justification::centred);
        g.drawText ("Gain", 425, 251, 120, 16, juce::Justification::centred);
    }

    FilterProcessor& proc;
    PurpleLook look;
    Knob hp, lp, res, gain;
    juce::TextButton b12 { "12 dB" }, b24 { "24 dB" };
    juce::ParameterAttachment slope;
    juce::Image background;
    std::array<float, 5> shown {};
};

juce::AudioProcessorEditor* FilterProcessor::createEditor() { return new FilterEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()    { return new FilterProcessor(); }
