#!/usr/bin/env python3
"""
Convert images to EPD 1.54G format (200x200, 2-bit grayscale, 4 pixels/byte).
Output: C header file with image arrays.
"""
import sys
import os
from PIL import Image

EPD_WIDTH = 200
EPD_HEIGHT = 200
BYTES_PER_ROW = EPD_WIDTH // 4  # 50
IMAGE_SIZE = BYTES_PER_ROW * EPD_HEIGHT  # 10000

# EPD 1.54G 4-COLOR display (from official header):
# 0 = black, 1 = white, 2 = yellow, 3 = red
COLOR_BLACK = 0
COLOR_WHITE = 1
COLOR_YELLOW = 2
COLOR_RED = 3

def rgb_to_epd(r, g, b):
    """Map RGB pixel to EPD 1.54G color: 0=black, 1=white, 2=yellow, 3=red."""
    lum = 0.299 * r + 0.587 * g + 0.114 * b
    mx = max(r, g, b)
    mn = min(r, g, b)
    sat = (mx - mn) / max(mx, 1)

    if lum > 200:
        return COLOR_WHITE
    if lum < 40:
        return COLOR_BLACK

    if sat > 0.2:
        # Yellow: warm colors with high green (orange/gold/yellow)
        if g > 100 and b < 120 and g > mn * 2:
            return COLOR_YELLOW
        # Red: red-dominant or low-saturation warm
        return COLOR_RED
    return COLOR_WHITE


def convert_image(img_path):
    """Convert a single image to EPD 1.54G byte array (RGB color mapping)."""
    img = Image.open(img_path).convert('RGB')
    img = img.resize((EPD_WIDTH, EPD_HEIGHT), Image.LANCZOS)

    pixels = list(img.getdata())
    data = bytearray(IMAGE_SIZE)

    for y in range(EPD_HEIGHT):
        for x in range(0, EPD_WIDTH, 4):
            byte_val = 0
            for i in range(4):
                r, g, b = pixels[y * EPD_WIDTH + (x + i)]
                epd_color = rgb_to_epd(r, g, b)
                byte_val |= (epd_color << (6 - i * 2))
            data[y * BYTES_PER_ROW + x // 4] = byte_val

    return bytes(data)

def generate_header(image_files, output_path):
    """Generate C header file with image arrays."""
    lines = [
        '#ifndef IMAGE_DATA_H',
        '#define IMAGE_DATA_H',
        '',
        '#include <stdint.h>',
        '',
        f'#define IMG_WIDTH  {EPD_WIDTH}',
        f'#define IMG_HEIGHT {EPD_HEIGHT}',
        f'#define IMG_SIZE   {IMAGE_SIZE}  // {EPD_WIDTH}*{EPD_HEIGHT}/4',
        f'#define IMG_COUNT  {len(image_files)}',
        '',
    ]

    for i, img_path in enumerate(image_files):
        name = os.path.splitext(os.path.basename(img_path))[0]
        var_name = f'img_{name.lower().replace("-", "_").replace(" ", "_")}'
        data = convert_image(img_path)

        lines.append(f'// {os.path.basename(img_path)} ({len(data)} bytes)')
        lines.append(f'const uint8_t {var_name}[IMG_SIZE] = {{')

        for y in range(EPD_HEIGHT):
            row = data[y * BYTES_PER_ROW:(y + 1) * BYTES_PER_ROW]
            hex_str = ','.join(f'0x{b:02X}' for b in row)
            lines.append('    ' + hex_str + ',')

        lines.append('};')
        lines.append('')

    # Image pointer array
    lines.append(f'const uint8_t *images[IMG_COUNT] = {{')
    for i, img_path in enumerate(image_files):
        name = os.path.splitext(os.path.basename(img_path))[0]
        var_name = f'img_{name.lower().replace("-", "_").replace(" ", "_")}'
        lines.append(f'    {var_name},')
    lines.append('};')
    lines.append('')
    lines.append('#endif // IMAGE_DATA_H')

    with open(output_path, 'w') as f:
        f.write('\n'.join(lines))

    print(f'Generated {output_path} with {len(image_files)} images')

if __name__ == '__main__':
    if len(sys.argv) < 3:
        print(f'Usage: {sys.argv[0]} output.h image1.png [image2.png ...]')
        sys.exit(1)

    output = sys.argv[1]
    images = sys.argv[2:]
    generate_header(images, output)
