// Drone Coach: put it on a voice or instrument track. It adds the drone and shows your pitch against pure intervals.
#include "Engine.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <limits>

static const juce::StringArray notes { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
static const juce::StringArray degrees { "root", "minor 2nd", "major 2nd", "minor 3rd", "major 3rd", "4th", "tritone", "5th", "minor 6th", "major 6th", "minor 7th", "major 7th" };
static constexpr std::array<int, 3> seconds { 7, 5, 11 };

class Processor : public juce::AudioProcessor
{
public:
    juce::AudioProcessorValueTreeState state;
    // the last 0.17 s of the input, written by the audio thread and read by the screen
    static constexpr int ringSize = 1 << 15;
    std::array<std::atomic<float>, ringSize> ring {};
    std::atomic<int> head { 0 };

    Processor() : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true).withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
                  state (*this, nullptr, "state", layout())
    {
        for (auto* id : { "play", "key", "octave", "second", "speed", "buzz", "level", "a4" }) raw.push_back (state.getRawParameterValue (id));
    }
    drone::Settings settings() const
    {
        drone::Settings s;
        s.play = raw[0]->load() > 0.5f; s.key = (int) raw[1]->load(); s.octave = 2 + (int) raw[2]->load(); s.second = seconds[(size_t) raw[3]->load()];
        s.speed = raw[4]->load(); s.buzz = raw[5]->load(); s.level = raw[6]->load(); s.a4 = raw[7]->load();
        return s;
    }
    void prepareToPlay (double sampleRate, int) override { engine.set (settings()); engine.prepare (sampleRate); }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        const auto o = b.getMainOutputChannelSet();
        return (o == juce::AudioChannelSet::mono() || o == juce::AudioChannelSet::stereo()) && b.getMainInputChannelSet() == o;
    }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        engine.set (settings());
        const int ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
        const bool pass = wrapperType != wrapperType_Standalone; // on its own, microphone to speakers would howl
        int h = head.load (std::memory_order_relaxed);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            float in = 0;
            for (int c = 0; c < ins; ++c) in += b.getSample (c, i);
            ring[(size_t) h].store (ins > 0 ? in / (float) ins : 0.0f, std::memory_order_relaxed);
            h = (h + 1) & (ringSize - 1);
            const float d = (float) engine.next();
            for (int c = 0; c < outs; ++c) b.setSample (c, i, (pass ? b.getSample (c, i) : 0.0f) + d);
        }
        head.store (h, std::memory_order_release);
    }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return std::numeric_limits<double>::infinity(); } // the drone keeps playing when the singer stops
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& m) override { if (auto x = state.copyState().createXml()) copyXmlToBinary (*x, m); }
    void setStateInformation (const void* d, int n) override { if (auto x = getXmlFromBinary (d, n)) if (x->hasTagName (state.state.getType())) state.replaceState (juce::ValueTree::fromXml (*x)); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout()
    {
        using namespace juce;
        const auto id = [] (const char* s) { return ParameterID { s, 1 }; };
        const auto pc = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100)) + "%"; })
                            .withValueFromStringFunction ([] (const String& t) { return t.getFloatValue() / 100.0f; });
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<AudioParameterBool> (id ("play"), "Drone", true));
        l.add (std::make_unique<AudioParameterChoice> (id ("key"), "Note", notes, 2));
        l.add (std::make_unique<AudioParameterChoice> (id ("octave"), "Octave", StringArray { "2", "3", "4" }, 1));
        l.add (std::make_unique<AudioParameterChoice> (id ("second"), "Second string", StringArray { "5th", "4th", "Major 7th" }, 0));
        l.add (std::make_unique<AudioParameterFloat> (id ("speed"), "Time between plucks", NormalisableRange<float> (0.7f, 2.0f, 0.01f), 1.15f, AudioParameterFloatAttributes().withLabel ("s")));
        l.add (std::make_unique<AudioParameterFloat> (id ("buzz"), "Bridge buzz", NormalisableRange<float> (0.0f, 1.0f), 0.35f, pc));
        l.add (std::make_unique<AudioParameterFloat> (id ("level"), "Drone level", NormalisableRange<float> (0.0f, 1.0f), 0.7f, pc));
        l.add (std::make_unique<AudioParameterFloat> (id ("a4"), "A4 reference", NormalisableRange<float> (430.0f, 446.0f, 1.0f), 440.0f, AudioParameterFloatAttributes().withLabel ("Hz")));
        return l;
    }
    std::vector<std::atomic<float>*> raw;
    drone::Drone engine;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Processor)
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor (Processor& o) : AudioProcessorEditor (o), p (o)
    {
        auto& lf = getLookAndFeel();
        juce::ignoreUnused (lf);
        play.setButtonText ("Drone on");
        addAndMakeVisible (play); playA = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.state, "play", play);
        play.setColour (juce::ToggleButton::textColourId, ink); play.setColour (juce::ToggleButton::tickColourId, ink); play.setColour (juce::ToggleButton::tickDisabledColourId, ink);
        const auto box = [this] (juce::ComboBox& b, const char* id, const juce::StringArray& items, const char* title)
        {
            b.addItemList (items, 1); b.setTitle (title); addAndMakeVisible (b);
            b.setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xfff4f6f5)); b.setColour (juce::ComboBox::textColourId, ink); b.setColour (juce::ComboBox::arrowColourId, ink); b.setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff8f9d99));
            boxes.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.state, id, b));
        };
        box (key, "key", notes, "Note"); box (octave, "octave", { "Octave 2", "Octave 3", "Octave 4" }, "Octave"); box (second, "second", { "With the 5th", "With the 4th", "With the major 7th" }, "Second string");
        int i = 0;
        for (auto* id : { "speed", "buzz", "level", "a4" })
        {
            auto& s = sliders[(size_t) i];
            s.setSliderStyle (juce::Slider::LinearHorizontal); s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 22); s.setTitle (p.state.getParameter (id)->getName (40));
            s.setColour (juce::Slider::thumbColourId, ink); s.setColour (juce::Slider::trackColourId, ink); s.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff9fadaa)); s.setColour (juce::Slider::textBoxTextColourId, ink); s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            addAndMakeVisible (s); sliderA.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.state, id, s)); ++i;
        }
        setResizable (true, true); setResizeLimits (620, 420, 1400, 950); setSize (820, 540);
        startTimerHz (30);
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xffc3ccca));
        const auto a = glass().toFloat();
        g.setColour (juce::Colour (0xff10231f)); g.fillRoundedRectangle (a, 7.0f);
        const float x0 = a.getX() + 108, w = a.getRight() - 14 - x0;
        const auto y = [a] (double c) { return (float) (a.getBottom() - 24 - (c + 60) / 1320 * (a.getHeight() - 48)); };
        const auto s = p.settings();
        g.setFont (juce::FontOptions (14.0f));
        for (int d : { 0, 2, 4, 5, 7, 9, 11, 12 })
        {
            const double c = d == 12 ? 1200 : 1200 * std::log2 (drone::ratios[(size_t) d]); const bool hot = d % 12 == 0 || d == s.second;
            g.setColour (hot ? juce::Colour (0x2459d3a2) : juce::Colour (0x0bffffff)); g.fillRect (x0, y (c + 10), w, y (c - 10) - y (c + 10));
            g.setColour (hot ? juce::Colour (0xffc9b884) : juce::Colour (0xff5b7a71)); g.drawLine (x0, y (c), x0 + w, y (c), hot ? 1.8f : 1.0f);
            g.setColour (hot ? juce::Colour (0xfff0e2b4) : juce::Colour (0xffa9c2ba));
            g.drawText (notes[(s.key + d) % 12] + "  " + (d == 12 ? juce::String ("octave") : degrees[d]), juce::Rectangle<float> (a.getX() + 12, y (c) - 9, 92, 18), juce::Justification::centredLeft);
        }
        for (size_t i = 1; i < trace.size(); ++i)
            if (trace[i].on && trace[i - 1].on && std::abs (trace[i].cents - trace[i - 1].cents) < 260)
            {
                const auto x = [&] (size_t k) { return x0 + w * (float) (k + points - trace.size()) / (float) points; };
                g.setColour (trace[i].ok ? good : bad); g.drawLine ({ x (i - 1), y (trace[i - 1].cents), x (i), y (trace[i].cents) }, 4.0f);
            }
        const auto r = a.reduced (18, 12).removeFromTop (74).removeFromRight (250);
        g.setColour (juce::Colour (0xd910231f)); g.fillRoundedRectangle (r, 6);
        g.setColour (now.ok ? good : now.on ? bad : juce::Colour (0xffe6f1ed)); g.setFont (juce::FontOptions (32.0f, juce::Font::bold)); g.drawText (title, r.withTrimmedRight (8).withHeight (42), juce::Justification::centredRight);
        g.setColour (juce::Colour (0xffa9c2ba)); g.setFont (juce::FontOptions (16.0f)); g.drawText (detail, r.withTrimmedRight (8).withTrimmedTop (42), juce::Justification::centredRight);
        g.setColour (ink); g.setFont (juce::FontOptions (14.0f));
        for (auto& sl : sliders) g.drawText (sl.getTitle(), sl.getBounds().withHeight (18).translated (4, -17), juce::Justification::centredLeft);
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced (14).removeFromBottom (108);
        auto top = b.removeFromTop (34);
        play.setBounds (top.removeFromLeft (110)); key.setBounds (top.removeFromLeft (84)); top.removeFromLeft (10); octave.setBounds (top.removeFromLeft (120)); top.removeFromLeft (10); second.setBounds (top.removeFromLeft (190));
        b.removeFromTop (32); const int w = b.getWidth() / 4;
        for (auto& s : sliders) s.setBounds (b.removeFromLeft (w).withTrimmedRight (10).withHeight (28));
    }

private:
    struct Point { double cents = 0; bool on = false, ok = false; };
    static constexpr size_t points = 240;
    juce::Rectangle<int> glass() const { return getLocalBounds().reduced (14).withTrimmedBottom (120); }
    void timerCallback() override
    {
        const double sr = p.getSampleRate(); Point pt;
        if (sr > 0)
        {
            const int skip = std::max (1, (int) (sr / 44100)), n = (int) (sr / skip * 0.043), h = p.head.load (std::memory_order_acquire);
            if (h == lastHead) return; // the host is not sending sound, keep the picture still
            lastHead = h; buf.resize ((size_t) n);
            for (int i = 0; i < n; ++i) // at 88.2 kHz and up, average neighbours: the screen does not need more
            {
                float sum = 0;
                for (int j = 0; j < skip; ++j) sum += p.ring[(size_t) ((h - n * skip + i * skip + j + Processor::ringSize) & (Processor::ringSize - 1))].load (std::memory_order_relaxed);
                buf[(size_t) i] = sum / (float) skip;
            }
            const auto s = p.settings(); const double hz = drone::pitch (buf.data(), n, sr / skip);
            if (hz > 0)
            {
                const auto a = drone::against (hz, drone::keyHz (s.key, s.octave, s.a4)); const int c = juce::roundToInt (a.cents);
                pt = { 1200 * std::log2 (drone::ratios[(size_t) a.degree]) + a.cents, true, std::abs (a.cents) <= 10 };
                title = notes[(s.key + a.degree) % 12] + "  " + degrees[a.degree]; detail = c == 0 ? juce::String ("0 cents") : juce::String (std::abs (c)) + " cents " + (c < 0 ? "flat" : "sharp");
            }
            else { title = "Sing or play"; detail = idle; }
        }
        now = pt; trace.push_back (pt); if (trace.size() > points) trace.erase (trace.begin());
        repaint (glass());
    }
    Processor& p;
    const juce::Colour ink { 0xff14211f }, good { 0xff59d3a2 }, bad { 0xffff8a5c };
    juce::ToggleButton play; juce::ComboBox key, octave, second; std::array<juce::Slider, 4> sliders;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> playA;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> boxes;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderA;
    std::vector<Point> trace; std::vector<float> buf; Point now; juce::String title { "Sing or play" }, idle { p.wrapperType == juce::AudioProcessor::wrapperType_Standalone ? "unmute the input in Options" : "one long note" }, detail { idle }; int lastHead = -1;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Editor)
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
