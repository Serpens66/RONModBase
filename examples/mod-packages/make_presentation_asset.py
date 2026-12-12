"""Write the original sample menu texture into a copy of the presentation package."""

import argparse
from pathlib import Path
import struct


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, help="copy of the presentation-overlay folder")
    args = parser.parse_args()
    if not (args.package / "ronfixes-info.xml").is_file():
        parser.error("copy presentation-overlay first and pass its folder")

    destination = args.package / "art" / "anim" / "anim_overlay.tga"
    destination.parent.mkdir(parents=True, exist_ok=True)

    # The native menu overlay uses a 1280 by 720 texture. TGA stores BGRA pixels.
    width, height = 1280, 720
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, width, height, 32, 8)
    tinted = bytes((0x70, 0x38, 0x12, 0x45)) * width
    transparent = bytes(width * 4)
    try:
        with destination.open("xb") as asset:
            asset.write(header)
            for row in range(height):
                asset.write(tinted if row < 100 else transparent)
    except FileExistsError:
        parser.error(f"the destination already exists: {destination}")
    print(destination)


if __name__ == "__main__":
    main()
