# Makes kernel/menu.h: the plain menu (one picture for each choice) and "are you sure?".
# Usage: python make_menu.py font.ttf [preview.png]
import os
import sys
from PIL import Image, ImageDraw, ImageFont

W, H = 440, 220        # must fit the smallest screen, 480x272
title = ImageFont.truetype(sys.argv[1], 30)
row = ImageFont.truetype(sys.argv[1], 26)
small = ImageFont.truetype(sys.argv[1], 16)

def picture(selected):
    im = Image.new('RGB', (W, H), (0, 0, 0))
    d = ImageDraw.Draw(im)
    d.text((W // 2, 26), 'Game paused', font=title, fill=(255, 255, 255), anchor='mm')
    for i, words in enumerate(('Resume game', 'Close game')):
        top = 60 + i * 62
        on = i == selected
        d.rounded_rectangle((60, top, W - 61, top + 50), 25,
                            fill=(255, 255, 255) if on else (28, 34, 52))
        d.text((W // 2, top + 25), words, font=row,
               fill=(10, 14, 28) if on else (215, 220, 232), anchor='mm')
    d.text((W // 2, 202), 'X: choose     O: resume', font=small, fill=(140, 146, 162), anchor='mm')
    return im

def sure():
    im = Image.new('RGB', (W, H), (0, 0, 0))
    d = ImageDraw.Draw(im)
    d.text((W // 2, 52), 'Close this game?', font=title, fill=(255, 255, 255), anchor='mm')
    d.text((W // 2, 100), "Anything you haven't saved will be lost.", font=small, fill=(215, 220, 232), anchor='mm')
    d.text((W // 2, 164), 'X: close it     O: go back', font=row, fill=(255, 255, 255), anchor='mm')
    return im

# one palette for all of them
pictures = [picture(0), picture(1), sure()]
both = Image.new('RGB', (W, H * len(pictures)))
for i, im in enumerate(pictures):
    both.paste(im, (0, H * i))
quant = both.quantize(256, dither=Image.Dither.NONE)
palette = quant.getpalette()[:768]
palette += [0] * (768 - len(palette))
pixels = quant.tobytes()

out = ['// Made by make_menu.py.', '#pragma once', '',
       '#define MENU_W %d' % W, '#define MENU_H %d' % H, '',
       'static const unsigned int menu_colors[256] = {']
for i in range(0, 256, 6):
    out.append('    ' + ' '.join('0x%08X,' % (0xFF000000 | palette[3 * c + 2] << 16 |
               palette[3 * c + 1] << 8 | palette[3 * c]) for c in range(i, min(i + 6, 256))))
out += ['};', '', 'static const unsigned char menu_pixels[3][MENU_W * MENU_H] = {']
for n in range(3):
    out.append('  {')
    part = pixels[n * W * H:(n + 1) * W * H]
    for i in range(0, len(part), 24):
        out.append('    ' + ''.join('%d,' % p for p in part[i:i + 24]))
    out.append('  },')
out += ['};', '']
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'menu.h'), 'w', newline='\n').write('\n'.join(out))

if len(sys.argv) > 2:
    screen = Image.new('RGB', (960, 544))
    screen.paste(quant.crop((0, H * 2, W, H * 3)).convert('RGB'), ((960 - W) // 2, (544 - H) // 2))
    screen.save(sys.argv[2])
