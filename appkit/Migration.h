// Where SIDstring keeps its files. (SIDwire's version of this header also migrates files from its
// old name; SIDstring has no old name, so only the folder helpers are left.)
#pragma once

#include <juce_core/juce_core.h>

namespace migration {

/// For tests: where "Application Support" is (default: ~/Library/Application Support).
inline juce::File& supportDirOverride()
{
    static juce::File f;
    return f;
}

/// ~/Library/Application Support on macOS, %APPDATA% on Windows.
inline juce::File supportDir()
{
    if (supportDirOverride() != juce::File())
        return supportDirOverride();
    auto appData = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
   #if JUCE_MAC
    return appData.getChildFile ("Application Support");
   #else
    return appData;
   #endif
}

/// SIDstring's own files (settings, theme, SID restore): Application Support itself on macOS
/// (SIDstring.* files), a SIDstring folder in %APPDATA% on Windows.
inline juce::String filesFolderName()
{
   #if JUCE_MAC
    return {};
   #else
    return "SIDstring";
   #endif
}

inline juce::File filesDir()
{
    auto folder = filesFolderName();
    return folder.isEmpty() ? supportDir() : supportDir().getChildFile (folder);
}

} // namespace migration
