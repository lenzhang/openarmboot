#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pack a local PNG as a 96 × 96 straight-alpha RGBA OpenArmBoot icon."""

import argparse
from pathlib import Path

from PIL import Image, ImageOps


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("png", type=Path)
    parser.add_argument("rgba", type=Path)
    args = parser.parse_args()
    with Image.open(args.png, formats=("PNG",)) as original:
        icon = ImageOps.contain(original.convert("RGBA"), (96, 96), Image.Resampling.LANCZOS)
    canvas = Image.new("RGBA", (96, 96))
    canvas.paste(icon, ((96 - icon.width) // 2, (96 - icon.height) // 2))
    args.rgba.write_bytes(canvas.tobytes())


if __name__ == "__main__":
    main()
