#include "SidMatch.h"

#include "Migration.h"
#include "Sounds.h"

#include <array>
#include <cmath>
#include <limits>
#include <map>

namespace sidmatch {

juce::String settingsOf (const msid::Preset& p)
{
    return juce::String (p.waveform.value_or ("")) + " pw " + juce::String (p.pulseWidth.value_or (0))
         + " " + juce::String (p.filterMode.value_or ("off")) + (p.filterVoices.value_or (false) ? " on" : " off")
         + " cutoff " + juce::String (p.cutoff.value_or (0)) + " res " + juce::String (p.resonance.value_or (0))
         + " vol " + juce::String (p.volume.value_or (15));
}

juce::String chipsOf (const std::vector<msid::FoundSid>& found)
{
    juce::StringArray s;
    for (auto& f : found)
        for (auto& src : f.sources)
            if (src.rfind ("socket ", 0) == 0)
                s.add (src);
    s.sort (true);
    return s.joinIntoString (", ");
}

namespace {

struct Step
{
    int volume = 0;
    double level = 0;
};

// From `from` (measured: `level`), one volume step at a time in `dir` until the socket reaches
// target: the closer of the steps on either side. At 1 or 15, the last step. NaN: stopped.
std::optional<Step> stepTo (int socket, Step from, int dir, double target,
                            const std::function<double (int, int)>& measure)
{
    Step prev = from;
    for (int v = from.volume + dir; v >= 1 && v <= 15; v += dir)
    {
        const double l = measure (socket, v);
        if (std::isnan (l))
            return std::nullopt;
        if (dir < 0 ? l <= target : l >= target)
            return std::abs (l - target) < std::abs (prev.level - target) ? Step { v, l } : prev;
        prev = { v, l };
    }
    return prev;
}

const Sound* find (const Result& r, const msid::Preset& p)
{
    for (auto& s : r.sounds)
        if (s.name == juce::String (p.name.value_or ("")))
            return s.settings == settingsOf (p) ? &s : nullptr;
    return nullptr;
}

juce::String db (double v) { return juce::String (std::abs (v), 1) + " dB"; }

} // namespace

namespace {

// The volume (1-15) whose level on `socket` comes closest to `target`, from its level at 15.
std::optional<Step> closest (int socket, Step at15, double target, const std::function<double (int, int)>& measure)
{
    if (at15.level <= target + kEvenDb)
        return at15;   // as loud as it goes there
    // a first guess as if the register were linear (filtered sounds fall less), then step
    const int guess = juce::jlimit (1, 14, (int) std::lround (15.0 * std::pow (10.0, (target - at15.level) / 20.0)));
    const double l = measure (socket, guess);
    if (std::isnan (l))
        return std::nullopt;
    const Step g { guess, l };
    if (std::abs (l - target) <= kEvenDb)
        return g;
    if (l > target)
        return stepTo (socket, g, -1, target, measure);
    return stepTo (socket, g, +1, target, [&] (int s, int v) { return v == 15 ? at15.level : measure (s, v); });
}

} // namespace

std::optional<std::vector<Sound>> levelSounds (const std::vector<msid::Preset>& presets, const std::vector<SoundInfo>& info,
                                               const std::function<double (int, int, int)>& measure,
                                               const std::function<void (int, bool)>& progress)
{
    const size_t n = presets.size();
    if (info.size() != n || n == 0)
        return std::nullopt;
    // each sound at 15 on both: the most it can give, on its quieter SID
    std::vector<std::array<Step, 2>> full (n);
    double target = std::numeric_limits<double>::infinity(), anyTarget = target;
    for (size_t k = 0; k < n; ++k)
    {
        if (progress)
            progress ((int) k, false);
        for (int i = 0; i < 2; ++i)
        {
            const double l = measure ((int) k, i + 1, 15);
            if (std::isnan (l))
                return std::nullopt;
            full[k][(size_t) i] = { 15, l };
        }
        const double most = std::min (full[k][0].level, full[k][1].level) + info[k].pickDb;
        anyTarget = std::min (anyTarget, most);
        if (info[k].holds)
            target = std::min (target, most);
    }
    if (! std::isfinite (target))
        target = anyTarget;   // no sound holds: the quietest of them all

    // then each socket's volume closest to the target
    std::vector<Sound> out;
    for (size_t k = 0; k < n; ++k)
    {
        if (progress)
            progress ((int) k, true);
        Sound s;
        s.name = presets[k].name.value_or ("");
        s.settings = settingsOf (presets[k]);
        std::map<std::pair<int, int>, double> known;   // (socket, volume): measured for this sound
        known[{ 1, 15 }] = full[k][0].level;
        known[{ 2, 15 }] = full[k][1].level;
        auto m = [&] (int socket, int v) {
            auto it = known.find ({ socket, v });
            return it != known.end() ? it->second : (known[{ socket, v }] = measure ((int) k, socket, v));
        };
        // a sound that can't reach the target (Pluck) at least sounds alike on both SIDs
        const double aim = std::min (target - info[k].pickDb, std::min (full[k][0].level, full[k][1].level));
        Step got[2];
        for (int i = 0; i < 2; ++i)
        {
            auto st = closest (i + 1, full[k][(size_t) i], aim, m);
            if (! st)
                return std::nullopt;
            got[i] = *st;
        }
        // each socket's closest can round opposite ways (a step is up to 3.5 dB at low volumes):
        // then a step on one side, if the two come closer. Alike SIDs first (alternate notes go
        // loud, quiet, loud), the others' level second.
        if (std::abs (got[0].level - got[1].level) > kEvenDb)
        {
            auto score = [&] (const Step& a, const Step& b) {
                return 2.0 * std::abs (a.level - b.level) + std::abs (0.5 * (a.level + b.level) + info[k].pickDb - target);
            };
            const int loud = got[0].level > got[1].level ? 0 : 1, quiet = 1 - loud;
            Step best[2] { got[0], got[1] };
            double bestScore = score (got[0], got[1]);
            auto tryStep = [&] (int i, int v) -> bool {
                if (v < 1 || v > 15)
                    return true;
                const double l = m (i + 1, v);
                if (std::isnan (l))
                    return false;
                Step c[2] { got[0], got[1] };
                c[i] = { v, l };
                if (score (c[0], c[1]) < bestScore)
                {
                    bestScore = score (c[0], c[1]);
                    best[0] = c[0];
                    best[1] = c[1];
                }
                return true;
            };
            if (! tryStep (loud, got[loud].volume - 1) || ! tryStep (quiet, got[quiet].volume + 1))
                return std::nullopt;
            got[0] = best[0];
            got[1] = best[1];
        }
        s.volume[0] = got[0].volume;
        s.volume[1] = got[1].volume;
        s.before = full[k][0].level - full[k][1].level;
        s.after = got[0].level - got[1].level;
        s.level = 0.5 * (got[0].level + got[1].level) + info[k].pickDb - target;
        out.push_back (s);
    }
    return out;
}

int volumeFor (const Result& r, const juce::String& chips, const std::vector<msid::Preset>& presets, int sound,
               int socket, int voiceMode)
{
    if (sound < 0 || sound >= (int) presets.size())
        return 15;
    const auto& p = presets[(size_t) sound];
    const int own = p.volume.value_or (15);
    if (socket < 1 || socket > 2 || r.empty() || r.chips != chips)
        return own;
    if (! r.levelled && sounds::monoOnOneSid (voiceMode))
        return own;   // a match of the two SIDs only, which could turn SID 1 down for Mono
    const Sound* s = find (r, p);
    return s != nullptr ? s->volume[socket - 1] : own;
}

juce::String summary (const Result& r, const juce::String& chips, const std::vector<msid::Preset>& presets)
{
    if (r.empty())
        return "Not matched yet: some sounds are louder than others, and a note can sound louder on one SID "
               "than on the other.";
    if (r.chips != chips)
        return "Matched for other chips (" + r.chips + "): match them again.";
    auto t = "Matched " + r.when.formatted ("%e %b, %H:%M").trim() + ". ";
    juce::StringArray stale, under;
    double lo = 0, hi = 0, pair = 0;
    bool any = false;
    for (auto& p : presets)
    {
        const Sound* s = find (r, p);
        if (s == nullptr)
        {
            stale.add (p.name.value_or (""));
            continue;
        }
        pair = std::max (pair, std::abs (s->after));
        if (s->level < -1.0)
        {
            under.add (s->name + " " + db (s->level));
            continue;
        }
        lo = any ? std::min (lo, s->level) : s->level;
        hi = any ? std::max (hi, s->level) : s->level;
        any = true;
    }
    if (! r.levelled)
        t << "The two SIDs within " << db (pair) << "; match again to even out the sounds too.";
    else if (any)
    {
        t << "The sounds within " << db (hi - lo) << " of each other, each within " << db (pair) << " on the two SIDs.";
        if (! under.isEmpty())
            t << " Quieter, at their SIDs' full volume: " << under.joinIntoString (", ") << ".";
    }
    if (! stale.isEmpty())
        t << " " << stale.joinIntoString (", ") << (stale.size() == 1 ? " has" : " have")
          << " changed since: match again.";
    return t;
}

juce::String details (const Result& r)
{
    juce::StringArray lines;
    for (auto& s : r.sounds)
    {
        auto l = s.name + ": volumes " + juce::String (s.volume[0]) + " / " + juce::String (s.volume[1]);
        if (r.levelled)
            l << ", " << (std::abs (s.level) < 0.05 ? juce::String ("as loud as the others")
                                                    : db (s.level) + (s.level < 0 ? " quieter" : " louder") + " than the others");
        l << "; SID 1 " << (s.before >= 0 ? "louder" : "quieter") << " by " << db (s.before) << ", now "
          << db (s.after) << " apart";
        lines.add (l);
    }
    return lines.joinIntoString ("\n");
}

double levelDb (const AudioStreamReceiver::Energy& a, const AudioStreamReceiver::Energy& b)
{
    if (b.frames <= a.frames)
        return -200.0;
    const double n = (double) (b.frames - a.frames);
    double power = 0;
    for (int c = 0; c < 2; ++c)
    {
        const double mean = (b.sum[c] - a.sum[c]) / n;
        power += std::max (0.0, (b.sumSq[c] - a.sumSq[c]) / n - mean * mean) / 2.0;
    }
    return power > 1e-20 ? 10.0 * std::log10 (power) : -200.0;
}

double loudnessDb (const AudioStreamReceiver::Energy& a, const AudioStreamReceiver::Energy& b)
{
    if (b.frames <= a.frames)
        return -200.0;
    const double n = (double) (b.frames - a.frames);
    const double power = std::max (0.0, (b.kSq[0] - a.kSq[0]) + (b.kSq[1] - a.kSq[1])) / (2.0 * n);
    return power > 1e-20 ? 10.0 * std::log10 (power) : -200.0;
}

// ------------------------------------------------------------------------- the file

juce::File& fileOverride()
{
    static juce::File f;
    return f;
}

juce::File file()
{
    return fileOverride() != juce::File() ? fileOverride() : migration::filesDir().getChildFile ("SIDstring.sid-match");
}

namespace {

std::unique_ptr<juce::XmlElement> read()
{
    auto xml = juce::XmlDocument::parse (file());
    if (xml == nullptr || ! xml->hasTagName ("SidMatch"))
        xml = std::make_unique<juce::XmlElement> ("SidMatch");
    return xml;
}

juce::XmlElement* entry (juce::XmlElement& root, const juce::String& host)
{
    for (auto* e : root.getChildWithTagNameIterator ("C64U"))
        if (e->getStringAttribute ("host") == host)
            return e;
    return nullptr;
}

} // namespace

Result load (const juce::String& host)
{
    Result r;
    auto root = read();
    if (auto* e = entry (*root, host))
    {
        r.chips = e->getStringAttribute ("chips");
        r.when = juce::Time::fromISO8601 (e->getStringAttribute ("when"));
        r.levelled = e->getBoolAttribute ("levelled", false);
        for (auto* i : e->getChildWithTagNameIterator ("Sound"))
        {
            Sound s;
            s.name = i->getStringAttribute ("name");
            s.settings = i->getStringAttribute ("settings");
            s.volume[0] = juce::jlimit (0, 15, i->getIntAttribute ("socket1", 15));
            s.volume[1] = juce::jlimit (0, 15, i->getIntAttribute ("socket2", 15));
            s.before = i->getDoubleAttribute ("before");
            s.after = i->getDoubleAttribute ("after");
            s.level = i->getDoubleAttribute ("level");
            r.sounds.push_back (s);
        }
    }
    return r;
}

void save (const juce::String& host, const Result& r)
{
    auto root = read();
    if (auto* e = entry (*root, host))
        root->removeChildElement (e, true);
    auto* e = root->createNewChildElement ("C64U");
    e->setAttribute ("host", host);
    e->setAttribute ("chips", r.chips);
    e->setAttribute ("when", r.when.toISO8601 (true));
    if (r.levelled)
        e->setAttribute ("levelled", 1);
    for (auto& s : r.sounds)
    {
        auto* i = e->createNewChildElement ("Sound");
        i->setAttribute ("name", s.name);
        i->setAttribute ("settings", s.settings);
        i->setAttribute ("socket1", s.volume[0]);
        i->setAttribute ("socket2", s.volume[1]);
        i->setAttribute ("before", juce::String (s.before, 2));
        i->setAttribute ("after", juce::String (s.after, 2));
        if (r.levelled)
            i->setAttribute ("level", juce::String (s.level, 2));
    }
    file().getParentDirectory().createDirectory();
    root->writeTo (file());
}

} // namespace sidmatch
