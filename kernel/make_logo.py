# Makes logo.h, the picture ValCover shows while the Vita starts.
# Usage: python make_logo.py font.ttf [preview.png]
import os
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

W, H = 400, 140        # must fit the smallest screen, 480x272

font = ImageFont.truetype(sys.argv[1], 76)

words = Image.new('L', (W, H), 0)
ImageDraw.Draw(words).text((W // 2, 60), 'PS5ita', font=font, fill=255, anchor='mm')
line = Image.new('L', (W, H), 0)
ImageDraw.Draw(line).rounded_rectangle((W // 2 - 62, 110, W // 2 + 62, 112), 1, fill=255)

def tinted(mask, colour, strength=1.0):
    mask = mask.point(lambda v: min(255, int(v * strength)))
    return Image.composite(Image.new('RGB', (W, H), colour), Image.new('RGB', (W, H)), mask)

logo = tinted(words.filter(ImageFilter.GaussianBlur(11)), (40, 110, 255), 1.1)
logo = ImageChops.screen(logo, tinted(line.filter(ImageFilter.GaussianBlur(6)), (60, 150, 255), 3.0))
logo = ImageChops.screen(logo, tinted(line, (150, 205, 255)))
logo.paste((255, 255, 255), (0, 0), words)

# fade to pure black at the edges, so no box can be seen
edge = Image.new('L', (W, H), 0)
ImageDraw.Draw(edge).rectangle((22, 18, W - 23, H - 19), fill=255)
logo = ImageChops.multiply(logo, edge.filter(ImageFilter.GaussianBlur(8)).convert('RGB'))

small = logo.quantize(256, dither=Image.Dither.FLOYDSTEINBERG)
palette = small.getpalette()[:768]
palette += [0] * (768 - len(palette))
pixels = small.tobytes()

out = ['// Made by make_logo.py.', '#pragma once', '',
       '#define LOGO_W %d' % W, '#define LOGO_H %d' % H, '',
       'static const unsigned int logo_colors[256] = {']
for i in range(0, 256, 6):
    out.append('    ' + ' '.join('0x%08X,' % (0xFF000000 | palette[3 * c + 2] << 16 |
               palette[3 * c + 1] << 8 | palette[3 * c]) for c in range(i, min(i + 6, 256))))
out += ['};', '', 'static const unsigned char logo_pixels[LOGO_W * LOGO_H] = {']
for i in range(0, len(pixels), 24):
    out.append('    ' + ''.join('%d,' % p for p in pixels[i:i + 24]))
out += ['};', '']
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'logo.h'), 'w', newline='\n').write('\n'.join(out))

if len(sys.argv) > 2:
    screen = Image.new('RGB', (960, 544))
    screen.paste(small.convert('RGB'), ((960 - W) // 2, (544 - H) // 2))
    screen.save(sys.argv[2])
