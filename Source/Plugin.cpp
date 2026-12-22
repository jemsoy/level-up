#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <BinaryData.h>
#include "Leveler.h"

using namespace juce;

static const Colour pink (0xffff2e93), blue (0xff3d9bff), orange (0xffff9a0a), ink (0xff1f0f35), lilac (0xffd9ccf2);

//==============================================================================
class LevelUp : public AudioProcessor, private AsyncUpdater
{
public:
    static constexpr int scope = 600; // 6 s of 10 ms frames for the display

    LevelUp()
        : AudioProcessor (BusesProperties().withInput ("Input", AudioChannelSet::stereo(), true)
                                           .withInput ("Music Sidechain", AudioChannelSet::stereo(), false)
                                           .withOutput ("Output", AudioChannelSet::stereo(), true)),
          state (*this, nullptr, "LevelUp", layout())
    {}

    static AudioProcessorValueTreeState::ParameterLayout layout()
    {
        auto reduction = [] (float t, int) { return t < 0.05f ? String ("Off") : String (t, 1); };
        auto allowed = [] (float v, int) { return v > 6.95f ? String ("Off") : String (v, 1) + " dB"; };
        auto ms = [] (float v, int) { return String (roundToInt (v)) + " ms"; };
        AudioProcessorValueTreeState::ParameterLayout p;
        auto add = [&p] (const char* id, const char* name, NormalisableRange<float> r, float def, auto text)
        {
            p.add (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                       AudioParameterFloatAttributes().withStringFromValueFunction (text)));
        };
        add ("reduction", "Reduction Tightness", { 0.0f, 6.0f, 0.1f }, 4.0f, reduction); // allowed = 7 - value
        add ("expansion", "Expansion Window", { 1.0f, 7.0f, 0.1f }, 3.0f, allowed);
        add ("attack", "Attack", { 1.0f, 200.0f, 1.0f, 0.4f }, 1.0f, ms);
        add ("release", "Release", { 10.0f, 500.0f, 1.0f, 0.5f }, 40.0f, ms);
        p.add (std::make_unique<AudioParameterBool> (ParameterID { "protect", 1 }, "Breath Protection", true));
        p.add (std::make_unique<AudioParameterBool> (ParameterID { "zero", 1 }, "Zero Delay", false));
        auto db = [] (float v, int) { return String (v, 1) + " dB"; };
        auto target = [] (float v, int) { return v <= Leveler::autoTarget ? String ("Auto") : String (roundToInt (v)) + " dB"; };
        auto percent = [] (float v, int) { return String (roundToInt (v)) + " %"; };
        add ("target", "Target", { -37.0f, -6.0f, 1.0f }, -37.0f, target);
        add ("maxcut", "Max Cut", { 0.0f, 24.0f, 0.5f }, 24.0f, db);
        add ("maxboost", "Max Boost", { 0.0f, 12.0f, 0.5f }, 6.0f, db);
        add ("sensitivity", "Vocal Sensitivity", { -60.0f, -20.0f, 1.0f }, -40.0f, db);
        add ("music", "Music Follow", { 0.0f, 100.0f, 1.0f }, 0.0f, percent);
        return p;
    }

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto in = l.getMainInputChannelSet();
        const auto side = l.getChannelSet (true, 1);
        return in == l.getMainOutputChannelSet() && (in == AudioChannelSet::mono() || in == AudioChannelSet::stereo())
               && (side.isDisabled() || side == AudioChannelSet::mono() || side == AudioChannelSet::stereo());
    }

    void prepareToPlay (double sr, int) override
    {
        engine.prepare (sr, getMainBusNumInputChannels());
        handleAsyncUpdate();
    }
    void releaseResources() override {}
    void reset() override { engine.reset(); }

    void processBlock (AudioBuffer<float>& buffer, MidiBuffer&) override
    {
        Leveler::Settings s;
        s.down = 7.0f - value ("reduction");
        s.up = value ("expansion");
        s.attack = value ("attack");
        s.release = value ("release");
        s.protect = value ("protect") > 0.5f;
        s.zero = value ("zero") > 0.5f;
        s.target = value ("target");
        s.maxCut = value ("maxcut");
        s.maxBoost = value ("maxboost");
        s.sensitivity = value ("sensitivity");
        s.music = value ("music") * 0.01f;
        run (buffer, s);
    }

    // keeps the same delay when bypassed, so the track stays in time
    void processBlockBypassed (AudioBuffer<float>& buffer, MidiBuffer&) override
    {
        Leveler::Settings s;
        s.down = s.up = 7;
        s.zero = value ("zero") > 0.5f;
        run (buffer, s);
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "Level Up"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 1.5; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}

    void getStateInformation (MemoryBlock& d) override
    {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, d);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            if (xml->hasTagName (state.state.getType())) state.replaceState (ValueTree::fromXml (*xml));
    }

    AudioProcessorValueTreeState state;
    std::atomic<float> peaks[scope] {}, gains[scope] {};
    std::atomic<int> written { 0 };

private:
    Leveler engine;
    float value (const char* id) const { return state.getRawParameterValue (id)->load(); }

    void handleAsyncUpdate() override { setLatencySamples (value ("zero") > 0.5f ? 0 : engine.latency); }

    void run (AudioBuffer<float>& buffer, const Leveler::Settings& s)
    {
        // the host is told about a change of delay from the message thread
        if ((s.zero ? 0 : engine.latency) != getLatencySamples()) triggerAsyncUpdate();
        ScopedNoDenormals noDenormals;
        if (buffer.getNumChannels() < engine.channels) return;
        const auto* sideBus = getBus (true, 1);
        const int sideChannels = sideBus != nullptr && sideBus->isEnabled() ? sideBus->getNumberOfChannels() : 0;
        const int sideStart = sideChannels > 0 ? getChannelIndexInProcessBlockBuffer (true, 1, 0) : 0;
        const float* side[2] {};
        for (int c = 0; c < sideChannels && sideStart + c < buffer.getNumChannels(); ++c)
            side[c] = buffer.getReadPointer (sideStart + c);
        const int usable = side[0] == nullptr ? 0 : side[1] == nullptr ? 1 : 2;
        engine.process (buffer.getArrayOfWritePointers(), buffer.getNumSamples(), s, [this] (Leveler::Frame f)
        {
            const int n = written.load();
            peaks[n % scope] = f.inPeak;
            gains[n % scope] = f.gainDb;
            written = n + 1;
        }, side, usable);
    }
};

//==============================================================================
struct Knobs : LookAndFeel_V4
{
    void drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float, float, Slider& s) override
    {
        const auto box = Rectangle<int> (x, y, w, h).toFloat();
        const auto c = box.getCentre();
        const float r = jmin (box.getWidth(), box.getHeight()) * 0.5f - 2;
        const bool big = r > 50;

        g.setColour (Colour (0xff120820));
        g.fillEllipse (Rectangle<float> (r * 2, r * 2).withCentre (c));
        if (big)
        {
            g.setColour (Colour (0xff4a3560));
            for (float dy = -r; dy < r; dy += 11)
                for (float dx = -r; dx < r; dx += 11)
                    if (dx * dx + dy * dy < (r - 6) * (r - 6)) g.fillEllipse (c.x + dx, c.y + dy, 3.5f, 3.5f);
        }
        g.setColour (Colour (0xff8d8592));
        g.drawEllipse (Rectangle<float> (r * 2, r * 2).withCentre (c), big ? 5.0f : 3.0f);

        const float from = -2.35f, to = 2.35f, arc = r * (big ? 0.66f : 0.7f);
        const bool pinkRight = s.getName() == "reduction";
        Path p;
        p.addCentredArc (c.x, c.y, arc, arc, 0, from, to, true);
        g.setGradientFill (ColourGradient (pinkRight ? blue : pink, c.x - arc, c.y, pinkRight ? pink : blue, c.x + arc, c.y, false));
        g.strokePath (p, PathStrokeType (big ? 12.0f : 5.0f, PathStrokeType::curved, PathStrokeType::rounded));

        const float face = r * (big ? 0.5f : 0.48f), angle = from + pos * (to - from);
        g.setColour (ink);
        g.fillEllipse (Rectangle<float> (face * 2, face * 2).withCentre (c));
        g.setColour (Colours::white);
        g.drawEllipse (Rectangle<float> (face * 2, face * 2).withCentre (c), big ? 3.0f : 2.0f);
        g.drawLine ({ c.getPointOnCircumference (face * 0.42f, angle), c.getPointOnCircumference (face * 0.9f, angle) }, big ? 7.0f : 3.5f);
    }
};

// the breath protection switch
struct Condom : Button
{
    Condom() : Button ("Breath protection") { setClickingTogglesState (true); }
    void paintButton (Graphics& g, bool over, bool) override
    {
        const bool on = getToggleState();
        g.setColour (Colours::white);
        g.setFont (FontOptions (10.5f, Font::bold));
        g.drawFittedText (on ? "BREATH\nPROTECTION" : "BREATH\nPROTECTION OFF", getLocalBounds().withTrimmedRight (34).withTrimmedBottom (14), Justification::centredRight, 2);
        const float x = (float) getWidth() - 28;
        g.setColour (Colour (0xffe8e0f0));
        g.fillRoundedRectangle (x + 11, 44, 3, (float) getHeight() - 44, 1.5f);
        Path p;
        p.startNewSubPath (x + 4, 42);
        p.lineTo (x + 4, 14);
        p.quadraticTo (x + 5, 8, x + 9, 8);
        p.quadraticTo (x + 8, 0, x + 12.5f, 0);
        p.quadraticTo (x + 17, 0, x + 16, 8);
        p.quadraticTo (x + 20, 8, x + 21, 14);
        p.lineTo (x + 21, 42);
        p.closeSubPath();
        g.setColour (on ? Colour (0xffff7ab8).withAlpha (over ? 1.0f : 0.92f) : Colour (0xff77697f));
        g.fillPath (p);
        g.setColour (Colours::white);
        g.strokePath (p, PathStrokeType (1.8f));
        g.fillRoundedRectangle (x, 40, 25, 7, 3.5f);
    }
};

//==============================================================================
class Editor : public AudioProcessorEditor, private Timer
{
public:
    explicit Editor (LevelUp& p) : AudioProcessorEditor (p), proc (p)
    {
        background = ImageCache::getFromMemory (BinaryData::background_jpg, BinaryData::background_jpgSize);
        title = ImageCache::getFromMemory (BinaryData::title_png, BinaryData::title_pngSize);
        grain = ImageCache::getFromMemory (BinaryData::grain_png, BinaryData::grain_pngSize);

        const char* ids[] = { "reduction", "expansion", "attack", "release", "target", "maxcut", "maxboost", "sensitivity", "music" };
        for (int i = 0; i < 9; ++i)
        {
            auto& s = knobs[i];
            s.setName (ids[i]);
            s.setLookAndFeel (&look);
            s.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (Slider::NoTextBox, true, 0, 0);
            s.setPopupDisplayEnabled (i == 2 || i == 3, false, this);
            addAndMakeVisible (s);
            links[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (proc.state, ids[i], s);
            s.setDoubleClickReturnValue (true, proc.state.getParameter (ids[i])->convertFrom0to1 (proc.state.getParameter (ids[i])->getDefaultValue()));
        }
        addAndMakeVisible (condom);
        condomLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.state, "protect", condom);
        addAndMakeVisible (zeroDelay);
        zeroDelay.setClickingTogglesState (true);
        zeroDelay.setColour (TextButton::buttonColourId, ink);
        zeroDelay.setColour (TextButton::buttonOnColourId, pink);
        zeroDelay.onStateChange = [this] { zeroDelay.setButtonText (zeroDelay.getToggleState() ? "ZERO DELAY ON" : "ZERO DELAY OFF"); };
        zeroLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.state, "zero", zeroDelay);
        zeroDelay.onStateChange();
        setSize (660, 736);
        startTimerHz (30);
    }

    ~Editor() override { for (auto& s : knobs) s.setLookAndFeel (nullptr); }

    void resized() override
    {
        knobs[0].setBounds (62, 342, 156, 156);
        knobs[1].setBounds (442, 342, 156, 156);
        knobs[2].setBounds (254, 432, 62, 62);
        knobs[3].setBounds (344, 432, 62, 62);
        for (int i = 4; i < 9; ++i) knobs[i].setBounds (40 + (i - 4) * 132, 653, 52, 52);
        condom.setBounds (492, 242, 142, 66);
        zeroDelay.setBounds (20, 264, 104, 28);
    }

    void paint (Graphics& g) override
    {
        g.drawImage (background, getLocalBounds().toFloat(), RectanglePlacement::fillDestination);
        g.fillAll (Colour (0x66200a30));
        g.drawImage (title, Rectangle<float> (30, 4, 600, 110), RectanglePlacement::centred);
        paintScope (g, { 18, 122, 624, 112 });

        // boombox
        g.setColour (Colour (0xff8d8592));
        g.drawRoundedRectangle (132, 284, 392, 40, 5, 6);
        const Rectangle<float> box (18, 306, 624, 224);
        g.setGradientFill (ColourGradient (Colour (0xff3a2c3e), 0, box.getY(), Colour (0xff140c18), 0, box.getBottom(), false));
        g.fillRoundedRectangle (box, 12);
        g.setColour (Colour (0xff8d8592));
        g.drawRoundedRectangle (box, 12, 5);
        for (auto s : { Point<float> (32, 320), { 628, 320 }, { 32, 516 }, { 628, 516 } })
            g.drawEllipse (s.x - 4, s.y - 4, 8, 8, 2.5f);
        paintTape (g, { 256, 318, 148, 80 });

        g.setFont (FontOptions (11.0f));
        g.setColour (Colours::white);
        g.drawText ("ATTACK", 245, 416, 80, 14, Justification::centred);
        g.drawText ("RELEASE", 335, 416, 80, 14, Justification::centred);
        g.setFont (FontOptions (11.0f, Font::bold));
        g.drawText (knobs[2].getTextFromValue (knobs[2].getValue()), 245, 498, 80, 14, Justification::centred);
        g.drawText (knobs[3].getTextFromValue (knobs[3].getValue()), 335, 498, 80, 14, Justification::centred);

        g.setFont (FontOptions (14.0f, Font::bold));
        auto label = [&g] (const char* t, Colour c, int x) { g.setColour (c); g.drawText (t, x, 500, 80, 18, Justification::centred); };
        label ("Off", blue.brighter (0.3f), 34);      label ("Tighter", pink, 178);
        label ("Tighter", pink, 402);                 label ("Off", blue.brighter (0.3f), 546);

        paintMeters (g, { 18, 542, 624, 88 });
        g.setColour (Colour (0xcc140a1c));
        g.fillRoundedRectangle (18, 636, 624, 92, 6);
        const char* names[] = { "TARGET", "MAX CUT", "MAX BOOST", "VOCAL SENSITIVITY", "MUSIC FOLLOW" };
        g.setColour (Colours::white);
        for (int i = 0; i < 5; ++i)
        {
            const int x = 66 + i * 132;
            g.setFont (FontOptions (10.0f));
            g.drawText (names[i], x - 48, 640, 96, 12, Justification::centred);
            g.setFont (FontOptions (11.0f, Font::bold));
            g.drawText (knobs[i + 4].getTextFromValue (knobs[i + 4].getValue()), x - 48, 710, 96, 14, Justification::centred);
        }
        g.setTiledImageFill (grain, 0, 0, 0.12f);
        g.fillAll();
    }

private:
    void timerCallback() override
    {
        const int n = proc.written.load();
        const bool moving = n != seen;
        seen = n;
        const float peak = moving && n > 0 ? proc.peaks[(n - 1) % LevelUp::scope].load() : 0.0f;
        const float gain = moving && n > 0 ? proc.gains[(n - 1) % LevelUp::scope].load() : 0.0f;
        level = jmax (jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (peak) + 48.0f) / 48.0f), level * 0.85f);
        shown += (gain - shown) * 0.3f;
        if (moving && peak > 0.001f) spin += 0.2f;
        repaint();
    }

    void paintScope (Graphics& g, Rectangle<float> r)
    {
        g.setColour (ink);
        g.fillRoundedRectangle (r, 8);
        const int n = proc.written.load();
        const float mid = r.getCentreY(), w = (r.getWidth() - 8) / LevelUp::scope;
        for (int i = 0; i < jmin (n, LevelUp::scope); ++i)
        {
            const int k = (n - 1 - i) % LevelUp::scope;
            const float peak = proc.peaks[k], db = proc.gains[k];
            const float h = jmax (0.5f, jmin (1.0f, peak * std::pow (10.0f, db / 20.0f)) * (r.getHeight() * 0.5f - 6));
            g.setColour (db < -0.1f ? orange : db > 0.1f ? blue : lilac);
            g.fillRect (r.getRight() - 4 - (float) (i + 1) * w, mid - h, w + 0.4f, h * 2);
        }
        g.setColour (Colour (0xff8d8592));
        g.drawRoundedRectangle (r, 8, 4);
        if (n == 0)
        {
            g.setColour (Colours::white);
            g.setFont (FontOptions (12.0f));
            g.drawText ("PRESS PLAY IN YOUR DAW", r, Justification::centred);
        }
    }

    void paintTape (Graphics& g, Rectangle<float> r)
    {
        g.setColour (Colour (0xff2c1248));
        g.fillRoundedRectangle (r, 9);
        g.setColour (pink);
        g.drawRoundedRectangle (r, 9, 2.5f);
        for (float x : { r.getX() + 42, r.getRight() - 42 })
        {
            const Point<float> c (x, r.getY() + 36);
            g.setColour (Colour (0xff120820));
            g.fillEllipse (c.x - 17, c.y - 17, 34, 34);
            g.setColour (Colours::white);
            g.drawEllipse (c.x - 17, c.y - 17, 34, 34, 2.5f);
            g.setColour (Colour (0xff2ef2ff));
            for (int i = 0; i < 3; ++i)
                g.drawLine ({ c.getPointOnCircumference (5, spin + (float) i * 2.094f), c.getPointOnCircumference (14, spin + (float) i * 2.094f) }, 4);
        }
        g.setColour (Colour (0xffc98a7a));
        g.fillRect (r.getX() + 42, r.getBottom() - 14, r.getWidth() - 84, 4.0f);
    }

    void paintMeters (Graphics& g, Rectangle<float> r)
    {
        g.setColour (Colour (0xcc140a1c));
        g.fillRoundedRectangle (r, 6);
        g.setFont (FontOptions (12.0f));
        g.setColour (Colours::white);
        const float x = r.getX() + 14, w = r.getWidth() - 28;
        g.drawText ("Level", Rectangle<float> (x, r.getY() + 7, 100, 14), Justification::left);
        for (int i = 0; i < 50; ++i)
        {
            const float t = (float) i / 49.0f;
            g.setColour (pink.interpolatedWith (blue, t).withAlpha (t < level ? 1.0f : 0.25f));
            g.fillRect (x + (float) i * w / 50, r.getY() + 25, w / 50 - 3, 13.0f);
        }
        const float mid = x + w * 0.5f, end = mid + jlimit (-12.0f, 12.0f, shown) / 12.0f * w * 0.5f;
        g.setColour (ink);
        g.fillRect (x, r.getY() + 48, w, 13.0f);
        g.setColour (shown < 0 ? orange : blue);
        g.fillRect (jmin (mid, end), r.getY() + 48, std::abs (end - mid), 13.0f);
        g.setColour (Colours::white);
        g.fillRect (mid - 1, r.getY() + 45, 2.0f, 19.0f);
        const Rectangle<float> row (x, r.getY() + 65, w, 16);
        g.drawText ("Reduction", row, Justification::left);
        g.drawText (String (shown, 1) + " dB", row, Justification::centred);
        g.drawText ("Expansion", row, Justification::right);
    }

    LevelUp& proc;
    Knobs look;
    Slider knobs[9];
    Condom condom;
    TextButton zeroDelay;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> links[9];
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> condomLink, zeroLink;
    Image background, title, grain;
    int seen = 0;
    float level = 0, shown = 0, spin = 0;
};

AudioProcessorEditor* LevelUp::createEditor() { return new Editor (*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new LevelUp(); }
