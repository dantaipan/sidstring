#include "SidMatch.h"

#include "Migration.h"
#include "Sounds.h"

#include <cmath>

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

std::optional<Sound> matchSound (const msid::Preset& p, const std::function<double (int, int)>& measure)
{
    const int own = juce::jlimit (1, 15, p.volume.value_or (15));
    Sound s;
    s.name = p.name.value_or ("");
    s.settings = settingsOf (p);
    Step a { own, measure (1, own) };
    if (std::isnan (a.level))
        return std::nullopt;
    Step b { own, measure (2, own) };
    if (std::isnan (b.level))
        return std::nullopt;
    s.before = a.level - b.level;
    s.volume[0] = s.volume[1] = own;
    s.after = s.before;
    if (std::abs (s.before) <= kEvenDb)
        return s;

    // SID 2 to SID 1 (Mono's level); SID 1 down only if SID 2 can't come up far enough
    auto b2 = stepTo (2, b, b.level > a.level ? -1 : +1, a.level, measure);
    if (! b2)
        return std::nullopt;
    b = *b2;
    if (b.level < a.level - kEvenDb && b.volume == 15)
    {
        auto a2 = stepTo (1, a, -1, b.level, measure);
        if (! a2)
            return std::nullopt;
        a = *a2;
    }
    s.volume[0] = a.volume;
    s.volume[1] = b.volume;
    // the two again, side by side: the result as it plays
    const double l1 = measure (1, a.volume);
    const double l2 = std::isnan (l1) ? l1 : measure (2, b.volume);
    if (std::isnan (l2))
        return std::nullopt;
    s.after = l1 - l2;
    return s;
}

int volumeFor (const Result& r, const juce::String& chips, const std::vector<msid::Preset>& presets, int sound,
               int socket, int voiceMode)
{
    if (sound < 0 || sound >= (int) presets.size())
        return 15;
    const auto& p = presets[(size_t) sound];
    const int own = p.volume.value_or (15);
    if (sounds::monoOnOneSid (voiceMode) || socket < 1 || socket > 2 || r.empty() || r.chips != chips)
        return own;
    const Sound* s = find (r, p);
    return s != nullptr ? s->volume[socket - 1] : own;
}

juce::String summary (const Result& r, const juce::String& chips, const std::vector<msid::Preset>& presets)
{
    if (r.empty())
        return "Not matched yet: a note can sound louder on one SID than on the other.";
    if (r.chips != chips)
        return "Matched for other chips (" + r.chips + "): match them again.";
    juce::StringArray changed, stale;
    double worstBefore = 0, worstAfter = 0;
    for (auto& p : presets)
    {
        const Sound* s = find (r, p);
        if (s == nullptr)
        {
            stale.add (p.name.value_or (""));
            continue;
        }
        worstAfter = std::max (worstAfter, std::abs (s->after));
        if (s->volume[0] != p.volume.value_or (15) || s->volume[1] != p.volume.value_or (15))
        {
            changed.add (s->name);
            worstBefore = std::max (worstBefore, std::abs (s->before));
        }
    }
    auto t = "Matched " + r.when.formatted ("%e %b, %H:%M").trim() + ". ";
    if (changed.isEmpty())
        t << "The SIDs already sounded alike (within " << db (worstAfter) << ").";
    else
        t << changed.joinIntoString (", ") << ": " << db (worstBefore) << " apart before, within "
          << db (worstAfter) << " now.";
    if (! stale.isEmpty())
        t << " " << stale.joinIntoString (", ") << (stale.size() == 1 ? " has" : " have")
          << " changed since: match again.";
    return t;
}

juce::String details (const Result& r)
{
    juce::StringArray lines;
    for (auto& s : r.sounds)
        lines.add (s.name + ": SID 1 " + (s.before >= 0 ? "louder" : "quieter") + " by " + db (s.before)
                   + "; volumes " + juce::String (s.volume[0]) + " / " + juce::String (s.volume[1])
                   + ", now " + db (s.after) + " apart");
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
        for (auto* i : e->getChildWithTagNameIterator ("Sound"))
        {
            Sound s;
            s.name = i->getStringAttribute ("name");
            s.settings = i->getStringAttribute ("settings");
            s.volume[0] = juce::jlimit (0, 15, i->getIntAttribute ("socket1", 15));
            s.volume[1] = juce::jlimit (0, 15, i->getIntAttribute ("socket2", 15));
            s.before = i->getDoubleAttribute ("before");
            s.after = i->getDoubleAttribute ("after");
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
    for (auto& s : r.sounds)
    {
        auto* i = e->createNewChildElement ("Sound");
        i->setAttribute ("name", s.name);
        i->setAttribute ("settings", s.settings);
        i->setAttribute ("socket1", s.volume[0]);
        i->setAttribute ("socket2", s.volume[1]);
        i->setAttribute ("before", juce::String (s.before, 2));
        i->setAttribute ("after", juce::String (s.after, 2));
    }
    file().getParentDirectory().createDirectory();
    root->writeTo (file());
}

} // namespace sidmatch
