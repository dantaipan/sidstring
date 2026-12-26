#include "MixerPan.h"

#include "msid/RestGet.h"

namespace mixerpan {

namespace {
std::string statusError (int status)
{
    return status == 0 ? std::string ("no answer") : "HTTP " + std::to_string (status);
}

// the C64U answers 200 with { "errors" : [ "..." ] } for a value it doesn't take
// (as SIDwire core's putSidAddressing checks)
std::string refused (const std::string& body)
{
    auto e = body.find ("\"errors\"");
    auto open = e == std::string::npos ? e : body.find ('[', e);
    auto first = open == std::string::npos ? open : body.find_first_not_of (" \r\n\t", open + 1);
    if (first == std::string::npos || body[first] == ']')
        return {};
    return body.substr (first, body.find (']', first) - first);
}
} // namespace

const msid::ConfigItems& centred()
{
    static const msid::ConfigItems items {
        { "Pan Socket 1", "Center" }, { "Pan Socket 2", "Center" },
        { "Pan UltiSID 1", "Center" }, { "Pan UltiSID 2", "Center" },
    };
    return items;
}

bool get (const std::string& host, int port, const std::string& password, std::string& body, std::string& error)
{
    if (int status = msid::httpGet (host, port, password, "/v1/configs/Audio%20Mixer", body); status != 200)
    {
        error = statusError (status);
        return false;
    }
    return true;
}

bool put (const std::string& host, int port, const std::string& password, const msid::ConfigItems& items, std::string& error)
{
    for (auto& [item, value] : items)
    {
        std::string body;
        int status = msid::httpPut (host, port, password,
                                    "/v1/configs/Audio%20Mixer/" + msid::urlEncode (item) + "?value=" + msid::urlEncode (value), body);
        if (status != 200)
        {
            error = statusError (status);
            return false;
        }
        if (auto r = refused (body); ! r.empty())
        {
            error = "the C64U refused " + item + " = " + value + ": " + r;
            return false;
        }
    }
    return true;
}

} // namespace mixerpan
