// C64 audio Mono on the C64U's analog out: the C64U's Audio Mixer pans SID socket 1 left and
// socket 2 right (Left 3 / Right 3 on the user's), and SIDstring plays each pick on the next SID,
// so single notes jumped from side to side. With Mono on, SIDstring sets the SIDs' pans to Center
// while it is connected and puts the old values back afterwards, kept in the restore file
// (SidRestore, key "<host>|mixer") until then, like Voices 24 / 30 does with SID Addressing.
// Not saved to the C64U's flash: a power cycle undoes it too.
#pragma once

#include "msid/SidDetect.h"

#include <string>

namespace mixerpan {

/// The pans Mono sets: every SID's, to Center.
const msid::ConfigItems& centred();

/// GET /v1/configs/Audio%20Mixer. False with error set.
bool get (const std::string& host, int port, const std::string& password, std::string& body, std::string& error);

/// Sets Audio Mixer items; stops at the first the C64U refuses. False with error set.
bool put (const std::string& host, int port, const std::string& password, const msid::ConfigItems& items, std::string& error);

/// The restore file's key for a C64U's mixer values.
inline std::string restoreKey (const std::string& host) { return host + "|mixer"; }

} // namespace mixerpan
