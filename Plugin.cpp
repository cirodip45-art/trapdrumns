#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <vector>

struct Hit { double beat; int note; float vel; int semis; };
struct Pattern { double beats; std::vector<Hit> hits; };
constexpr int ROOT = 60, KICK = 36, SNARE = 38, CLAP = 39, HAT = 42, OPEN = 46;

static void roll(std::vector<Hit>& h, double start, double end, double step, int note = HAT,
                 float v0 = .75f, float v1 = .75f, int p1 = 0) {
    int n = (int) std::lround((end - start) / step);
    for (int i = 0; i < n; ++i) {
        float t = (float) i / (float) juce::jmax(n - 1, 1);
        h.push_back({ start + i * step, note, v0 + (v1 - v0) * t, (int) std::lround(p1 * t) });
    }
}

static std::vector<Pattern> makePatterns() {
    std::vector<Pattern> p(13, { 1.0, {} });
    roll(p[0].hits, 0, 1, 1. / 2);
    roll(p[1].hits, 0, 1, 1. / 4);
    roll(p[2].hits, 0, 1, 1. / 6);
    roll(p[3].hits, 0, 1, 1. / 8, HAT, .6f, .8f);
    roll(p[4].hits, 0, 1, 1. / 12, HAT, .55f, .8f);
    p[5].beats = 4;
    roll(p[5].hits, 0, 1.5, .5);
    roll(p[5].hits, 1.5, 2, 1. / 6);
    roll(p[5].hits, 2, 3, .5);
    roll(p[5].hits, 3, 3.5, .25);
    roll(p[5].hits, 3.5, 4, .125, HAT, .5f, .9f);
    roll(p[6].hits, 0, 1, .125, HAT, .4f, .9f, 7);
    roll(p[7].hits, 0, 1, .125, HAT, .9f, .4f, -7);
    p[8] = { 2, { { .5, OPEN, .75f, 0 } } };
    p[9].beats = 4;
    roll(p[9].hits, 0, 2, .5, SNARE, .4f, .55f);
    roll(p[9].hits, 2, 3, .25, SNARE, .55f, .7f);
    roll(p[9].hits, 3, 4, .125, SNARE, .7f, 1.f);
    p[10] = { 4, { { 2, SNARE, .9f, 0 }, { 2, CLAP, .8f, 0 } } };
    p[11] = { 4, { { 2, SNARE, .9f, 0 } } };
    roll(p[11].hits, 3.5, 4, 1. / 6, SNARE, .45f, .8f);
    p[12].beats = 8;
    for (double b : { 0., .75, 2.5, 4., 5.5, 6.25 }) p[12].hits.push_back({ b, KICK, .9f, 0 });
    return p;
}

struct Sample { juce::AudioBuffer<float> data; double rate = 44100; };
constexpr int SLOTS = 5;
constexpr int slotNote[SLOTS] = { KICK, SNARE, CLAP, HAT, OPEN };
const char* const slotName[SLOTS] = { "KICK", "SNARE", "CLAP", "HI-HAT", "OPEN HAT" };

static int slotOf(int note) {
    for (int i = 0; i < SLOTS; ++i) if (slotNote[i] == note) return i;
    return 3;
}

class TrapDrums : public juce::AudioProcessor {
public:
    TrapDrums() : AudioProcessor(BusesProperties().withOutput("Out", juce::AudioChannelSet::stereo())) {
        addParameter(pitch = new juce::AudioParameterBool({ "pitch", 1 }, "Hat con pitch", false));
        addParameter(human = new juce::AudioParameterFloat({ "human", 1 }, "Humanizar", 0.f, .5f, .1f));
    }
    void prepareToPlay(double sr, int) override { rate = sr; reset(); }
    void reset() override { for (auto& k : keys) k = {}; offs.clear(); }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override {
        audio.clear();
        const int n = audio.getNumSamples();
        juce::MidiBuffer out;
        // Los cambios de tecla se aplican al inicio del bloque
        for (const auto meta : midi) {
            auto m = meta.getMessage();
            int k = m.getNoteNumber() - ROOT;
            if (m.isNoteOnOrOff() && k >= 0 && k < 13) {
                keys[k] = { m.isNoteOn(), 0.0, m.getFloatVelocity() };
                if (! m.isNoteOn()) continue;
                const juce::SpinLock::ScopedLockType pl(patLock);
                bool fired[SLOTS] = {};
                for (const auto& h : patterns[(size_t) k].hits) {
                    const int sl = slotOf(h.note);
                    if (synced[sl] || fired[sl]) continue;
                    fired[sl] = true;
                    out.addEvent(juce::MidiMessage::noteOn(1, h.note, m.getFloatVelocity()), meta.samplePosition);
                    offs.push_back({ h.note, meta.samplePosition + (int) (.03 * rate) });
                }
            }
            else out.addEvent(m, meta.samplePosition);
        }
        double bpm = 140.0, ppq = 0.0;
        bool playing = false;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition()) {
                bpm = pos->getBpm().orFallback(bpm);
                ppq = pos->getPpqPosition().orFallback(0.0);
                playing = pos->getIsPlaying();
            }
        const double perSample = bpm / (60.0 * rate), len = n * perSample;

        for (auto it = offs.begin(); it != offs.end();) {
            if (it->left < n) { out.addEvent(juce::MidiMessage::noteOff(1, it->note), it->left); it = offs.erase(it); }
            else { it->left -= n; ++it; }
        }
        const juce::SpinLock::ScopedLockType pl(patLock);
        for (int k = 0; k < 13; ++k) {
            if (! keys[k].on) continue;
            const auto& p = patterns[(size_t) k];
            const double start = playing ? ppq : keys[k].age;
            for (const auto& h : p.hits)
                if (synced[slotOf(h.note)])
                for (double t = h.beat + std::ceil((start - h.beat) / p.beats) * p.beats; t < start + len; t += p.beats) {
                    const int at = juce::jlimit(0, n - 1, (int) ((t - start) / perSample));
                    const int note = (pitch->get() && h.note == HAT) ? ROOT + h.semis : h.note;
                    float vel = h.vel * keys[k].vel / .8f * (1.f - random.nextFloat() * human->get());
                    out.addEvent(juce::MidiMessage::noteOn(1, note, juce::jlimit(.05f, 1.f, vel)), at);
                    offs.push_back({ note, juce::jmax(0, at + (int) (.03 * rate) - n) });
                }
            keys[k].age += len;
        }
        midi.swapWith(out);
        render(audio, midi);
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Trap Drums"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool load(int slot, const juce::File& file) {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(file));
        if (r == nullptr || r->lengthInSamples <= 0) return false;
        auto sample = std::make_shared<Sample>();
        const int len = (int) juce::jmin(r->lengthInSamples, (juce::int64) (r->sampleRate * 20));
        sample->data.setSize((int) juce::jmin(2u, r->numChannels), len);
        r->read(&sample->data, 0, len, 0, true, true);
        sample->rate = r->sampleRate;
        const juce::SpinLock::ScopedLockType l(lock);
        samples[slot] = sample;
        files[slot] = file;
        return true;
    }
    void getStateInformation(juce::MemoryBlock& d) override {
        juce::XmlElement x("TrapDrums");
        x.setAttribute("pitch", pitch->get());
        x.setAttribute("human", (double) human->get());
        for (int i = 0; i < SLOTS; ++i) {
            const juce::String n(i);
            x.setAttribute("file" + n, files[i].getFullPathName());
            x.setAttribute("gain" + n, (double) gain[i].load());
            x.setAttribute("sync" + n, synced[i].load());
        }
        for (int k = 0; k < 13; ++k) {
            juce::String t(patterns[(size_t) k].beats);
            for (const auto& h : patterns[(size_t) k].hits)
                t << ";" << h.beat << "," << h.note << "," << h.vel << "," << h.semis;
            x.setAttribute("pat" + juce::String(k), t);
        }
        copyXmlToBinary(x, d);
    }
    void setStateInformation(const void* data, int size) override {
        auto x = getXmlFromBinary(data, size);
        if (x == nullptr) return;
        *pitch = x->getBoolAttribute("pitch");
        *human = (float) x->getDoubleAttribute("human", 0.1);
        for (int i = 0; i < SLOTS; ++i) {
            const juce::String n(i);
            gain[i] = (float) x->getDoubleAttribute("gain" + n, 1.0);
            synced[i] = x->getBoolAttribute("sync" + n, true);
            auto path = x->getStringAttribute("file" + n);
            if (path.isNotEmpty()) load(i, juce::File(path));
        }
        for (int k = 0; k < 13; ++k) {
            auto parts = juce::StringArray::fromTokens(x->getStringAttribute("pat" + juce::String(k)), ";", "");
            if (parts.isEmpty()) continue;
            Pattern p { parts[0].getDoubleValue(), {} };
            for (int i = 1; i < parts.size(); ++i) {
                auto v = juce::StringArray::fromTokens(parts[i], ",", "");
                p.hits.push_back({ v[0].getDoubleValue(), v[1].getIntValue(), v[2].getFloatValue(), v[3].getIntValue() });
            }
            if (p.beats > 0) setPattern(k, p);
        }
    }
    Pattern getPattern(int k) {
        const juce::SpinLock::ScopedLockType l(patLock);
        return patterns[(size_t) k];
    }
    void setPattern(int k, const Pattern& p) {
        const juce::SpinLock::ScopedLockType l(patLock);
        patterns[(size_t) k] = p;
    }
    std::atomic<float> gain[SLOTS] { 1.f, 1.f, 1.f, 1.f, 1.f };
    std::atomic<bool> synced[SLOTS] { true, true, true, true, true };
    juce::File files[SLOTS];
    std::atomic<int> preview { 0 };
    juce::AudioParameterBool* pitch;
    juce::AudioParameterFloat* human;
private:
    struct Key { bool on = false; double age = 0; float vel = .8f; };
    struct Off { int note; int left; };
    Key keys[13];
    std::vector<Off> offs;
    std::vector<Pattern> patterns = makePatterns();
    juce::SpinLock patLock;
    juce::Random random;
    double rate = 44100;
    struct Voice { std::shared_ptr<Sample> sample; double pos = 0, step = 1; float gain = 0; int slot = 0; };
    Voice voices[32];
    std::shared_ptr<Sample> samples[SLOTS];
    juce::SpinLock lock;
    int next = 0;

    void start(int slot, float vel, int semis) {
        if (slot == 3) for (auto& v : voices) if (v.slot == 4) v.sample.reset();
        if (samples[slot] == nullptr) return;
        voices[next] = { samples[slot], 0.0, samples[slot]->rate / rate * std::pow(2.0, semis / 12.0), vel * gain[slot].load(), slot };
        next = (next + 1) % 32;
    }
    void mix(juce::AudioBuffer<float>& out, int from, int to) {
        for (auto& v : voices) {
            for (int i = from; i < to && v.sample != nullptr; ++i) {
                const auto& d = v.sample->data;
                const int p = (int) v.pos;
                if (p + 1 >= d.getNumSamples()) { v.sample.reset(); break; }
                const float f = (float) (v.pos - p);
                for (int c = 0; c < out.getNumChannels(); ++c) {
                    const int src = juce::jmin(c, d.getNumChannels() - 1);
                    out.addSample(c, i, v.gain * (d.getSample(src, p) * (1 - f) + d.getSample(src, p + 1) * f));
                }
                v.pos += v.step;
            }
        }
    }
    void render(juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi) {
        const juce::SpinLock::ScopedTryLockType l(lock);
        if (! l.isLocked()) return;
        const int mask = preview.exchange(0);
        for (int i = 0; i < SLOTS; ++i) if (mask & (1 << i)) start(i, .8f, 0);
        int done = 0;
        for (const auto meta : midi) {
            const auto m = meta.getMessage();
            if (! m.isNoteOn()) continue;
            mix(audio, done, meta.samplePosition);
            done = meta.samplePosition;
            const int note = m.getNoteNumber();
            for (int i = 0; i < SLOTS; ++i) if (note == slotNote[i]) start(i, m.getFloatVelocity(), 0);
            if (pitch->get() && std::abs(note - ROOT) <= 7) start(3, m.getFloatVelocity(), note - ROOT);
        }
        mix(audio, done, audio.getNumSamples());
    }
};

const char* const keyNames[13] = { "C5   Hi-hat 1/8", "C#5  Hi-hat 1/16", "D5   Tresillo 1/16", "D#5  Hi-hat 1/32",
    "E5   Tresillo 1/32", "F5   Groove hi-hat", "F#5  Roll que sube", "G5   Roll que baja", "G#5  Open hat contratiempo",
    "A5   Build de snare", "A#5  Snare + clap", "B5   Snare + fill", "C6   Patron de kick" };

class Editor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget {
public:
    explicit Editor(TrapDrums& p) : AudioProcessorEditor(p), proc(p) {
        look.setColourScheme(juce::LookAndFeel_V4::getGreyColourScheme());
        setLookAndFeel(&look);
        for (auto* c : std::initializer_list<juce::Component*> { &mainB, &advB, &pitchB, &human, &keyBox, &resBox, &lenBox, &resetB })
            addAndMakeVisible(c);
        for (int i = 0; i < SLOTS; ++i) {
            auto& k = knob[i];
            k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            k.setRange(0.0, 2.0, 0.01);
            k.setValue(p.gain[i].load(), juce::dontSendNotification);
            k.setDoubleClickReturnValue(true, 1.0);
            k.setPopupDisplayEnabled(true, false, this);
            k.onValueChange = [this, i] { proc.gain[i] = (float) knob[i].getValue(); };
            sy[i].setButtonText("SYNC");
            sy[i].setToggleState(p.synced[i].load(), juce::dontSendNotification);
            sy[i].onClick = [this, i] { proc.synced[i] = sy[i].getToggleState(); };
            addAndMakeVisible(k);
            addAndMakeVisible(sy[i]);
        }
        mainB.onClick = [this] { show(false); };
        advB.onClick = [this] { show(true); };
        pitchB.setToggleState(p.pitch->get(), juce::dontSendNotification);
        pitchB.onClick = [this] { *proc.pitch = pitchB.getToggleState(); };
        human.setRange(0.0, 0.5, 0.01);
        human.setValue(p.human->get(), juce::dontSendNotification);
        human.onValueChange = [this] { *proc.human = (float) human.getValue(); };
        for (int i = 0; i < 13; ++i) keyBox.addItem(keyNames[i], i + 1);
        resBox.addItemList({ "1/8", "1/16", "1/16 T", "1/32", "1/32 T" }, 1);
        lenBox.addItemList({ "1 tiempo", "2 tiempos", "4 tiempos", "8 tiempos" }, 1);
        keyBox.setSelectedId(1, juce::dontSendNotification);
        resBox.setSelectedId(2, juce::dontSendNotification);
        keyBox.onChange = [this] { syncLength(); repaint(); };
        resBox.onChange = [this] { repaint(); };
        lenBox.onChange = [this] {
            auto pat = proc.getPattern(key());
            pat.beats = 1 << (lenBox.getSelectedId() - 1);
            proc.setPattern(key(), pat);
            repaint();
        };
        resetB.onClick = [this] { proc.setPattern(key(), makePatterns()[(size_t) key()]); syncLength(); repaint(); };
        setSize(600, 600);
        syncLength();
        show(false);
    }
    ~Editor() override { setLookAndFeel(nullptr); }
    static juce::Rectangle<int> pad(int i) { return { 12 + i * 116, 56, 112, 180 }; }
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff1b1b1d));
        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(22.0f, juce::Font::bold));
        g.drawText("TRAP DRUMS", 12, 12, 250, 30, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(13.0f));
        if (advanced) { paintGrid(g); return; }
        for (int i = 0; i < SLOTS; ++i) {
            auto r = pad(i);
            g.setColour(juce::Colour(0xff262629));
            g.fillRect(r);
            g.setColour(juce::Colour(0xff55555a));
            g.drawRect(r);
            g.setColour(juce::Colours::white);
            g.drawText(slotName[i], r.withHeight(30), juce::Justification::centred);
            if (auto s = proc.getSample(i)) {
                const int len = s->data.getNumSamples();
                g.setColour(juce::Colour(0xffb8b8bd));
                for (int x = 0; x < 96; ++x) {
                    const int from = (int) ((juce::int64) len * x / 96);
                    const int count = juce::jmax(1, len / 96);
                    const auto range = s->data.findMinMax(0, from, juce::jmin(count, len - from));
                    g.drawVerticalLine(r.getX() + 8 + x, 118.0f - juce::jlimit(-1.0f, 1.0f, range.getEnd()) * 30.0f,
                                       119.0f - juce::jlimit(-1.0f, 1.0f, range.getStart()) * 30.0f);
                }
            }
            auto name = proc.files[i] == juce::File() ? juce::String("Arrastra un audio") : proc.files[i].getFileName();
            g.setColour(juce::Colours::lightgrey);
            g.drawFittedText(name, r.getX() + 4, 154, r.getWidth() - 8, 40, juce::Justification::centred, 2);
            g.drawText("CARGAR", r.withTop(r.getBottom() - 34), juce::Justification::centred);
            g.drawText("VOL", r.getX(), 298, r.getWidth(), 14, juce::Justification::centred);
        }
        g.setColour(juce::Colours::grey);
        g.drawText("SYNC apagado = one shot", 12, 342, 576, 18, juce::Justification::centred);
        g.drawText("Humanizar", 200, 372, 80, 24, juce::Justification::centredRight);
        g.setColour(juce::Colours::lightgrey);
        for (int i = 0; i < 13; ++i)
            g.drawText(keyNames[i], 40 + (i / 7) * 290, 415 + (i % 7) * 24, 250, 22, juce::Justification::centredLeft);
    }
    void resized() override {
        mainB.setBounds(388, 14, 90, 26);
        advB.setBounds(488, 14, 100, 26);
        for (int i = 0; i < SLOTS; ++i) {
            knob[i].setBounds(pad(i).getX() + 29, 244, 54, 54);
            sy[i].setBounds(pad(i).getX() + 22, 316, 80, 22);
        }
        pitchB.setBounds(12, 372, 140, 24);
        human.setBounds(285, 372, 300, 24);
        keyBox.setBounds(12, 56, 240, 26);
        resBox.setBounds(262, 56, 90, 26);
        lenBox.setBounds(362, 56, 110, 26);
        resetB.setBounds(482, 56, 106, 26);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (advanced) { toggleCell(e.getPosition()); return; }
        for (int i = 0; i < SLOTS; ++i) {
            if (! pad(i).contains(e.getPosition())) continue;
            if (e.y < pad(i).getBottom() - 34 && proc.files[i] != juce::File()) { proc.preview |= 1 << i; return; }
            chooser = std::make_unique<juce::FileChooser>("Elegir audio", juce::File(), "*.wav;*.mp3;*.aif;*.aiff;*.flac;*.ogg");
            chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this, i](const juce::FileChooser& fc) { if (fc.getResult().existsAsFile()) proc.load(i, fc.getResult()); repaint(); });
        }
    }
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray& f, int x, int y) override {
        for (int i = 0; i < SLOTS; ++i) if (! advanced && pad(i).contains(x, y)) proc.load(i, juce::File(f[0]));
        repaint();
    }
private:
    const juce::Rectangle<int> grid { 90, 100, 498, 300 };
    int key() const { return keyBox.getSelectedId() - 1; }
    double step() const {
        const double d[] = { 2, 4, 6, 8, 12 };
        return 1.0 / d[resBox.getSelectedId() - 1];
    }
    void syncLength() {
        const double b = proc.getPattern(key()).beats;
        lenBox.setSelectedId(b >= 8 ? 4 : b >= 4 ? 3 : b >= 2 ? 2 : 1, juce::dontSendNotification);
    }
    void show(bool adv) {
        advanced = adv;
        for (auto* c : std::initializer_list<juce::Component*> { &keyBox, &resBox, &lenBox, &resetB }) c->setVisible(adv);
        pitchB.setVisible(! adv);
        human.setVisible(! adv);
        for (int i = 0; i < SLOTS; ++i) { knob[i].setVisible(! adv); sy[i].setVisible(! adv); }
        repaint();
    }
    void paintGrid(juce::Graphics& g) {
        const auto pat = proc.getPattern(key());
        const float cell = (float) (grid.getWidth() * step() / pat.beats);
        const int rowH = grid.getHeight() / SLOTS;
        for (int i = 0; i < SLOTS; ++i)
            g.drawText(slotName[i], 12, grid.getY() + i * rowH, 74, rowH, juce::Justification::centredLeft);
        g.setColour(juce::Colour(0xff3a3a3e));
        for (int c = 0; c * cell <= grid.getWidth() + 0.5f; ++c)
            g.drawVerticalLine(grid.getX() + (int) (c * cell), (float) grid.getY(), (float) grid.getBottom());
        for (int i = 0; i <= SLOTS; ++i)
            g.drawHorizontalLine(grid.getY() + i * rowH, (float) grid.getX(), (float) grid.getRight());
        g.setColour(juce::Colour(0xffd0d0d4));
        for (const auto& h : pat.hits) {
            if (h.beat >= pat.beats) continue;
            const float x = grid.getX() + (float) (h.beat / pat.beats) * grid.getWidth();
            const float height = (rowH - 8) * juce::jlimit(0.2f, 1.0f, h.vel);
            g.fillRect(x + 1.0f, grid.getY() + (slotOf(h.note) + 1) * rowH - 4 - height, juce::jmax(2.0f, cell - 2.0f), height);
        }
        g.drawText("Clic en una casilla para poner o quitar un golpe", 12, 415, 576, 20, juce::Justification::centred);
    }
    void toggleCell(juce::Point<int> p) {
        if (! grid.contains(p)) return;
        auto pat = proc.getPattern(key());
        const int row = juce::jmin(SLOTS - 1, (p.y - grid.getY()) / (grid.getHeight() / SLOTS));
        const double t = std::floor((p.x - grid.getX()) * pat.beats / grid.getWidth() / step()) * step();
        const auto before = pat.hits.size();
        for (auto it = pat.hits.begin(); it != pat.hits.end();)
            if (slotOf(it->note) == row && it->beat > t - 0.001 && it->beat < t + step() - 0.001) it = pat.hits.erase(it);
            else ++it;
        if (pat.hits.size() == before) pat.hits.push_back({ t, slotNote[row], 0.75f, 0 });
        proc.setPattern(key(), pat);
        repaint();
    }
    TrapDrums& proc;
    juce::LookAndFeel_V4 look;
    juce::TextButton mainB { "MAIN" }, advB { "ADVANCED" }, resetB { "Restaurar" };
    juce::ToggleButton pitchB { "Hat con pitch" }, sy[SLOTS];
    juce::Slider knob[SLOTS], human { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::ComboBox keyBox, resBox, lenBox;
    bool advanced = false;
    std::unique_ptr<juce::FileChooser> chooser;
};

juce::AudioProcessorEditor* TrapDrums::createEditor() { return new Editor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TrapDrums(); }
