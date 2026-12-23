#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include <cmath>

static constexpr int L = 8, S = 32;
static const char* names[L] = {"STUTTER","REVERSO","TAPE STOP","GATE","CRUSH","FILTRO","ECO","REVERB"};

struct Prisma : juce::AudioProcessor
{
    std::atomic<juce::uint32> grid[L];
    std::atomic<float> amt[L], mix { 1.0f }, level { 0.0f };
    std::atomic<int> step { 0 };
    juce::AudioBuffer<float> ring, echo;
    juce::Reverb reverb;
    int w = 0, e = 0, hold = 0;
    double sr = 44100, freeQ = 0;
    double bp[L] = {}, total[L] = {};
    float gateSm = 1, gain[L] = {}, held[2] = {}, ic1[2] = {}, ic2[2] = {};

    Prisma() : AudioProcessor(BusesProperties()
        .withInput("In", juce::AudioChannelSet::stereo()).withOutput("Out", juce::AudioChannelSet::stereo()))
    { for (int i = 0; i < L; ++i) { grid[i] = 0; amt[i] = 0.5f; } }

    void prepareToPlay(double rate, int) override
    {
        sr = rate;
        ring.setSize(2, (int)(sr * 30)); ring.clear();
        echo.setSize(2, (int)(sr * 4)); echo.clear();
        reverb.setSampleRate(sr); reverb.reset();
        w = e = hold = 0;
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& b) const override
    { return b.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
          && b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo(); }

    float tap(int ch, double delay) const
    {
        int n = ring.getNumSamples();
        return ring.getSample(ch, (w - juce::jlimit(0, n - 1, (int)delay) + n) % n);
    }

    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        double bpm = 120, q = freeQ;
        bool playing = true;   // sem host (standalone) o sequenciador roda sozinho
        if (auto* ph = getPlayHead())
            if (auto p = ph->getPosition())
            {
                if (p->getBpm()) bpm = juce::jmax(40.0, *p->getBpm());
                playing = p->getIsPlaying();
                if (playing && p->getPpqPosition()) q = *p->getPpqPosition();
            }
        const double len = sr * 60.0 / bpm / 4.0, inc = playing ? bpm / 60.0 / sr : 0.0;
        const float fade = (float)(1.0 - std::exp(-1.0 / (0.005 * sr)));
        float peak = 0;

        for (int i = 0; i < buf.getNumSamples(); ++i, q += inc)
        {
            double st = q * 4.0, frac = st - std::floor(st), pos = frac * len;
            int s = (((int)std::floor(st)) % S + S) % S;
            step = playing ? s : -1;
            float a[L], y[2], in[2];
            for (int l = 0; l < L; ++l)
            {
                a[l] = amt[l];
                const juce::uint32 m = grid[l];
                const bool on = playing && ((m >> s) & 1u);
                if (on)   // passos vizinhos formam um único bloco longo
                {
                    int before = 0, after = 0;
                    if (m == 0xffffffffu) { before = s; after = S - 1 - s; }
                    else
                    {
                        while (before < S - 1 && ((m >> ((s - before - 1 + S) % S)) & 1u)) ++before;
                        while (after < S - 1 && ((m >> ((s + after + 1) % S)) & 1u)) ++after;
                    }
                    bp[l] = (before + frac) * len;
                    total[l] = (before + after + 1) * len;
                }
                else bp[l] += 1.0;   // segue suave durante o fade de saída
                gain[l] += fade * ((on ? 1.0f : 0.0f) - gain[l]);
            }
            for (int c = 0; c < 2; ++c) { in[c] = y[c] = buf.getSample(c, i); ring.setSample(c, w, in[c]); }
            auto blend = [&](int l, int c, float fx) { y[c] += gain[l] * (fx - y[c]); };

            const double sizes[4] = { 2.0, 1.0, 0.5, 0.25 };
            const double slice = len * sizes[juce::jlimit(0, 3, (int)(a[0] * 4.0f))];
            const double x = std::fmod(bp[0], slice);
            const float edge = (float)juce::jlimit(0.0, 1.0, juce::jmin(x, slice - x) / (0.004 * sr));
            const double tp = juce::jmin(bp[2], total[2]);
            const float tprog = total[2] > 0 ? (float)(tp / total[2]) : 0.0f;
            const double sweep = total[5] > 0 ? juce::jmin(1.0, bp[5] / total[5]) : 0.0;
            gateSm += fade * ((std::fmod(frac * (2 + (int)(a[3] * 6)), 1.0) < 0.5 ? 1.0f : 0.0f) - gateSm);
            bool newHold = (hold++ % (1 + (int)(a[4] * 30))) == 0;
            float fc = (float)juce::jmin(sr * 0.45, 9000.0 * std::pow(0.02 + 0.3 * (1 - a[5]), sweep));
            float g = std::tan(juce::MathConstants<float>::pi * fc / (float)sr);
            float a1 = 1.0f / (1.0f + g * (g + 0.9f));
            int en = echo.getNumSamples();
            int er = (e - juce::jmin(en - 1, (int)(len * 3)) + en) % en;

            for (int c = 0; c < 2; ++c)
            {
                blend(0, c, tap(c, bp[0] - x) * edge);
                blend(1, c, tap(c, 2.0 * bp[1]));
                blend(2, c, tap(c, a[2] * tp * tp / (2.0 * juce::jmax(1.0, total[2]))) * (1.0f - a[2] * tprog));
                blend(3, c, y[c] * gateSm);
                if (newHold) held[c] = y[c];
                float levels = std::pow(2.0f, 12.0f - 9.0f * a[4]);
                blend(4, c, std::round(held[c] * levels) / levels);
                float v3 = y[c] - ic2[c], v1 = a1 * ic1[c] + g * a1 * v3, v2 = ic2[c] + g * v1;
                ic1[c] = 2 * v1 - ic1[c]; ic2[c] = 2 * v2 - ic2[c];
                blend(5, c, v2);
                float d = echo.getSample(c, er);
                echo.setSample(c, e, y[c] * gain[6] + d * (0.2f + 0.65f * a[6]));
                y[c] += d * 0.7f;
            }
            float rl = y[0] * gain[7], rr = y[1] * gain[7];
            reverb.processStereo(&rl, &rr, 1);
            y[0] += rl * a[7] * 1.5f; y[1] += rr * a[7] * 1.5f;

            for (int c = 0; c < 2; ++c)
            {
                float out = in[c] + mix * (y[c] - in[c]);
                buf.setSample(c, i, out);
                peak = juce::jmax(peak, std::abs(out));
            }
            w = (w + 1) % ring.getNumSamples();
            e = (e + 1) % en;
        }
        freeQ = q;
        level = peak;
    }

    void getStateInformation(juce::MemoryBlock& d) override
    {
        juce::MemoryOutputStream o(d, false);
        for (int l = 0; l < L; ++l) { o.writeInt((int)grid[l].load()); o.writeFloat(amt[l]); }
        o.writeFloat(mix);
    }
    void setStateInformation(const void* data, int size) override
    {
        if (size < L * 8 + 4) return;
        juce::MemoryInputStream in(data, (size_t)size, false);
        for (int l = 0; l < L; ++l) { grid[l] = (juce::uint32)in.readInt(); amt[l] = in.readFloat(); }
        mix = in.readFloat();
    }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "PrismaGrid"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 4; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
};

struct Editor : juce::AudioProcessorEditor, juce::Timer
{
    Prisma& p;
    int drag = -1;           // 0 pintar, 1 volume do efeito, 2 mix
    int lane = 0;
    bool paintOn = true;
    float glow = 0;

    Editor(Prisma& pr) : AudioProcessorEditor(pr), p(pr)
    {
        setResizable(true, true);
        setResizeLimits(750, 420, 1500, 840);
        getConstrainer()->setFixedAspectRatio(1000.0 / 560.0);
        setSize(1000, 560);
        startTimerHz(30);
    }
    void timerCallback() override { glow = juce::jmax(p.level.load(), glow * 0.85f); repaint(); }

    static juce::Colour col(int l) { return juce::Colour::fromHSV(l / (float)L * 0.9f, 0.75f, 1.0f, 1.0f); }

    void text(juce::Graphics& g, const juce::String& t, juce::Rectangle<float> r, float size, juce::Colour c)
    {
        g.setColour(c);
        g.setFont(juce::Font(juce::FontOptions(size, juce::Font::bold)));
        g.drawText(t, r, juce::Justification::centred);
    }

    void paint(juce::Graphics& g) override
    {
        g.addTransform(juce::AffineTransform::scale(getWidth() / 1000.0f));
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff171329), 0, 0, juce::Colour(0xff07080d), 1000, 560, false));
        g.fillRect(0, 0, 1000, 560);
        int now = p.step;
        text(g, "PRISMAGRID", { 20, 14, 230, 40 }, 30, juce::Colours::white);
        for (int i = 0; i < 48; ++i)   // espectro decorativo que pulsa com o áudio
        {
            float h = 4 + 34 * juce::jmin(1.0f, glow) * std::abs(std::sin(i * 0.7f + now));
            g.setColour(col(i % L).withAlpha(0.7f));
            g.fillRoundedRectangle(270 + i * 7.0f, 34 - h / 2, 4, h, 2);
        }
        g.setColour(juce::Colour(0x22ffffff));
        g.fillRoundedRectangle(630, 18, 110, 32, 8);
        g.fillRoundedRectangle(750, 18, 90, 32, 8);
        g.fillRoundedRectangle(855, 18, 125, 32, 8);
        g.setColour(col(5).withAlpha(0.6f));
        g.fillRoundedRectangle(855, 18, 125 * p.mix, 32, 8);
        text(g, "CAOS", { 630, 18, 110, 32 }, 15, juce::Colours::white);
        text(g, "LIMPAR", { 750, 18, 90, 32 }, 15, juce::Colours::white);
        text(g, "MIX", { 855, 18, 125, 32 }, 15, juce::Colours::white);

        for (int l = 0; l < L; ++l)
        {
            float yy = 70 + l * 60.0f;
            text(g, names[l], { 16, yy, 120, 34 }, 15, col(l));
            g.setColour(juce::Colour(0x22ffffff));
            g.fillRoundedRectangle(20, yy + 38, 112, 8, 4);
            g.setColour(col(l));
            g.fillRoundedRectangle(20, yy + 38, 112 * p.amt[l], 8, 4);
            const juce::uint32 m = p.grid[l];
            for (int s = 0; s < S; ++s)
            {
                g.setColour(juce::Colours::white.withAlpha((s / 4) % 2 ? 0.05f : 0.09f));
                g.fillRoundedRectangle(146 + s * 26.0f, yy, 23, 52, 5);
            }
            for (int s = 0; s < S; ++s)
            {
                if (! ((m >> s) & 1u)) continue;
                int end = s;
                while (end + 1 < S && ((m >> (end + 1)) & 1u)) ++end;
                juce::Rectangle<float> r(146 + s * 26.0f, yy, (end - s) * 26.0f + 23, 52);
                if (now >= s && now <= end) { g.setColour(col(l).withAlpha(0.35f)); g.fillRoundedRectangle(r.expanded(4), 10); }
                g.setColour(col(l));
                g.fillRoundedRectangle(r, 8);
                s = end;
            }
        }
        if (now >= 0)   // cursor só aparece durante o play
        {
            g.setColour(juce::Colours::white.withAlpha(0.8f));
            g.drawRoundedRectangle(144 + now * 26.0f, 66, 27, 480, 7, 1.5f);
        }
    }

    void mouseDown(const juce::MouseEvent& ev) override
    {
        auto m = ev.position * (1000.0f / getWidth());
        drag = -1;
        if (m.y < 60)
        {
            auto& r = juce::Random::getSystemRandom();
            if (m.x >= 855) drag = 2;
            else if (m.x >= 750) for (auto& x : p.grid) x = 0;
            else if (m.x >= 630 && m.x < 740)
                for (auto& x : p.grid) x = (juce::uint32)(r.nextInt() & r.nextInt() & r.nextInt());
        }
        else
        {
            lane = juce::jlimit(0, L - 1, (int)((m.y - 70) / 60));
            if (m.x < 140) drag = 1;
            else
            {
                drag = 0;
                int s = juce::jlimit(0, S - 1, (int)((m.x - 146) / 26));
                paintOn = ! ev.mods.isRightButtonDown() && ! ((p.grid[lane] >> s) & 1u);
            }
        }
        mouseDrag(ev);
    }
    void mouseDrag(const juce::MouseEvent& ev) override
    {
        auto m = ev.position * (1000.0f / getWidth());
        if (drag == 0)
        {
            juce::uint32 bit = 1u << juce::jlimit(0, S - 1, (int)((m.x - 146) / 26));
            if (paintOn) p.grid[lane] |= bit; else p.grid[lane] &= ~bit;
        }
        if (drag == 1) p.amt[lane] = juce::jlimit(0.0f, 1.0f, (m.x - 20) / 112);
        if (drag == 2) p.mix = juce::jlimit(0.0f, 1.0f, (m.x - 855) / 125);
        repaint();
    }
};

juce::AudioProcessorEditor* Prisma::createEditor() { return new Editor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Prisma(); }
