"""Draw the Atlas Maior ship. Run through make-icons.sh on macOS."""
from pathlib import Path
import subprocess
from xml.dom import minidom

ROOT = Path(__file__).resolve().parents[1]
BRAND = ROOT / "docs/brand"
SIZES = (16, 24, 32, 48, 64, 96, 128, 256, 512, 1024)
PAPER, NAVY = "#f6f3e9", "#172c3e"

# Sail geometry from the closing frame of the Atlas Maior film.
SAIL = "M118 38C121 69 163 128 194 146C172 147 148 144 119 142C128 107 118 62 118 38Z"


def ship(size, ink, ground, flag):
    """Keep the geometry in the film's 224-unit coordinate system."""
    if size <= 24:
        # Leave a gap beside the mast and give the amber parcel a full pixel.
        return f"""<path d="M111 24V165" stroke="{ink}" stroke-width="12"/>
<path d="M111 12C136 1 152 30 189 14Q163 53 111 42Z" fill="{flag}"/>
<path d="M92 48Q69 109 20 149L92 143Z" fill="#98bed1"/>
<path d="M130 42Q151 106 205 144L130 141Z" fill="#fffdf6"/>
<path d="M130 112H171L205 144H130Z" fill="#a2aacc"/>
<path d="M130 112H155V141H130Z" fill="#e2b675"/>
<path d="M9 163L215 154L177 187H48Z" fill="{ink}"/>
<path d="M54 207H161" stroke="{ink}" stroke-width="10"/>"""

    compact = size < 96
    lines = [
        f'<path d="M111 20L17 163M111 20L203 157" stroke-width="{3 if compact else 1.25}" opacity=".66"/>',
        '<path d="M103 46C83 96 55 131 27 150C51 151 83 149 104 145C96 110 99 74 103 46Z" fill="#98bed1"/>',
        f'<defs><clipPath id="maior-sail"><path d="{SAIL}"/></clipPath></defs>',
        '<g clip-path="url(#maior-sail)" stroke="none">',
        '<path d="M110 32H200V150H110Z" fill="#fffdf6"/>',
        '<path d="M110 117H200V151H110Z" fill="#98bed1"/>',
        '<path d="M152 117H200V151H152Z" fill="#a2aacc"/>',
        '<path d="M152 117H174V133H152Z" fill="#e2b675"/>',
        '<path d="M110 117H189M152 78V154M174 116V134H152M153 98H111M134 98V117" stroke="#203d50"/>',
        '</g>',
        f'<path d="{SAIL}"/>',
    ]
    if not compact:
        lines.append('<path d="M44 145Q76 125 99 63M60 144Q86 116 98 77M81 143Q93 117 98 89" stroke-width="1" opacity=".62"/>')
    lines.extend([
        f'<path d="M111 20L113 166" stroke-width="{6 if compact else 3.7}"/>',
        f'<path d="M111 20C131 8 153 36 178 19C150 50 130 26 111 34Z" fill="{flag}" stroke="none"/>',
        f'<path d="M15 164C54 170 150 164 207 156L177 179C140 188 66 188 47 181Z" fill="{ink}" stroke="none"/>',
    ])
    if compact:
        lines.append('<path d="M34 195h79m14 0h54" stroke-width="4"/>')
    else:
        lines.extend([
            f'<path d="M32 170Q108 176 193 164" stroke="{ground}"/>',
            '<path d="M23 185h44m87 0h52M50 191h108m-65 7h43" stroke-width="1.7"/>',
        ])
    return f'<g fill="none" stroke="{ink}" stroke-width="{3.5 if compact else 2}">\n' + "\n".join(lines) + "\n</g>"


def svg(body, size):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" '
            'viewBox="0 0 224 224" stroke-linejoin="round" stroke-linecap="round">\n'
            '<title>Atlas Maior</title>\n' + body + '\n</svg>\n')


def icon(size, dark):
    top, bottom = ("#172c3e", "#0b1722") if dark else ("#25465d", "#132839")
    scale = 0.96 if size <= 24 else 0.88
    tile = f"""<defs><linearGradient id="sea" x2="0" y2="1">
<stop stop-color="{top}"/><stop offset="1" stop-color="{bottom}"/>
</linearGradient></defs>
<rect width="224" height="224" rx="50" fill="url(#sea)"/>"""
    boat = ship(size, PAPER, NAVY, "#fa7965")
    return svg(f'{tile}\n<g transform="translate(112 115) scale({scale}) translate(-112 -112)">\n{boat}\n</g>', size)


def preview(name, samples):
    tiles = []
    for i, (drawing, x, y, width) in enumerate(samples):
        # IDs must be unique when several inline drawings share a sheet.
        drawing = drawing.replace("maior-sail", f"sail{i}").replace('id="sea"', f'id="sea{i}"').replace('#sea)', f'#sea{i})')
        tiles.append(f'<g transform="translate({x} {y}) scale({width / 224})">{drawing.split("</title>")[1].split("</svg>")[0]}</g>')
    sheet = ('<svg xmlns="http://www.w3.org/2000/svg" width="960" height="360" stroke-linejoin="round" stroke-linecap="round">'
             f'<rect width="960" height="360" fill="{PAPER}"/><rect y="180" width="960" height="180" fill="{NAVY}"/>'
             + "".join(tiles) + "</svg>")
    subprocess.run(["rsvg-convert", "-o", BRAND / "icon" / name], input=sheet.encode(), check=True)


def main():
    icons, marks = [], []
    for theme in ("light", "dark"):
        dark = theme == "dark"
        y = 270 if dark else 90
        ink, ground, flag = (PAPER, NAVY, "#fa7965") if dark else (NAVY, PAPER, "#c03938")
        mark = svg(ship(224, ink, ground, flag), 224)
        suffix = "-night" if dark else ""
        (BRAND / f"mark/atlas-maior-mark{suffix}.svg").write_text(mark)
        for size in SIZES:
            image = icon(size, dark)
            (BRAND / f"icon/{theme}/atlas-{theme}-{size}.svg").write_text(image)
        x = 30
        for size in reversed(SIZES):
            width = min(size, 120)
            icons.append((icon(size, dark), x, y - width / 2, width))
            x += width + 16
        marks.extend([(mark, 60, y - 78, 156), (svg(ship(43, ink, ground, flag), 43), 300, y - 22, 43),
                      (icon(16, dark), 440, y - 64, 128), (icon(24, dark), 610, y - 64, 128),
                      (icon(32, dark), 780, y - 64, 128)])
    preview("preview.png", icons)
    preview("preview-extra.png", marks)
    page = ROOT / "web/index.html"
    html = page.read_text()
    start = html.index('<svg ', html.index('class="folio-brand"'))
    end = html.index('</svg>', start) + len('</svg>')
    inline = ('<svg aria-hidden="true" viewBox="0 0 224 224" stroke-linecap="round" stroke-linejoin="round">\n'
              + ship(43, "currentColor", "var(--paper)", "var(--c-accent)") + '\n</svg>')
    inline = minidom.parseString(inline.replace("\n", "")).documentElement.toprettyxml(indent="  ").strip()
    page.write_text(html[:start] + inline.replace("\n", "\n          ") + html[end:])


if __name__ == "__main__":
    main()
