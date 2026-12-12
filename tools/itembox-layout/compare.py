"""An RE0 shot of the item box screen next to RE1HD's, with RE1HD's layout drawn over the RE0 shot
(biorand/re0#160). Both games map the GUI's 1280x720 units onto the window (1.25 px a unit at 1600x900), so
RE1HD's mouse areas (mouse\\subscr: ITEMBOX_TOP/CENTER/BOTTOM) land where RE1HD draws its list and band.

    python compare.py <re0 shot> <out> <re1hd shot>
"""
import sys
from PIL import Image, ImageDraw

re0 = Image.open(sys.argv[1]).convert('RGB').resize((1600, 900))
ref = Image.open(sys.argv[3]).convert('RGB').resize((1600, 900))

S = 1.25
guides = Image.new('RGBA', (1600, 900), (0, 0, 0, 0))
g = ImageDraw.Draw(guides)
for (x0, y0, x1, y1), c in [((186, 64, 721, 460), (0, 255, 255, 150)),     # the list areas
                            ((186, 229, 721, 295), (255, 0, 255, 150))]:  # the band
    g.rectangle([x0 * S, y0 * S, x1 * S, y1 * S], outline=c, width=2)
over = Image.alpha_composite(re0.convert('RGBA'), guides).convert('RGB')

crop = (200, 0, 1400, 900)
a, b = over.crop(crop), ref.crop(crop)
out = Image.new('RGB', (a.width * 2 + 10, a.height), (30, 30, 30))
out.paste(a, (0, 0))
out.paste(b, (a.width + 10, 0))
out.resize((out.width * 2 // 3, out.height * 2 // 3), Image.LANCZOS).save(sys.argv[2])
