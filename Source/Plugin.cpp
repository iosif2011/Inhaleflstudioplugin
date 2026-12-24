#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;

struct Preset { const char* name; float v[9]; };
static const char* presetIds[] = { "len", "trem", "size", "tone", "width", "depth", "lowcut", "curve", "drive" };
static const Preset presets[] = {
 {"Default",{2,0,.8f,.6f,1,.7f,.1f,.3f,0}},
 {"Vocal - Clean Lead",{2,0,.7f,.65f,.8f,.7f,.2f,.3f,0}}, {"Vocal - Airy Hook",{3,0,.85f,.95f,1,.7f,.45f,.3f,0}},
 {"Vocal - Warm Verse",{2,0,.65f,.35f,.7f,.7f,.15f,.25f,.1f}}, {"Vocal - Word Pickup",{1,0,.6f,.6f,.6f,.7f,.2f,.2f,0}},
 {"Vocal - Quick Suck",{0,0,.5f,.7f,.5f,.7f,.25f,.5f,0}}, {"Vocal - Big Chorus",{3,0,.95f,.7f,1,.7f,.2f,.35f,.1f}},
 {"Vocal - Whisper",{2,0,.8f,1,1,.7f,.6f,.45f,0}}, {"Vocal - Intimate",{1,0,.35f,.5f,.3f,.7f,.15f,.2f,0}},
 {"Trap - Trap Riser",{3,3,.85f,.7f,1,.6f,.3f,.5f,.25f}}, {"Trap - Drill Slide",{2,5,.75f,.55f,.9f,.8f,.2f,.4f,.3f}},
 {"Trap - Rage",{2,3,.8f,.8f,1,.5f,.25f,.3f,.8f}}, {"Trap - Plugg Cloud",{3,0,.95f,.85f,1,.7f,.35f,.2f,.05f}},
 {"Trap - Phone Call",{2,0,.6f,.3f,.2f,.7f,.85f,.3f,.4f}}, {"Trap - Dark Alley",{3,0,.9f,.15f,.8f,.7f,.1f,.4f,.35f}},
 {"Trap - Ad-lib Zap",{0,4,.55f,.85f,1,.9f,.4f,.3f,.2f}}, {"Trap - 808 Lead-in",{2,0,.7f,.2f,.4f,.7f,0,.6f,.5f}},
 {"Ambient - Cathedral",{4,0,1,.6f,1,.7f,.2f,.25f,0}}, {"Ambient - Dream Wash",{4,1,.98f,.75f,1,.35f,.3f,.2f,0}},
 {"Ambient - Deep Ocean",{4,0,1,.1f,1,.7f,.05f,.3f,.1f}}, {"Ambient - Halo",{3,0,1,1,1,.7f,.55f,.15f,0}},
 {"Ambient - Slow Bloom",{4,0,.9f,.5f,.9f,.7f,.15f,.8f,0}}, {"Ambient - Ghost",{3,0,.95f,.45f,1,.7f,.5f,.65f,0}},
 {"Ambient - Frozen",{4,0,1,.9f,.7f,.7f,.4f,0,0}}, {"Ambient - Soft Pad",{3,0,.85f,.3f,1,.7f,.25f,.1f,0}},
 {"Rhythm - Quarter Pulse",{4,1,.85f,.65f,1,.8f,.2f,.3f,0}}, {"Rhythm - Eighth Bounce",{3,2,.8f,.65f,.9f,.75f,.2f,.3f,0}},
 {"Rhythm - Sixteenth Chop",{2,3,.75f,.7f,.9f,1,.25f,.2f,.1f}}, {"Rhythm - Machine Gun",{2,4,.7f,.8f,.8f,1,.3f,.4f,.3f}},
 {"Rhythm - Triplet Flow",{3,5,.8f,.6f,1,.85f,.2f,.3f,0}}, {"Rhythm - Triplet Stutter",{2,6,.7f,.75f,1,1,.3f,.3f,.2f}},
 {"Rhythm - Helicopter",{4,3,.9f,.4f,1,1,.15f,.6f,.5f}}, {"Rhythm - Glitch Mono",{1,4,.45f,.9f,0,1,.5f,.1f,.7f}} };

struct Inhale : AudioProcessor
{
    enum State { idle, armed, recording, captured };
    std::atomic<int> state { idle }, recorded { 0 };
    std::atomic<bool> play { false };
    std::atomic<double> bpm { 120.0 };
    AudioBuffer<float> take, swell;
    std::atomic<double> onset { -1e9 };   // song position (quarter notes) where the vocal starts
    int program = 0;
    SpinLock lock;
    std::atomic<int> playPos { 0 };
    double rate = 44100.0;
    AudioProcessorValueTreeState params { *this, nullptr, "p", layout() };

    static AudioProcessorValueTreeState::ParameterLayout layout()
    {
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { "len", 1 }, "Length", StringArray { "1/8 bar", "1/4 bar", "1/2 bar", "1 bar", "2 bars" }, 2));
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { "trem", 1 }, "Tremolo", StringArray { "Off", "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T" }, 0));
        auto knob = [&l] (const char* id, const char* name, float lo, float hi, float def)
        { l.add (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, lo, hi, def)); };
        knob ("size", "Size", 0, 1, 0.8f);   knob ("tone", "Tone", 0, 1, 0.6f);
        knob ("width", "Width", 0, 1, 1);    knob ("depth", "Depth", 0, 1, 0.7f);
        knob ("out", "Output dB", -24, 12, 0);
        knob ("lowcut", "Low Cut", 0, 1, 0.1f); knob ("curve", "Curve", 0, 1, 0.3f); knob ("drive", "Drive", 0, 1, 0);
        l.add (std::make_unique<AudioParameterBool> (ParameterID { "vocal", 1 }, "Play with vocal", true));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { "place", 1 }, "Auto-place", false));
        return l;
    }
    float get (const char* id) const { return params.getRawParameterValue (id)->load(); }

    Inhale() : AudioProcessor (BusesProperties().withInput ("In", AudioChannelSet::stereo())
                                               .withOutput ("Out", AudioChannelSet::stereo())) {}

    bool isBusesLayoutSupported (const BusesLayout& b) const override
    { return b.getMainInputChannelSet() == AudioChannelSet::stereo() && b.getMainOutputChannelSet() == AudioChannelSet::stereo(); }

    void prepareToPlay (double sr, int) override
    {
        if (sr == rate && take.getNumSamples() > 0) return;
        {
            const SpinLock::ScopedLockType l (lock);
            AudioBuffer<float> next (2, (int) (sr * 10));
            next.clear();
            int n = 0;
            if (state == captured && recorded > 0)
            {
                n = jmin (next.getNumSamples(), (int) (recorded * sr / rate));
                for (int c = 0; c < 2; ++c)
                    LagrangeInterpolator().process (rate / sr, take.getReadPointer (c), next.getWritePointer (c), n, recorded, 0);
            }
            else state = idle;
            rate = sr; take = std::move (next); recorded = n; swell.setSize (2, 0); play = false;
        }
        render();
    }
    void releaseResources() override {}

    void processBlock (AudioBuffer<float>& buf, MidiBuffer&) override
    {
        double ppq = -1e9;
        bool playing = false;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
            {
                if (auto b = pos->getBpm()) bpm = *b;
                if (auto q = pos->getPpqPosition()) ppq = *q;
                playing = pos->getIsPlaying();
            }

        const int n = buf.getNumSamples();
        int start = 0;
        if (state == armed)   // wait for sound, so the take starts on the word
        {
            while (start < n && std::abs (buf.getSample (0, start)) < 0.01f
                             && std::abs (buf.getSample (1, start)) < 0.01f) ++start;
            if (start < n)
            {
                onset = playing && ppq > -1e8 ? ppq + start * bpm / (60.0 * rate) : -1e9;
                recorded = 0; state = recording;
            }
        }
        if (state == recording)
        {
            const int at = recorded, count = jmin (n - start, take.getNumSamples() - at);
            for (int c = 0; c < 2; ++c) take.copyFrom (c, at, buf, c, start, count);
            recorded = at + count;
            if (at + count >= take.getNumSamples()) state = captured;
        }
        const SpinLock::ScopedTryLockType l (lock);
        if (l.isLocked() && play)
        {
            buf.clear();
            const int pos = playPos, sl = swell.getNumSamples();
            const int total = sl + (get ("vocal") > 0.5f ? recorded.load() : 0);
            int done = 0;
            if (pos < sl)
            {
                done = jmin (n, sl - pos);
                for (int c = 0; c < 2; ++c) buf.copyFrom (c, 0, swell, c, pos, done);
            }
            const int rest = jmin (n - done, total - pos - done);
            if (rest > 0)   // the dry vocal follows straight after the swell
                for (int c = 0; c < 2; ++c) buf.copyFrom (c, done, take, c, pos + done - sl, rest);
            playPos = pos + n;
            if (pos + n >= total) play = false;
        }
        else if (l.isLocked() && playing && state == captured && get ("place") > 0.5f && onset > -1e8 && ppq > -1e8)
        {
            const int64 sl = swell.getNumSamples();
            const int64 off = sl - (int64) std::llround ((onset - ppq) * 60.0 / bpm * rate);
            const int64 from = jmax ((int64) 0, -off), to = jmin ((int64) n, sl - off);
            if (to > from)
                for (int c = 0; c < 2; ++c) buf.addFrom (c, (int) from, swell, c, (int) (off + from), (int) (to - from));
        }
    }

    // reverse the take, add reverb, keep the tail, reverse it again
    void render()
    {
        const int n = recorded;
        if (state != captured || n == 0) return;
        const double beat = 60.0 / bpm;
        const double beats[] = { 0.5, 1.0, 2.0, 4.0, 8.0 };   // assumes 4/4
        const int len = (int) (beats[(int) get ("len")] * beat * rate);

        AudioBuffer<float> work (2, n + len);
        work.clear();
        for (int c = 0; c < 2; ++c)
        {
            work.copyFrom (c, 0, take, c, 0, n);
            work.reverse (c, 0, n);
        }
        Reverb verb;
        verb.setSampleRate (rate);
        Reverb::Parameters p;
        p.roomSize = get ("size"); p.width = get ("width");
        p.damping = 1.0f - get ("tone"); p.wetLevel = 0.5f; p.dryLevel = 0.0f;
        verb.setParameters (p);
        verb.processStereo (work.getWritePointer (0), work.getWritePointer (1), n + len);

        AudioBuffer<float> result (2, len);
        for (int c = 0; c < 2; ++c)
        {
            result.copyFrom (c, 0, work, c, n, len);
            IIRFilter low;
            low.setCoefficients (IIRCoefficients::makeLowPass (rate, 800.0 * std::pow (20.0, (double) get ("tone"))));
            low.processSamples (result.getWritePointer (c), len);
            result.reverse (c, 0, len);
        }
        for (int c = 0; c < 2; ++c)
        {
            IIRFilter high;
            high.setCoefficients (IIRCoefficients::makeHighPass (rate, 20.0 * std::pow (50.0, (double) get ("lowcut"))));
            high.processSamples (result.getWritePointer (c), len);
        }
        const float peak = result.getMagnitude (0, len);
        if (peak > 0) result.applyGain (0.7f / peak);

        const float drive = 1.0f + 8.0f * get ("drive"), curve = 3.0f * get ("curve");
        for (int c = 0; c < 2; ++c)
        {
            auto* d = result.getWritePointer (c);
            for (int i = 0; i < len; ++i)
            {
                if (drive > 1.0f) d[i] = 0.7f * std::tanh (drive * d[i] / 0.7f) / std::tanh (drive);
                d[i] *= std::pow ((float) i / (float) len, curve);
            }
        }
        const int trem = (int) get ("trem");
        if (trem > 0)
        {
            const double steps[] = { 0, 1.0, 0.5, 0.25, 0.125, 1.0 / 3, 1.0 / 6 };
            const double period = beat * rate * steps[trem];
            for (int i = 0; i < len; ++i)   // phase counted back from the end, so it lands on beat
            {
                const float g = 1.0f - get ("depth") * (float) (0.5 + 0.5 * std::cos (MathConstants<double>::twoPi * (len - i) / period));
                for (int c = 0; c < 2; ++c) result.getWritePointer (c)[i] *= g;
            }
        }
        result.applyGain (Decibels::decibelsToGain (get ("out")));
        result.applyGainRamp (0, len / 4, 0.0f, 1.0f);
        const int fade = jmin (len, (int) (rate * 0.005));
        result.applyGainRamp (len - fade, fade, 1.0f, 0.0f);

        const SpinLock::ScopedLockType l (lock);
        play = false;
        swell = std::move (result);
    }

    File exportWav()
    {
        if (swell.getNumSamples() == 0) return {};
        auto dir = File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Inhale");
        dir.createDirectory();
        auto file = dir.getNonexistentChildFile ("swell", ".wav");
        std::unique_ptr<FileOutputStream> stream (file.createOutputStream());
        if (stream == nullptr) return {};
        std::unique_ptr<AudioFormatWriter> w (WavAudioFormat().createWriterFor (stream.get(), rate, 2, 24, {}, 0));
        if (w == nullptr) return {};
        stream.release();
        w->writeFromAudioSampleBuffer (swell, 0, swell.getNumSamples());
        return file;
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "Inhale"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return numElementsInArray (presets); }
    int getCurrentProgram() override { return program; }
    const String getProgramName (int i) override
    { return isPositiveAndBelow (i, getNumPrograms()) ? String (presets[i].name) : String(); }
    void changeProgramName (int, const String&) override {}
    void setCurrentProgram (int i) override
    {
        if (i == program || ! isPositiveAndBelow (i, getNumPrograms())) return;
        program = i;
        for (int k = 0; k < 9; ++k)
        {
            auto* param = params.getParameter (presetIds[k]);
            param->setValueNotifyingHost (param->convertTo0to1 (presets[i].v[k]));
        }
    }

    // the captured vocal is saved in the FL project, so auto-place still works after reopening
    void getStateInformation (MemoryBlock& d) override
    {
        auto xml = params.copyState().createXml();
        if (xml == nullptr) return;
        xml->setAttribute ("program", program);
        if (state == captured)
        {
            MemoryBlock mb;
            for (int c = 0; c < 2; ++c) mb.append (take.getReadPointer (c), sizeof (float) * (size_t) recorded.load());
            xml->setAttribute ("bpm", bpm.load());
            xml->setAttribute ("onset", onset.load());
            xml->setAttribute ("rate", rate);
            xml->setAttribute ("take", mb.toBase64Encoding());
        }
        copyXmlToBinary (*xml, d);
    }
    void setStateInformation (const void* d, int size) override
    {
        auto xml = getXmlFromBinary (d, size);
        if (xml == nullptr) return;
        program = xml->getIntAttribute ("program");
        const double sr = xml->getDoubleAttribute ("rate"), savedBpm = xml->getDoubleAttribute ("bpm", 120.0);
        const double savedOnset = xml->getDoubleAttribute ("onset", -1e9);
        const String data = xml->getStringAttribute ("take");
        for (auto* name : { "program", "bpm", "onset", "rate", "take" }) xml->removeAttribute (name);
        params.replaceState (ValueTree::fromXml (*xml));
        MemoryBlock mb;
        if (sr <= 0 || ! mb.fromBase64Encoding (data) || mb.getSize() == 0) return;
        {
            const SpinLock::ScopedLockType l (lock);
            const int n = (int) (mb.getSize() / (2 * sizeof (float)));
            rate = sr; bpm = savedBpm; onset = savedOnset;
            take.setSize (2, jmax (n, (int) (sr * 10)));
            take.clear();
            for (int c = 0; c < 2; ++c) take.copyFrom (c, 0, static_cast<const float*> (mb.getData()) + c * n, n);
            recorded = n; state = captured;
        }
        if (getSampleRate() > 0) prepareToPlay (getSampleRate(), 0);
        render();
    }
};

struct Look : LookAndFeel_V4
{
    Look()
    {
        setColour (ComboBox::backgroundColourId, Colour (0xff140a0c));
        setColour (ComboBox::outlineColourId, Colour (0xff4a151b));
        setColour (TextButton::buttonColourId, Colour (0xff2a0d11));
        setColour (PopupMenu::backgroundColourId, Colour (0xff140a0c));
        setColour (ToggleButton::tickColourId, Colour (0xffff2d3f));
        setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    }
    void drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider&) override
    {
        const float r = jmin (w, h) * 0.5f - 5.0f, cx = x + w * 0.5f, cy = y + h * 0.5f, a = a0 + pos * (a1 - a0);
        g.setColour (Colour (0xff1c0b0e));
        g.fillEllipse (cx - r + 5, cy - r + 5, 2 * r - 10, 2 * r - 10);
        Path back, value;
        back.addCentredArc (cx, cy, r, r, 0, a0, a1, true);
        value.addCentredArc (cx, cy, r, r, 0, a0, a, true);
        g.setColour (Colour (0xff4a151b)); g.strokePath (back, PathStrokeType (4.0f));
        g.setColour (Colour (0xffff2d3f)); g.strokePath (value, PathStrokeType (4.0f));
        g.drawLine (cx, cy, cx + std::sin (a) * (r - 7), cy - std::cos (a) * (r - 7), 2.5f);
    }
};

struct DragPad : Label
{
    std::function<File()> make;
    bool dragging = false;
    void mouseDrag (const MouseEvent&) override
    {
        if (dragging) return;
        auto f = make();
        if (f == File()) return;
        dragging = true;
        DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
    }
    void mouseUp (const MouseEvent&) override { dragging = false; }
};

struct Editor : AudioProcessorEditor, Timer
{
    Inhale& p;
    Look look;
    TextButton capture { "Capture" }, preview { "Preview" };
    ToggleButton vocal { "Play with vocal" };
    DragPad drag;
    ComboBox len, trem;
    TextButton place;
    Slider knobs[8];
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> vocalA, placeA;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> lenA, tremA;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> knobA[8];
    String last;

    Editor (Inhale& owner) : AudioProcessorEditor (owner), p (owner)
    {
        setLookAndFeel (&look);
        const char* ids[] = { "size", "tone", "width", "lowcut", "curve", "drive", "depth", "out" };
        for (int i = 0; i < 8; ++i)
        {
            knobs[i].setSliderStyle (Slider::RotaryVerticalDrag);
            knobs[i].setTextBoxStyle (Slider::TextBoxBelow, false, 60, 16);
            addAndMakeVisible (knobs[i]);
            knobA[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (p.params, ids[i], knobs[i]);
            knobs[i].textFromValueFunction = [i] (double v)
            { return i == 7 ? String (v, 1) + " dB" : String (roundToInt (v * 100)) + "%"; };
            knobs[i].updateText();
        }
        len.addItemList (p.params.getParameter ("len")->getAllValueStrings(), 1);
        trem.addItemList (p.params.getParameter ("trem")->getAllValueStrings(), 1);
        lenA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (p.params, "len", len);
        tremA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (p.params, "trem", trem);
        vocalA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (p.params, "vocal", vocal);
        for (auto* c : std::initializer_list<Component*> { &len, &trem, &capture, &preview, &vocal, &drag, &place })
            addAndMakeVisible (c);

        place.setClickingTogglesState (true);
        place.setColour (TextButton::buttonOnColourId, Colour (0xffb0101f));
        placeA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (p.params, "place", place);
        capture.onClick = [this]
        {
            if (p.state == Inhale::recording) p.state = Inhale::captured;
            else if (p.state == Inhale::armed) p.state = Inhale::idle;
            else { p.play = false; p.state = Inhale::armed; }
            last.clear();
        };
        preview.onClick = [this]
        {
            if (p.play) { p.play = false; return; }
            p.playPos = 0;
            p.play = p.state == Inhale::captured && p.swell.getNumSamples() > 0;
        };
        drag.setText ("DRAG SWELL TO PLAYLIST", dontSendNotification);
        drag.setJustificationType (Justification::centred);
        drag.setColour (Label::backgroundColourId, Colour (0xffff2d3f));
        drag.setColour (Label::textColourId, Colours::black);
        drag.make = [this] { return p.exportWav(); };
        setSize (680, 480);
        startTimerHz (30);
    }
    ~Editor() override { setLookAndFeel (nullptr); }

    void timerCallback() override
    {
        const int s = p.state;
        capture.setButtonText (s == Inhale::armed ? "Waiting for sound..." : s == Inhale::recording ? "Stop recording" : "Capture");
        preview.setButtonText (p.play ? "Stop" : "Preview");
        place.setButtonText (s == Inhale::captured && p.onset < -1e8 ? "TO AUTO-PLACE, CAPTURE WHILE THE SONG PLAYS"
                             : place.getToggleState() ? "AUTO-PLACE: ON" : "AUTO-PLACE IN SONG: OFF");
        if (s == Inhale::captured)
        {
            String now (p.bpm.load());
            for (auto* id : { "len", "trem", "size", "tone", "width", "depth", "out", "lowcut", "curve", "drive" })
                now << "," << p.get (id);
            if (now != last) { last = now; p.render(); }
        }
        repaint();
    }

    void paint (Graphics& g) override
    {
        g.setGradientFill (ColourGradient::vertical (Colour (0xff1f0508), 0.0f, Colour (0xff000000), (float) getHeight()));
        g.fillAll();
        g.setColour (Colour (0xffff2d3f)); g.setFont (28.0f);
        g.drawText ("INHALE", 20, 12, 200, 30, Justification::centredLeft);
        g.setColour (Colour (0xff000000));
        g.fillRoundedRectangle (20.0f, 54.0f, 640.0f, 90.0f, 8.0f);
        g.setColour (Colour (0xff4a151b));
        g.drawRoundedRectangle (20.0f, 54.0f, 640.0f, 90.0f, 8.0f, 1.5f);

        const int sl = p.swell.getNumSamples();
        const int dry = p.state == Inhale::captured && vocal.getToggleState() ? p.recorded.load() : 0;
        if (p.state == Inhale::captured && sl > 0)
        {
            const int total = sl + dry;
            for (int x = 0; x < 632; ++x)
            {
                const int a = (int) ((int64) x * total / 632), b = (int) ((int64) (x + 1) * total / 632);
                const bool isSwell = a < sl;
                const auto& src = isSwell ? p.swell : p.take;
                const int from = isSwell ? a : a - sl;
                const int count = jmin (jmax (1, b - a), src.getNumSamples() - from);
                const float h = jmin (1.0f, src.getMagnitude (0, from, count)) * 42.0f;
                g.setColour (isSwell ? Colour (0xffff2d3f) : Colour (0xff8c222c));
                g.fillRect (24.0f + x, 99.0f - h, 1.0f, 2 * h + 1);
            }
            if (p.play)
            {
                g.setColour (Colours::white);
                g.fillRect (24.0f + 632.0f * jmin (1.0f, (float) p.playPos / total), 56.0f, 2.0f, 86.0f);
            }
        }
        else
        {
            g.setColour (Colours::grey); g.setFont (15.0f);
            g.drawText ("Press Capture, then play your vocal", 20, 54, 640, 90, Justification::centred);
        }

        g.setColour (Colours::white.withAlpha (0.7f)); g.setFont (13.0f);
        const char* names[] = { "SIZE", "TONE", "WIDTH", "LOW CUT", "CURVE", "DRIVE", "DEPTH", "OUTPUT" };
        for (int i = 0; i < 8; ++i) g.drawText (names[i], 20 + i * 80, 238, 80, 16, Justification::centred);
        g.drawText ("LENGTH", 20, 198, 60, 28, Justification::centredLeft);
        g.drawText ("TREMOLO", 350, 198, 70, 28, Justification::centredLeft);
    }

    void resized() override
    {
        capture.setBounds (20, 154, 250, 34);
        preview.setBounds (280, 154, 220, 34);
        vocal.setBounds (515, 154, 145, 34);
        len.setBounds (85, 198, 245, 28);
        trem.setBounds (425, 198, 235, 28);
        for (int i = 0; i < 8; ++i) knobs[i].setBounds (20 + i * 80, 256, 80, 96);
        drag.setBounds (20, 366, 640, 44);
        place.setBounds (20, 420, 640, 44);
    }
};

AudioProcessorEditor* Inhale::createEditor() { return new Editor (*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Inhale(); }
