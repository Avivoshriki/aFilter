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
    return { param ("hp",  "High Pass", range (20.0f, 20000.0f, 640.0f, 1.0f), 20.0f),
             param ("lp",  "Low Pass",  range (20.0f, 20000.0f, 640.0f, 1.0f), 20000.0f),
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
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        hpHz.setTargetValue (get ("hp"));
        lpHz.setTargetValue (get ("lp"));
        res.setTargetValue (get ("res"));
        steep.setTargetValue (get ("slope"));

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float h = juce::jmin (hpHz.getNextValue(), maxHz);
            const float l = juce::jmin (lpHz.getNextValue(), maxHz);
            const float q = res.getNextValue();
            const float mix = steep.getNextValue();   // 0 = 12 dB, 1 = 24 dB

            hp1.setCutoffFrequency (h);  hp2.setCutoffFrequency (h);
            lp1.setCutoffFrequency (l);  lp2.setCutoffFrequency (l);
            hp1.setResonance (q);        lp1.setResonance (q);   // hp2/lp2 keep 0.707

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                float x = buffer.getSample (ch, i);
                const float a = hp1.processSample (ch, x);
                x = a + mix * (hp2.processSample (ch, a) - a);
                const float b = lp1.processSample (ch, x);
                x = b + mix * (lp2.processSample (ch, b) - b);
                buffer.setSample (ch, i, x);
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
    const juce::String getName() const override     { return "Aviv Filter"; }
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
    juce::SmoothedValue<float> res, steep;
    float maxHz = 20000.0f;
};

struct MinimalLook : juce::LookAndFeel_V4
{
    MinimalLook()
    {
        setColour (juce::TextButton::buttonColourId, juce::Colour (0xff111113));
        setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xfff2f2f2));
        setColour (juce::TextButton::textColourOffId, juce::Colour (0xff9a9aa2));
        setColour (juce::TextButton::textColourOnId, juce::Colour (0xff111113));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider&) override
    {
        auto area = juce::Rectangle<int> (x, y, w, h).toFloat();
        const float r = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f - 2.0f;
        const auto c = area.getCentre();
        auto circle = juce::Rectangle<float> (r * 2.0f, r * 2.0f).withCentre (c);
        g.setColour (juce::Colour (0xff1d1d20));  g.fillEllipse (circle);
        g.setColour (juce::Colour (0xff34343a));  g.drawEllipse (circle, 2.0f);

        const float angle = start + pos * (end - start);
        g.setColour (juce::Colour (0xfff2f2f2));
        g.drawLine ({ c.getPointOnCircumference (r * 0.5f, angle),
                      c.getPointOnCircumference (r * 0.85f, angle) }, 3.0f);
    }
};

class FilterEditor : public juce::AudioProcessorEditor
{
public:
    explicit FilterEditor (FilterProcessor& p)
        : AudioProcessorEditor (p),
          slope (*p.state.getParameter ("slope"), [this] (float v)
          {
              (v < 0.5f ? b12 : b24).setToggleState (true, juce::dontSendNotification);
          })
    {
        setLookAndFeel (&look);
        setup (p.state, hp, "hp");
        setup (p.state, lp, "lp");
        setup (p.state, res, "res");

        for (auto* b : { &b12, &b24 })
        {
            b->setClickingTogglesState (true);
            b->setRadioGroupId (1);
            addAndMakeVisible (b);
        }
        b12.onClick = [this] { slope.setValueAsCompleteGesture (0.0f); };
        b24.onClick = [this] { slope.setValueAsCompleteGesture (1.0f); };
        slope.sendInitialUpdate();
        setSize (520, 220);
    }

    ~FilterEditor() override { setLookAndFeel (nullptr); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff111113));
        g.setColour (juce::Colour (0xff9a9aa2));
        g.setFont (juce::FontOptions (11.0f));
        g.drawText ("HIGH PASS", 32, 164, 128, 16, juce::Justification::centred);
        g.drawText ("LOW PASS", 360, 164, 128, 16, juce::Justification::centred);
        g.drawText ("RES", 196, 186, 128, 16, juce::Justification::centred);
    }

    void resized() override
    {
        hp.slider.setBounds (32, 30, 128, 128);
        lp.slider.setBounds (360, 30, 128, 128);
        b12.setBounds (216, 30, 44, 36);
        b24.setBounds (260, 30, 44, 36);
        res.slider.setBounds (232, 124, 56, 56);
    }

private:
    struct Knob
    {
        juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
        std::unique_ptr<APVTS::SliderAttachment> link;
    };

    void setup (APVTS& state, Knob& k, const char* id)
    {
        k.link = std::make_unique<APVTS::SliderAttachment> (state, id, k.slider);
        k.slider.setPopupDisplayEnabled (true, true, this);   // shows value while dragging
        addAndMakeVisible (k.slider);
    }

    MinimalLook look;
    Knob hp, lp, res;
    juce::TextButton b12 { "12" }, b24 { "24" };
    juce::ParameterAttachment slope;
};

juce::AudioProcessorEditor* FilterProcessor::createEditor() { return new FilterEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()    { return new FilterProcessor(); }
