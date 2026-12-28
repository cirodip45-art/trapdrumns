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

class TrapDrums : public juce::AudioProcessor {
public:
    TrapDrums() : AudioProcessor(BusesProperties().withOutput("Out", juce::AudioChannelSet::stereo())) {
        addParameter(sync = new juce::AudioParameterBool({ "sync", 1 }, "Sincronizar", true));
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
            if (m.isNoteOnOrOff() && k >= 0 && k < 13) keys[k] = { m.isNoteOn(), 0.0, m.getFloatVelocity() };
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
        for (int k = 0; k < 13; ++k) {
            if (! keys[k].on) continue;
            const auto& p = patterns[(size_t) k];
            const double start = (sync->get() && playing) ? ppq : keys[k].age;
            for (const auto& h : p.hits)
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
    }

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }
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
    void getStateInformation(juce::MemoryBlock& d) override {
        juce::MemoryOutputStream s(d, false);
        s.writeBool(sync->get()); s.writeBool(pitch->get()); s.writeFloat(human->get());
    }
    void setStateInformation(const void* data, int size) override {
        juce::MemoryInputStream s(data, (size_t) size, false);
        *sync = s.readBool(); *pitch = s.readBool(); *human = s.readFloat();
    }
private:
    struct Key { bool on = false; double age = 0; float vel = .8f; };
    struct Off { int note; int left; };
    Key keys[13];
    std::vector<Off> offs;
    const std::vector<Pattern> patterns = makePatterns();
    juce::Random random;
    double rate = 44100;
    juce::AudioParameterBool* sync;
    juce::AudioParameterBool* pitch;
    juce::AudioParameterFloat* human;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TrapDrums(); }
