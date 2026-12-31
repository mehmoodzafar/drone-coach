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
        for (int k = 0; k < 12; ++k)
        {
            auto& b = keys[(size_t) k]; b.setButtonText (notes[k]); b.setTitle ("Drone note " + notes[k]); b.black = isBlack (k);
            b.onClick = [this, k] { if (auto* q = p.state.getParameter ("key")) { q->beginChangeGesture(); q->setValueNotifyingHost (q->convertTo0to1 ((float) k)); q->endChangeGesture(); } };
        }
        for (bool black : { false, true }) for (int k = 0; k < 12; ++k) if (isBlack (k) == black) addAndMakeVisible (keys[(size_t) k]); // black keys on top
        box (octave, "octave", { "Octave 2", "Octave 3", "Octave 4" }, "Octave"); box (second, "second", { "Add the 5th", "Add the 4th", "Add the major 7th" }, "Second string");
        int i = 0;
        for (auto* id : { "speed", "buzz", "level", "a4" })
        {
            auto& s = sliders[(size_t) i];
            s.setSliderStyle (juce::Slider::LinearHorizontal); s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 22); s.setTitle (juce::StringArray { "Time between plucks", "String buzz", "Drone volume", "Tuning (A4)" }[i]);
            s.setColour (juce::Slider::thumbColourId, ink); s.setColour (juce::Slider::trackColourId, ink); s.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff9fadaa)); s.setColour (juce::Slider::textBoxTextColourId, ink); s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            addAndMakeVisible (s); sliderA.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.state, id, s)); ++i;
        }
        setResizable (true, true); setResizeLimits (760, 520, 1500, 1000); setSize (900, 600);
        startTimerHz (30);
    }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xffc3ccca));
        const auto whole = glass().toFloat();
        g.setColour (juce::Colour (0xff10231f)); g.fillRoundedRectangle (whole, 7.0f);
        const auto side = whole.withLeft (whole.getRight() - 240.0f), a = whole.withRight (side.getX());
        const float x0 = a.getX() + 118, w = a.getRight() - 16 - x0;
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
        paintReading (g, side);
        g.setColour (ink); g.setFont (juce::FontOptions (14.0f));
        for (auto& sl : sliders) g.drawText (sl.getTitle(), sl.getBounds().withHeight (18).translated (4, -17), juce::Justification::centredLeft);
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced (14).removeFromBottom (166).withTrimmedTop (12);
        auto left = b.removeFromLeft (juce::jmin (430, b.getWidth() / 2)); b.removeFromLeft (26);
        auto piano = left.removeFromTop (108); const float kw = (float) piano.getWidth() / 7.0f; int white = 0;
        for (int k = 0; k < 12; ++k)
        {
            if (! isBlack (k)) { keys[(size_t) k].setBounds (juce::Rectangle<float> ((float) piano.getX() + kw * (float) white++, (float) piano.getY(), kw - 3, 108).toNearestInt()); continue; }
            keys[(size_t) k].setBounds (juce::Rectangle<float> ((float) piano.getX() + kw * (float) white - kw * 0.33f - 1.5f, (float) piano.getY(), kw * 0.66f, 64).toNearestInt());
        }
        left.removeFromTop (10);
        play.setBounds (left.removeFromLeft (100)); octave.setBounds (left.removeFromLeft (108)); left.removeFromLeft (8); second.setBounds (left.withTrimmedRight (3));
        const int w = b.getWidth() / 2, h = b.getHeight() / 2;
        for (size_t i = 0; i < 4; ++i) sliders[i].setBounds (juce::Rectangle<int> (b.getX() + (int) (i % 2) * w, b.getY() + (int) (i / 2) * h, w, h).withTrimmedTop (22).withHeight (28).withTrimmedRight (8));
    }

private:
    struct Point { double cents = 0; bool on = false, ok = false; };
    static constexpr size_t points = 240;
    static bool isBlack (int k) { return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
    struct Key : juce::Button
    {
        bool black = false;
        Key() : Button ({}) {}
        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            const auto r = getLocalBounds().toFloat().reduced (0.5f);
            const bool on = getToggleState();
            g.setColour (on ? juce::Colour (0xff0f7a55) : black ? juce::Colour (over ? 0xff31443f : 0xff1b2a27) : juce::Colour (over ? 0xffffffff : 0xfff4f6f5)); g.fillRoundedRectangle (r, 5);
            g.setColour (hasKeyboardFocus (true) ? juce::Colour (0xff0b5bd3) : juce::Colour (0xff8f9d99)); g.drawRoundedRectangle (r, 5, hasKeyboardFocus (true) ? 2.5f : 1.0f);
            g.setColour (on || black ? juce::Colours::white : juce::Colour (0xff14211f)); g.setFont (juce::FontOptions (black ? 13.0f : 15.0f, juce::Font::bold)); g.drawText (getButtonText(), getLocalBounds().removeFromBottom (28), juce::Justification::centred);
        }
    };
    // The note, a plain word and a needle: readable from a music stand
    void paintReading (juce::Graphics& g, juce::Rectangle<float> r)
    {
        g.setColour (juce::Colour (0xff0b1a17)); g.fillRoundedRectangle (r, 7);
        r = r.reduced (20, 14);
        const auto col = now.ok ? good : now.on ? bad : juce::Colour (0xffe6f1ed), soft = juce::Colour (0xffa9c2ba);
        auto dial = r.removeFromBottom (118);
        const auto line = [&] (const juce::String& t, float size, float height, juce::Colour c, bool bold) { g.setColour (c); g.setFont (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain)); g.drawText (t, r.removeFromTop (height), juce::Justification::centredLeft); };
        line (title, juce::jmin (84.0f, r.getHeight() * 0.42f), juce::jmin (84.0f, r.getHeight() * 0.42f), col, true); line (detail, 15, 22, soft, false); r.removeFromTop (8); line (word, 25, 30, col, true); line (cents, 15, 20, soft, false);
        const float cx = dial.getCentreX(), cy = dial.getBottom() - 20, rad = 88; const auto rads = [] (double c) { return (float) (juce::jlimit (-50.0, 50.0, c) * 1.55 * drone::pi / 180); };
        const auto arc = [&] (double from, double to, juce::Colour c) { juce::Path q; q.addCentredArc (cx, cy, rad, rad, 0, rads (from), rads (to), true); g.setColour (c); g.strokePath (q, juce::PathStrokeType (11)); };
        arc (-50, -11, bad); arc (-9.5, 9.5, good); arc (11, 50, bad);
        const float t = rads (needle); g.setColour (juce::Colours::white.withAlpha (now.on ? 1.0f : 0.25f)); g.drawLine (cx, cy, cx + std::sin (t) * 72, cy - std::cos (t) * 72, 4); g.fillEllipse (cx - 7, cy - 7, 14, 14);
        g.setColour (soft); g.setFont (juce::FontOptions (14.0f)); g.drawText ("too low", dial.removeFromBottom (18).removeFromLeft (70), juce::Justification::centredLeft); g.drawText ("too high", juce::Rectangle<float> (dial.getRight() - 70, cy + 2, 70, 18), juce::Justification::centredRight);
    }
    juce::Rectangle<int> glass() const { return getLocalBounds().reduced (14).withTrimmedBottom (166); }
    void timerCallback() override
    {
        const int k = p.settings().key; for (int i = 0; i < 12; ++i) keys[(size_t) i].setToggleState (i == k, juce::dontSendNotification);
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
                const int d = std::abs (c); const char* way = c < 0 ? "low" : "high";
                title = notes[(s.key + a.degree) % 12]; detail = a.degree == 0 ? juce::String ("same as the drone") : degrees[a.degree] + " above " + notes[s.key];
                word = pt.ok ? juce::String ("In tune") : juce::String (d < 25 ? "A little too " : "Too ") + way; cents = c == 0 ? juce::String ("exactly on the note") : juce::String (d) + " cents " + (c < 0 ? "flat" : "sharp");
                needle += 0.45 * (a.cents - needle); silence = 0;
            }
            else if (++silence > 10) { title = "-"; detail = {}; word = "Sing or play"; cents = idle; needle = 0; }
        }
        if (pt.on || silence > 10) now = pt; // a short gap does not make the reading flicker
        trace.push_back (pt); if (trace.size() > points) trace.erase (trace.begin());
        repaint (glass());
    }
    Processor& p;
    const juce::Colour ink { 0xff14211f }, good { 0xff59d3a2 }, bad { 0xffff8a5c };
    juce::ToggleButton play; juce::ComboBox octave, second; std::array<Key, 12> keys; std::array<juce::Slider, 4> sliders;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> playA;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> boxes;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderA;
    std::vector<Point> trace; std::vector<float> buf; Point now; juce::String idle { p.wrapperType == juce::AudioProcessor::wrapperType_Standalone ? "unmute the input in Options" : "one long note" }, title { "-" }, detail, word { "Sing or play" }, cents { idle }; double needle = 0; int silence = 99, lastHead = -1;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Editor)
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
