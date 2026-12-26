"""Builds SIDstring's icon: a guitar pick in the SID chip's black, over six strings, one of them
ringing. The squircle and the SID lettering come from SIDwire's icon (in the submodule), so the
two icons are a family.

    python3 tools/make_icon.py external/sidwire/docs/icon.svg docs/icon.svg

Then render docs/icon.png (1024 x 1024, used for JUCE's ICON_BIG and the README) with headless
Chrome, from a page that shows the SVG at 1024 px on a transparent background:

    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless --hide-scrollbars \
        --default-background-color=00000000 --window-size=1024,1024 --force-device-scale-factor=1 \
        --screenshot=docs/icon.png page.html
"""
import math, re, sys

src = open(sys.argv[1]).read()
out = sys.argv[2]

squircle = re.search(r'<clipPath id="clip"><path d="([^"]+)"', src).group(1)
sid = re.search(r'<path d="(M420\.82[^"]+)" fill="#eceef6"', src).group(1)

# SIDwire's lettering spans about x 371-652, y 417-545; centre it on the pick
sid_cx, sid_cy = (371.3 + 651.9) / 2, (417.3 + 544.4) / 2
scale = 1.0
pick_text_cy = 468

def f(v): return f"{v:.1f}"

# the strings: low E at the top, as a player looks down at the guitar
string_y = [318, 398, 478, 558, 638, 718]
string_w = [15, 13, 11, 8.5, 6.5, 5]
ring = 2                       # the string that rings (D)
L, R = 100, 924                # the squircle's edges

def lens(y, amp, steps=120):
    top = [(L + (R - L) * i / steps, y - amp * math.sin(math.pi * i / steps)) for i in range(steps + 1)]
    bot = [(x, 2 * y - yy) for x, yy in reversed(top)]
    pts = top + bot
    return "M" + " L".join(f"{f(x)},{f(yy)}" for x, yy in pts) + " Z"

def edge(y, amp, sign, steps=120):
    pts = [(L + (R - L) * i / steps, y - sign * amp * math.sin(math.pi * i / steps)) for i in range(steps + 1)]
    return "M" + " L".join(f"{f(x)},{f(yy)}" for x, yy in pts)

# a plucked string's wave under the lettering: a sine that dies away
def pluck(x0, x1, y, amp, cycles=4.5, steps=160):
    pts = []
    for i in range(steps + 1):
        t = i / steps
        a = amp * math.exp(-2.2 * t)
        pts.append((x0 + (x1 - x0) * t, y - a * math.sin(2 * math.pi * cycles * t)))
    return "M" + " L".join(f"{f(x)},{f(yy)}" for x, yy in pts)

pick = ("M512,236 C656,236 772,280 772,398 C772,526 606,764 544,822 "
        "Q512,850 480,822 C418,764 252,526 252,398 C252,280 368,236 512,236 Z")

strings = []
for i, (y, w) in enumerate(zip(string_y, string_w)):
    if i == ring:
        continue
    strings.append(f'<rect x="{L-20}" y="{f(y - w/2)}" width="{R-L+40}" height="{w}" fill="url(#str)"/>')
    # a thin shadow under each string
    strings.append(f'<rect x="{L-20}" y="{f(y + w/2 + 2)}" width="{R-L+40}" height="{f(w*0.6)}" fill="#000" opacity="0.25" filter="url(#blur3)"/>')

ry = string_y[ring]
ringing = f'''
  <path d="{lens(ry, 48)}" fill="url(#rb)" opacity="0.22"/>
  <g filter="url(#neon)" fill="none" stroke="url(#rb)" stroke-width="5" stroke-linecap="round">
    <path d="{edge(ry, 48, 1)}"/><path d="{edge(ry, 48, -1)}"/>
  </g>
  <rect x="{L-20}" y="{f(ry - 4)}" width="{R-L+40}" height="8" fill="url(#rb)" filter="url(#neon)"/>
  <rect x="{L-20}" y="{f(ry - 1.5)}" width="{R-L+40}" height="3" fill="#fff" opacity="0.7"/>'''

svg = f'''<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">
<!-- SIDstring's icon. Made by a script from SIDwire's docs/icon.svg (the squircle and the SID
     lettering); rendered to docs/icon.png for JUCE's ICON_BIG and the README. -->
<defs>
  <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#3f2c57"/><stop offset="0.55" stop-color="#241a33"/><stop offset="1" stop-color="#160f20"/>
  </linearGradient>
  <linearGradient id="rim" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#ffffff" stop-opacity="0.22"/><stop offset="0.35" stop-color="#ffffff" stop-opacity="0.04"/>
    <stop offset="1" stop-color="#000000" stop-opacity="0.25"/>
  </linearGradient>
  <radialGradient id="glow" cx="0.5" cy="0.30" r="0.7">
    <stop offset="0" stop-color="#d0a2ff" stop-opacity="0.20"/><stop offset="1" stop-color="#d0a2ff" stop-opacity="0"/>
  </radialGradient>
  <linearGradient id="str" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#8a8fa6"/><stop offset="0.45" stop-color="#f4f5fa"/><stop offset="1" stop-color="#6d7189"/>
  </linearGradient>
  <linearGradient id="body" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="#2e2b3c"/><stop offset="0.14" stop-color="#1b1925"/><stop offset="1" stop-color="#0d0c13"/>
  </linearGradient>
  <linearGradient id="sheen" x1="0" y1="0" x2="1" y2="1">
    <stop offset="0" stop-color="#ffffff" stop-opacity="0.10"/><stop offset="0.4" stop-color="#ffffff" stop-opacity="0"/>
  </linearGradient>
  <linearGradient id="rb" x1="0" y1="0" x2="1" y2="0">
    <stop offset="0.00" stop-color="#e8423a"/><stop offset="0.25" stop-color="#f7862a"/>
    <stop offset="0.50" stop-color="#fcd23a"/><stop offset="0.75" stop-color="#46b649"/>
    <stop offset="1.00" stop-color="#2f8fe0"/>
  </linearGradient>
  <linearGradient id="rbPick" gradientUnits="userSpaceOnUse" x1="392" y1="0" x2="632" y2="0">
    <stop offset="0.00" stop-color="#e8423a"/><stop offset="0.25" stop-color="#f7862a"/>
    <stop offset="0.50" stop-color="#fcd23a"/><stop offset="0.75" stop-color="#46b649"/>
    <stop offset="1.00" stop-color="#2f8fe0"/>
  </linearGradient>
  <filter id="drop" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="14"/></filter>
  <filter id="soft" x="-30%" y="-30%" width="160%" height="160%"><feGaussianBlur stdDeviation="12"/></filter>
  <filter id="blur3" x="-5%" y="-200%" width="110%" height="500%"><feGaussianBlur stdDeviation="3"/></filter>
  <filter id="neon" x="-20%" y="-300%" width="140%" height="700%">
    <feGaussianBlur stdDeviation="7" result="b"/><feMerge><feMergeNode in="b"/><feMergeNode in="SourceGraphic"/></feMerge>
  </filter>
  <clipPath id="clip"><path d="{squircle}"/></clipPath>
</defs>
<path d="{squircle}" fill="#000" opacity="0.35" transform="translate(0 12)" filter="url(#drop)"/>
<path d="{squircle}" fill="url(#bg)"/>
<g clip-path="url(#clip)">
  <rect x="100" y="100" width="824" height="824" fill="url(#glow)"/>
  {''.join(strings)}
  {ringing}
  <path d="{pick}" fill="#000" opacity="0.55" transform="translate(8 22)" filter="url(#soft)"/>
  <path d="{pick}" fill="url(#body)"/>
  <path d="{pick}" fill="url(#sheen)"/>
  <path d="{pick}" fill="none" stroke="#ffffff" stroke-opacity="0.10" stroke-width="3" transform="translate(512 520) scale(0.985) translate(-512 -520)"/>
  <path d="{pick}" fill="none" stroke="#c49bff" stroke-opacity="0.40" stroke-width="4"/>
  <path d="{sid}" fill="#eceef6" transform="translate({f(512 - sid_cx*scale)} {f(pick_text_cy - sid_cy*scale)}) scale({scale})"/>
  <path d="{pluck(392, 632, 590, 26)}" fill="none" stroke="url(#rbPick)" stroke-width="11" stroke-linejoin="round" stroke-linecap="round" filter="url(#neon)"/>
</g>
<path d="{squircle}" fill="none" stroke="url(#rim)" stroke-width="5"/>
</svg>
'''
open(out, "w").write(svg)
print("wrote", out)
